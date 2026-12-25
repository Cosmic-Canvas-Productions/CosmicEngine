using System.Text.Json.Serialization;
using System.Text.RegularExpressions;
using Cosmic.Tools;

namespace Cosmic.Studio;

[JsonConverter(typeof(JsonStringEnumConverter<ActivityState>))]
internal enum ActivityState { Waiting,Running,Cancelling,Completed,Failed,Cancelled,Denied,Interrupted,Proposed,Applied,Saved }
internal sealed record ActivityItem(long Id,string Actor,string Title,string Detail,ActivityState State,
    DateTime Started,DateTime Updated,string? Revision=null,string? Target=null,long? Parent=null,
    int Completed=0,int Total=0,int Repeats=1,bool Reviewed=false)
{
    public AgentReceipt? Receipt {get;init;}
    public bool Resolved {get;init;}
    [JsonIgnore] public bool Live=>State is ActivityState.Running or ActivityState.Cancelling or ActivityState.Waiting;
    [JsonIgnore] public bool Issue=>!Resolved && State is ActivityState.Failed or ActivityState.Denied or ActivityState.Interrupted;
    [JsonIgnore] public bool Agent=>Actor.StartsWith("MCP",StringComparison.Ordinal);
    [JsonIgnore] public string Stage=>Detail+(Total>0 ? $"  ·  {Completed} of {Total}" : "")+(Repeats>1 ? "  ×"+Repeats : "");
}
internal sealed record ActivityJournal(int Version,long Serial,DateTime ReviewedAt,ActivityItem[] Items)
{
    public DateTime? AgentReviewedAt {get;init;}
    public DateTime? LastEvictedAt {get;init;}
}
internal sealed record ReviewSummary(DateTime Since,DateTime? Oldest,int Changes,int Completed,int Pending,int Issues,
    ActivityItem[] Entries,DateTime? LastEvictedAt);

internal sealed class ActivityJob
{
    private readonly ActivityService service;
    private readonly CancellationTokenSource stop;
    internal readonly long Id;
    private int committed;
    internal CancellationToken Token=>stop.Token;
    internal bool Cancellable=>Volatile.Read(ref committed)==0 && !stop.IsCancellationRequested;
    internal ActivityJob(ActivityService service,long id,CancellationTokenSource stop)
        =>(this.service,Id,this.stop)=(service,id,stop);
    internal void Update(string stage,int unit=0,int total=0)
        =>service.Progress(Id,stage,unit,total,Token.IsCancellationRequested ? ActivityState.Cancelling : ActivityState.Running);
    internal void Cancel()
    {
        if (!Cancellable) return;
        stop.Cancel();
        service.Progress(Id,"Cancelling",0,0,ActivityState.Cancelling);
    }
    internal void Committing(string stage,int unit=0,int total=0)
    {
        Token.ThrowIfCancellationRequested();
        Interlocked.Exchange(ref committed,1);
        Update(stage,unit,total);
    }
    internal void Export(ExportStep step)
    {
        switch (step)
        {
            case ExportStep.Scene: Update("Writing the scene",1,5);break;
            case ExportStep.Player: Update("Preparing the player",2,5);break;
            case ExportStep.Scripts: Update("Building game code",3,5);break;
            case ExportStep.Verify: Update("Verifying candidate",4,5);break;
            case ExportStep.Publish: Committing("Publishing",5,5);break;
            case ExportStep.Waiting: Committing("Waiting for the destination",5,5);break;
        }
    }
}

internal sealed class DiskBudget
{
    private readonly object gate=new();
    private readonly Dictionary<string,long> reserved=new(StringComparer.OrdinalIgnoreCase);
    internal long KeepFree {get;set;}=512L<<20;
    internal long Pending(string path)
    {
        lock (gate) return reserved.GetValueOrDefault(Volume(path));
    }
    private static string Volume(string path)=>Path.GetPathRoot(Path.GetFullPath(path))!;
    private sealed class Ticket(DiskBudget owner,string volume,long bytes):IDisposable
    {
        private int released;
        public void Dispose()
        {
            if (Interlocked.Exchange(ref released,1)!=0) return;
            lock (owner.gate) owner.reserved[volume]-=bytes;
        }
    }
    internal IDisposable Reserve(string path,long bytes,long minimumFree=0)
    {
        var volume=Volume(path);
        if (bytes<0) throw new ArgumentOutOfRangeException(nameof(bytes));
        lock (gate)
        {
            var next=checked(reserved.GetValueOrDefault(volume)+bytes);
            long reserve=Math.Max(KeepFree,minimumFree);
            if (new DriveInfo(volume).AvailableFreeSpace-reserve<next)
                throw new IOException($"Insufficient space on {volume} · {next>>20} MiB required plus a {reserve>>20} MiB recovery reserve.");
            reserved[volume]=next;
            return new Ticket(this,volume,bytes);
        }
    }
}

internal sealed partial class ActivityService : IDisposable
{
    private readonly Session s;
    private readonly string file;
    private readonly object gate=new();
    private readonly List<ActivityItem> history=[];
    // The command boundary also reports exceptions to the status bar. Track
    // this exact failure without conflating simultaneous jobs with equal text
    // or retaining exceptions after their command has finished.
    private readonly System.Runtime.CompilerServices.ConditionalWeakTable<Exception,object> reported=new();
    internal bool ConsumeFailure(Exception error)=>reported.Remove(error.GetBaseException());
    private readonly Dictionary<long,ActivityJob> running=[];
    private readonly SemaphoreSlim heavy=new(2,2);
    private readonly SemaphoreSlim artifacts=new(1,1);
    private long serial;
    private DateTime reviewedAt,agentReviewedAt;
    private DateTime? lastEvictedAt;
    private int pending;
    private bool closed;
    private Task writer=Task.CompletedTask;
    private readonly DispatcherTimer timer=new(){Interval=TimeSpan.FromMilliseconds(125)};
    private readonly DispatcherTimer save=new(){Interval=TimeSpan.FromMilliseconds(900)};
    internal readonly DiskBudget Budget=new();
    internal event Action? Changed;
    internal event Action<string>? StorageIssue;
    internal int Publications {get;private set;}
    internal bool Busy {get{lock(gate) return running.Count>0;}}
    internal ActivityService(Session session)
    {
        s=session;
        file=Path.Combine(s.Profile.Workspace,"Activity.json");
        var data=StudioProfile.Recover(file,()=>new ActivityJournal(1,0,DateTime.UtcNow,[]),j=>
        {
            if (j.Version!=1 || j.Items is not {Length:<=512} || j.Items.Any(x=>x==null || x.Id<=0 || x.Id>j.Serial ||
                x.Actor==null || x.Title==null || x.Detail==null) || j.Items.Select(x=>x.Id).Distinct().Count()!=j.Items.Length)
                throw new InvalidDataException("Invalid Activity history.");
        },Console.Error.WriteLine,out _);
        reviewedAt=data.ReviewedAt;
        agentReviewedAt=data.AgentReviewedAt ?? reviewedAt;
        lastEvictedAt=data.LastEvictedAt;
        serial=data.Serial;
        foreach (var old in data.Items)
            history.Add(old.Live || old.State==ActivityState.Proposed ? old with {State=ActivityState.Interrupted,Detail="Interrupted · inspect the destination before retrying",
                Updated=DateTime.UtcNow,Reviewed=false} : old);
        timer.Tick+=(_,_)=>
        {
            if (Interlocked.Exchange(ref pending,0)==0)
            {
                if (!Busy) timer.Stop();
                return;
            }
            Publications++;
            Changed?.Invoke();
            if (!save.IsEnabled) save.Start();
        };
        save.Tick+=(_,_)=>{save.Stop();Persist();};
        if (data.Items.Any(x=>x.Live || x.State==ActivityState.Proposed)) Notify();
    }
    [GeneratedRegex(@"(?i)(https?://\S+|(?:password|bearer|apikey|access_token|secret)[ =:\s]+\S+)",RegexOptions.CultureInvariant)]
    private static partial Regex Sensitive();
    private static string Brief(string? value,int n=350)
    {
        if (string.IsNullOrWhiteSpace(value)) return "";
        var text=value[..Math.Min(n,value.Length)].Split('\r','\n')[0];
        return Sensitive().Replace(text,"[private]");
    }
    private void Notify()
    {
        if (closed || Interlocked.Exchange(ref pending,1)!=0) return;
        Dispatch.UIThread.Post(()=>{if (!closed && !timer.IsEnabled) timer.Start();},DispatcherPriority.Background);
    }
    private void Trim()
    {
        var age=DateTime.UtcNow.AddDays(-30);
        void Evict(int index)
        {
            var item=history[index];
            if (lastEvictedAt==null || item.Updated>lastEvictedAt) lastEvictedAt=item.Updated;
            history.RemoveAt(index);
        }
        for (int i=history.Count-1;i>=0;i--)
        {
            var x=history[i];
            if (!x.Live && !x.Issue && x.State!=ActivityState.Proposed && x.Updated<age && x.Reviewed) Evict(i);
        }
        while (history.Count>320)
        {
            int remove=history.FindLastIndex(x=>!x.Live && x.Reviewed && !x.Issue);
            if (remove<0) remove=history.FindLastIndex(x=>!x.Live && !x.Issue && x.State!=ActivityState.Proposed);
            if (remove<0) remove=history.FindLastIndex(x=>!x.Live && x.State!=ActivityState.Proposed);
            if (remove<0) break;
            Evict(remove);
        }
    }
    internal long Record(string actor,string title,string detail,ActivityState state=ActivityState.Completed,
        string? revision=null,string? target=null,long? parent=null,bool combine=false,AgentReceipt? receipt=null)
    {
        DateTime now=DateTime.UtcNow;
        actor=Brief(actor,120);title=Brief(title,160);detail=Brief(detail);
        lock (gate)
        {
            if (closed) return -1;
            var old=combine && history.Count!=0 ? history[0] : null;
            if (old!=null && !old.Reviewed && !old.Live && old.Title==title && old.Actor==actor && old.Detail==detail &&
                old.State==state && old.Target==target && (now-old.Updated).TotalSeconds<15)
            {
                history[0]=old with {Updated=now,Repeats=old.Repeats+1};
                Notify();
                return old.Id;
            }
            var item=new ActivityItem(++serial,actor,title,detail,state,now,now,revision==null ? null : Brief(revision,150),
                target==null ? null : Brief(target,640),parent){Receipt=receipt};
            history.Insert(0,item);
            if (history.Count>320) Trim();
            Notify();
            return item.Id;
        }
    }
    internal void Progress(long id,string detail,int unit,int total,ActivityState status)
    {
        lock (gate)
        {
            int index=history.FindIndex(x=>x.Id==id);
            if (index<0 || !history[index].Live) return;
            var item=history[index];
            if (item.State==ActivityState.Cancelling && status==ActivityState.Running) return;
            history[index]=item with {Detail=Brief(detail),Updated=DateTime.UtcNow,Completed=unit,Total=total,State=status,Reviewed=false};
            Notify();
        }
    }
    internal ActivityItem[] Entries()
    {
        lock (gate) return history.ToArray();
    }
    internal void Finish(long id,string detail,ActivityState state,string? target,AgentReceipt? receipt)
    {
        lock (gate)
        {
            int index=history.FindIndex(x=>x.Id==id);
            if (index<0 || !history[index].Live && history[index].State!=ActivityState.Proposed) return;
            var old=history[index];
            history[index]=old with {Detail=Brief(detail),Updated=DateTime.UtcNow,State=state,Target=Brief(target,640),
                Receipt=receipt,Revision=receipt?.After ?? old.Revision,Reviewed=false};
            Notify();
        }
    }
    internal void Resolve(long id)
    {
        lock(gate)
        {
            int index=history.FindIndex(x=>x.Id==id && x.Issue);
            if (index<0) return;
            history[index]=history[index] with {Resolved=true};
            Notify();
        }
    }
    internal ReviewSummary Review(bool agentOnly=false)
    {
        lock (gate)
        {
            var next=history.Where(x=>(!agentOnly || x.Agent) && (!x.Reviewed || x.Live || x.Issue)).ToArray();
            return new(agentOnly ? agentReviewedAt : reviewedAt,history.LastOrDefault()?.Started,
                next.Count(x=>x.State is ActivityState.Applied or ActivityState.Saved),
                next.Count(x=>x.State==ActivityState.Completed),next.Count(x=>x.Live || x.State==ActivityState.Proposed),
                next.Count(x=>x.Issue),next,lastEvictedAt);
        }
    }
    internal void MarkReviewed(bool agentOnly=false)
    {
        lock (gate)
        {
            for (int i=0;i<history.Count;i++)
                if (!history[i].Live && history[i].State!=ActivityState.Proposed && (!agentOnly || history[i].Agent))
                    history[i]=history[i] with {Reviewed=true};
            agentReviewedAt=DateTime.UtcNow;
            if (!agentOnly) reviewedAt=agentReviewedAt;
            Trim();
            Notify();
        }
    }
    internal bool CanCancel(long id)
    {
        lock(gate) return running.TryGetValue(id,out var job) && job.Cancellable;
    }
    internal void Cancel(long id)
    {
        ActivityJob? job;
        lock(gate) job=running.GetValueOrDefault(id);
        job?.Cancel();
    }
    internal async Task<T> Run<T>(string title,Func<ActivityJob,Task<T>> action,CancellationToken outer,
        string actor="Studio",string? target=null,long estimate=0,bool exclusive=false,string? revision=null,
        Func<T,string>? summary=null,Func<T,bool>? success=null,long? parent=null)
    {
        long id=Record(actor,title,"Waiting for a work slot",ActivityState.Waiting,revision,target,parent);
        using var stop=CancellationTokenSource.CreateLinkedTokenSource(outer,s.Token);
        var job=new ActivityJob(this,id,stop);
        lock (gate)
        {
            if (closed) throw new ObjectDisposedException(nameof(ActivityService));
            running.Add(id,job);
        }
        bool acquired=false,limited=false;
        try
        {
            if (exclusive) {await artifacts.WaitAsync(job.Token);acquired=true;}
            await heavy.WaitAsync(job.Token);
            limited=true;
            job.Token.ThrowIfCancellationRequested();
            using var ticket=estimate>0 ? Budget.Reserve(target ?? s.Profile.Root,estimate) : null;
            job.Update("Preparing");
            T result=await action(job);
            bool ok=success?.Invoke(result) ?? true;
            Progress(id,summary?.Invoke(result) ?? (ok ? "Completed" : "See Console"),0,0,ok ? ActivityState.Completed : ActivityState.Failed);
            return result;
        }
        catch (OperationCanceledException) when (job.Token.IsCancellationRequested)
        {
            Progress(id,"Cancelled",0,0,ActivityState.Cancelled);
            throw;
        }
        catch (Exception e)
        {
            Progress(id,e.GetBaseException().Message,0,0,ActivityState.Failed);
            reported.GetOrCreateValue(e.GetBaseException());
            throw;
        }
        finally
        {
            if (limited) heavy.Release();
            if (acquired) artifacts.Release();
            lock (gate) running.Remove(id);
        }
    }
    private void Persist()
    {
        ActivityJournal journal;
        lock (gate) journal=new(1,serial,reviewedAt,history.ToArray()){AgentReviewedAt=agentReviewedAt,LastEvictedAt=lastEvictedAt};
        var previous=writer;
        writer=Task.Run(async ()=>
        {
            await previous.ConfigureAwait(false);
            try {StudioProfile.Store(file,journal);}
            catch (Exception e)
            {
                Console.Error.WriteLine(e.Message);
                Dispatch.UIThread.Post(()=>{if (!closed) StorageIssue?.Invoke("Activity history unavailable · "+e.Message);});
            }
        });
    }
    public void Dispose()
    {
        timer.Stop();save.Stop();
        lock (gate)
        {
            closed=true;
            if (serial!=0) Persist();
        }
        writer.GetAwaiter().GetResult();
    }
}

using Cosmic.Tools;
using System.IO;
using System.Globalization;
using System.Text;
using System.Security.Cryptography;

namespace Cosmic.Studio;

// Each running window owns one marker and two immutable checkpoints.
// DeleteOnClose normally removes the marker even on abnormal process
// exit. An abandoned marker on disk is ignored if it can be opened.
internal sealed class RecoveryStore : IDisposable
{
    internal string Folder { get; }
    private readonly string session=Guid.NewGuid().ToString("N");
    private readonly Queue<(DiskScene Scene,DiskScene? Metadata)> owned=new(3);
    private FileStream? marker;
    private long timestamp;

    internal RecoveryStore(Options options)
    {
        static string Key(string? path)=>path==null ? "" : Path.GetFullPath(path).ToUpperInvariant();
        // A rebuild can replace Compiled/Relay.dll with bin/.../Game.dll.
        // Preserve the project's recovery set across those transitions.
        string identity=string.Join('\0',Key(options.Scene),Key(options.Catalog),Key(options.Library));
        string hash=Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(identity)));
        Folder=Path.Combine(options.Saves!,".cosmic-recovery",hash[..32]);
    }

    private string Marker(string id)=>Path.Combine(Folder,id+".active");

    private bool Exists()
    {
        string parent=Path.GetDirectoryName(Folder)!;
        if (!Directory.Exists(parent)) return false;
        static void Check(string dir)
        {
            if ((File.GetAttributes(dir)&FileAttributes.ReparsePoint)!=0)
                throw new IOException("Recovery requires a regular directory");
        }
        Check(parent);
        if (!Directory.Exists(Folder)) return false;
        Check(Folder);
        return true;
    }

    private bool Active(string id)
    {
        if (id==session) return true;
        string path=Marker(id);
        if (!File.Exists(path)) return false;
        try
        {
            using var file=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.None);
            return false;
        }
        catch (FileNotFoundException) { return false; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return true; }
    }

    internal static long Time(DiskScene item)=>long.Parse(Path.GetFileName(item.FileName).AsSpan(0,16),
        NumberStyles.HexNumber,CultureInfo.InvariantCulture);

    // Enumerate only our format. Do not treat arbitrary JSON files as a
    // checkpoint. Verify contents before displaying a recovery offer and
    // again when the user actually chooses to restore it.
    internal DiskScene? Latest(CancellationToken cancel)=>Candidates(cancel).FirstOrDefault();

    // Each interrupted window gets its own offer. An invalid newer
    // checkpoint cannot hide the earlier intact copy in that session.
    internal DiskScene[] Candidates(CancellationToken cancel)
    {
        if (!Exists()) return [];
        List<DiskScene> files=[];
        foreach (var path in Directory.EnumerateFiles(Folder,"*.scene.json"))
        {
            cancel.ThrowIfCancellationRequested();
            string name=Path.GetFileName(path);
            if (name.Length!=16+1+32+1+64+11 || name[16]!='.' || name[49]!='.' ||
                !long.TryParse(name.AsSpan(0,16),NumberStyles.HexNumber,CultureInfo.InvariantCulture,out long ticks) ||
                ticks<1 || ticks>DateTime.MaxValue.Ticks ||
                !Guid.TryParseExact(name.AsSpan(17,32),"N",out _)) continue;
            var digest=name[50..114];
            if (digest.Any(x=>!char.IsAsciiHexDigit(x)) || Active(name[17..49])) continue;
            files.Add(new(path,digest));
        }
        files.Sort((a,b)=>string.CompareOrdinal(b.FileName,a.FileName));
        var sessions=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var result=new List<DiskScene>();
        foreach (var item in files)
        {
            cancel.ThrowIfCancellationRequested();
            string id=Path.GetFileName(item.FileName)[17..49];
            if (sessions.Contains(id)) continue;
            try
            {
                if (!SceneStorage.Matches(item)) continue;
                sessions.Add(id);
                result.Add(item);
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        }
        return result.ToArray();
    }

    internal DiskScene Write(Action<Stream> write,CancellationToken cancel,Func<DiskScene,DiskScene?>? metadata=null)
    {
        cancel.ThrowIfCancellationRequested();
        if (!Exists())
        {
            Directory.CreateDirectory(Folder);
            if (!Exists()) throw new IOException("Cannot create the recovery folder");
        }
        marker??=new FileStream(Marker(session),FileMode.CreateNew,FileAccess.ReadWrite,
            FileShare.None,1,FileOptions.DeleteOnClose);
        timestamp=Math.Max(timestamp+1,DateTime.UtcNow.Ticks);
        var item=SceneStorage.Snapshot(Folder,digest=>$"{timestamp:x16}.{session}.{digest}.scene.json",write,cancel);
        owned.Enqueue((item,metadata?.Invoke(item)));
        while (owned.Count>2) Retire();
        return item;
    }

    private void Retire()
    {
        var (item,metadata)=owned.Dequeue();
        if (Exists() && File.Exists(item.FileName) && SceneStorage.Matches(item))
        {
            File.Delete(item.FileName);
            if (metadata!=null && metadata.FileName==item.FileName+".editor.json" &&
                File.Exists(metadata.FileName) && SceneStorage.Matches(metadata)) File.Delete(metadata.FileName);
        }
    }

    internal void Clear()
    {
        while (owned.Count>0) Retire();
    }

    public void Dispose()
    {
        marker?.Dispose();
        marker=null;
    }
}

internal sealed class RecoverySchedule
{
    internal const int QuietMs=1800, MaximumMs=20000, RetryMs=5000;
    private (ulong Content,ulong LastId)? seen, written;
    private long? began;
    private long due, earliest;

    internal bool Update((ulong Content,ulong LastId) value,long now)
    {
        if (seen!=value)
        {
            seen=value;
            began??=now;
            due=Math.Min(now+QuietMs,began.Value+MaximumMs);
        }
        return written!=value && now>=due && now>=earliest;
    }

    internal void Captured((ulong Content,ulong LastId) value)
    {
        written=value;
        began=null;
        earliest=0;
    }

    internal void Retry(long now,int interval)=>earliest=now+interval;

    internal void Reset()
    {
        seen=written=null;
        began=null;
        due=earliest=0;
    }
}

// Poll on the UI's slow status cadence. No task, buffer or timer on a
// clean idle frame. At most one background file operation per window.
// The worker never waits for the dispatcher, including during shutdown.
internal sealed class Recovery(Project project,Options options,CancellationToken cancel,
    Action<string,bool> report,PlacementBook placements) : IDisposable
{
    internal sealed record Offer(DiskScene Scene,string Name);
    private readonly RecoveryStore store=new(options);
    private readonly RecoverySchedule schedule=new();
    private Task? pending;
    private Task<Offer[]>? search;
    private (ulong Content,ulong LastId)? capturing;
    private bool snapshots, clear;
    internal bool DiscardOnClose { get; set; }
    internal Offer[] Offers {get;private set;}=[];
    internal DiskScene? Previous=>Offers.FirstOrDefault()?.Scene;
    internal bool Busy=>pending!=null;

    internal void Start()
    {
        search=Task.Run(()=>store.Candidates(cancel).Select(disk=>
        {
            cancel.ThrowIfCancellationRequested();
            var origin=placements.Read(disk,true);
            return new Offer(disk,origin.Level is { } level ? $"{origin.LevelName}   ·   #{level}" : "Scene copy");
        }).ToArray(),cancel);
        pending=search;
    }

    internal void Reset()
    {
        schedule.Reset();
        clear=snapshots || capturing!=null;
    }

    // Called with the scene command gate held. Capture a stable identity
    // before scheduling work. Pagination checks authored versions only,
    // allowing play ticks, selection and viewport activity to continue.
    internal void Poll((ulong Content,ulong LastId) key,bool dirty,Revision revision,long now)
    {
        if (pending is { IsCompleted:false }) return;
        if (pending!=null)
        {
            try
            {
                pending.GetAwaiter().GetResult();
                if (search!=null)
                {
                    Offers=search.Result;
                    if (Previous!=null)
                    {
                        var saved=new DateTime(RecoveryStore.Time(Previous),DateTimeKind.Utc).ToLocalTime();
                        report($"Interrupted session from {saved:g}   ·   File / Restore scene",false);
                    }
                }
                else if (capturing is { } finished)
                {
                    snapshots=true;
                    if (!clear) schedule.Captured(finished);
                }
            }
            catch (OperationCanceledException) when (cancel.IsCancellationRequested) { }
            catch (InvalidOperationException) when (capturing!=null && (capturing!=key || clear))
            {
                // A real edit invalidated a partial copy. Retry the latest
                // document once edits settle, without reporting a failure.
                schedule.Retry(now,250);
            }
            catch (Exception error)
            {
                schedule.Retry(now,RecoverySchedule.RetryMs);
                report("Recovery unavailable. "+error.Message,true);
            }
            finally { pending=search=null; capturing=null; }
        }
        if (cancel.IsCancellationRequested) return;
        if (!dirty) Reset();
        if (clear)
        {
            clear=snapshots=false;
            pending=Task.Run(store.Clear,cancel);
            return;
        }
        if (!dirty || !schedule.Update(key,now)) return;
        var metadata=placements.Capture();
        var copy=project.BeginDocument(revision);
        capturing=key;
        // Never pass cancellation to Task.Run here. The delegate owns
        // the native copy and must release it even when already canceled.
        pending=Task.Run(()=>
        {
            using (copy) store.Write(stream=>project.WriteDocument(copy,stream,cancel),cancel,
                disk=>placements.Store(disk,metadata,true,cancel));
        });
    }

    public void Dispose()
    {
        try { pending?.GetAwaiter().GetResult(); }
        catch (OperationCanceledException) when (cancel.IsCancellationRequested) { }
        catch (Exception e) { Console.Error.WriteLine("Recovery capture ended. "+e.Message); }
        try { if (DiscardOnClose) store.Clear(); }
        catch (Exception e) { Console.Error.WriteLine("Could not remove the last recovery file. "+e.Message); }
        finally { store.Dispose(); }
    }
}

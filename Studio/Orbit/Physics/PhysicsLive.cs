using System.Diagnostics;
using System.Numerics;
using Avalonia.Interactivity;
using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed partial class PhysicsPane
{
    private readonly TextBlock stats=Label("",13,Muted),detail=Label("",13),events=Label("",12,Muted),page=Label("",12);
    private readonly ListBox bodies=new(){Height=216,Background=Inset,BorderThickness=new(0)};
    private Control? runtime;
    private readonly List<string> names=[];
    private ulong[] displayed=[];
    private static string XYZ(Vector3 v)=>$"{v.X:F3}    {v.Y:F3}    {v.Z:F3}";
    private static string Describe(ContactMark mark)
    {
        var c=mark.Hit;
        string type=c.Sensor ? "sensor" : "solid";
        return $"{mark.Stamp.Tick,6}    {(c.Transition==ContactTransition.Added ? "+" : "−")}   {c.First} → {c.Second}   {type}";
    }

    private readonly Border captureSettings=new();
    private readonly TextBlock coverage=Label("",12,Muted);
    internal bool TraceEnabled
    {
        get=>trace.IsChecked==true;
        set=>trace.IsChecked=value;
    }

    internal void ConfigureTrace(TraceLimits next)
    {
        lock (s.Tools.Commands) Trace.Configure(next);
        observed=0;
        if (s.State.Playing) Tick();
        else note.Text=$"Trace limits applied for this session · {next.Page} bodies · {next.Frames} snapshots · {next.History} transitions";
    }

    private Control TraceControls()
    {
        var limits=Trace.Limits;
        var pageSize=Entry(limits.Page.ToString(),"Bodies per page");
        var frames=Entry(limits.Frames.ToString(),"Pose snapshot history");
        var records=Entry(limits.History.ToString(),"Contact transition history");
        var guidance=Label("Keeps the newest records. Reducing a limit can discard older entries.",12,Muted);
        guidance.TextWrapping=TextWrapping.Wrap;
        static int Value(TextBox field)=>int.TryParse(field.Text,out var n) ? n : 0;
        var apply=ActionButton("Apply trace limits",()=>s.Try(()=>
            ConfigureTrace(new(Value(pageSize),Value(frames),Value(records)))));
        return new Expander
        {
            Header="Trace limits",
            Content=Column(Across("*,*,*",Label("Bodies",12),Label("Snapshots",12),Label("Contacts",12)),
                Across("*,*,*",pageSize,frames,records),guidance,apply)
        };
    }

    private void LiveForm()
    {
        buttons.IsVisible=false;
        editDocument=document.Child;
        if (runtime==null)
        {
            void Page(int delta)
            {
                lock (s.Tools.Commands)
                {
                    if (!s.Project.State.Playing) return;
                    Trace.PageBy(delta);
                }
                observed=0;Tick();
            }
            var navigation=Row(ActionButton("‹",()=>Page(-1)),ActionButton("›",()=>Page(1)),page,trace);
            void Select()
            {
                int index=bodies.SelectedIndex;
                if ((uint)index<displayed.Length && s.State.Playing) s.Try(()=>s.Select(displayed[index]));
            }
            bodies.DoubleTapped+=(_,_)=>Select();
            bodies.KeyDown+=(_,e)=>{if (e.Key==Key.Enter) Select();};
            stats.TextWrapping=detail.TextWrapping=events.TextWrapping=coverage.TextWrapping=TextWrapping.Wrap;
            runtime=Scroll(Column(stats,navigation,bodies,Label("Selected body",13,Fore,true),
                detail,Label("Recent transitions",13,Fore,true),events,coverage,captureSettings));
        }
        notice.Text=Dirty ? "Edit draft retained · Play is read-only." : "";
        captureSettings.Child=TraceControls();
        document.Child=runtime;
    }

    private void History()=>s.Try(()=>
    {
        ContactMark[] data;
        TraceCoverage history;
        lock (s.Tools.Commands)
        {
            data=Trace.Recent(Trace.Count,Trace.Last);
            history=Trace.Coverage;
        }
        if (data.Length==0) throw new InvalidOperationException("No recorded transitions. "+history.Status);
        new Picker<ContactMark>("Contact history",()=>data.Select(x=>new Choice<ContactMark>(Describe(x),
            x.Hit.Transition==ContactTransition.Added ? "Point   "+XYZ(x.Hit.Point)+"     Normal   "+XYZ(x.Hit.Normal) :
            "Separation",x)),x=>s.Try(()=>
            {
                if (!s.State.Playing || s.State.Revision.Generation!=x.Stamp.Generation)
                    throw new InvalidOperationException("The selected contact belongs to a previous run.");
                s.Select(x.Hit.First);
                s.Select(x.Hit.Second,true);
            })).Show(Owner);
    });

    private void Tick()
    {
        if (!Visible || !s.State.Playing || !playing) return;
        long now=Stopwatch.GetTimestamp();
        if (s.Player.Stream.Running && now-observed<Stopwatch.Frequency/12) return;
        observed=now;
        try
        {
            ContactMark[] latest;
            TraceCoverage history;
            TickCoverage? current;
            BodyPose[] rows;
            PhysicsStats? solver;
            BodyPose? selected;
            Revision stamp;
            lock (s.Tools.Commands)
            {
                var state=s.Project.State;
                if (!state.Playing) return;
                stamp=state.Revision;
                if (Trace.Last!=stamp) Trace.Capture(stamp);
                solver=Trace.Stats;
                history=Trace.Coverage;
                current=Trace.At(stamp);
                rows=Trace.Poses(stamp).ToArray();
                latest=Trace.Recent(8,stamp);
                selected=s.Selection.LastOrDefault() is >0 and var actor && s.Project.TryReadBody(stamp,actor,out var body)
                    ? body : null;
            }
            banner.Text="Play   ·   Tick "+stamp.Tick;
            if (history.Error!=null) notice.Text=history.Error;
            stats.Text=solver is {} live ?
                $"{live.Bodies} bodies    {live.Active} active    {live.Suspended} suspended\n"+
                $"{live.ContactEvents} events   ·   {live.MembershipChanges} membership changes\n"+
                $"Peak scratch {live.ScratchPeak/1024d:F1} KiB    Fallbacks {live.ScratchFallbacks}/{live.BufferFallbacks}" :
                "No active physics solver in this level.";
            page.Text=rows.Length==0 ? "0" : $"{history.Offset+1}–{history.Offset+rows.Length} of {solver?.Bodies}";
            names.Clear();
            foreach (var row in rows)
            {
                string title=s.Tree.Objects.TryGetValue(row.ObjectId,out var node) ? node.Name : "Runtime";
                names.Add($"#{row.ObjectId}   {title}   ·   {(row.Suspended ? "Suspended" : row.Active ? "Active" : "Resting")}");
            }
            if (bodies.ItemsSource is not string[] values || !values.SequenceEqual(names))
            {
                int index=bodies.SelectedIndex;
                displayed=rows.Select(x=>x.ObjectId).ToArray();
                bodies.ItemsSource=names.ToArray();
                if (index>=0 && index<displayed.Length) bodies.SelectedIndex=index;
            }
            detail.Text=selected is {} pose ?
                $"#{pose.ObjectId}     {(pose.Active ? "active" : pose.Suspended ? "suspended" : "resting")}\n"+
                $"Position   {XYZ(pose.Position)}\nVelocity   {XYZ(pose.LinearVelocity)} m/s\n"+
                $"Spin   {XYZ(pose.AngularVelocity)} rad/s\n"+
                $"XYZW   {pose.Rotation.X:F2}   {pose.Rotation.Y:F2}   {pose.Rotation.Z:F2}   {pose.Rotation.W:F2}" :
                "Double-click a body or press Enter to inspect it.";
            string empty=history.Incomplete ? "No transitions retained for the observed ticks." :
                history.Observed==0 ? "Awaiting the first tick." : "No contact transitions in the observed ticks.";
            events.Text=latest.Length==0 ? empty : string.Join("\n",latest.Select(Describe));
            coverage.Foreground=history.Incomplete ? Warn : Muted;
            coverage.Text=history.Status+
                (history.MostRecentGap is {} gap ? $"\nLast unobserved tick {gap:N0}" : "")+
                (history.OldestTransition is {} start ? $"\nOldest retained transition at tick {start:N0}" : "")+
                $"\n{history.Poses:N0} pose snapshots · {history.PoseEvictions:N0} overwritten"+
                $"\n{history.BodiesOnPage:N0} of {history.Bodies:N0} body poses on this page";
            note.Text=(TraceEnabled && history.Error==null ? "Tick tracing" : "Snapshots only")+
                (current is {} tick ? $"   ·   {tick.Retained} of {tick.Transitions} transitions this tick" : "   ·   Tick unavailable");
            if (!s.Player.Stream.Running) Overlay(host.Scene);
        }
        catch (Exception ex) {notice.Text=ex.Message;}
    }

    private void Overlay(WorldView view)
    {
        if (!Visible || draw.IsChecked!=true || !view.Loaded)
        {
            if (view.Physics!=null) view.ShowBodies(null);
            return;
        }
        var shown=view.Shown.Stamp;
        var list=new List<BodyOutline>();
        ContactMark[] hits=[];
        if (s.State.Playing)
        {
            lock (s.Tools.Commands)
            {
                if (s.Project.State.Revision.Generation!=shown.Generation || shown.Generation!=currentGeneration) return;
                foreach (ref readonly var pose in Trace.Poses(shown))
                {
                    if (!definitions.TryGetValue(pose.ObjectId,out var body))
                    {
                        if (s.Project.TryReadBodyDefinition(s.Project.State.Revision,pose.ObjectId,out var registered))
                            body=registered;
                        definitions.Add(pose.ObjectId,body);
                    }
                    var world=Matrix4x4.CreateFromQuaternion(pose.Rotation);
                    world.Translation=pose.Position;
                    list.Add(new(pose.ObjectId,world,body,pose.LinearVelocity,pose.Active,pose.Suspended));
                }
                hits=Trace.Recent(32,shown,40);
            }
        }
        else
        {
            BodyDefinition? pending=null;
            Matrix4x4? pivot=null;
            if (!Solver && Form!=null && shown==stamp)
            {
                try
                {
                    pending=Form.Body();
                    if (Form.Wrap) pivot=Form.Pivot();
                }
                catch (Exception ex) {note.Text=ex.Message;}
            }
            lock (s.Tools.Commands)
            {
                if (s.Project.State.Revision!=shown || s.State.Revision!=shown) return;
                var selected=Selection.ToHashSet();
                if (!Solver && pending.HasValue)
                    foreach (var item in items.Take(64))
                        list.Add(new(item.Id,pivot ?? item.World,pending,pending.Value.LinearVelocity,true,false,Dirty || item.Body==null));
                for (int i=0;i<s.Tree.Objects.Count && list.Count<64;i++)
                {
                    var n=s.Tree.At(i);
                    if (!n.Body || s.Hidden(n.Id) || !Solver && pending.HasValue && selected.Contains(n.Id)) continue;
                    var item=s.Project.Find(n.Id);
                    if (item.Body is {} def) list.Add(new(item.Id,item.World,def,def.LinearVelocity,true,false));
                }
            }
        }
        view.ShowBodies(new(shown,list.ToArray(),hits));
    }
}

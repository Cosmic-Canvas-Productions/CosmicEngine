using System.Diagnostics;
using System.Numerics;
using Avalonia.VisualTree;
using Cosmic.Studio.Motion;

namespace Cosmic.Studio;

internal sealed partial class TimelinePane : IDisposable
{
    private readonly StudioWindow host;
    private readonly Session s;
    private readonly TakeLibrary library;
    private readonly Stack<Take> undo=[],redo=[];
    private readonly DispatcherTimer timer=new(){Interval=TimeSpan.FromMilliseconds(16)};
    private readonly Button player,subject,attach,back,audition,joint,name;
    private readonly TextBlock details=Label("",12,Muted),time=Label("",12,Fore,true);
    private readonly StackPanel controls;
    internal readonly TakeCanvas Canvas;
    internal readonly Control Root;
    internal Take Value {get; private set;}
    internal SavedTake? Saved {get; private set;}
    internal int Cursor {get; private set;}
    internal Track Track {get; private set;}
    internal ulong Actor {get; private set;}
    internal bool Busy {get;private set;}
    internal bool Dirty=>committed!=Value;
    private Take committed;
    private long started,observed;
    private int first,highlight=-1;
    private bool hidden,closed;
    private SkeletonSampler? skeleton;
    private (Revision Revision,ulong Actor,Take Take,SceneObject Item,Matrix4x4 Parent,Vector3[] Trail)? cached;
    private Window Owner=>(Window?)TopLevel.GetTopLevel(Root) ?? host;
    private bool Visible=>!closed && Root.IsAttachedToVisualTree() && Root.IsEffectivelyVisible;
    private CharacterInfo? Rig=>s.Project.Character;
    internal string Clip(int number)=>number<0 ? "Rest" : Rig!.Clips[number].Name;
    internal TimelinePane(StudioWindow host)
    {
        this.host=host;
        s=host.Session;
        library=new(s);
        committed=Value=Take.New("Take 1",Rig);
        Canvas=new(this);
        Track=Rig==null ? Track.Root : Track.Clips;
        back=IconButton("undo","Undo timeline edit  Ctrl+Z",()=>Undo(false));
        subject=ActionButton("Use selection",()=>s.Try(()=>Target(s.Selection.LastOrDefault())),"Bind the preview to the selected object");
        subject.MaxWidth=160;
        name=ActionButton(Value.Name,()=>_=s.TryAsync(Settings),"Name, duration and repeat");
        name.MaxWidth=150;
        player=IconButton("play","Audition on the Scene view  Space",Toggle);
        audition=IconButton("eye","Show or hide the preview pose",()=>{hidden=!hidden;Refresh();});
        joint=ActionButton("Skeleton",PickJoint,"Show joints and select a bone");
        joint.MaxWidth=130;
        joint.IsVisible=Rig!=null;
        attach=ActionButton("Attach…",()=>_=s.TryAsync(()=>Attach(false)),"Review and attach the published component");
        controls=Row(ActionButton("New",()=>_=s.TryAsync(New)),ActionButton("Open…",()=>_=s.TryAsync(Pick)),name,
            ActionButton("Save + build",()=>_=s.TryAsync(Publish),"Write the gameplay component and build the project  Ctrl+S"),
            attach,subject,audition,joint,back,ActionButton("Redo",()=>Undo(true),flat:true),ActionButton("Fit",Canvas.Fit,flat:true));
        var transport=Row(ActionButton("|‹",()=>Seek(0),flat:true),player,ActionButton("›",()=>Seek(Cursor+1),flat:true),time,
            ActionButton("Key…",Edit,"Add or update the selected track at this tick"),
            ActionButton("Remove",Remove,"Delete selected key"));
        transport.Margin=new(2,0,9,0);
        details.Margin=new(6,0,6,0);
        var viewer=new ScrollViewer{Content=controls,
            HorizontalScrollBarVisibility=Avalonia.Controls.Primitives.ScrollBarVisibility.Auto,
            VerticalScrollBarVisibility=Avalonia.Controls.Primitives.ScrollBarVisibility.Disabled};
        Root=Scroll(Surface(Down("32,Auto,32",viewer,Canvas,Across("Auto,*",transport,details)),PanelBg,4));
        timer.Tick+=(_,_)=>Advance();
        Root.AttachedToVisualTree+=(_,_)=>Dispatch.UIThread.Post(Refresh,DispatcherPriority.Loaded);
        Root.DetachedFromVisualTree+=(_,_)=>{Stop();host.Scene.ShowPose(null);};
        s.Changed+=Refresh;
        s.Tick+=Live;
        s.SceneReplaced+=Clear;
    }

    private void Clear() {Actor=0;cached=null;Stop();host.Scene.ShowPose(null);}
    internal void Target(ulong actor)
    {
        if (actor==0 || s.State.Playing) throw new InvalidOperationException("Choose a scene object in Edit.");
        var item=s.Project.Find(actor);
        if (Value.Skinned && item.Mesh?.Asset!=Rig?.Mesh)
            throw new InvalidOperationException("Choose the character mesh.");
        Actor=actor;
        hidden=false;
        Refresh();
    }

    private void Refresh()
    {
        if (!Visible) return;
        bool play=s.State.Playing;
        controls.IsEnabled=!Busy && !play;
        attach.IsEnabled=!Dirty && Saved!=null && Actor!=0;
        back.IsEnabled=undo.Count>0;
        name.Content=Value.Name+(Dirty ? " *" : "");
        audition.Content=Icon(hidden ? "hidden" : "eye");
        if (play)
        {
            Stop();
            host.Scene.ShowPose(null);
            Live();
        }
        else Preview();
    }

    private void Describe(AnimationSample? sample,string suffix="")
    {
        time.Text=$"{Cursor} / {Value.Duration}  ·  {Cursor/120d:F2} s";
        string text=Value.Loop ? "Loop" : "Once";
        if (sample is {} motion)
            text+=motion.Fading ? $"   {Clip(motion.From.Clip)} → {Clip(motion.To.Clip)}   {motion.Weight:P0}" :
                $"   {Clip(motion.To.Clip)}   +{motion.To.Tick}";
        var cue=Value.Events.FirstOrDefault(e=>e.Tick==Cursor).Name;
        details.Text=text+(cue!=null ? "   ◆ "+cue : "")+suffix;
        details.Foreground=Muted;
        Canvas.Reveal(Cursor);
    }

    private void Live()
    {
        if (!s.State.Playing || !Visible) return;
        long now=Stopwatch.GetTimestamp();
        if (s.Player.Stream.Running && now-observed<Stopwatch.Frequency/15) return;
        observed=now;
        if (Actor==0 || Saved==null || Dirty) {details.Text="Play · awaiting an attached, saved take";return;}
        try
        {
            lock (s.Tools.Commands)
            {
                var state=s.Project.State;
                if (!state.Playing || state.InLevel) {details.Text="Play · changed level";return;}
                var results=s.Project.Observe(state.Revision,Actor,Value.Script);
                if (results.Length==0 || !int.TryParse(EditService.Show(results[0]),out var frame))
                {details.Text="Play · controller inactive";return;}
                Cursor=frame;
                Describe(s.Project.TryReadAnimation(state.Revision,Actor,out var active) ? active.Animation : null,"   ·   Play");
            }
        }
        catch (Exception ex) {details.Text=ex.Message;}
    }

    private void Preview()
    {
        if (!Visible || s.State.Playing) return;
        try
        {
            AnimationSample? sample=Value.Skinned ? Value.Cursor(Cursor) : null;
            Describe(sample);
            if (Actor==0 || !s.Tree.Objects.ContainsKey(Actor))
            {
                Actor=0;
                subject.Content="Use selection";
                host.Scene.ShowPose(null);
                return;
            }
            if (hidden) {host.Scene.ShowPose(null);return;}
            if (cached is not {} snapshot || snapshot.Revision!=s.State.Revision || snapshot.Actor!=Actor || snapshot.Take!=Value)
            {
                SceneObject actor;
                Matrix4x4 parent;
                lock (s.Tools.Commands)
                {
                    if (s.Project.State.Revision!=s.State.Revision) return;
                    actor=s.Project.Find(Actor);
                    if (Value.Skinned && actor.Mesh?.Asset!=Rig?.Mesh)
                        throw new InvalidOperationException("Rebind to a character.");
                    parent=actor.Parent==0 ? Matrix4x4.Identity : s.Project.Find(actor.Parent).World;
                }
                subject.Content=actor.Name;
                var trail=Value.Roots.Length<2 ? [] : Enumerable.Range(0,97).Select(i=>
                    (Value.Root((int)(i*(long)Value.Duration/96),actor.Local)*parent).Translation).ToArray();
                snapshot=(s.State.Revision,Actor,Value,actor,parent,trail);
                cached=snapshot;
            }
            var local=Value.Root(Cursor,snapshot.Item.Local);
            var points=sample is {} pose && highlight!=-2 ?
                (skeleton??=new(s.Project)).Sample(pose,local*snapshot.Parent) : Array.Empty<Vector3>();
            if ((uint)highlight<points.Length)
            {
                var v=points[highlight];
                details.Text+=$"   {skeleton!.Names[highlight]}   {v.X:F2}, {v.Y:F2}, {v.Z:F2}";
            }
            host.Scene.ShowPose(new(new(snapshot.Revision,Actor,local),sample,points,skeleton?.Parents ?? [],
                snapshot.Trail,highlight));
        }
        catch (Exception ex)
        {
            Stop();
            host.Scene.ShowPose(null);
            details.Foreground=Warn;
            details.Text=ex.Message;
        }
    }

    private void PickJoint()=>s.Try(()=>
    {
        var rig=skeleton??=new(s.Project);
        new Picker<int>("Skeleton",()=>rig.Names.Select((n,i)=>new Choice<int>(n,
            rig.Parents[i]<0 ? "Root" : "Child of "+rig.Names[rig.Parents[i]],i,"tree"))
            .Prepend(new("All joints",rig.Names.Length+" joints",-1,"tree"))
            .Prepend(new("Hide skeleton","Skin only",-2,"hidden")),id=>
            {
                highlight=id;
                joint.Content=id<0 ? "Skeleton" : rig.Names[id];
                Preview();
            }).Show(Owner);
    });

    internal void Select(Track track) {Track=track;Canvas.InvalidateVisual();}
    internal void Seek(int tick)
    {
        if (s.State.Playing || Busy) return;
        Stop();
        Cursor=Math.Clamp(tick,0,Value.Duration);
        Preview();
    }

    internal void Toggle()
    {
        if (s.State.Playing || Busy) return;
        if (timer.IsEnabled) {Stop();return;}
        first=Cursor==Value.Duration ? 0 : Cursor;
        started=Stopwatch.GetTimestamp();
        timer.Start();
        player.Content=Icon("pause");
    }
    private void Advance()
    {
        if (!Visible || s.State.Playing || Busy) {Stop();return;}
        Cursor=Value.Time((ulong)(first+Stopwatch.GetElapsedTime(started).TotalSeconds*120));
        Preview();
        if (!Value.Loop && Cursor==Value.Duration) Stop();
    }
    private void Stop()
    {
        if (!timer.IsEnabled) return;
        timer.Stop();
        player.Content=Icon("play");
    }

    public void Dispose()
    {
        closed=true;
        Stop();
        s.Changed-=Refresh;
        s.Tick-=Live;
        s.SceneReplaced-=Clear;
        skeleton?.Dispose();
    }
}

using System.Diagnostics;
using System.Numerics;
using Avalonia.VisualTree;
using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed partial class Session
{
    internal Action<ulong>? InspectPhysics;
}

internal sealed partial class PhysicsPane : IDisposable
{
    private readonly StudioWindow host;
    private readonly Session s;
    private readonly TextBlock banner=Label("",13,Fore,true),note=Label("",12,Muted),notice=Label("",12,Warn);
    private readonly Border document=Surface(new Border());
    private readonly Button apply,remove,clear;
    private readonly StackPanel buttons;
    private readonly CheckBox draw=new(){Content="Show outlines",IsChecked=true,MinHeight=28};
    private readonly CheckBox trace=new(){Content="Trace ticks",IsChecked=true,MinHeight=28};
    private readonly Dictionary<ulong,BodyDefinition?> definitions=[];
    internal readonly PhysicsTrace Trace;
    internal readonly Control Root;
    internal PhysicsForm? Form {get;private set;}
    internal bool Dirty=>Form?.Changed==true;
    internal bool Solver {get;private set;}
    internal ulong[] Selection {get;private set;}=[];
    private string? revision;
    private Revision stamp;
    private SceneObject[] items=[];
    private long observed;
    private ulong currentGeneration;
    private bool closed,playing;
    private Control? editDocument;
    private Window Owner=>(Window?)TopLevel.GetTopLevel(Root) ?? host;
    private bool Visible=>!closed && Root.IsAttachedToVisualTree() && Root.IsEffectivelyVisible;

    internal PhysicsPane(StudioWindow host)
    {
        this.host=host;
        s=host.Session;
        Trace=new(s);
        s.InspectPhysics=id=>s.Try(()=>
        {
            if (Dirty && (Solver || !Selection.SequenceEqual([id])))
                throw new InvalidOperationException("Apply or revert the existing physics draft.");
            if (!s.Selection.SequenceEqual([id])) s.Select(id);
            host.Dock.Show("physics","inspector");
            if (!Dirty) Choose(false);
        });
        draw.IsCheckedChanged+=(_,_)=>Overlay(host.Scene);
        trace.Hint("While this tab is open, collect contact transitions after each committed tick. Turn off to inspect snapshots only.");
        trace.IsCheckedChanged+=(_,_)=>Monitor();
        var header=Row(ActionButton("Body",()=>Choose(false)),ActionButton("Solver",()=>Choose(true)),
            ActionButton("History",History),draw);
        apply=ActionButton("Apply",()=>_=s.TryAsync(()=>Apply(false)));
        remove=ActionButton("Remove",()=>_=s.TryAsync(()=>Remove(false)));
        clear=ActionButton("Clear settings",()=>_=s.TryAsync(()=>Remove(false)));
        buttons=Row(apply,ActionButton("Revert",Revert),remove,clear);
        notice.TextWrapping=TextWrapping.Wrap;
        var panel=Down("Auto,*,Auto",Column(header,banner,notice),document,Column(note,buttons));
        panel.RowSpacing=6;
        Root=Surface(panel,PanelBg,10);
        Root.AttachedToVisualTree+=(_,_)=>Dispatch.UIThread.Post(Refresh,DispatcherPriority.Loaded);
        Root.DetachedFromVisualTree+=(_,_)=>Hide();
        s.Changed+=Refresh;
        s.Tick+=Tick;
        host.Scene.Presented+=Overlay;
    }

    private void Hide()
    {
        lock (s.Tools.Commands) s.Tools.InspectTick=null;
        host.Scene.ShowBodies(null);
    }
    private void Monitor()
    {
        lock (s.Tools.Commands)
        {
            bool tracing=Visible && trace.IsChecked==true;
            s.Tools.InspectTick=tracing ? Trace.Capture : null;
            if (tracing && s.Project.State is {Playing:true} state && Trace.Last!=state.Revision)
                Trace.Capture(state.Revision);
        }
    }

    internal void Choose(bool solver)
    {
        if (s.State.Playing) return;
        if (Dirty && solver!=Solver) {notice.Text="Finish this draft before switching tabs.";return;}
        Solver=solver;
        if (!Dirty) Revert();
    }

    internal void Revert()
    {
        if (s.State.Playing) return;
        Form=null;
        revision=null;
        Refresh();
    }

    private void Refresh()
    {
        if (!Visible) return;
        s.Try(()=>
        {
            Monitor();
            bool wasLive=playing;
            playing=s.State.Playing;
            if (playing)
            {
                if (currentGeneration!=s.State.Revision.Generation)
                {
                    currentGeneration=s.State.Revision.Generation;
                    definitions.Clear();
                    observed=0;
                }
                if (!wasLive) LiveForm();
                Tick();
                return;
            }
            if (wasLive)
            {
                document.Child=editDocument;
                editDocument=null;
                buttons.IsVisible=true;
            }
            if (Dirty)
            {
                UpdateDraft();
                return;
            }
            string token=s.Tools.Status().Revision;
            if (revision==token && s.Selection.SequenceEqual(Selection) && !wasLive) {Overlay(host.Scene);return;}
            revision=token;
            stamp=s.State.Revision;
            Selection=s.Selection.ToArray();
            notice.Text="";
            note.Text="";
            clear.IsVisible=Solver;
            remove.IsVisible=false;
            items=[];
            Form=null;
            lock (s.Tools.Commands)
            {
                s.Tools.RequireEditing(token);
                if (Solver)
                {
                    var opts=s.Tools.PhysicsOptions(token);
                    Form=new(opts.Settings);
                    Form.Root.Children.Add(TraceControls());
                    clear.IsEnabled=opts.Saved;
                    banner.Text=opts.Saved ? "Solver · saved in this scene" : "Solver · engine defaults";
                }
                else if (Selection.Length is >0 and <=1024)
                {
                    items=Selection.Select(s.Project.Find).ToArray();
                    banner.Text=items.Length==1 ? items[0].Name+"   #"+items[0].Id :
                        $"{items.Length} objects · complete definition from {items[^1].Name}";
                    remove.IsVisible=items.Any(x=>x.Body.HasValue);
                    if (items.Length>1 && items.Any(x=>!x.CanHostBody))
                        notice.Text="Select each scaled or parented visual separately to create a rigid root.";
                    else Form=new(items[^1],desc=>s.Try(()=>Fit(desc)),
                        (desc,kind)=>s.Try(()=>Bake(desc,kind)),s.Project.Character,
                        items.Length==1 && s.Project.Character is {Clips.Count:>0} ? s.AnimatedBranch(items[0].Id) : []);
                }
                else banner.Text="Select one object or up to 1,024 rigid roots.";
            }
            apply.IsEnabled=Form!=null;
            apply.Content=Solver ? "Save settings" : Form?.Wrap==true ? "Create root" :
                Selection.Length>1 ? "Apply to all…" : items.FirstOrDefault()?.Body==null ? "Add body" : "Apply";
            if (Form!=null)
            {
                Form.Edited+=UpdateDraft;
                document.Child=Scroll(Form.Root);
                UpdateDraft();
            }
            else {document.Child=null;Overlay(host.Scene);}
        });
    }

    private void UpdateDraft()
    {
        if (s.State.Playing || Form==null || !Visible) return;
        bool stale=s.Tools.Status().Revision!=revision;
        apply.IsEnabled=!stale;
        remove.IsEnabled=!stale;
        if (stale) notice.Text="The scene changed. Draft retained for review. Revert to load the latest values.";
        else if (Dirty) notice.Text=(Selection.SequenceEqual(s.Selection) || Solver ? "Pending" : "Draft pinned to the original selection")+
            " · Play and Save use committed settings.";
        else notice.Text="";
        note.Text=Solver ? "1 fixed tick = 1/120 s" : Form.Wrap ? "Orange · proposed root and collider" :
            "Blue · static   Green · dynamic   Lilac · sensor   Gold · joint";
        Overlay(host.Scene);
    }

    internal void Fit(bool descendants)
    {
        if (Form==null || Solver || revision==null || items.Length!=1)
            throw new InvalidOperationException("Choose a single visual.");
        var pose=Form.Pose(descendants);
        var fit=s.Tools.Bounds(revision,items[0].Id.ToString(),descendants,EditService.Matrix(Form.Frame()),Form.Wrap,
            pose.Sample.Clip,pose.Sample.Seconds,pose.End,pose.Count);
        if (fit.Box==null) throw new InvalidOperationException("No measured mesh fits this collider.");
        Form.Fit(fit.Box);
        note.Text=$"Fit {fit.Meshes} mesh(es) · {pose.Count} pose sample(s).";
    }

    internal void Bake(bool descendants,CollisionFitKind kind)
    {
        if (Form==null || Solver || revision==null || items.Length!=1)
            throw new InvalidOperationException("Choose a single visual.");
        var pose=Form.Pose(descendants);
        if (pose.End!=null) throw new InvalidOperationException("Choose one pose for a baked surface.");
        CollisionFit fit;
        lock (s.Tools.Commands)
        {
            s.Tools.RequireEditing(revision);
            fit=s.Project.FitCollider(stamp,items[0].Id,kind,descendants,Form.Pivot(),pose.Sample);
        }
        Form.Bake(fit.Shape);
        note.Text=$"Baked {fit.Bounds.MeshCount} mesh(es)."+
            (fit.OmittedTriangles==0 ? "" : $" Omitted {fit.OmittedTriangles} zero-area triangles.");
    }

    internal async Task Apply(bool reviewed)
    {
        var form=Form ?? throw new InvalidOperationException("Choose an object or solver.");
        string expected=revision!;
        if (!reviewed && !Solver && (items.Length>1 || form.Wrap) &&
            await Ask(Owner,"Apply physics",form.Wrap ?
                "Create a new root for "+items[0].Name+"? Its world pose will be preserved." :
                $"Replace complete rigid body settings on {items.Length} objects with the displayed values?",
                "Cancel","Apply")!=2) return;
        if (!ReferenceEquals(Form,form) || revision!=expected) throw new InvalidOperationException("Review this physics edit again.");
        lock (s.Tools.Commands)
        {
            s.Tools.RequireEditing(expected);
            if (Solver) s.Tools.SetPhysicsOptions(expected,form.Settings());
            else
            {
                var body=form.Body();
                if (form.Wrap)
                {
                    if (s.Edits.Pending!=0) throw new InvalidOperationException("Finish pending fields before reparenting.");
                    string name=items[0].Name.Length<=240 ? items[0].Name+" body" : "Body "+items[0].Id;
                    s.Tools.WrapBody(expected,items[0].Id,name,form.Pivot(),body);
                }
                else s.Tools.SetBodyDefinitions(expected,items.Select(item=>new BodyEdit(item.Id,body)).ToArray());
            }
        }
        Form=null;revision=null;
        s.Refresh();
    }

    internal async Task Remove(bool reviewed)
    {
        string expected=revision!;
        bool settings=Solver;
        var targets=items.Where(item=>item.Body!=null).Select(x=>new BodyAssignment(x.Id.ToString(),null)).ToArray();
        if (!reviewed && await Ask(Owner,"Remove physics",settings ? "Return solver configuration to scripts?" :
            $"Remove {targets.Length} bodies from the selected roots?","Cancel","Remove")!=2) return;
        if (settings) s.Tools.SetPhysicsOptions(expected,clear:true);
        else s.Tools.SetBodies(expected,targets);
        Form=null;revision=null;
        s.Refresh();
    }

    public void Dispose()
    {
        closed=true;
        Hide();
        s.InspectPhysics=null;
        s.Changed-=Refresh;
        s.Tick-=Tick;
        host.Scene.Presented-=Overlay;
    }
}

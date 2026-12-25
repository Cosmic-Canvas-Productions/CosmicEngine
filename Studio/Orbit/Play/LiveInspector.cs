using System.Numerics;
using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed partial class InspectorPane
{
    private ulong? liveWorld;
    private ulong[]? liveLock;
    private long nextSample;
    private Action? liveUpdate;
    internal Dictionary<TuningKey,TextBox> TuningBoxes {get;}=[];
    private void UpdatePin()
    {
        pin.Content=Icon(Locked ? "lock" : "unlock");
        pin.Background=Locked ? Active : Brushes.Transparent;
    }
    private void LiveTick()
    {
        if (liveUpdate==null || !s.State.Playing || Environment.TickCount64<nextSample ||
            !Root.IsEffectivelyVisible || TopLevel.GetTopLevel(Root)==null) return;
        nextSample=Environment.TickCount64+100;
        try
        {
            lock (s.Tools.Commands)
            {
                var state=s.Project.State;
                if (state.Playing && state.Revision.Generation==liveWorld) liveUpdate();
            }
        }
        catch (Exception ex) {liveUpdate=null;s.Error(ex);}
    }
    private void RuntimeForm(bool newTarget)
    {
        BindForm("runtime",newTarget);
        current.Cards.Clear();
        sections.Children.Clear();
        sections.IsEnabled=name.IsEnabled=true;
        TuningBoxes.Clear();
        var id=Target;
        var item=s.Project.Find(id);
        var clock=Label("",12,Muted);
        var badge=Label(s.Debugger.Replaying ? "REPLAY" : s.Debugger.Recording ? "REC" : "LIVE",11,Warn,true);
        var label=Label(item.Name,14,Fore,true);
        label.Hint($"#{item.Id}   ·   Local parent #{item.Parent}");
        var summary=Column(Across("28,*,Auto",Icon("cube",19),label,badge),clock);
        if (ids.Length>1) summary.Children.Add(Label($"Inspecting the last of {ids.Length} selected objects.",12,Muted));
        if (s.Debugger.Frozen) summary.Children.Add(Label("Inspection only · Tuning is frozen for this run",12,Muted));
        else if (!s.Debugger.OriginalDocument(s.Project.State))
            summary.Children.Add(Label("Runtime level · Changes here cannot be copied to the edit scene",12,Warn));
        else if (s.Player.Stream.Running)
            summary.Children.Add(Label("Pause to tune sampled fields or capture changes",12,Muted));
        name.Child=Surface(summary,PanelBg,8);
        var updates=new List<Action<SceneObject,SceneState>>();
        static string XYZ(Vector3 v)=>FormattableString.Invariant($"{v.X:0.###}     {v.Y:0.###}     {v.Z:0.###}");
        void Value(StackPanel body,string title,Func<SceneObject,string> read)
        {
            var text=Label("",13);
            Line(body,title,text);
            updates.Add((obj,_)=>text.Text=read(obj));
        }
        Section("Live transform","move",body=>
        {
            Value(body,"Local",obj=>XYZ(obj.Local.Translation));
            Value(body,"World",obj=>XYZ(obj.World.Translation));
            Value(body,"Rotation",obj=>Matrix4x4.Decompose(obj.Local,out _,out var q,out _) ?
                XYZ(EditService.Euler(q)) : "Sheared basis");
            Value(body,"Scale",obj=>Matrix4x4.Decompose(obj.Local,out var scale,out _,out _) ? XYZ(scale) : "Sheared basis");
            Value(body,"Visibility",obj=>obj.VisibleInHierarchy ? "Visible" : obj.Visible ? "Hidden by parent" : "Hidden");
        });
        if (item.Body!=null)
            Section("Physics","cube",body=>
            {
                var velocity=Label("");
                var state=Label("");
                Line(body,"State",state);
                Line(body,"Velocity",velocity);
                updates.Add((obj,_)=>
                {
                    var current=s.Tools.Physics(s.Tools.Status().Revision,obj.Id.ToString()).Bodies.FirstOrDefault();
                    state.Text=current==null ? "Unavailable" : current.Suspended ? "Suspended" : current.Active ? "Active" : "Resting";
                    velocity.Text=current!=null ? XYZ(new(current.LinearVelocity)) : "—";
                });
            });
        var tune=s.Player.Stream.Running ? [] : s.Debugger.Fields(item);
        foreach (var script in item.Scripts)
        {
            string title=s.Project.ScriptTypes.FirstOrDefault(x=>x.Id==script).Name?.Split('.').Last() ?? $"#{script}";
            var fields=s.Project.DescribeObservations(script);
            var values=s.Project.GetScriptFields(id,script);
            var schema=s.Project.DescribeScript(script);
            Section(title+" (Script)","script",body=>
            {
                if (fields.Count!=0)
                {
                    body.Children.Add(Label("Observed",12,Muted,true));
                    var outputs=new List<TextBlock>();
                    foreach (var field in fields)
                    {
                        var text=Label("",13);
                        outputs.Add(text);
                        Line(body,field.Name,text);
                    }
                    updates.Add((obj,state)=>
                    {
                        try
                        {
                            var observed=s.Project.Observe(state.Revision,id,script);
                            for(int i=0;i<observed.Length;i++)
                                outputs[i].Text=EditService.Show(observed[i]) ?? "—";
                        }
                        catch (Exception ex) {foreach (var output in outputs) output.Text=ex.Message;}
                    });
                }
                if (values.Length>0) body.Children.Add(Label("Saved overrides",12,Muted,true));
                foreach (var field in values)
                    Line(body,schema.FirstOrDefault(x=>x.Id==field.Id).Name ?? "#"+field.Id,Label(EditService.Show(field) ?? "—",13,Muted));
                var current=tune.Where(x=>x.Key.Script==script).ToArray();
                if (current.Length>0) body.Children.Add(Label("Temporary tuning · Next fixed update",12,Warn,true));
                foreach (var entry in current)
                {
                    var displayed=EditService.Show(entry.Override ?? entry.Original) ?? "";
                    var input=Entry(displayed);
                    var expected=stamp;
                    var field=SceneTools.DescribeMember(entry.Schema);
                    var hint=field.Options is {} options ?
                        string.Join(", ",options.Select(o=>$"{o.Name} = {o.Value}"))+(field.Flags ? " · combine as a bit mask" : "") :
                        field.Asset!=null ? field.Asset+" ID, or zero to clear" :
                        field.Type switch
                        {
                            "vector"=>"X, Y, Z", "boolean"=>"true or false", "text"=>"Text up to 1,024 UTF-8 bytes",
                            _=>field.Type+((field.Minimum ?? field.Maximum)!=null ? $" · {field.Minimum} … {field.Maximum}" : "")
                        };
                    input.Hint($"{field.Name}   ·   {hint}\nGame value · {EditService.Show(entry.Original)}");
                    var targets=ids;
                    void Assign(ulong[]? targets)=>s.Try(()=>
                    {
                        var value=SceneTools.ReadField(EditService.Parse(field,input.Text ?? ""),entry.Key.Script);
                        s.Debugger.TuneValue(expected,entry,value,targets);
                    });
                    void Apply()=>Assign(null);
                    TuningBoxes[entry.Key]=input;
                    input.KeyDown+=(_,e)=>
                    {
                        if (e.Key==Key.Return) {e.Handled=true;Apply();}
                        if (e.Key==Key.Escape) {e.Handled=true;input.Text=displayed;}
                    };
                    var revert=IconButton("undo","Restore the game value",()=>s.Try(()=>s.Debugger.TuneValue(expected,entry,null)));
                    revert.IsEnabled=entry.Override.HasValue;
                    var buttons=Row(ActionButton("Set",Apply));
                    if (targets.Length>1)
                    {
                        var all=ActionButton($"Set all ({targets.Length:N0})",()=>Assign(targets));
                        all.Hint($"Apply to all {targets.Length:N0} inspected objects. Each must sample this field.");
                        buttons.Children.Add(all);
                        buttons.Children.Add(IconButton("undo","Restore this field on all inspected objects",
                            ()=>s.Try(()=>s.Debugger.TuneValue(expected,entry,null,targets))));
                    }
                    var editor=targets.Length==1 ? Across("*,Auto,Auto",input,buttons,revert) :
                        Down("Auto,Auto",Across("*,Auto",input,revert),buttons);
                    Line(body,field.Name,editor);
                }
                if (fields.Count==0 && values.Length==0 && current.Length==0)
                    body.Children.Add(Label("No observed fields or saved overrides",12,Muted));
            });
        }
        liveUpdate=()=>
        {
            var state=s.Project.State;
            clock.Text=$"Tick {state.GameTick:N0}   ·   Run {state.RunTick:N0}   ·   Level {state.LevelId ?? 0}";
            var obj=s.Project.Find(id);
            foreach (var update in updates) update(obj,state);
        };
        liveUpdate();
        nextSample=Environment.TickCount64+100;
    }
}

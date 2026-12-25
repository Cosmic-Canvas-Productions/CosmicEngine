using System.Globalization;
using System.Numerics;
using Cosmic.Studio.Motion;

namespace Cosmic.Studio;

internal sealed partial class TimelinePane
{
    internal IEnumerable<int> Keys()=>Track switch
    {
        Track.Clips=>Value.States.Select(x=>x.Tick),
        Track.Root=>Value.Roots.Select(x=>x.Tick),
        Track.Joint=>JointKeys.Select(x=>x.Tick),
        _=>Value.Events.Select(x=>x.Tick).Distinct()
    };
    internal void Change(Take take)
    {
        if (Busy || s.State.Playing) throw new InvalidOperationException("Finish the build and stop Play first.");
        CheckBinding();
        if (take.Id!=Value.Id) throw new InvalidOperationException("The selected take changed.");
        if (take.States is [] && Value.Skinned) take=take with {SourceMesh=0,Bindings=null};
        take.Validate(Rig);
        if (Actor!=0) take.Match(Rig,s.Project.AnimationTarget(Actor));
        if (take==Value) return;
        take=take.WithBindings(Rig);
        Stop();
        if (undo.Count>=128)
        {
            var tail=undo.Take(96).Reverse().ToArray();
            undo.Clear();
            foreach (var t in tail) undo.Push(t);
        }
        undo.Push(Value);
        redo.Clear();
        ApplyEdit(take);
    }

    private void ApplyEdit(Take take)
    {
        bool resized=take.Skinned!=Value.Skinned;
        if (resized || take.SourceMesh!=Value.SourceMesh) ResetSkeleton();
        Value=take;
        if (resized)
        {
            Track=take.Skinned ? Track.Clips : Track.Root;
            Canvas.Fit();
        }
        Cursor=Math.Min(Cursor,Value.Duration);
        Refresh();
    }

    internal void Undo(bool forward)
    {
        var source=forward ? redo : undo;
        if (Busy || s.State.Playing || !source.TryPeek(out var previous)) return;
        Take next;
        try
        {
            next=previous.ResolveBindings(Rig);
            next.Validate(Rig);
        }
        catch (InvalidDataException ex) {s.Error(ex);return;}
        Stop();
        source.Pop();
        (forward ? undo : redo).Push(Value);
        if (previous==committed)
        {
            committed=next;
            if (Saved!=null) Saved=Saved with {Take=next};
        }
        bindingIssue=null;
        ApplyEdit(next);
    }

    private static T[] Set<T>(T[] keys,int replace,T key) where T:struct,IKey=>
        keys.Where(k=>k.Tick!=replace).Append(key).OrderBy(k=>k.Tick).ToArray();

    internal void Move(int before,int after)=>s.Try(()=>
    {
        try
        {
            Change(Track switch
            {
                Track.Root=>Value with {Roots=Set(Value.Roots,before,Value.Roots.Single(k=>k.Tick==before) with {Tick=after})},
                Track.Clips=>Value with {States=Set(Value.States,before,Value.States.Single(k=>k.Tick==before) with {Tick=after})},
                Track.Joint=>WithJoint(Set(JointKeys,before,JointKeys.Single(k=>k.Tick==before) with {Tick=after})),
                _=>Value with {Events=Value.Events.Select(k=>k.Tick==before ? k with {Tick=after} : k)
                    .OrderBy(k=>k.Tick).ToArray()}
            });
        }
        catch {Seek(before);throw;}
    });
    internal void Remove()=>s.Try(()=>
    {
        if (!Keys().Contains(Cursor)) return;
        if (Track==Track.Clips && Value.States.Length==1) throw new InvalidOperationException("Keep one state or select Rest.");
        Change(Track switch
        {
            Track.Root=>Value with {Roots=Value.Roots.Where(k=>k.Tick!=Cursor).ToArray()},
            Track.Clips=>Value with {States=Value.States.Where(k=>k.Tick!=Cursor).ToArray()},
            Track.Joint=>WithJoint(JointKeys.Where(k=>k.Tick!=Cursor).ToArray()),
            _=>Value with {Events=Value.Events.Where(k=>k.Tick!=Cursor).ToArray()}
        });
    });

    private async Task<bool> Replace()=>!Dirty || await Ask(Owner,"Unsaved take",
        "Discard the timeline changes?","Cancel","Discard")==2;
    private async Task New()
    {
        if (!await Replace()) return;
        if (await Prompt(Owner,"New timeline","Take name","Take 1","Create") is not {} label) return;
        var selection=s.Selection.LastOrDefault();
        var take=Take.New(label,Rig);
        if (selection==0) Reset(take,null);
        else
        {
            var target=ResolveTarget(selection,take,fresh:true);
            Reset(target.Take,null,target.Actor);
        }
    }

    private void Reset(Take take,SavedTake? saved,ulong actor=0)
    {
        if (Busy || s.State.Playing) throw new InvalidOperationException("Stop Play and finish active edits first.");
        take=saved==null ? take.WithBindings(Rig) : take.ResolveBindings(Rig);
        take.Validate(Rig);
        bindingIssue=null;
        Clear();
        undo.Clear();redo.Clear();
        committed=Value=take;
        Actor=actor;
        Saved=saved;
        Track=take.Skinned ? Track.Clips : Track.Root;
        Cursor=0;
        hidden=false;
        Canvas.Fit();
        Refresh();
    }

    private async Task Pick()
    {
        var list=await Task.Run(()=>library.List(s.Token),s.Token);
        if (list.Length==0) throw new InvalidOperationException("Save a take first.");
        new Picker<Guid>("Open timeline",()=>list,id=>_=s.TryAsync(async ()=>
        {
            if (await Replace()) await Open(id);
        })).Show(Owner);
    }

    internal async Task Open(Guid id)
    {
        if (Busy) return;
        Busy=true;
        SavedTake item;
        try {item=await Task.Run(()=>library.Open(id,s.Token),s.Token);}
        finally {Busy=false;}
        ulong selected=s.Selection.LastOrDefault();
        var actor=selected==0 ? 0 : ResolveTarget(selected,item.Take,fresh:false,optional:true).Actor;
        Reset(item.Take,item,actor);
    }

    internal async Task Publish()
    {
        CheckBinding();
        if (Busy || s.State.Playing || !s.Ready || s.Compiling) throw new InvalidOperationException("Wait for Edit.");
        string revision=s.Tools.Status().Revision;
        ulong mesh=0;
        if (Actor!=0 && Value.Skinned)
        {
            mesh=s.Project.AnimationTarget(Actor);
            if (mesh==0) throw new InvalidOperationException("Choose an animated mesh or transform controller.");
        }
        Busy=true;
        Stop();
        Refresh();
        try
        {
            Saved=await s.Activity.Run("Save animation take",job=>Task.Run(()=>
                    library.Publish(Value,Saved,revision,job.Token,()=>job.Committing("Writing controller"),mesh)),
                s.Token,target:Value.Name,revision:revision,estimate:2L<<20,exclusive:true);
            committed=Value=Saved.Take;
            await s.Compile();
            if (s.Game?.Last?.Succeeded!=true)
                throw new InvalidOperationException("Take saved. Resolve compiler diagnostics before attaching.");
        }
        finally {Busy=false;Refresh();}
    }

    internal async Task Attach(bool reviewed)
    {
        CheckBinding();
        if (Busy || s.State.Playing || Dirty || Saved==null || Actor==0)
            throw new InvalidOperationException("Publish a take and choose an actor in Edit.");
        var saved=Saved;
        string revision=s.Tools.Status().Revision;
        ulong actor=Actor;
        Busy=true;
        try
        {
            var change=await Task.Run(()=>library.Review(actor,saved,revision),s.Token);
            if (!reviewed && await Ask(Owner,"Attach timeline",Value.Name+" → "+change.Name+
                (change.Remove.Length==0 ? "" : "\n\nReplaces controller "+string.Join(", ",change.Remove)+
                " and its overrides. Undo restores both.")+"\n\nThe controller runs on the fixed game clock.",
                "Cancel","Attach")!=2) return;
            if (Actor!=actor) throw new InvalidOperationException("Target changed. Review again.");
            await Task.Run(()=>library.Attach(saved,change),s.Token);
            s.Refresh();
        }
        finally {Busy=false;Refresh();}
    }

    private static int Integer(TextBox box)=>int.TryParse(box.Text,NumberStyles.None,CultureInfo.InvariantCulture,out int n)
        ? n : throw new InvalidDataException("Enter a nonnegative tick count.");
    private static Grid Field(string label,Control input)=>Across("118,*",Label(label,13,Muted),input);

    internal Window? Editor {get;private set;}
    private async Task Dialog(string title,Control fields,Func<Take> commit)
    {
        var initial=Value;
        var initialRig=Rig;
        var initialActor=Actor;
        var box=new Window {Title=title,Width=428,SizeToContent=SizeToContent.Height,Background=PanelBg,
            WindowStartupLocation=WindowStartupLocation.CenterOwner,CanResize=false,ShowInTaskbar=false};
        var issue=Label("",13,Warn);
        issue.TextWrapping=TextWrapping.Wrap;
        void Apply()
        {
            try
            {
                if (initial!=Value || Actor!=initialActor || !ReferenceEquals(Rig,initialRig))
                    throw new InvalidOperationException("This take or model changed. Reopen this editor.");
                Change(commit());
                box.Close();
            }
            catch (Exception ex) {issue.Text=ex.Message;}
        }
        var actions=Row(ActionButton("Cancel",box.Close),ActionButton("Apply",Apply));
        actions.HorizontalAlignment=HorizontalAlignment.Right;
        var body=Column(Label(title,15,Fore,true),fields,issue,actions);
        body.Spacing=12;
        box.Content=Surface(body,PanelBg,16);
        box.KeyDown+=(_,e)=>
        {
            if (e.Key==Key.Escape) box.Close();
            else if (e.Key==Key.Enter && e.Source is not TextBox {AcceptsReturn:true}) Apply();
        };
        Editor=box;
        try {await box.ShowDialog(Owner);}
        finally {Editor=null;}
    }

    private async Task Settings()
    {
        Stop();
        var label=Entry(Value.Name,"Name");
        var length=Entry(Value.Duration.ToString(),"Length in ticks");
        var loop=new CheckBox{Content="Repeat from tick zero",IsChecked=Value.Loop};
        var mode=new ComboBox
        {
            ItemsSource=new[]{"Transform","Kinematic body","Dynamic body with release"},
            SelectedIndex=Value.Physics?.Motion switch {BodyMotion.Kinematic=>1,BodyMotion.Dynamic=>2,_=>0}
        };
        var through=Entry((Value.Physics is {ThroughTick:>0} p ? p.ThroughTick : Value.Duration).ToString(),
            "Last driven tick");
        void EnableRelease()=>through.IsEnabled=mode.SelectedIndex==2;
        mode.SelectionChanged+=(_,_)=>EnableRelease();
        EnableRelease();
        await Dialog("Take settings",Column(Field("Name",label),Field("Ticks at 120 Hz",length),loop,
            Field("Root motion",mode),Field("Drive through",through),
            Label("Add root keys before selecting a body. Dynamic motion resumes on the following tick.",12,Muted)),
            ()=>Value with {Name=label.Text!.Trim(),Duration=Integer(length),Loop=loop.IsChecked==true,
                LegacyStateVersion=mode.SelectedIndex==0 ? Value.LegacyStateVersion : 0,
                Physics=mode.SelectedIndex switch
                {
                    1=>new(BodyMotion.Kinematic),2=>new(BodyMotion.Dynamic,Integer(through)),_=>null
                }});
    }

    internal void Edit()=>_=s.TryAsync(EditKey);
    private async Task EditKey()
    {
        if (Busy || s.State.Playing || Editor!=null) return;
        Stop();
        int at=Cursor;
        var tick=Entry(at.ToString(),"Tick");
        var when=Field("Tick",tick);
        if (Track==Track.Joint)
            await EditJoint(at,tick,when);
        else if (Track==Track.Events)
        {
            var evt=Entry(string.Join("\n",Value.Events.Where(e=>e.Tick==at).Select(e=>e.Name)),"One event per line");
            evt.AcceptsReturn=true;
            evt.Height=112;
            evt.MaxLength=1024*66;
            await Dialog("Animation events",Column(when,Field("Event names",evt),
                Label("Play calls OnMarker in line order at this tick.",12,Muted)),()=>
            {
                int time=Integer(tick);
                var names=(evt.Text ?? "").ReplaceLineEndings("\n").Split('\n',StringSplitOptions.TrimEntries|StringSplitOptions.RemoveEmptyEntries);
                if (names.Length==0) throw new InvalidDataException("Enter a name or remove this marker.");
                return Value with { Events=Value.Events.Where(e=>e.Tick!=at).Concat(names.Select(n=>new CueKey(time,n)))
                    .OrderBy(e=>e.Tick).ToArray() };
            });
        }
        else if (Track==Track.Clips)
        {
            if (Rig==null || !Value.Skinned) throw new InvalidOperationException("Create a take on the character mesh first.");
            var source=SelectedSource();
            var available=Rig.Clips.Skip(source.FirstClip).Take(source.Clips).ToArray();
            int first=source.Clips==0 ? -1 : source.FirstClip;
            var key=Value.States.FirstOrDefault(k=>k.Tick==at,new(at,first,0,0,first>=0));
            var choices=available.Select(c=>$"{c.Index}   {c.Name}   ·   {c.DurationSeconds:F2} s").Prepend("Rest").ToArray();
            var clip=new ComboBox {ItemsSource=choices,SelectedIndex=Array.FindIndex(available,c=>c.Index==key.Clip)+1,
                HorizontalAlignment=HorizontalAlignment.Stretch};
            var start=Entry(key.Start.ToString(),"Source tick");
            var fade=Entry(key.Fade.ToString(),"Fade ticks");
            var loop=new CheckBox{Content="Loop this clip",IsChecked=key.Loop};
            await Dialog("Clip transition",Column(when,Field("State",clip),Field("Source tick",start),
                Field("Fade ticks",fade),loop),()=>
            {
                if (clip.SelectedIndex<0) throw new InvalidDataException("Choose a clip or Rest.");
                int index=clip.SelectedIndex==0 ? -1 : available[clip.SelectedIndex-1].Index;
                return Value with {States=Set(Value.States,at,new(Integer(tick),index,index<0 ? 0 : Integer(start),
                    Integer(fade),index>=0 && loop.IsChecked==true))};
            });
        }
        else
        {
            var key=Value.Roots.LastOrDefault(k=>k.Tick<=at,new(0,Vector3.Zero,Vector3.Zero,Vector3.One,Ease.Linear));
            (Grid,Func<Vector3>) Vector(string label,Vector3 v)
            {
                var fields=new[]{v.X,v.Y,v.Z}.Select((x,i)=>
                {
                    var input=Entry(x.ToString("R",CultureInfo.InvariantCulture),label+" "+"XYZ"[i]);
                    input.Foreground=AxisColors[i];
                    input.Margin=new(0,0,4,0);
                    return input;
                }).ToArray();
                float Read(int i)=>float.Parse(fields[i].Text!,NumberStyles.Float,CultureInfo.InvariantCulture);
                return (Field(label,Across("*,*,*",fields)),()=>new(Read(0),Read(1),Read(2)));
            }
            var (position,p)=Vector("Position · m",key.Position);
            var (rotation,r)=Vector("Rotation · °",key.Rotation);
            var (scale,z)=Vector("Scale",key.Scale);
            var curve=new ComboBox{ItemsSource=Enum.GetValues<Ease>(),SelectedItem=key.Ease};
            await Dialog("Root motion",Column(when,position,rotation,scale,Field("To next key",curve),
                Label("Offsets from the authored transform. Start at tick 0.",12,Muted)),
                ()=>Value with {Roots=Set(Value.Roots,at,new(Integer(tick),p(),r(),z(),(Ease)curve.SelectedItem!))});
        }
    }
}

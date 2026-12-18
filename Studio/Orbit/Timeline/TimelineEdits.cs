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
        _=>Value.Events.Select(x=>x.Tick)
    };
    internal void Change(Take take)
    {
        if (Busy || s.State.Playing) throw new InvalidOperationException("Finish the build and stop Play first.");
        if (take.Id!=Value.Id) throw new InvalidOperationException("The selected take changed.");
        take.Validate(Rig);
        if (take==Value) return;
        Stop();
        if (undo.Count>=128)
        {
            var tail=undo.Take(96).Reverse().ToArray();
            undo.Clear();
            foreach (var t in tail) undo.Push(t);
        }
        undo.Push(Value);
        redo.Clear();
        Value=take;
        Cursor=Math.Min(Cursor,Value.Duration);
        Refresh();
    }

    internal void Undo(bool forward)
    {
        if (Busy || s.State.Playing || !(forward ? redo : undo).TryPop(out var previous)) return;
        Stop();
        (forward ? undo : redo).Push(Value);
        Value=previous;
        Cursor=Math.Min(Cursor,Value.Duration);
        Refresh();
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
                _=>Value with {Events=Set(Value.Events,before,Value.Events.Single(k=>k.Tick==before) with {Tick=after})}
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
        var rig=Rig!=null && (selection==0 || s.Project.Find(selection).Mesh?.Asset==Rig.Mesh) ? Rig : null;
        Reset(Take.New(label,rig),null);
        if (selection!=0) Target(selection);
    }

    private void Reset(Take take,SavedTake? saved)
    {
        if (Busy || s.State.Playing) throw new InvalidOperationException("Stop Play and finish active edits first.");
        take.Validate(Rig);
        Clear();
        undo.Clear();redo.Clear();
        committed=Value=take;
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
        Reset(item.Take,item);
        if (s.Selection.LastOrDefault() is >0 and var actor) Target(actor);
    }

    internal async Task Publish()
    {
        if (Busy || s.State.Playing || !s.Ready || s.Compiling) throw new InvalidOperationException("Wait for Edit.");
        string revision=s.Tools.Status().Revision;
        Busy=true;
        Stop();
        Refresh();
        try
        {
            Saved=await s.Activity.Run("Save animation take",job=>Task.Run(()=>
                    library.Publish(Value,Saved,revision,job.Token,()=>job.Committing("Writing controller"))),
                s.Token,target:Value.Name,revision:revision,estimate:2L<<20,exclusive:true);
            committed=Value;
            await s.Compile();
            if (s.Game?.Last?.Succeeded!=true)
                throw new InvalidOperationException("Take saved. Resolve compiler diagnostics before attaching.");
        }
        finally {Busy=false;Refresh();}
    }

    internal async Task Attach(bool reviewed)
    {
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
        var box=new Window {Title=title,Width=428,SizeToContent=SizeToContent.Height,Background=PanelBg,
            WindowStartupLocation=WindowStartupLocation.CenterOwner,CanResize=false,ShowInTaskbar=false};
        var issue=Label("",13,Warn);
        issue.TextWrapping=TextWrapping.Wrap;
        void Apply()
        {
            try
            {
                if (initial!=Value) throw new InvalidOperationException("This take changed. Reopen this key.");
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
        box.KeyDown+=(_,e)=>{if (e.Key==Key.Escape) box.Close();else if (e.Key==Key.Enter) Apply();};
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
        await Dialog("Take settings",Column(Field("Name",label),Field("Ticks at 120 Hz",length),loop),
            ()=>Value with {Name=label.Text!.Trim(),Duration=Integer(length),Loop=loop.IsChecked==true});
    }

    internal void Edit()=>_=s.TryAsync(EditKey);
    private async Task EditKey()
    {
        if (Busy || s.State.Playing || Editor!=null) return;
        Stop();
        int at=Cursor;
        var tick=Entry(at.ToString(),"Tick");
        var when=Field("Tick",tick);
        if (Track==Track.Events)
        {
            var evt=Entry(Value.Events.FirstOrDefault(e=>e.Tick==at).Name,"Event name");
            await Dialog("Animation event",Column(when,Field("Event name",evt),
                Label("Calls OnMarker and logs the name during Play.",12,Muted)),
                ()=>Value with {Events=Set(Value.Events,at,new(Integer(tick),evt.Text?.Trim() ?? ""))});
        }
        else if (Track==Track.Clips)
        {
            if (Rig==null || !Value.Skinned) throw new InvalidOperationException("Create a take on the character mesh first.");
            var key=Value.States.FirstOrDefault(k=>k.Tick==at,new(at,0,0,0,true));
            var choices=Rig.Clips.Select(c=>$"{c.Index}   {c.Name}   ·   {c.DurationSeconds:F2} s").Prepend("Rest").ToArray();
            var clip=new ComboBox {ItemsSource=choices,SelectedIndex=Math.Min(choices.Length-1,key.Clip+1),
                HorizontalAlignment=HorizontalAlignment.Stretch};
            var start=Entry(key.Start.ToString(),"Source tick");
            var fade=Entry(key.Fade.ToString(),"Fade ticks");
            var loop=new CheckBox{Content="Loop this clip",IsChecked=key.Loop};
            await Dialog("Clip transition",Column(when,Field("State",clip),Field("Source tick",start),
                Field("Fade ticks",fade),loop),()=>
            {
                int index=clip.SelectedIndex-1;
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

using System.Diagnostics;
using System.Numerics;
using System.Text.Json;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Input.Raw;
using Avalonia.Interactivity;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Reference=Cosmic.Studio.Reference;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int InspectorCheck(string repo,string output,int count,bool sampleTypes=false)
    {
        if (count is <2048 or >262144 || Path.Exists(output))
            throw new ArgumentException("Expected 2048 to 262144 objects and a new test folder.");
        Directory.CreateDirectory(output);
        string game=NewMeridian(repo,output);
        string folder=Path.Combine(output,"Evidence");
        string path=Path.Combine(game,"Assets","Game.scene.json");
        using (var original=JsonDocument.Parse(File.ReadAllBytes(path)))
        using (var file=File.Create(path))
        using (var writer=new Utf8JsonWriter(file))
        {
            writer.WriteStartObject();
            writer.WriteNumber("cosmicScene",1);
            writer.WriteString("lastId",count.ToString());
            writer.WriteStartArray("objects");
            var objects=original.RootElement.GetProperty("objects");
            foreach (var item in objects.EnumerateArray()) item.WriteTo(writer);
            for (int i=objects.GetArrayLength()+1;i<=count;i++)
            {
                writer.WriteStartObject();
                writer.WriteString("id",i.ToString());
                int parent=i>=32 && i%16!=0 ? i-i%16 : 0;
                writer.WriteString("parent",parent.ToString());
                writer.WriteString("name",i==count ? "Dawn sentinel" : "Marker "+i.ToString("D6"));
                writer.WriteStartArray("local");
                foreach (float n in EditService.Matrix(Matrix4x4.CreateTranslation(i%11,i%7,-i%13)))
                    writer.WriteNumberValue(n);
                writer.WriteEndArray();
                writer.WriteEndObject();
            }
            writer.WriteEndArray();
            writer.WriteEndObject();
        }
        var editor=Path.Combine(game,"Editor","PropDrawers.cs");
        File.Copy(Path.Combine(repo,"Templates","Editor","PropDrawers.cs"),editor);
        File.AppendAllText(editor,"""

            [Tool("workshop.failure","Broken drawer")]
            public sealed class Fail : IPropertyDrawer
            {
                public ulong Script=>5401;
                public string Field=>"6";
                public Presentation Describe(Field field)=>throw new System.Exception("Deliberate drawer failure");
            }
            """);
        File.WriteAllText(Path.Combine(game,"Scripts","Mark.cs"),"""
            using Cosmic;
            using System.Numerics;
            [Script(5401)]
            public sealed class Interaction : Behaviour
            {
                [Expose(1,Minimum=0,Maximum=20)] public float Reach=2;
                [Expose(2)] public bool Enabled=true;
                [Expose(3)] public string Instructions="Interact";
                [Expose(4)] public Vector3 Offset;
                [Expose(5)] public ObjectReference Target;
                [Expose(6,Minimum=1,Maximum=8)] public int Priority=3;
                public override void FixedUpdate(ScriptContext item)
                {
                    if (Enabled && Target.IsSet && item.Buttons.Pressed(1))
                        item.Local=Matrix4x4.CreateTranslation(Offset);
                }
            }
            """);
        var launch=Stopwatch.GetTimestamp();
        return Program.Launch(["--project",game,"--trust-project","--trust-editor-code","--raster",
            "--cache",Path.Combine(repo,"out","Phase3","Cache"),"--check",folder],async host=>
        {
            var s=host.Session;
            var panel=host.Inspector;
            var browser=host.Tree;
            var project=s.Project;
            var list=browser.List;
            var issues=new List<string>();
            s.Feedback+=(m,failed)=>{if (failed) issues.Add(m);};
            void Shot(string name)=>StudioWindow.Capture(host.Shell,Path.Combine(folder,name+".png"));
            void Save(string name,object result)=>File.WriteAllText(Path.Combine(folder,name+".json"),JsonSerializer.Serialize(result,Json));
            async Task Frame()
            {
                await Until(()=>host.Scene.Failed || host.Scene.Displayed==host.Scene.CameraVersion &&
                    host.Scene.Shown.Stamp==project.State.Revision,"Viewport did not catch up");
                Require(!host.Scene.Failed,"Viewport failure");
                await Flush();
            }
            try
            {
                double launchMs=Stopwatch.GetElapsedTime(launch).TotalMilliseconds;
                Require(s.Ready && project.State.Count==count && list.ItemCount==count,"Unexpected fixture count");
                Require(s.Extensions?.Tools.Count()==3 && project.ScriptTypes.Any(t=>t.Id==5401),
                    "Script discovery "+s.CompilerOutput+" / "+s.Extensions?.Diagnostics);
                int initial=browser.Realized;
                Require(initial<256 && browser.Attached<128,"Unbounded items at startup · "+initial);
                await Frame();
                Shot("Large");
                var process=Process.GetCurrentProcess();
                var memoryStart=process.PrivateMemorySize64;
                long bytesStart=GC.GetTotalAllocatedBytes();
                var choose=new List<double>();
                var searches=new List<double>();
                var searchCpu=new List<double>();
                var tree=s.Tree;
                var reader=new Random(129);
                using var allocation=sampleTypes ? new AllocationProbe() : null;
                for (int i=0;i<130;i++)
                {
                    int rank=reader.Next(32,count);
                    long before=Stopwatch.GetTimestamp();
                    browser.Choose(rank,KeyModifiers.None);
                    host.Shell.UpdateLayout();
                    if (i>=10) choose.Add(Stopwatch.GetElapsedTime(before).TotalMilliseconds);
                    Require(s.Selection.Count==1 && panel.Target==((TreeRow)list.Items[rank]!).Id,"Virtual row identity");
                    await Task.Delay(1);
                }
                int afterScroll=browser.Realized;
                var traces=new List<object>();
                long scrollBytes=GC.GetTotalAllocatedBytes()-bytesStart;
                if (allocation!=null)
                {
                    await allocation.Save(folder,"HierarchyTypes");
                    return;
                }
                int cells=browser.Created;
                Require(afterScroll<Math.Min(count,12000) && browser.Attached<128,"Recycling failed · "+afterScroll);
                for (int i=0;i<110;i++)
                {
                    var q=i%2==0 ? "Marker 00" : "sentinel";
                    long before=Stopwatch.GetTimestamp();
                    var result=await Task.Run(new NameSearch(tree,q).Run);
                    if (i>=10) searchCpu.Add(Stopwatch.GetElapsedTime(before).TotalMilliseconds);
                    Require(result?.Count==(i%2==0 ? Math.Min(count-1,9999)-22 : 1),"Incorrect filtered count");
                }
                for (int i=0;i<24;i++)
                {
                    var expected=i%2==0 ? count-23 : 1;
                    int oldCreated=browser.Created;
                    long allocated=GC.GetAllocatedBytesForCurrentThread();
                    long before=Stopwatch.GetTimestamp();
                    browser.Search.Text=expected==1 ? "dawn" : "marker";
                    while (list.ItemCount!=expected || browser.Searching)
                    {
                        if (Stopwatch.GetElapsedTime(before).TotalSeconds>5) throw new Exception("Stalled search "+browser.Search.Text+" · "+list.ItemCount);
                        await Task.Delay(1);
                    }
                    var wait=Stopwatch.GetElapsedTime(before).TotalMilliseconds;
                    host.Shell.UpdateLayout();
                    var elapsed=Stopwatch.GetElapsedTime(before).TotalMilliseconds;
                    if (i>=4) searches.Add(elapsed);
                    traces.Add(new{expected,wait,elapsed,allocated=GC.GetAllocatedBytesForCurrentThread()-allocated,
                        browser.Realized,browser.Attached,created=browser.Created-oldCreated});
                    if (i<2 || i==23) Save("Trace",new{scrollBytes,cells,traces});
                    Require(browser.Realized<160 && browser.Attached<128,"Search realized distant off-screen items.");
                }
                browser.Search.Text="Marker";
                browser.Search.Text="Marker 00";
                browser.Search.Text="t:camera Play";
                await Until(()=>!browser.Searching && list.ItemCount==1 && ((TreeRow)list.Items[0]!).Id==18,"New search lost");
                browser.Search.Text="#"+count;
                await Until(()=>!browser.Searching && list.ItemCount==1 && ((TreeRow)list.Items[0]!).Id==(ulong)count,"Exact search");
                browser.Choose(0,0);
                await Flush();
                Shot("Filtered");
                browser.Search.Text="";
                await Until(()=>list.ItemCount==count,"Reset search");
                process.Refresh();
                Save("Virtualization",new{count,initial,afterScroll,browser.Attached,launchMs,scrollBytes,cells,
                    selectionAndLayoutMs=Pace.Times(choose),searchAndLayoutMs=Pace.Times(searches),
                    backgroundSearchMs=Pace.Times(searchCpu),memoryStart,memoryEnd=process.PrivateMemorySize64,
                    bytesAllocated=GC.GetTotalAllocatedBytes()-bytesStart});
                var scroll=list.Scroll!;
                void Visible(int rank)
                {
                    host.Shell.UpdateLayout();
                    var box=list.ContainerFromIndex(rank) as ListBoxItem ?? throw new Exception($"Missing container at {rank}");
                    var y=box.TranslatePoint(default,list)!.Value.Y;
                    Require(y>=-2 && y+box.Bounds.Height<=list.Bounds.Height+2 && list.IndexFromContainer(box)==rank &&
                        ReferenceEquals(box.DataContext,list.Items[rank]),$"Unexpected row {rank} at {y} of {list.Bounds.Height}");
                }
                browser.Choose(42,0);
                var selected=s.Selection.Single();
                foreach (double position in new[]{.12,.8,1,.7,.01,0})
                {
                    double offset=(scroll.Extent.Height-scroll.Viewport.Height)*position;
                    scroll.Offset=new(0,offset);
                    await Flush();
                    Visible(position==1 ? count-1 : (int)Math.Ceiling(offset/HierarchyPanel.RowHeight));
                    Require(browser.Attached<128 && s.Selection.Single()==selected,"Scrollbar changed selection or realized excess items.");
                }
                browser.Choose(13,0);
                await Flush();
                list.Focus();
                KeyPress(list,Key.End);
                await Flush();
                Require(list.SelectedIndex==count-1,$"End stopped at {list.SelectedIndex} of {count}.");
                Visible(count-1);
                KeyPress(list,Key.PageUp);
                await Flush();
                Require(list.SelectedIndex<count-10 && list.SelectedIndex>count-80,"Page Up left the visible range.");
                Visible(list.SelectedIndex);
                KeyPress(list,Key.Home);
                await Flush();
                Visible(0);
                Require(list.SelectedIndex==0,"Home did not reach the first item.");
                KeyPress(list,Key.Down);
                await Flush();
                Require(list.SelectedIndex==1 && panel.Target==((TreeRow)list.Items[1]!).Id,"Arrow key lost selection.");
                void Click(int rank,KeyModifiers modifiers)
                {
                    host.Shell.UpdateLayout();
                    var box=list.ContainerFromIndex(rank) as ListBoxItem ?? throw new Exception("Missing row "+rank);
                    var line=box.GetVisualDescendants().OfType<Grid>().Single(x=>x.Name=="SceneItem");
                    var row=(TreeRow)list.Items[rank]!;
                    Require(ReferenceEquals(line.Tag,row) && ReferenceEquals(box.DataContext,row) &&
                        line.GetVisualDescendants().OfType<TextBlock>().Single().Text==row.Label,
                        "A recycled cell displayed stale data");
                    var point=line.TranslatePoint(new Point(42,12),host)!.Value;
                    var pointer=new Pointer(490,PointerType.Mouse,true);
                    var held=new PointerPointProperties(RawInputModifiers.LeftMouseButton,PointerUpdateKind.LeftButtonPressed);
                    var released=new PointerPointProperties(RawInputModifiers.None,PointerUpdateKind.LeftButtonReleased);
                    line.RaiseEvent(new PointerPressedEventArgs(line,pointer,host,point,0,held,modifiers,1));
                    line.RaiseEvent(new PointerReleasedEventArgs(line,pointer,host,point,14,released,modifiers,MouseButton.Left));
                }
                browser.Choose(22,0);
                await Flush();
                Click(22,0);
                Click(24,KeyModifiers.Shift);
                Click(27,KeyModifiers.Control);
                ulong[] ids=[23,24,25,28];
                Require(s.Selection.SequenceEqual(ids),"Ctrl/Shift did not extend");
                await Flush();
                Shot("Range");
                var locals=ids.Select(i=>project.Find(i).Local).ToArray();
                var y=new Property(PropertyKind.Position,1);
                TextBox Y()=>(TextBox)panel.Fields[y];
                Require(Y().PlaceholderText=="Mixed" && Y().Text=="","No mixed marker");
                Y().Text="-";
                panel.Lock();
                s.Select(19);
                Require(panel.Target==28 && Y().Text=="-" && s.Edits.Pending==1,"Lock or draft failed");
                Y().Text="6.25";
                KeyPress(Y(),Key.Return);
                for (int i=0;i<ids.Length;i++)
                {
                    var expected=locals[i];
                    expected.M42=6.25f;
                    Require(project.Find(ids[i]).Local==expected,"Multi-edit changed a sibling");
                }
                await Frame();
                Shot("Multi");
                host.Invoke("undo");
                Require(ids.Select(i=>project.Find(i).Local).SequenceEqual(locals),"Undo was not grouped");
                panel.Lock();
                s.Select(14);
                await Frame();
                var hidden=project.State.Revision;
                var firstHash=ImageHash(host.Scene);
                host.Invoke("visibility");
                await Frame();
                Require(s.Hidden(14) && project.Find(14).Visible && project.State.Revision==hidden &&
                    firstHash!=ImageHash(host.Scene),"Editor visibility affected authoring or missed renderer");
                s.ToggleVisibility(32);
                Require(s.Hidden(33) && !s.HiddenRoot(33) && !s.Hidden(48),"Inherited visibility");
                Shot("Hidden");
                host.Invoke("visibleAll");
                Require(!s.Hidden(14) && !s.Hidden(33),"Reveal all");
                await InspectorFields(host,folder,issues);
                Save("Inspector",new{objects=count,issues,after=s.Project.State.Revision,s.Edits.Pending,browser.Attached});
            }
            catch (Exception error)
            {
                File.WriteAllText(Path.Combine(folder,"Failed.txt"),error+"\n"+string.Join("\n",issues));
                throw;
            }
        });
    }

    private static string ImageHash(WorldView view)
    {
        using var buffer=new MemoryStream();
        view.SaveImage(buffer);
        return Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(buffer.ToArray()));
    }

    private static async Task InspectorFields(StudioWindow host,string output,List<string> issues)
    {
        var s=host.Session;
        var panel=host.Inspector;
        var project=s.Project;
        const ulong script=5401;
        s.Select(23);
        var before=project.State.Revision;
        var picker=panel.ComponentPicker();
        picker.Show(host);
        picker.Search.Text="Interaction";
        await Flush();
        Require(picker.Results.ItemCount==1 && project.State.Revision==before && !project.Find(23).Scripts.Contains(script),
            "Search mutated the component list");
        picker.Accept();
        await Flush();
        Require(project.Find(23).Scripts.Contains(script),"Attachment failed");
        Require(issues.Any(i=>i.Contains("Deliberate drawer failure")),"Drawer failure did not fall back");
        Property P(uint key)=>new(PropertyKind.Script,Script:script,Field:key);
        TextBox Entry(uint key)=>(TextBox)panel.Fields[P(key)];
        void Type(uint key,string text,bool multiline=false)
        {
            var control=Entry(key);
            control.Text=text;
            control.RaiseEvent(new KeyEventArgs{RoutedEvent=InputElement.KeyDownEvent,Source=control,
                Key=Key.Return,KeyModifiers=multiline ? KeyModifiers.Control : 0});
        }
        ScriptField Read(uint key)=>project.GetScriptFields(23,script).Single(x=>x.Id==key);
        void Shot(string name)=>StudioWindow.Capture(host.Shell,Path.Combine(output,name+".png"));
        Type(6,"5");
        Require(Read(6).Integer==5,"Integer fallback");
        var slider=(Slider)(panel.SliderFor(P(1)) ?? throw new Exception("Missing range drawer"));
        var revision=project.State.Revision;
        void SliderKey(bool cancel)
        {
            slider.Focus();
            KeyPress(slider,Key.Right);
            slider.Value=3;
            slider.Value=5.75;
            Require(project.State.Revision==revision,"Slider committed intermediate values");
            if (cancel) KeyPress(slider,Key.Escape);
            slider.RaiseEvent(new KeyEventArgs{RoutedEvent=InputElement.KeyUpEvent,Source=slider,Key=Key.Right});
        }
        SliderKey(true);
        Require(project.State.Revision==revision && s.Edits.Pending==0,"Slider escape");
        SliderKey(false);
        Require(Read(1).Number==5.75f,"No final slider commit");
        host.Invoke("undo");
        Require(project.GetScriptFields(23,script).All(f=>f.Id!=1) && Read(6).Integer==5,"Slider history split");
        host.Invoke("redo");
        var check=(CheckBox)panel.Fields[P(2)];
        void Toggle(bool value)
        {
            check.IsChecked=value;
            check.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        }
        Toggle(false);
        Require(!Read(2).Boolean && !Entry(3).IsEffectivelyVisible,"Metadata condition");
        Toggle(true);
        Require(Entry(3).AcceptsReturn && Entry(3).IsEffectivelyVisible,"Missing multiline drawer");
        Type(3,"F · focus the marker\nH · toggle visibility",true);
        Require(Read(3).Text!.Contains('\n'),"Multiline text lost");
        var cells=panel.Fields[P(4)].GetVisualDescendants().OfType<TextBox>().ToArray();
        Require(cells.Length==3,"Script Vector3 editor");
        cells[0].Text="1.25";cells[1].Text="-2.5";cells[2].Text="3.75";
        KeyPress(cells[2],Key.Return);
        Require(Read(4).Vector==new Vector3(1.25f,-2.5f,3.75f),"Vector3 assignment");
        await Flush();
        var slot=panel.Slots.Single(x=>x.Kind==RefKind.Object);
        var field=panel.Root.GetVisualDescendants().OfType<Border>().Single(x=>x.Tag is Slot a && a==slot);
        DragDropEffects Drop(Reference asset)
        {
            using var transfer=References.Transfer(s,asset);
            var e=new DragEventArgs(DragDrop.DropEvent,transfer,field,new Point(5,5),KeyModifiers.None);
            field.RaiseEvent(e);
            return e.DragEffects;
        }
        var target=new Reference(RefKind.Object,project.State.Count,"Dawn sentinel");
        Require(Drop(new(RefKind.Material,1,"Velvet"))==DragDropEffects.None &&
            project.GetScriptFields(23,script).All(x=>x.Id!=5),"Incompatible object drop");
        Require(Drop(target)==DragDropEffects.Link && Read(5).Target==target.Id,"Object drag");
        host.Invoke("undo");
        Require(project.GetScriptFields(23,script).All(x=>x.Id!=5),"Object assignment undo");
        var stale=panel.ReferencePicker(panel.Slots.Single());
        stale.Show(host);
        await Flush();
        Require(stale.Results.ItemCount==project.State.Count+1 &&
            stale.Results.ItemsSource is IndexedItems<Choice<Reference>> {Realized:<128},"Object picker not virtualized");
        s.Select(24);
        stale.Accept();
        Require(project.GetScriptFields(23,script).All(x=>x.Id!=5),"Stale picker assignment");
        stale.Close();
        s.Select(23);
        var choose=panel.ReferencePicker(panel.Slots.Single());
        choose.Show(host);
        choose.Search.Text="Dawn sentinel";
        await Until(()=>choose.Results.ItemCount==1,"Search by object name");
        await Flush();
        StudioWindow.Capture((Control)choose.Content!,Path.Combine(output,"ObjectPicker.png"));
        choose.Accept();
        await Flush();
        Require(Read(5).Target==target.Id && Read(1).Number==5.75f && Read(6).Integer==5,"Picker diverged");
        Shot("Drawers");
        s.Select(24);
        var attach=panel.ComponentPicker();
        attach.Show(host);
        attach.Search.Text="Interaction";
        await Flush();
        attach.Accept();
        s.Select(23,true);
        Type(6,"8");
        Require(Read(6).Integer==8 && project.GetScriptFields(24,script).Single().Integer==8,"Shared script edit");
        host.Invoke("undo");
        Require(Read(6).Integer==5 && project.GetScriptFields(24,script).Length==0,"Shared script undo");
        var group=panel.Slots.Single();
        s.Edits.Assign(group,new(RefKind.Object,18,"Player"));
        Require(Read(5).Target==18 && project.GetScriptFields(24,script).Single().Target==18,"Shared target reference");
        host.Invoke("undo");
        Require(Read(5).Target==target.Id && project.GetScriptFields(24,script).Length==0,"Shared target undo");
        s.Select(23);
        string save=Path.Combine(output,"Large.scene.json");
        await s.Save(save);
        await s.Open(save);
        Require(Read(5).Target==target.Id && Read(4).Vector.Y==-2.5f && Read(3).Text!.Contains('\n') &&
            s.Edits.Pending==0,"Large-scene round trip");
        Require(issues.All(x=>x.Contains("Deliberate drawer failure") || x.Contains("Incompatible or stale")),
            "Unexpected errors · "+string.Join(" | ",issues));
    }
}

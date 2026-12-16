using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Numerics;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void CheckColliderProjection()
    {
        var lines=new ColliderLines();
        var area=new Rect(119,24,1280,720);
        var pose=new Pose(new(0,0,6),default,Vector3.UnitY,.8f);
        void Draw(Collider shape,int count)
        {
            lines.Update(area,pose,Matrix4x4.Identity,shape,false,false);
            Require(lines.Edges.Count==count && !lines.Pending,"Missing collider edge");
            Require(lines.Edges.All(e=>area.Contains(e.A) && area.Contains(e.B)),"Collider outside image");
        }
        Draw(Collider.Box(new(.75f,.5f,.3f)),12);
        Draw(Collider.Sphere(.5f),120);
        Draw(Collider.Capsule(.23f,.58f),164);
        Draw(Collider.Box(new(1,float.NaN,1)),0);
        Draw(Collider.Sphere(float.PositiveInfinity),0);
        Draw(Collider.Capsule(1,-1),0);
        var shape=Collider.Box(new(.06f,.06f,.8f));
        lines.Update(area,pose,Matrix4x4.CreateTranslation(0,0,6.1f),shape,true,true);
        Require(lines.Edges.Count is >0 and <12 && lines.Pending &&
            lines.Edges.All(e=>area.Contains(e.A) && area.Contains(e.B)),"Near-plane clipping");
        lines.Update(area,pose,Matrix4x4.CreateTranslation(0,0,7),shape,false,false);
        Require(lines.Edges.Count==0,"A collider behind the eye leaked onto the canvas");
        Require(ColliderLines.ClipSegment(area,new(-300,200),new(3000,200),out var edge) &&
            (edge.A-new Point(119,200)).Length<1e-8 && (edge.B-new Point(1399,200)).Length<1e-8 &&
            !ColliderLines.ClipSegment(area,new(0,20),new(3000,20),out _) &&
            !ColliderLines.ClipSegment(area,new(0,0),new(float.NaN,200),out _),"Invalid edge clipping");
        var random=new Random(99551);
        for (int i=0;i<2000;++i)
        {
            float Value()=>random.NextSingle()*4000-2000;
            var a=new Vector2(Value(),Value());
            var b=new Vector2(Value(),Value());
            bool one=ColliderLines.ClipSegment(area,a,b,out var ab);
            bool two=ColliderLines.ClipSegment(area,b,a,out var ba);
            Require(one==two && (!one || area.Contains(ab.A) && area.Contains(ab.B) &&
                (ab.A-ba.B).Length<1e-6 && (ab.B-ba.A).Length<1e-6),"Line clipping changed with direction");
        }
    }

    private static void BodyEditorTest(string root,string output,string cache)
    {
        if (Directory.Exists(output)) throw new IOException("Choose a fresh body editor test directory");
        Directory.CreateDirectory(output);
        // Exercise the same visible geometry as Relay without its gameplay
        // behaviours. The source project and its scripts stay untouched.
        var input=Path.Combine(root,"Samples","Games","Relay","Assets","Game.scene.json");
        var catalog=Path.Combine(root,"Samples","Games","Orbit","Orbit.assets.json");
        var scene=Path.Combine(output,"Workshop.scene.json");
        using (var original=new Project(input,catalogFile:catalog))
        {
            for (uint i=0; i<original.State.Count; ++i)
            {
                var item=original.At(i);
                if (item.Scripts.Length>0) original.SetScripts(original.State.Revision,item.Id,[]);
            }
            original.Transform(original.State.Revision,1,0,Matrix4x4.CreateTranslation(0,1.3f,1.3f));
            original.CreateBatch(original.State.Revision,[new("Floor",Local:Matrix4x4.CreateTranslation(0,-.25f,0))
                { Body=BodyDefinition.Static(Collider.Box(new(5,.25f,4))) }]);
            original.SaveNew(original.State.Revision,scene);
        }
        using var project=new Project(scene,catalogFile:catalog);
        project.Select(project.State.Revision,1);
        var tools=new SceneTools(project,output,null,project.Actions,null);
        var options=new Options(scene,catalog,null,null,false,null,output,cache,null,false,true,false);
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        CheckColliderProjection();
        using var shell=new Shell(options,project,tools);
        using var timeout=new CancellationTokenSource(TimeSpan.FromSeconds(110));
        const int width=1660,height=982;
        void Layout()
        {
            shell.Measure(new Size(width,height));
            shell.Arrange(new Rect(0,0,width,height));
            shell.UpdateLayout();
        }
        Layout();
        async Task Display()
        {
            shell.RefreshScene(false);
            while (!shell.ImageReady || shell.CurrentFrame.Stamp!=project.State.Revision)
                await Task.Delay(6,timeout.Token);
            Layout();
        }
        void Record(string name)
        {
            Layout();
            var bitmap=new RenderTargetBitmap(width,height,96,96,PixelFormats.Pbgra32);
            bitmap.Render(shell);
            var encoder=new PngBitmapEncoder();
            encoder.Frames.Add(BitmapFrame.Create(bitmap));
            using var file=File.Open(Path.Combine(output,name+".png"),FileMode.CreateNew);
            encoder.Save(file);
        }
        static IEnumerable<T> Under<T>(DependencyObject root) where T:DependencyObject
        {
            for (int i=0;i<VisualTreeHelper.GetChildrenCount(root);i++)
            {
                var child=VisualTreeHelper.GetChild(root,i);
                if (child is T result) yield return result;
                foreach (var nested in Under<T>(child)) yield return nested;
            }
        }
        var properties=(Panel)shell.FindName("Properties");
        var lines=Under<ColliderLines>((Panel)shell.FindName("Overlay")).Single();
        T Field<T>(string name) where T:FrameworkElement=>Under<T>(properties)
            .Single(e=>AutomationProperties.GetName(e)==name);
        Button ButtonNamed(string name)=>Under<Button>(properties).Single(b=>b.Content as string==name);
        void Click(Button b)
        {
            Require(b.IsEnabled,"Disabled control "+b.Content);
            b.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            Layout();
        }
        void Edit(string name,string value)=>Field<InspectorValue>(name).BeginEdit().Text=value;
        void Choose(string name,int index)
        {
            Field<ComboBox>(name).SelectedIndex=index;
            Layout();
        }
        void Flag(string name,bool value)=>Field<ToggleButton>(name).IsChecked=value;
        string Revision()=>tools.Status().Revision;
        BodyDefinition Body()=>project.Find(1).Body!.Value;
        void Store(BodyDefinition? next)
        {
            tools.SetBody(Revision(),1,next);
            shell.RefreshScene(false);
            Layout();
        }
        string? failure=null;
        Exception? error=null;
        shell.Failed+=e=>failure=e.Message;
        app.Startup+=async (_,_) =>
        {
            try
            {
                await Display();
                Require(!shell.InspectorPending && lines.Edges.Count==0,"Phantom initial body");
                Click(ButtonNamed("+ Rigid body"));
                Require(shell.DraftTarget=="1" && lines.Pending && lines.Edges.Count==12 &&
                    project.Find(1).Body==null && !shell.Unsaved,"New body committed too early");
                Edit("Position X","0.1");
                Click(ButtonNamed("Cancel"));
                Require(shell.DraftTarget=="1" && Field<InspectorValue>("Position X").Modified &&
                    lines.Edges.Count==0,"Cancel threw away a separate draft");
                shell.DiscardInspector();
                Click(ButtonNamed("+ Rigid body"));
                Choose("Collider",2);
                Edit("Radius","0.23");
                Edit("Half length","0.28");
                Require(lines.Edges.Count==164,"Missing capsule preview");
                await shell.Dispatcher.InvokeAsync(()=>{},System.Windows.Threading.DispatcherPriority.ContextIdle);
                Layout();
                var scroll=(ScrollViewer)shell.FindName("PropertiesScroll");
                var submit=ButtonNamed("Add body");
                Require(scroll.VerticalOffset>0 && Field<ComboBox>("Motion").TranslatePoint(default,scroll).Y>=0 &&
                    submit.TranslatePoint(new(0,submit.ActualHeight),scroll).Y<scroll.ActualHeight,
                    "New component opened outside the inspector");
                Record("Capsule");
                Choose("Collider",1);
                Edit("Mass (kg)","2");
                Flag("Continuous",true);
                Flag("Collide with layer 7",false);
                Choose("Layer",1);
                Edit("Radius","-1");
                Click(ButtonNamed("Add body"));
                Require(failure?.Contains("radius",StringComparison.OrdinalIgnoreCase)==true &&
                    shell.InspectorPending && project.Find(1).Body==null && lines.Edges.Count==0,
                    "Invalid draft committed or closed");
                failure=null;
                Edit("Radius","0.23");
                Require(lines.Edges.Count==120 && lines.Pending,"Missing sphere preview");
                Click(ButtonNamed("Add body"));
                await Display();
                Require(!shell.InspectorPending && shell.Unsaved && Body() is
                    { Motion:BodyMotion.Dynamic,Layer:1,Mask:127,Mass:2,Flags:BodyFlags.Continuous } body &&
                    body.Shape==Collider.Sphere(.23f) && lines.Edges.Count==120 && !lines.Pending &&
                    shell.CurrentOutline.Objects[1UL].Body,"New rigid body did not bind to its row");
                Require(!Field<ComboBox>("Parent").IsEnabled && !Field<InspectorValue>("Scale X").IsEnabled &&
                    !((Button)shell.FindName("ScaleTool")).IsEnabled,"Rigid root offered scale or parent editing");
                Click((Button)shell.FindName("AssetTab"));
                Record("Committed");
                Click((Button)shell.FindName("ColliderTool"));
                Require(lines.Edges.Count==0,"Collider toggle ignored");
                Click((Button)shell.FindName("ColliderTool"));
                Require(lines.Edges.Count==120,"Collider did not return");

                // User edits one coordinate, a bit, and a material value.
                // An independent writer changes different fields and axes.
                Click(ButtonNamed("Velocity and damping   ▾"));
                Edit("m/s X","0.2");
                Edit("Friction","0.45");
                Flag("Collide with layer 6",false);
                Store(Body() with { LinearVelocity=new(0,0,-.3f), Restitution=.035f,Mask=95 });
                int reviews=0;
                shell.ConfirmReplacement=_=>{ ++reviews; return false; };
                Click(ButtonNamed("Apply body"));
                var merged=Body();
                Require(reviews==0 && !shell.InspectorPending && merged.LinearVelocity==new Vector3(.2f,0,-.3f) &&
                        merged.Mask==31 && merged.Friction==.45f && merged.Restitution==.035f,"Body merge clobbered an independent write");
                await Display();
                Edit("Radius","0.27");
                Store(Body() with { Friction=.7f });
                var box=BodyDefinition.Dynamic(Collider.Box(new(.4f)));
                Store(box);
                Click(ButtonNamed("Apply body"));
                Require(reviews==1 && shell.InspectorPending && Body()==box,"Box became a sphere without review");
                shell.ConfirmReplacement=_=>true;
                Click(ButtonNamed("Apply body"));
                Require(Body().Shape==Collider.Sphere(.27f) && Body().Friction==box.Friction &&
                    Body().Mass==box.Mass && Body().Mask==box.Mask,"Accepted shape review dropped a remote value");

                Choose("Collider",2);
                Edit("Half length","0.4");
                Click(ButtonNamed("Apply body"));
                Require(Body().Shape==Collider.Capsule(.27f,.4f),"Capsule authoring");
                Edit("Radius","0.24");
                Store(BodyDefinition.Dynamic(Collider.Capsule(.27f,.75f),2));
                shell.ConfirmReplacement=_=>{ ++reviews; return false; };
                Click(ButtonNamed("Apply body"));
                Require(reviews==1 && Body().Shape==Collider.Capsule(.24f,.75f) && Body().Mass==2,
                    "Independent capsule edits conflicted");
                Choose("Collider",0);
                Edit("Half size Y","0.13");
                Click(ButtonNamed("Apply body"));
                Edit("Half size X","0.2");
                Store(BodyDefinition.Dynamic(Collider.Box(new(.24f,.13f,.61f)),2));
                Click(ButtonNamed("Apply body"));
                Require(reviews==1 && Body().Shape==Collider.Box(new(.2f,.13f,.61f)),"Box axis merge");

                Flag("Lock rotation",true);
                Store(Body() with { AngularVelocity=Vector3.UnitY });
                Click(ButtonNamed("Apply body"));
                Require(reviews==2 && Body().AngularVelocity==Vector3.UnitY && shell.InspectorPending,
                    "Rotation lock erased spin without review");
                shell.ConfirmReplacement=_=>true;
                Click(ButtonNamed("Apply body"));
                Require(Body().Flags==BodyFlags.LockRotation && Body().AngularVelocity==Vector3.Zero,
                    "Locked rotation retained spin");
                Flag("Sensor",true);
                Store(Body() with { Flags=BodyFlags.Continuous|BodyFlags.LockRotation });
                shell.ConfirmReplacement=_=>{ ++reviews; return false; };
                Click(ButtonNamed("Apply body"));
                Require(reviews==3 && Body().Flags.HasFlag(BodyFlags.Continuous) && shell.InspectorPending,
                    "A dynamic sensor request erased continuous mode");
                shell.DiscardInspector();
                Edit("Mass (kg)","3");
                Store(BodyDefinition.Kinematic(Body().Shape));
                Click(ButtonNamed("Apply body"));
                Require(reviews==4 && shell.InspectorPending && Body().Motion==BodyMotion.Kinematic,"Stale mass changed motion");
                shell.DiscardInspector();
                Choose("Motion",0);
                Flag("Sensor",true);
                Click(ButtonNamed("Apply body"));
                Require(Body() is {Motion:BodyMotion.Static,Flags:BodyFlags.Sensor,Mass:0},"Static sensor edit");
                Edit("Friction","0.23");
                Store(null);
                Click(ButtonNamed("Apply body"));
                Require(failure?.Contains("removed",StringComparison.OrdinalIgnoreCase)==true &&
                    shell.InspectorPending && project.Find(1).Body==null,"Missing body resurrected");
                failure=null;
                shell.DiscardInspector();
                Click(ButtonNamed("+ Rigid body"));
                Store(merged);
                Click(ButtonNamed("Add body"));
                Require(failure?.Contains("added",StringComparison.OrdinalIgnoreCase)==true &&
                    shell.InspectorPending && Body()==merged,"A concurrent add was replaced");
                failure=null;
                shell.DiscardInspector();
                Click(ButtonNamed("Remove"));
                Require(project.Find(1).Body==null,"Remove button did not remove the body");
                tools.Undo(Revision());
                await Display();
                Require(Body()==merged,"Undo did not restore the authored body");
                tools.Select(Revision(),"3");
                await Display();
                var part=project.Find(3);
                Require(!part.CanHostBody && ButtonNamed("+ Physics root").IsEnabled && lines.Edges.Count==0,
                    "No physics root option for a scaled child");
                Click(ButtonNamed("+ Physics root"));
                Edit("Offset X","0.5");
                Click(ButtonNamed("Fit mesh"));
                Require(Field<InspectorValue>("Half size X").Text=="0.228" &&
                    Field<InspectorValue>("Offset X").Text=="0" &&
                    lines.Edges.Count==12 && lines.Pending && project.Find(3).Parent==1,
                    "A mesh fit missed its world scale or retained an old offset");
                Choose("Collider",1);
                Edit("Radius","0.228");
                Edit("Offset X","0.01");
                Require(lines.Edges.Count==120 && lines.Pending && shell.DraftTarget=="3" &&
                    project.Find(3).Parent==1,"Root preview changed the hierarchy");
                Edit("Position X","0.05");
                Click(ButtonNamed("Create root"));
                Require(failure?.Contains("transform",StringComparison.OrdinalIgnoreCase)==true &&
                    shell.InspectorPending && project.Find(3).Parent==1,
                    "Root creation invalidated a pending transform");
                failure=null;
                shell.DiscardInspector();
                Click(ButtonNamed("+ Physics root"));
                Choose("Collider",1);
                Edit("Radius","0.228");
                Edit("Offset X","invalid");
                Require(lines.Edges.Count==0,"Invalid pivot still drew a collider");
                Click(ButtonNamed("Create root"));
                Require(failure?.Contains("number",StringComparison.OrdinalIgnoreCase)==true &&
                    project.State.Count==127 && project.Find(3).Parent==1,"Invalid offset was accepted");
                failure=null;
                Edit("Offset X","0.01");
                Click((Button)shell.FindName("AssetTab"));
                await shell.Dispatcher.InvokeAsync(()=>{},System.Windows.Threading.DispatcherPriority.ContextIdle);
                Record("Pivot");
                tools.Position(Revision(),"3",.04f,0,0);
                await Display();
                var moved=project.Find(3);
                string? asked=null;
                shell.ConfirmReplacement=text=>{ asked=text; return false; };
                Click(ButtonNamed("Create root"));
                Require(asked?.Contains("New physics root")==true && project.Find(3).Parent==1 &&
                    shell.InspectorPending,"A concurrent move lost its review");
                shell.ConfirmReplacement=_=>true;
                Click(ButtonNamed("Create root"));
                await Display();
                var groupId=project.State.Selection;
                var group=project.Find(groupId);
                Require(!shell.InspectorPending && groupId==128 && project.State.Count==128 && group.CanHostBody &&
                    group.Parent==0 && group.Name=="Porcelain body" && group.Body?.Shape==Collider.Sphere(.228f) &&
                    MathF.Abs(group.World.M41-.05f)<.00001f && project.Find(3).Parent==groupId &&
                    MathF.Abs(project.Find(3).World.M41-moved.World.M41)<.00001f &&
                    shell.CurrentOutline.Objects[3UL].Parent==groupId && shell.CurrentOutline.Objects[groupId].Body &&
                    Body()==merged,"Root creation drifted, replaced the old parent body or lost the visible tree");
                var tree=(ListBox)shell.FindName("SceneTree");
                var treeScroll=Under<ScrollViewer>(tree).First();
                async Task LayoutTree()
                {
                    Layout();
                    await shell.Dispatcher.InvokeAsync(()=>{},System.Windows.Threading.DispatcherPriority.ContextIdle);
                    Layout();
                }
                async Task CheckSelected(ulong id)
                {
                    await LayoutTree();
                    int rank=tree.SelectedIndex;
                    Require(rank>=0 && tree.SelectedItem is TreeRow row && row.Id==id,
                        "Wrong selected hierarchy row for #"+id);
                    var cell=tree.ItemContainerGenerator.ContainerFromIndex(rank) as FrameworkElement;
                    double y=cell?.TranslatePoint(new Point(),tree).Y??-1;
                    Require(cell!=null && y>=0 && y+cell.ActualHeight<=tree.ActualHeight+1,
                        $"Selected row #{id} outside the visible hierarchy, rank={rank}, y={y}");
                }
                Require(shell.ReadyMessage.Contains("#128") && shell.ReadyMessage.Contains("#3"),
                    "Creation message lost either the new root or the visual");
                await CheckSelected(groupId);
                Record("Grouped");
                var search=(TextBox)shell.FindName("Search");
                search.Text="#3";
                await LayoutTree();
                Require(tree.SelectedIndex==-1 && tree.Items.Count==1 && project.State.Selection==groupId,
                    "A filter changed the saved selection");
                search.Clear();
                await CheckSelected(groupId);
                treeScroll.ScrollToTop();
                await LayoutTree();
                tools.Rename(Revision(),"4","Renamed by agent");
                await Display();
                await LayoutTree();
                Require(treeScroll.VerticalOffset==0,"A rename pulled the reader away from the top");
                tools.Undo(Revision());
                await Display();
                // Several selections can arrive before the dispatcher runs.
                foreach (string target in new[]{"1","128","1","128"})
                {
                    tools.Select(Revision(),target);
                    shell.RefreshScene(false);
                }
                await Display();
                await CheckSelected(groupId);
                Console.WriteLine("Hierarchy selection, filtered rows, scroll preservation and coalesced reveals passed");
                tools.Undo(Revision());
                await Display();
                Require(project.Find(3).Parent==1 && project.Find(3).World==moved.World &&
                    project.State.Selection==3 && !shell.CurrentOutline.Objects.ContainsKey(groupId) &&
                    shell.CurrentOutline.Objects[3UL].Parent==1,"Undo did not restore hierarchy and visual");
                await CheckSelected(3);
                tools.Redo(Revision());
                await Display();
                await CheckSelected(groupId);
                Require(project.State.Selection==groupId && project.Find(3).Parent==groupId,
                    "Redo changed the group ID");
                tools.Undo(Revision());
                tools.Undo(Revision());
                await Display();
                Require(project.Find(3).World==part.World && project.State.Count==127,"Failed to restore the branch");
                tools.Select(Revision(),"1");
                await Display();

                var savedStamp=project.State.Revision;
                Choose("Collider",0);
                Click(ButtonNamed("Fit mesh"));
                Require(failure?.Contains("no mesh")==true && Body()==merged,"An empty pivot produced a fit");
                failure=null;
                Click(ButtonNamed("Fit branch"));
                var expected=project.FitBox(savedStamp,1,frame:project.Find(1).World).Fit!.Value;
                Require(project.State.Revision==savedStamp && lines.Edges.Count==12 && lines.Pending &&
                    shell.InspectorPending && Body()==merged,"Fitting wrote to the scene before Apply");
                Click((Button)shell.FindName("FocusObject"));
                var visual=project.Bounds(savedStamp,1);
                await Display();
                while (Vector3.Distance(shell.CurrentFrame.Camera.Eye,visual.Center)>3)
                {
                    await Task.Delay(6,timeout.Token);
                    shell.RefreshScene(false);
                }
                Require(Vector3.Distance(shell.CurrentFrame.Camera.Target,visual.Center)<.001f,
                    "Framing ignored the branch center");
                await shell.Dispatcher.InvokeAsync(()=>{},System.Windows.Threading.DispatcherPriority.ContextIdle);
                Record("Fit");
                tools.Position(Revision(),"3",1,0,0);
                await Display();
                Click(ButtonNamed("Apply body"));
                Require(failure?.Contains("bounds changed")==true && Body()==merged && shell.InspectorPending,
                    "A changed branch accepted the old fit");
                failure=null;
                tools.Undo(Revision());
                await Display();
                Click(ButtonNamed("Fit branch"));
                Click(ButtonNamed("Apply body"));
                await Display();
                Require(Body().Shape==Collider.Box(expected.HalfExtents) && !shell.InspectorPending,
                    "The committed branch fit disagrees with the measured box");
                tools.Undo(Revision());
                await Display();
                Require(Body()==merged,"Box fit did not undo as one edit");
                Click((Button)shell.FindName("ResetView"));
                await Display();

                // A suspended object stays in the scene. The initial
                // velocities are coupled to that choice across writers.
                var localBefore=project.Find(1).Local;
                int launchReviews=0;
                Flag("Start suspended",true);
                Click(ButtonNamed("Velocity and damping   ▾"));
                Require(!Field<InspectorValue>("m/s X").IsEnabled && !Field<InspectorValue>("rad/s Z").IsEnabled &&
                    Field<InspectorValue>("Gravity").IsEnabled,"Parking left velocity controls editable");
                Store(Body() with { AngularVelocity=Vector3.UnitY, Friction=.7f });
                shell.ConfirmReplacement=_=>{ ++launchReviews; return false; };
                Click(ButtonNamed("Apply body"));
                Require(launchReviews==1 && shell.InspectorPending && Body().AngularVelocity==Vector3.UnitY,
                    "Suspension cleared a remote spin without approval");
                shell.ConfirmReplacement=_=>true;
                Click(ButtonNamed("Apply body"));
                await Display();
                Require(Body().Flags.HasFlag(BodyFlags.StartSuspended) && Body().Friction==.7f &&
                    Body().AngularVelocity==Vector3.Zero && Body().LinearVelocity==Vector3.Zero,
                    "Parking changed friction or kept a launch velocity");
                scroll.ScrollToEnd();
                await Display();
                Click((Button)shell.FindName("AssetTab"));
                Record("Suspension");
                tools.Play(Revision());
                tools.Step(Revision(),28);
                await Display();
                Require(Field<TextBlock>("State").Text=="Suspended" && project.Find(1).Local==localBefore,
                    "A parked body moved or appeared to be sleeping");
                scroll.ScrollToEnd();
                await Display();
                Click((Button)shell.FindName("AssetTab"));
                Record("Parked");
                tools.Stop(Revision());
                await Display();
                tools.Undo(Revision());
                tools.Undo(Revision());
                await Display();
                Require(Body()==merged,"Parking or remote edit could not be undone");

                Click(ButtonNamed("Velocity and damping   ▾"));
                Edit("m/s X","0.625");
                Store(Body() with { Flags=Body().Flags|BodyFlags.StartSuspended, LinearVelocity=Vector3.Zero,
                    AngularVelocity=Vector3.Zero, Restitution=.4f });
                shell.ConfirmReplacement=_=>{ ++launchReviews; return false; };
                Click(ButtonNamed("Apply body"));
                Require(launchReviews==2 && shell.InspectorPending && Body().Flags.HasFlag(BodyFlags.StartSuspended),
                    "A local launch silently replaced a remote suspension");
                shell.ConfirmReplacement=_=>true;
                Click(ButtonNamed("Apply body"));
                Require(Body().LinearVelocity.X==.625f && Body().Restitution==.4f &&
                    !Body().Flags.HasFlag(BodyFlags.StartSuspended),"Restoring launch lost independent edits");
                tools.Undo(Revision());
                tools.Undo(Revision());
                await Display();
                Require(Body()==merged,"Launch merge did not undo");

                // Paused simulation drives both the script-free inspector
                // and the original artwork. Stop must restore the source.
                var initial=project.WorldDigest(project.State.Revision);
                tools.Play(Revision());
                tools.Step(Revision(),28);
                await Display();
                Require(project.TryReadBody(project.State.Revision,1,out var live) && live.Position.Y<1.3f &&
                    Field<TextBlock>("State").Text=="Active" && Field<TextBlock>("m/s").Text.Contains('-') &&
                    lines.Edges.Count==0,"Missing live physics information or editor overlay leaked into play");
                Record("Playing");
                tools.Stop(Revision());
                await Display();
                Require(project.WorldDigest(project.State.Revision)==initial && Body()==merged && lines.Edges.Count==120,
                    "Body or overlay changed on stop");
                var save=Path.Combine(output,"Authored.scene.json");
                Require(await shell.Document(Shell.FileAction.SaveAs,save),"Save As failed");
                using var restored=new Project(save,catalogFile:catalog);
                Require(restored.Find(1).Body==merged && restored.WorldDigest(restored.State.Revision)==initial &&
                    failure==null,"Published scene or clean shutdown failed. "+failure);
                await SolverEditor(shell,project,tools,output,catalog,timeout.Token);
                Require(failure==null,"Solver settings affected the scene editor. "+failure);
            }
            catch (Exception issue) { error=issue; }
            finally { app.Shutdown(); }
        };
        app.Run();
        if (error!=null) throw error;
        shell.Dispose();
        Require(Host.cosmic_view_errors()==0,"Vulkan errors during body edits");
        Console.Error.WriteLine("Rigid body panel, 2,000 clip pairs, 3 colliders, draft merges, suspension in play, 7 reviews, child grouping, mesh and branch fits, framing, add and removal races, script-free play and save passed");
    }
}

using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Numerics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void ProbePanel(string root,string bin,string output,string cache,bool pathMode=false)
    {
        if (Directory.Exists(output)) throw new IOException("Choose a fresh physics probe directory.");
        Directory.CreateDirectory(output);
        var game=pathMode ? GameStarter.Find("highline").Create(Path.Combine(output,"Runway"),"Runway",
            CancellationToken.None).GetAwaiter().GetResult() : null;
        string path=game?.AssemblyPath ?? Path.Combine(bin,"Relay",Cosmic.Tools.GameWorkspace.HostConfiguration,"Relay.dll");
        string scene=game?.Scene ?? Path.Combine(root,"Samples","Games","Relay","Assets","Game.scene.json");
        string? catalog=game!=null ? null : Path.Combine(root,"Samples","Games","Orbit","Orbit.assets.json");
        using var source=new ScriptSource(path,deferred:game!=null);
        using var project=game==null ? source.Open(scene,catalog,null) :
            Project.OpenEditable(game.Id,game.Scene,game.Assets,game.Cache,measureAllocations:true);
        project.Select(project.State.Revision,1);
        var tools=new SceneTools(project,null,null,project.Actions,null,source);
        if (game!=null)
        {
            var result=game.Start(tools).GetAwaiter().GetResult();
            Require(result.Succeeded,"Game compilation failed. "+result.Issue+result.Output);
        }
        var options=new Options(scene,catalog,game?.Assets,path,false,null,null,cache,output,true,true,false);
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        using var shell=new Shell(options,project,tools);
        using var timeout=new CancellationTokenSource(TimeSpan.FromSeconds(110));
        var overlay=(Canvas)shell.FindName("Overlay");
        int existing=overlay.Children.Count;
        var panel=shell.AttachProbe();
        var layer=shell.ProbeLayer!;
        var tree=(ListBox)shell.FindName("SceneTree");
        string Token()=>tools.Status().Revision;
        static void Click(ButtonBase button)
        {
            Require(button.IsEnabled,"Expected an enabled action "+button.Name);
            button.RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
        }
        static void Layout(FrameworkElement view,int w,int h)
        {
            view.Measure(new Size(w,h));
            view.Arrange(new Rect(0,0,w,h));
            view.UpdateLayout();
        }
        void Record(FrameworkElement view,string name,int w=530,int h=738)
        {
            Layout(view,w,h);
            var pixels=new RenderTargetBitmap(w,h,96,96,PixelFormats.Pbgra32);
            pixels.Render(view);
            if (view==panel) Require(panel.Scroll.ScrollableHeight==0,"Clipped footer at "+h);
            var encoder=new PngBitmapEncoder();
            encoder.Frames.Add(BitmapFrame.Create(pixels));
            using var file=File.Open(Path.Combine(output,name+".png"),FileMode.CreateNew);
            encoder.Save(file);
        }
        Layout(shell,1660,982);
        Layout(panel,530,738);
        static ScrollViewer? FindScroll(DependencyObject root)
        {
            if (root is ScrollViewer scroll) return scroll;
            for (int i=0;i<VisualTreeHelper.GetChildrenCount(root);i++)
                if (FindScroll(VisualTreeHelper.GetChild(root,i)) is { } result) return result;
            return null;
        }
        async Task Present()
        {
            shell.RefreshScene(false);
            while (!shell.ImageReady || shell.CurrentFrame.Stamp!=project.State.Revision ||
                   project.State.Playing && !panel.Center.IsEnabled)
                await Task.Delay(6,timeout.Token);
            Layout(shell,1660,982);
            Layout(panel,530,738);
        }
        byte[] Frame()
        {
            var image=(BitmapSource)((System.Windows.Controls.Image)shell.FindName("Screen")).Source;
            int stride=checked(image.PixelWidth*4);
            var contents=new byte[checked(stride*image.PixelHeight)];
            image.CopyPixels(contents,stride,0);
            return contents;
        }
        void Reset()
        {
            Require(!layer.VisibleMark && panel.Mark==null && panel.Highlight==null && !panel.Next.IsEnabled &&
                !panel.Inspect.IsEnabled && panel.Hits.Items.Count==0 && !panel.GoPeak.IsEnabled &&
                !panel.GoLanding.IsEnabled && panel.Moments.Visibility==Visibility.Collapsed,"Stale result stayed visible");
        }
        void Hit(ulong id,int count)
        {
            Require(panel.Highlight?.Id==id && panel.Hits.Items.Count==count && layer.VisibleMark &&
                panel.Inspect.IsEnabled && panel.Next.IsEnabled,
                $"Expected #{id} in {count} hits, observed {panel.Highlight?.Id} in {panel.Hits.Items.Count}. "+panel.Notice.Text);
        }
        void Invalid(TextBox field,string text)
        {
            var value=field.Text;
            var previous=project.State;
            field.Text=text;
            Click(panel.Submit);
            Reset();
            Require(previous==project.State && panel.Summary.Text=="Check settings","Bad input escaped the probe");
            field.Text=value;
        }
        async Task PreviewPath(ulong edit)
        {
            tools.Step(Token(),193,1);
            await Present();
            var before=project.State;
            var digest=project.WorldDigest(before.Revision);
            var picture=Frame();
            Require(project.TryReadBody(before.Revision,1,out var hero) &&
                hero.Position.X is >=5.76f and <5.8f,"Missing the first platform");
            Click(panel.PathMode);
            Click(panel.Above);
            Click(panel.UseSpeed);
            var loaded=panel.ReadRequest();
            Require(loaded.Ignore==1 && loaded.Shape==Collider.Capsule(.26f,.32f) &&
                loaded.Origin==hero.Position && loaded.Path?.Velocity==hero.LinearVelocity,
                "The probe did not pick up a kinematic capsule");
            panel.Gravity.Text="-18";
            panel.SpeedX.Text="3.8"; panel.SpeedY.Text="6.25"; panel.SpeedZ.Text="0";
            panel.Mask.Text="1"; panel.PathLength.Text="96";
            panel.Slope.Text="44"; panel.Climb.Text=panel.DropLimit.Text="0.28";
            Invalid(panel.Slope,"90");
            Invalid(panel.Climb,"-1");
            Invalid(panel.DropLimit,"11");
            Invalid(panel.Gravity,"NaN");
            Invalid(panel.SpeedX,"1001");
            Invalid(panel.SizeX,"0.01");
            Invalid(panel.PathLength,"241");
            Click(panel.Submit);
            var plan=panel.Mark?.Path ?? throw new InvalidOperationException("No path. "+panel.Notice.Text);
            var trace=plan.Trace;
            Require(trace is { Steps:96,PeakStep:>=41 and <=43,LandingStep:>=82 and <=87 } &&
                panel.Hits.Items.Count==96 && panel.Hits.SelectedIndex==trace.LandingStep-1 &&
                panel.Highlight is { Id:>0 } && panel.Inspect.IsEnabled && layer.VisibleMark,
                "Path did not select the landing");
            async Task Visible(int step)
            {
                Layout(panel,530,738);
                await System.Windows.Threading.Dispatcher.Yield(System.Windows.Threading.DispatcherPriority.ContextIdle);
                Layout(panel,530,738);
                if (panel.Hits.ItemContainerGenerator.ContainerFromIndex(step-1) is not ListBoxItem row)
                    throw new InvalidOperationException("Preview row missing at "+step);
                var top=row.TranslatePoint(new Point(),panel.Hits).Y;
                Require(row.IsSelected && top>=-.5 && top+row.ActualHeight<=panel.Hits.ActualHeight+.5,
                    $"Selected step {step} outside the preview at {top}..{top+row.ActualHeight} of {panel.Hits.ActualHeight}");
            }
            Require(panel.Moments.Visibility==Visibility.Visible && panel.GoPeak.IsEnabled &&
                panel.GoLanding.IsEnabled,"Missing preview navigation");
            await Visible(trace.LandingStep);
            Record(panel,"Landing");
            Record(shell,"Jump",1660,982);
            Click(panel.GoPeak);
            await Visible(trace.PeakStep);
            Require(!panel.Inspect.IsEnabled && panel.Highlight==null && panel.Mark?.Step==trace.PeakStep &&
                layer.VisibleMark,"Peak should be above the ground");
            Record(panel,"Peak",471,738);
            Record(shell,"Arc",1660,982);
            Click(panel.GoLanding);
            await Visible(trace.LandingStep);
            Require(before==project.State && digest==project.WorldDigest(before.Revision) &&
                picture.SequenceEqual(Frame()),"Read-only preview changed the game or image");
            Click(panel.Overlap);
            Reset();
            Require(panel.ReadRequest().Path?.Velocity==Vector3.Zero,"Zero speed did not clear the velocity");
            Click(panel.Submit);
            Require(!panel.GoPeak.IsEnabled && !panel.GoLanding.IsEnabled &&
                panel.Mark?.Step==96,"Resting path allowed navigation to missing steps");
            panel.UseVelocity(loaded.Path!.Value.Velocity);
            panel.SpeedX.Text="3.8";
            panel.SpeedY.Text="6.25";
            Click(panel.Submit);
            tools.Step(Token(),1,1,taps:["Jump"]);
            Click(panel.Next);
            Reset();
            Require(project.State.Revision.Tick==194,"Stale path request stepped twice");
            for (int i=0;i<plan.Samples.Length;++i)
            {
                if (i!=0) tools.Step(Token(),1,1);
                var state=ReadCourier(project);
                Require(Vector3.Distance(plan.Samples[i].Position,state.Position)<.0005f &&
                    state.Grounded==plan.Samples[i].Grounded,"Unexpected position under playback at step "+(i+1));
            }
            await Present();
            Reset();
            Click(panel.Above);
            Click(panel.Submit);
            Click(panel.Next);
            Require(project.State.Revision.Tick==290 && panel.Mark?.Path!=null && !layer.VisibleMark,
                "Old viewport displayed an advanced path");
            await Present();
            Require(layer.VisibleMark && panel.Revision==project.State.Revision,"Fresh path not shown");
            Click(panel.Sphere);
            Reset();
            Require(!panel.FollowingPath && panel.MoveY.Text=="-6","Path replaced travel settings");
            tools.Stop(Token());
            await Present();
            Reset();
            Require(project.WorldDigest(project.State.Revision)==edit,"Trajectory escaped play");
            shell.DetachProbe();
            Require(overlay.Children.Count==existing && shell.ProbeLayer==null,"Path overlay leaked");
            Console.Error.WriteLine($"Highline preview matched 96 positions, peak {trace.PeakStep}, landing {trace.LandingStep}");
        }
        Exception? error=null;
        shell.Failed+=e=>{ error=e; app.Shutdown(1); };
        app.Startup+=async (_,_) =>
        {
            try
            {
                await Present();
                var edit=project.WorldDigest(project.State.Revision);
                Reset();
                Require(!panel.Submit.IsEnabled && overlay.Children.Count==existing+1,"Unexpected edit state");
                tools.Play(Token());
                if (pathMode) { await PreviewPath(edit); return; }
                tools.Step(Token(),180);
                await Present();
                var picture=Frame();
                var before=project.State;
                var digest=project.WorldDigest(before.Revision);
                Require(project.TryReadBody(before.Revision,1,out var live),"Missing the Relay marble");
                Click(panel.Above);
                Click(panel.Submit);
                Hit(1,2);
                var contact=panel.Highlight!.Value;
                Require(Math.Abs(contact.Fraction*3-1.145f)<.0001f &&
                    Vector3.Distance(contact.Point,live.Position+new Vector3(0,.23f,0))<.0001f &&
                    contact.Normal.Y>.9999f,"Incorrect swept sphere");
                Record(panel,"Marble");
                Record(shell,"Viewport",1660,982);
                panel.Hits.SelectedIndex=1;
                Hit(8,2);
                Click(panel.Inspect);
                Require(tree.SelectedItem is TreeRow { Id:8 },"Hit did not select the deck");
                Click(panel.Ray);
                Reset();
                Click(panel.Submit);
                Hit(1,1);
                Record(panel,"Ray",471,633);
                Require(Math.Abs(panel.Highlight!.Value.Fraction*3-1.27f)<.0001f,"Wrong nearest ray");
                panel.Ignore.Text="1";
                Reset();
                Click(panel.Submit);
                Hit(8,1);
                panel.Mask.Text="1";
                Click(panel.Submit);
                Require(panel.Hits.Items.Count==0 && panel.Mark.HasValue && !panel.Inspect.IsEnabled,"Ignored ID hit");
                panel.Ignore.Text="0";
                Click(panel.Box);
                panel.TurnY.Text="53";
                Click(panel.Submit);
                Hit(1,1);
                Require(Math.Abs(panel.ReadRequest().Rotation.Y-.4461978f)<.001f,"Unexpected yaw convention");
                Click(panel.Capsule);
                panel.TurnZ.Text="-37";
                Click(panel.Submit);
                Hit(1,1);
                Invalid(panel.TurnZ,"NaN");
                Invalid(panel.MoveZ,"Infinity");
                Invalid(panel.Mask,"256");
                Invalid(panel.Ignore,"-1");
                Invalid(panel.Ignore,"18446744073709551616");
                Invalid(panel.StartX,"0,5");
                Invalid(panel.StartZ,"-100001");
                Invalid(panel.SizeX,".001");
                Invalid(panel.SizeY,"1e40");
                var triggerLayer=(ToggleButton)panel.Layers.Children[2];
                Require(triggerLayer.IsChecked==false && ((ToggleButton)panel.Layers.Children[0]).IsChecked==true,
                    "Layer buttons did not follow typed mask");
                triggerLayer.IsChecked=true;
                Click(triggerLayer);
                Require(panel.Mask.Text=="5","Layer toggle lost an existing bit");
                var solidLayer=(ToggleButton)panel.Layers.Children[0];
                solidLayer.IsChecked=false;
                Click(solidLayer);
                Require(panel.Mask.Text=="4","Removing solid layer lost trigger layer");
                panel.Place(new(-2.5f,.41f,1.3f),-Vector3.UnitY);
                Click(panel.Overlap);
                Click(panel.Submit);
                Require(panel.Mark.HasValue && panel.Hits.Items.Count==0,"Unexpected default trigger hit");
                panel.Sensors.IsChecked=true;
                Reset();
                Click(panel.Submit);
                Hit(66,1);
                Require(panel.Highlight is { Sensor:true,Depth:>0,Fraction:0 } && panel.ValueLabel.Text=="DEPTH",
                    "Expected the first Relay trigger");
                Record(panel,"Overlap",471,675);
                Click(panel.Sphere);
                panel.Place(Vector3.Zero,Vector3.Zero);
                panel.Mask.Text="255";
                panel.SizeX.Text="6";
                Click(panel.Submit);
                Require(panel.Hits.Items.Count==14,"Large overlap missed course objects");
                Layout(panel,471,644);
                var scroll=FindScroll(panel.Hits) ?? throw new InvalidOperationException("Missing results scroll");
                scroll.ScrollToEnd();
                Layout(panel,471,644);
                panel.Hits.SelectedIndex=13;
                await panel.Dispatcher.InvokeAsync(()=>{},System.Windows.Threading.DispatcherPriority.ContextIdle);
                Record(panel,"Many",471,644);
                var target=panel.Hits.ItemContainerGenerator.ContainerFromIndex(13) as ListBoxItem;
                Require(target!=null && target.TranslatePoint(new Point(),panel.Hits).Y<panel.Hits.ActualHeight &&
                    target.TranslatePoint(new Point(),panel.Hits).Y>=0,"Last row is outside the result area");
                Require(panel.Highlight.HasValue && panel.Inspect.IsEnabled,"Last row lost its selection");
                Click(panel.Submit);
                Layout(panel,471,644);
                await panel.Dispatcher.InvokeAsync(()=>{},System.Windows.Threading.DispatcherPriority.ContextIdle);
                Layout(panel,471,644);
                Require(scroll.VerticalOffset==0 && panel.Hits.SelectedIndex==0,"First result is outside the result area");
                Click(panel.Ray);
                Click(panel.Submit);
                Reset();
                Require(panel.Notice.Text.Contains("nonzero"),"An empty ray was accepted");
                Click(panel.Center);
                var q=panel.ReadRequest();
                var camera=shell.CurrentFrame.Camera;
                Require(q.Origin==camera.Eye && q.Travel==(camera.Target-camera.Eye)*2,"Displayed camera drift");
                Click(panel.AllLayers);
                Require(panel.Mask.Text=="255" && panel.Layers.Children.Cast<ToggleButton>().All(b=>b.IsChecked==true),
                    "Selecting all layers failed");
                Click(panel.Submit);
                Require(picture.SequenceEqual(Frame()),"Probe changed the Vulkan frame");
                File.WriteAllBytes(Path.Combine(output,"Session.sha256"),System.Text.Encoding.ASCII.GetBytes(
                    Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(picture))+"\n"));
                Require(before==project.State && project.WorldDigest(before.Revision)==digest,
                    "The read-only probe changed the world");
                panel.Place(live.Position+1.5f*Vector3.UnitY,-3*Vector3.UnitY);
                Click(panel.Submit);
                Hit(101,1);
                Require(panel.Highlight is { Sensor:true } && ((Button)shell.FindName("ProbeButton")).IsEnabled,
                    "Expected the final sensor above the marble and a play-mode shortcut");
                panel.Sensors.IsChecked=false;
                Reset();
                Click(panel.Submit);
                Hit(1,1);
                Click(panel.Next);
                Require(!layer.VisibleMark && panel.Mark.HasValue && project.State.Revision.Tick==181,
                    "Old picture displayed a new contact");
                await Present();
                Hit(1,1);
                // Simulate an agent winning the revision race in the same dispatcher turn.
                tools.Step(Token(),3);
                Click(panel.Next);
                Reset();
                Require(project.State.Revision.Tick==184,"Stale probe advanced an extra tick");
                await Present();
                Click(panel.Submit);
                Hit(1,1);
                tools.Step(Token());
                Click(panel.Inspect);
                Reset();
                Require(tree.SelectedItem is TreeRow { Id:8 },"Stale inspect changed selection");
                await Present();
                Click(panel.Submit);
                Hit(1,1);
                tools.Stop(Token());
                await Present();
                Reset();
                Require(!panel.Submit.IsEnabled && project.WorldDigest(project.State.Revision)==edit,
                    "Probe state escaped play");
                shell.DetachProbe();
                Require(overlay.Children.Count==existing && shell.ProbeLayer==null,"Probe overlay leaked");
            }
            catch (Exception issue) { error=issue; }
            finally { app.Shutdown(); }
        };
        app.Run();
        if (error!=null) throw error;
        shell.Dispose();
        Require(Host.cosmic_view_errors()==0,"Vulkan errors during probe playback");
        if (!pathMode) Console.Error.WriteLine("Relay pause, four probe types, overlap, sensors, masks, camera, contact selection, step, stale input and stop passed");
    }
}

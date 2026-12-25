using System.Diagnostics;
using System.Numerics;
using System.Security.Cryptography;
using System.Text.Json;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.Input.Raw;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools.Packages;
using Permission=Cosmic.Tools.Packages.Permission;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int WorkspaceTest(string repo,string output,string pass)
    {
        if (pass is not ("design" or "copy" or "restart" or "recover" or "recheck")) throw new ArgumentException("Pass name.");
        string first=Path.Combine(output,"One","Meridian"),second=Path.Combine(output,"Two","Meridian");
        bool other=pass is "copy" or "recheck";
        string game=other ? second : first;
        string folder=Path.Combine(output,pass);
        string info=Path.Combine(output,"Fixture.json");
        if (pass=="design")
        {
            if (Path.Exists(output)) throw new IOException("Use a new check folder.");
            Directory.CreateDirectory(output);
            NewMeridian(repo,Path.GetDirectoryName(first)!);
            NewMeridian(repo,Path.GetDirectoryName(second)!);
            File.Copy(Path.Combine(first,"Game.cosmicproject"),Path.Combine(second,"Game.cosmicproject"),true);
            File.Copy(Path.Combine(repo,"Templates","Editor","Composition.cs"),Path.Combine(first,"Editor","Composition.cs"));
            File.WriteAllText(info,first);
        }
        else Require(File.ReadAllText(info)==first,"Unknown workspace test.");
        if (pass=="recover" && !Path.Exists(folder))
        {
            string path=Path.GetFullPath(File.ReadAllText(Path.Combine(output,"RestorePath")));
            var root=Path.Combine(output,"Profile","Workspaces")+Path.DirectorySeparatorChar;
            Require(path.StartsWith(root,StringComparison.OrdinalIgnoreCase) && Path.GetFileName(path)=="Workspace.json",
                "Only interrupt a disposable profile.");
            File.Copy(path,Path.Combine(output,"Before-interruption.json"));
            File.Copy(Path.Combine(output,"RestoreState"),path+".previous",true);
            File.WriteAllText(path,"{\"version\":1,");
        }
        string Fingerprint()
        {
            using var hash=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
            foreach (var path in Directory.EnumerateFiles(game,"*",SearchOption.AllDirectories)
                .Where(path=>Path.GetRelativePath(game,path).Split(Path.DirectorySeparatorChar)[0] is "Assets" or "Scripts" or "Scenes"
                    or "API" or "Game.csproj" or "Game.cosmicproject").Order())
                hash.AppendData(File.ReadAllBytes(path));
            return Convert.ToHexString(hash.GetHashAndReset());
        }
        var original=Fingerprint();
        var args=new List<string>{"--project",game,"--trust-project","--raster","--cache",Path.Combine(repo,"out","Phase3","Cache"),
            "--check",folder,"--profile",Path.Combine(output,"Profile")};
        if (!other) args.Add("--trust-editor-code");
        return Program.Launch(args.ToArray(),async host=>
        {
            try
            {
                var s=host.Session;
                var dock=host.Dock;
                var layouts=host.Workspaces;
                var profiles=host.Actions;
                var surface="Project/org.studio.surface/workshop.surface";
                var token=s.Token;
                const PackageScope scope=PackageScope.Project;
                const string id="org.studio.surface";
                var manager=host.Packages;
                var store=manager.Store(scope);
                var play=host.Play.TranslatePoint(default,host);
                void Save(string name,object value)=>File.WriteAllText(Path.Combine(folder,name+".json"),JsonSerializer.Serialize(value,Json));
                void Shot(string name)=>StudioWindow.Capture(host.Shell,Path.Combine(folder,name+".png"));
                if (pass=="design")
                {
                    var template=new LayoutFile(1,"Surfaces",SavedLayout.Default);
                    var tree=PackageTree.Create(new(1,id,"1.0.0","Surface Inspector","MIT",new()),
                        new Dictionary<string,byte[]>
                        {
                            ["Editor/Surface.cs"]=File.ReadAllBytes(Path.Combine(repo,"Templates","Editor","InspectorLayout.cs")),
                            ["Layouts/Surface.layout.json"]=JsonSerializer.SerializeToUtf8Bytes(template,StudioProfile.Json)
                        });
                    tree.Materialize(Path.Combine(output,id));
                    var plan=await manager.Preview(scope,new("add",id,"*",new(SourceKind.Folder,Path.Combine(output,id))),false,token);
                    await manager.Apply(plan.Token,token);
                    Require(layouts.NamesAvailable.Contains("Surfaces · surface") && layouts.Active=="General","Template changed working state.");
                    await manager.Decide(scope,store.ReviewExecution(id),Permission.Editor,token);
                    s.Select(13);
                    var secondPane=layouts.Add("inspector","inspector",surface);
                    var inspector=(InspectorPane)secondPane.Owner!;
                    inspector.Lock();
                    await Flush();
                    Require(inspector.Actual==surface && inspector.Root.GetVisualDescendants().OfType<TextBlock>()
                        .Any(t=>t.Text=="Surface Inspector"),"No alternative Inspector.");
                    var field=new Property(PropertyKind.Position,0);
                    ((TextBox)inspector.Fields[field]).Text=".767";
                    host.Inspector.ChooseProvider("builtin");
                    s.Select(8);
                    host.Inspector.Lock();
                    Require(inspector.Target==13 && host.Inspector.Target==8,"Locks leaked.");
                    inspector.ChooseProvider("builtin");
                    inspector.ChooseProvider(surface);
                    Require(((TextBox)inspector.Fields[field]).Text==".767","Provider switch lost a draft.");
                    await Flush();
                    Shot("Inspectors");
                    await DragTabs(host,folder);
                    var commandReport=await TestActions(host,game,folder);
                    layouts.SaveAs("Personal");
                    layouts.SaveAs("World building",rename:true);
                    Require(!layouts.Modified,"False modified state.");
                    var group=dock.Find("game")!;
                    dock.Move(group.Tabs.ToArray(),null,"float");
                    dock.Dock("console","game","bottom");
                    dock.Dock("scene","project","top");
                    if (host.Screens.All.Count>1) dock.ToDisplay("game",host.Screens.All.OrderBy(screen=>screen.Scaling).First());
                    dock.Maximize("game");
                    await Flush();
                    dock.Maximize("game");
                    await Flush();
                    Require(dock.Windows.Count()==1 && dock.Find("game")!=dock.Find("console"),"Floating split.");
                    layouts.Flush();
                    Require(layouts.Modified,"Missing modified state.");
                    layouts.Update();
                    dock.Show("console");
                    layouts.Flush();
                    Require(!layouts.Modified,"Tab selection changed preset identity.");
                    host.Invoke("layout.lock");
                    var shape=layouts.Capture().Shape();
                    dock.Float("hierarchy");
                    Require(shape==layouts.Capture().Shape() && dock.Locked,"Layout lock.");
                    host.Invoke("play");
                    await Until(()=>s.Project.State.Revision.Tick>5,"Play did not advance.");
                    var tick=s.Project.State.Revision;
                    layouts.Switch("Programming");
                    await Flush();
                    layouts.Switch("World building");
                    await Flush();
                    Require(s.State.Playing && s.State.Revision.Generation==tick.Generation && s.Project.State.Revision.Tick>tick.Tick &&
                        dock.Locked && host.Play.TranslatePoint(default,host)==play,"Switch changed Play or lost lock.");
                    host.Invoke("play");
                    Require(s.Edits.Pending==1 && ((TextBox)inspector.Fields[field]).Text==".767","Workspace lost draft.");
                    host.Invoke("layout.lock");
                    dock.Dock("project","hierarchy");
                    layouts.Revert();
                    Require(dock.Find("project")!=dock.Find("hierarchy"),"Revert failed.");
                    layouts.UndoLayout();
                    Require(dock.Find("project")==dock.Find("hierarchy") && s.Edits.Pending==1,"Layout undo failed.");
                    layouts.Revert();
                    inspector.Restore(new(surface,[13],LockScope:s.InspectorScope));
                    host.Inspector.Restore(new("builtin",[8],LockScope:s.InspectorScope));
                    var export=Path.Combine(folder,"Workspace.layout.json");
                    layouts.Export(export);
                    var portable=File.ReadAllText(export);
                    Require(!portable.Contains(output) && !portable.Contains(s.InspectorScope) &&
                        !portable.Contains("security",StringComparison.OrdinalIgnoreCase) &&
                        WorkspaceService.Inspect(export).Preset.Dock.Floating.All(x=>x.X==null && x.Y==null && x.Display==null),
                        "Private information escaped.");
                    var times=new List<double>();
                    for (int i=0;i<14;i++)
                    {
                        var start=Stopwatch.GetTimestamp();
                        layouts.Switch(i%2==0 ? "Level Design" : "World building");
                        host.UpdateLayout();
                        if (i>=2) times.Add(Stopwatch.GetElapsedTime(start).TotalMilliseconds);
                        await Flush();
                    }
                    times.Sort();
                    await TestActivity(host,inspector,folder);
                    dock.Show("scene");
                    layouts.Flush();
                    await Flush();
                    Shot("Workspace");
                    var floating=dock.Windows.Single();
                    StudioWindow.Capture((Control)floating.Content!,Path.Combine(folder,"Floating.png"));
                    Require(host.Play.TranslatePoint(default,host)==play && s.Edits.Pending==1,"Layout changed Play or drafts.");
                    Save("Workspace",new{s.Profile.Key,s.Game!.Id,commandReport,layouts.Active,layouts.Modified,layouts.Writes,
                        switchMs=times,median=times[times.Count/2],worst=times[^1],floating.RenderScaling,inspector.Actual});
                }
                else if (pass=="copy")
                {
                    Require(layouts.Active=="General" && !profiles.Items.Menus.Any() &&
                        layouts.OtherCopies().Count()==1,"Checkout inherited personal state.");
                    var imported=WorkspaceService.ReadCopy(layouts.OtherCopies().Single().File);
                    Require(imported.Panels.Values.Any(p=>p.Provider==surface),"Provider missing in explicit reuse.");
                    layouts.SaveAs("Second checkout",imported);
                    dock.BringBack();
                    host.Inspector.ChooseProvider("builtin");
                    host.Inspector.Restore(new("builtin",[6],LockScope:s.InspectorScope));
                    dock.Close("inspector.2");
                    layouts.Flush();
                    Require(!host.Extensions.Tools.Any() && !store.Exists,"Implicit trust.");
                }
                else if (pass=="restart")
                {
                    Require(layouts.Active=="World building" && host.Inspector.Locked && host.Inspector.Target==8 &&
                        profiles.Items.Menus.ContainsKey("Level tools") && dock.Windows.Count()==1,"Workspace did not restart.");
                    var pane=(InspectorPane)dock.Panels.Single(p=>p.Id=="inspector.2").Owner!;
                    Require(pane.Target==13 && pane.Actual==surface,"Personal provider or lock not recovered.");
                    await manager.Decide(scope,store.ReviewExecution(id),Permission.None,token);
                    Require(pane.Actual=="builtin" && pane.Requested==surface,"No provider fallback.");
                    dock.Show("scene");
                    layouts.Flush();
                    var path=Path.Combine(s.Profile.Workspace,"Workspace.json");
                    var working=StudioProfile.Read<WorkingSet>(path)!;
                    var group=working.Copies[layouts.Active].Dock.Floating.Single();
                    group.X=70000;group.Y=60000;group.Display="Unavailable monitor";
                    File.WriteAllText(Path.Combine(output,"RestorePath"),path);
                    File.WriteAllText(Path.Combine(output,"RestoreState"),JsonSerializer.Serialize(working,StudioProfile.Json));
                }
                else if (pass=="recover")
                {
                    var inspector=(InspectorPane)dock.Panels.Single(p=>p.Id=="inspector.2").Owner!;
                    Require(layouts.Recovered && dock.OffersDisplayRestore && inspector.Actual=="builtin" && inspector.Requested==surface &&
                        host.Screens.All.Any(m=>m.WorkingArea.Contains(dock.Windows.Single().Position)),"Profile recovery failed.");
                    Shot("Missing");
                    await manager.Decide(scope,store.ReviewExecution(id),Permission.Editor,token);
                    Require(inspector.Actual==surface && inspector.Target==13,"Did not repair the missing provider.");
                    Shot("Repaired");
                    dock.BringBack();
                    layouts.Flush();
                }
                else Require(layouts.Active=="Second checkout" && host.Inspector.Target==6 && !dock.Windows.Any() &&
                    !profiles.Items.Menus.Any() && !host.Extensions.Tools.Any(),"Other checkout changed.");
                Require(original==Fingerprint(),"Opening Studio modified shared game files.");
                Save("Result",new{pass,s.Profile.Key,s.Game!.Id,original,layouts.Recovered,layouts.Active,layouts.Modified,
                    provider=host.Inspector.Actual,locked=host.Inspector.Target,screens=host.Screens.ScreenCount});
            }
            catch (Exception e) {File.WriteAllText(Path.Combine(folder,"Failed.txt"),e.ToString());throw;}
        });
    }

    private static async Task DragTabs(StudioWindow host,string output)
    {
        var before=host.Workspaces.Capture();
        var dock=host.Dock;
        var tab=host.Shell.GetVisualDescendants().OfType<Button>().Single(b=>b.Tag as string=="console");
        var point=tab.TranslatePoint(new Point(18,16),host)!.Value;
        var center=host.Scene.Area.TranslatePoint(new Point(host.Scene.Area.Bounds.Width/2,
            host.Scene.Area.Bounds.Height/2),host)!.Value;
        var pointer=new Pointer(490,PointerType.Mouse,true);
        var held=new PointerPointProperties(RawInputModifiers.LeftMouseButton,PointerUpdateKind.LeftButtonPressed);
        var released=new PointerPointProperties(RawInputModifiers.None,PointerUpdateKind.LeftButtonReleased);
        void Begin()
        {
            tab.RaiseEvent(new PointerPressedEventArgs(tab,pointer,host,point,0,held,KeyModifiers.Control,1));
            tab.RaiseEvent(new PointerEventArgs(InputElement.PointerMovedEvent,tab,pointer,host,center,8,held,KeyModifiers.Control));
            Require(dock.Dragging,"Tab did not enter drag.");
        }
        Begin();
        await Flush();
        StudioWindow.Capture(host.Shell,Path.Combine(output,"Drag.png"));
        KeyPress(tab,Key.Escape);
        Require(!dock.Dragging && host.Workspaces.Capture().Shape()==before.Shape(),"Escape moved tabs.");
        Begin();
        tab.RaiseEvent(new PointerReleasedEventArgs(tab,pointer,host,center,14,released,KeyModifiers.Control,MouseButton.Left));
        await Flush();
        Require(dock.Find("console")==dock.Find("scene") && dock.Find("project")==dock.Find("scene"),"Group did not follow drag.");
        host.Workspaces.Apply(before);
        await Flush();
    }
}

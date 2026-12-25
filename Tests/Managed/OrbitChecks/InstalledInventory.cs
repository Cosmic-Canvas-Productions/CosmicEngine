using System.Numerics;
using System.Security.Cryptography;
using System.Text.Json;
using Avalonia.Controls;
using Avalonia.Interactivity;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools;
using Cosmic.Tools.Packages;
using Permission=Cosmic.Tools.Packages.Permission;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Use only kit files in this trial. The suite also exercises editor source
    // folders separately. Here activation must come from the package review.
    private static int InstalledInventory(string output,bool create)
    {
        string example=Path.Combine(GameWorkspace.RuntimeRoot,"examples","Templates");
        string game=Path.Combine(output,"Museum");
        string evidence=Path.Combine(output,create ? "Create" : "Reopen");
        string profile=Path.Combine(output,"Profile");
        string source=Path.Combine(output,"Inventory package");
        const string inventory="museum.inventory",coordinates="cosmic.selection.coordinates";
        const string package="org.museum.inventory",bundled="com.cosmic.selection";
        string Sample(string name)=>Path.Combine(example,name);
        string Hash(string path)=>Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(path)));
        var kit=EngineInstallation.ReadKit(GameWorkspace.RuntimeRoot).ContentId;
        if (create)
        {
            if (Path.Exists(output)) throw new IOException("Use a new installed Inventory test folder.");
            Directory.CreateDirectory(output);
            GameWorkspace.NewStudioProject(game,"Museum",chartDensity:0);
            PackageTree.Create(new(1,package,"1.0.0","Museum inventory","Private",new()),
                new Dictionary<string,byte[]>{{"Editor/InventoryTool.cs",File.ReadAllBytes(Sample("Editor/InventoryTool.cs"))}})
                .Materialize(source);
        }
        Require(!Path.Exists(evidence) && ProjectHealth.Read(game,profile).Pin==kit,"Expected fresh evidence and a matching engine pin.");
        return Program.Launch(["--project",game,"--trust-project","--raster","--cache",Path.Combine(output,"Cache"),
            "--check",evidence,"--profile",profile,"--no-user-packages","--validation"],async host=>
        {
            string At(string name)=>Path.Combine(evidence,name);
            var s=host.Session;
            var world=s.Project;
            var manager=host.Packages;
            var token=s.Token;
            string Revision()=>s.Tools.Status().Revision;
            string[] Tools()=>host.Extensions.Tools.Select(x=>x.Id).Order().ToArray();
            async Task Install(PackageScope scope,string id,Source location,string tool)
            {
                var store=manager.Store(scope);
                var plan=await manager.Preview(scope,new("add",id,"*",location),false,token);
                await manager.Apply(plan.Token,token);
                Require(!Tools().Contains(tool),"Installing a package without a grant activated "+tool);
                await manager.Decide(scope,store.ReviewExecution(id),Permission.Editor,token);
                Require(Tools().Contains(tool),"Package did not load "+tool+" "+host.Extensions.Diagnostics);
            }
            async Task<Control> Open(string id)
            {
                string panel=ExtensionService.PanelId(id);
                host.Invoke(panel);
                await Flush();
                return host.Dock.Panels.Single(row=>row.Id==panel).Content;
            }
            try
            {
                if (create)
                {
                    Require(!Tools().Any() && world.State.Count==0,"Expected a clean project without tools.");
                    host.Scene.SetCamera(new(new(2.4f,1.3f,4.2f),new(.6f,.2f,0),Vector3.UnitY,.84f));
                    host.Invoke("scene.camera");
                    host.Invoke("scene.light");
                    s.Tools.CreateBatch(Revision(),[new("Orb",Local:EditService.Matrix(Matrix4x4.CreateTranslation(1,2,3)),
                        Components:new(new("3",["3"]),null,null))]);
                    s.Refresh();
                    host.Dock.Show("designer");
                    var pane=host.Designer;
                    pane.Create("Inventory",File.ReadAllText(Sample("Inventory.cui")));
                    await pane.Action(1,"Equip",["Key.Space","Pad.South"],Revision());
                    await pane.Publish(true);
                    File.Copy(Sample("Inventory/Shop.cs"),Path.Combine(game,"Scripts","Shop.cs"));
                    await s.Compile();
                    Require(s.Game!.Last?.Succeeded==true,s.CompilerOutput ?? "Shop build failed.");
                    s.Select(1);
                    await pane.Attach(true);
                    await s.Save();
                    await Install(PackageScope.Project,package,new(SourceKind.Folder,source),inventory);
                    await Install(PackageScope.Engine,bundled,new(SourceKind.Kit),coordinates);
                }
                Require(Tools().SequenceEqual([coordinates,inventory]),"Missing project or bundled tool. "+host.Extensions.Diagnostics);
                var start=ProjectProof(game,true);
                s.Select(3);
                var inspector=await Open(coordinates);
                var center=inspector.GetVisualDescendants().OfType<Button>().Single(b=>b.Content as string=="Center in parent");
                Vector3 original=world.Find(3).Local.Translation;
                Require(original!=Vector3.Zero,"Missing off-center object.");
                PressButton(center);
                await Until(()=>world.Find(3).Local.Translation==Vector3.Zero,"The bundled tool failed to center the selection.");
                host.Invoke("undo");
                Require(world.Find(3).Local.Translation==original,"Bundled tool edit did not undo.");
                var control=await Open(inventory);
                var cards=control.GetVisualDescendants().OfType<ComponentPanel>().Single(x=>x.Component.Count==20);
                var messages=new List<string>();
                s.Feedback+=(m,_)=>messages.Add(m);
                foreach (string key in new[]{"sun.equip","moon.equip"})
                {
                    var button=(Button)cards.Children[cards.Component.Index(key)];
                    button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                    await Until(()=>messages.Contains("Selected "+key+" · Action 1"),"Wrong packaged item selected "+key,8);
                }
                StudioWindow.Capture(host.Shell,At("Tools.png"));
                host.Dock.Show("game");
                var purchases=new List<object>();
                foreach (string key in new[]{"moon.equip","sun.equip"})
                {
                    s.Debugger.Begin(continuous:false);
                    s.Refresh();
                    var rows=new UiElement[128];
                    world.ReadUIElements(world.State.Revision,1280,720,0,rows);
                    int sun=Array.FindIndex(rows,x=>x.Text=="Sunstone");
                    int moon=Array.FindIndex(rows,x=>x.Text=="Moonstone");
                    Require(sun>=0 && moon>=0,"Play inherited a prior purchase.");
                    var button=rows.Single(x=>x.Element==key);
                    var x=button.Area.X+6;
                    var y=button.Area.Y+6;
                    var tap=s.Tools.GameInterface(Revision(),x:x,y:y);
                    Require(tap.Control?.Element==key && tap.Click!=null,"Missing click target "+key);
                    s.Tools.Step(Revision(),4,click:tap.Click);
                    world.ReadUIElements(world.State.Revision,1280,720,0,rows);
                    var solar=rows[sun].Text;
                    var lunar=rows[moon].Text;
                    Require(key=="sun.equip" ? solar=="Purchased" && lunar=="Moonstone" :
                        solar=="Sunstone" && lunar=="Purchased","The wrong card changed for "+key);
                    var hud=world.ReadUI(world.State.Revision)!.Value.Hash.ToString("x16");
                    purchases.Add(new{key,x,y,solar,lunar,hud});
                    s.PlayStop();
                }
                Require(ProjectProof(game,true)==start,"Tool use or Play changed saved content.");
                if (!create)
                {
                    string path=Path.Combine(output,"Standalone");
                    await host.ExportTo(path,token);
                    var files=Directory.EnumerateFiles(path,"*",SearchOption.AllDirectories)
                        .Select(p=>Path.GetRelativePath(path,p)).ToArray();
                    Require(File.Exists(Path.Combine(path,"Play.exe")) && files.All(p=>!p.Contains("Avalonia") &&
                        !p.Contains("Editor") && !p.Contains("Studio") && !p.Contains("selection") &&
                        !p.Contains("InventoryTool") && !p.EndsWith(".cs")),"Editor code in exported game.");
                    var store=manager.Store(PackageScope.Project);
                    await manager.Decide(PackageScope.Project,store.ReviewExecution(package),Permission.None,token);
                    Require(Tools().SequenceEqual([coordinates]),"Project revocation affected the wrong tools.");
                }
                File.WriteAllText(At("Passed.json"),JsonSerializer.Serialize(new{kit,create,
                    layout=Hash(Sample("Inventory.cui")),gameScript=Hash(Sample("Inventory/Shop.cs")),
                    editorScript=Hash(Sample("Editor/InventoryTool.cs")),messages,purchases,tools=Tools(),start},Json));
            }
            catch(Exception e)
            {
                File.WriteAllText(At("Failure.txt"),e+"\n"+s.CompilerOutput+"\n"+host.Extensions.Diagnostics);
                throw;
            }
        });
    }
}

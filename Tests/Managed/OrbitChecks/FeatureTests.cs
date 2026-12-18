using Cosmic.Tools;
using Cosmic.Tools.Packages;
using Cosmic.Studio;
using System.Numerics;
using System.Reflection;
using System.Text.Json;
using Avalonia.Controls;
using Avalonia.VisualTree;

namespace Cosmic.OrbitChecks;
internal static partial class Checks
{
    private const string FeatureId="org.harbour.inventory";
    private const string FeatureLogic="""
        using Cosmic;

        [Script(9469)]
        public sealed class ItemOrbit : Behaviour
        {
            [Expose(1,Minimum=.25,Maximum=8)] public float Rate=1;
            public override void FixedUpdate(ScriptContext ctx)=>ctx.Local.M41+=Rate*.001f;
        }
        """;
    private const string FeatureInspector="""
        using Cosmic.Editor.UI;
        [Tool("harbour.inventory.motion","Inventory motion")]
        public sealed class Motion : ICustomInspector
        {
            public ulong Script=>9469;
            public Section Describe(Schema schema)=>new Section("Item motion",
                new[]{new Property("1","Drift rate","Item card carousel speed")});
        }
        """;
    private static readonly string[] FeatureFiles=["Scripts/Inventory/ItemOrbit.cs","Editor/Inventory/Motion.cs",
        "Assets/UI/Inventory.cui","Prefabs/Globe.cosmicprefab"];
    private static string FeaturePath(string file,bool packed)=>packed
        ? "Packages/"+FeatureId+"/"+(file.StartsWith("Scripts/") ? "Runtime/"+file[8..] : file) : file;

    private static async Task<int> FeatureTests(string repo,string output,string pass)
    {
        if (pass is not ("folder" or "package")) throw new ArgumentException("Choose folder or package.");
        bool packed=pass=="package";
        string evidence=Path.Combine(output,pass);
        if (Path.Exists(evidence) || !packed && Path.Exists(output)) throw new IOException("New evidence path required.");
        Directory.CreateDirectory(evidence);
        string At(string name)=>Path.Combine(evidence,name);
        string project=Path.Combine(output,"Game");
        string active=project;
        string? proof=null;
        if (!packed)
        {
            GameWorkspace.NewStudioProject(project,"Collection",chartDensity:0);
            void Add(string name,string source)
            {
                var file=Path.Combine(project,name);
                Directory.CreateDirectory(Path.GetDirectoryName(file)!);
                File.WriteAllText(file,source);
            }
            Add(FeatureFiles[0],FeatureLogic);
            Add(FeatureFiles[1],FeatureInspector);
        }
        else
        {
            string original=ProjectProof(project,true);
            string portable=At("Source");
            var history=new LocalHistory(portable);
            var view=ProjectHealth.Read(project,Path.Combine(output,"folder/Profile"));
            Require(view.Ready && !view.Truncated && !Directory.Exists(Path.Combine(project,".git")),"Check the folder project.");
            foreach (var file in view.Files.Where(f=>f.Role==FileRole.Shared && !f.Directory))
            {
                string to=Path.Combine(portable,FeaturePath(file.Path,FeatureFiles.Contains(file.Path)));
                Directory.CreateDirectory(Path.GetDirectoryName(to)!);
                File.Copy(Path.Combine(project,file.Path),to);
            }
            var store=new PackageStore(portable,At("Builder"));
            File.WriteAllText(Path.Combine(store.Embedded(FeatureId),"package.json"),JsonSerializer.Serialize(new
            {
                format=1,id=FeatureId,version="1.0.0",title="Inventory",license="MIT",
                description="Animated display stand, screen and custom Inspector.",dependencies=new Dictionary<string,string>(),
                permissions=new[]{"Advance display","Customize motion fields"}
            },Json));
            var plan=await store.Add(new(FeatureId,"1.0.0",new(SourceKind.Embedded,FeatureId)));
            store.Apply(plan,plan.Token);
            active=At("Checkout");
            string commit=await history.Checkout(active);
            proof=ProjectProof(active,true);
            Require(original==ProjectProof(project,true),"Packaging changed the original.");
            store=new PackageStore(active,At("Profile"));
            await store.Restore();
            var review=store.ReviewExecution(FeatureId);
            store.Authorize(review,Permission.Editor|Permission.Runtime);
            File.WriteAllText(At("Installation.json"),JsonSerializer.Serialize(new{original,proof,commit,review},Json));
        }
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(5));
        string[] options=[Assembly.GetExecutingAssembly().Location,"--feature-host",evidence,pass,"--project",active,
            "--trust-project","--raster","--cache",Path.Combine(repo,"out","Phase3","Cache"),"--validation",
            "--stdio","--mcp-read-only","--allow-source-read","--no-user-packages",
            "--profile",At("Profile"),"--check",At("Evidence")];
        if (!packed) options=[..options,"--trust-editor-code"];
        await using var a=await AgentDriver.Connect("dotnet",options,evidence,limit.Token);
        await Until(()=>File.Exists(At("Done.json")) || File.Exists(At("Failure.txt")),"Feature exercise timed out.",200);
        if (File.Exists(At("Failure.txt"))) throw new InvalidOperationException(File.ReadAllText(At("Failure.txt")));
        var inventory=await a.Call("studio_health",new{section="files",limit=128});
        var list=inventory.GetProperty("rows").EnumerateArray().Select(x=>StringOf(x,"file")).ToArray();
        Require(FeatureFiles.All(path=>list.Contains(FeaturePath(path,packed))),"Missing features from MCP inventory.");
        var card=await a.Call("studio_screen_source",new{name="Inventory"});
        Require(StringOf(card,"relative")==FeaturePath(FeatureFiles[2],packed),"Missing screen from MCP.");
        a.Save("Documents",new{inventory,screen=StringOf(card,"fingerprint")});
        var same=Path.Combine(output,"folder/Done.json");
        Require(File.ReadAllText(same)==File.ReadAllText(At("Done.json")),"Moving the feature altered identity, gameplay or UI.");
        if (packed)
        {
            Require(proof==ProjectProof(active,true),"New layout or activation changed shared files.");
            var pack=GameWorkspace.OpenForUse(active);
            pack.StudioProfileRoot=At("Profile");
            var locked=pack.ReadScreen("Inventory");
            try {pack.SaveScreen(locked,ScreenPart.Layout,"<invalid/>",default,()=>{});throw new Exception("Wrote locked UI.");}
            catch(IOException e) when (e.Message.Contains("embedded")) {}
            string test=At("Source");
            string source=Path.Combine(test,locked.Layout.Relative);
            var builder=GameWorkspace.OpenForUse(test);
            builder.StudioProfileRoot=At("Builder");
            _=builder.ReadScreen("Inventory");
            File.AppendAllText(source," ");
            try {builder.ReadScreen("Inventory");throw new Exception("Read modified package.");}
            catch(IOException e) when (e.Message.Contains("package lock")) {}
        }
        Console.WriteLine("Passed "+pass+" files, Inspector, prefab, UI, MCP, Play and export.");
        return 0;
    }

    private static async Task WithFeature(StudioWindow host,string output,bool packed)
    {
        string At(string name)=>Path.Combine(output,name);
        try
        {
            var s=host.Session;
            var project=s.Project;
            var game=s.Game!;
            var pane=host.Designer;
            string Revision()=>s.Tools.Status().Revision;
            Require(s.Ready && game.Last?.Succeeded==true,"Missing compiled game. "+s.CompilerOutput);
            Require(host.Extensions.Tools.Any(t=>t.Id=="harbour.inventory.motion"),"Missing Inspector. "+host.Extensions.Diagnostics);
            if (!packed)
            {
                host.Scene.SetCamera(new(new(2.4f,1.3f,4.2f),new(.6f,.2f,0),Vector3.UnitY,.84f));
                host.Invoke("scene.camera");
                host.Invoke("scene.light");
                s.Tools.CreateBatch(Revision(),[
                    new("Solar globe",Local:EditService.Matrix(Matrix4x4.CreateScale(1.7f)),Components:new(new("3",["3"]),null,null),
                        Scripts:["9469"],Fields:[new(1,"9469",Number:2f)]),
                    new("Inventory")]);
                s.Refresh();
                s.Select(3);
                var captured=await game.SavePrefab(s.Tools,Revision(),3,"Globe","new",s.Token);
                Require(captured.Asset.Scripts==1,"Script missing from prefab.");
                host.Dock.Show("designer");
                pane.Create("Inventory",ScreenLibrary.Starter(true));
                await pane.Action(1,"Equip",["Key.Space","Pad.South"],Revision());
                await pane.Publish(true);
                s.Select(4);
                await pane.Attach(true);
                await s.Save();
            }
            s.Select(3);
            host.Dock.Show("scene");
            host.Dock.Show("inspector");
            host.Dock.Show("project");
            await Flush();
            Require(host.Inspector.Root.GetVisualDescendants().OfType<TextBlock>().Any(x=>x.Text=="Item motion"),
                "Custom Inspector section did not render.");
            var browser=host.ProjectPane;
            browser.Browse(Shelf.Files);
            await browser.Scan();
            string before=ProjectProof(game.Root,true);
            foreach (var path in FeatureFiles)
            {
                var file=browser.Matches.Single(b=>b.File==FeaturePath(path,packed));
                browser.Collect("Inventory",file);
            }
            browser.Collection("Inventory");
            await browser.Scan();
            Require(browser.Matches.Count==4 && before==ProjectProof(game.Root,true),"Creating a collection moved files.");
            await Flush();
            StudioWindow.Capture(host.Shell,At("Feature.png"));
            await browser.Activate(browser.Matches.Single(b=>b.Name=="Inventory.cui"));
            Require(pane.Document?.Files.Packaged==packed && pane.Editable!=packed,"Designer did not respect feature ownership.");
            var fingerprint=pane.Document!.Files.Fingerprint;
            await browser.Activate(browser.Matches.Single(b=>b.Name=="Globe.cosmicprefab"));
            var prefab=host.Prefabs.Asset ?? throw new Exception("No prefab.");
            Require(prefab.Scripts==1 && (await game.ListPrefabs()).Names.SequenceEqual(["Globe"]),"Prefab not mounted.");
            if (packed)
            {
                try {await game.SavePrefab(s.Tools,Revision(),3,"Globe",prefab.Digest,s.Token);throw new Exception("Locked prefab updated.");}
                catch(IOException e) when (e.Message.Contains("locked")) {}
            }
            var baseline=s.Versions.SavedState;
            var instance=await game.PlacePrefab(s.Tools,Revision(),prefab.Name,prefab.Digest,[new()],s.Token);
            Require(project.Find(instance.Instances.RootAt(0)).Scripts.Single()==9469,"Lost behavior on placement.");
            s.Refresh();host.Invoke("undo");
            // Undo restores authored content but never recycles an issued ID.
            Require(project.State.Count==4 && s.Dirty && s.Versions.SavedState.Content==baseline.Content &&
                s.Versions.SavedState.LastId==baseline.LastId+1,"Undo did not retain the issued ID.");
            await s.Open(game.Scene,discardAt:Revision());
            Require(!s.Dirty && project.State.Count==4,"Saved document did not reopen.");
            host.Dock.Show("game");
            s.Debugger.Begin(continuous:false);
            s.Tools.Step(Revision(),60);
            s.Tools.Step(Revision(),1,taps:["Equip"]);
            s.Refresh();
            await Until(()=>host.Game.Shown.Stamp==project.State.Revision || host.Game.Failed,"Missing game view.");
            Require(!host.Game.Failed && project.ReadUI(project.State.Revision)?.Buttons==2,"No game overlay.");
            var script=project.Find(4).Scripts.Single();
            var x=project.Find(3).Local.M41;
            int activations=checked((int)project.Observe(project.State.Revision,4,script).Single(v=>v.Id==2).Integer);
            Require(activations==1 && Math.Abs(x-.122f)<.00001f,"Unexpected script result "+x+" / "+activations);
            using (var stream=File.Create(At("Play.png"))) host.Game.SaveImage(stream);
            s.PlayStop();
            var result=await host.ExportTo(At("Standalone"),s.Token);
            var contents=Directory.EnumerateFiles(result.Directory,"*",SearchOption.AllDirectories)
                .Select(p=>Path.GetRelativePath(result.Directory,p)).ToArray();
            Require(contents.All(file=>!file.Contains("Avalonia") && !file.Contains("Cosmic.Editor") &&
                !file.Contains("Packages") && !file.EndsWith(".cs") && !file.EndsWith(".cui")),"Editor code leaked to player.");
            File.WriteAllText(At("Export.json"),JsonSerializer.Serialize(new{result,contents},Json));
            File.WriteAllText(At("Done.json"),JsonSerializer.Serialize(new{game.Id,prefabId=prefab.Id,prefab.Digest,fingerprint,x,script,activations},Json));
        }
        catch(Exception e)
        {
            File.WriteAllText(At("Failure.txt"),e.ToString());
            throw;
        }
    }
}

using System.Diagnostics;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Numerics;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int ContentChecks(string repo,string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a new game folder.");
        Directory.CreateDirectory(output);
        var game=GameWorkspace.NewStudioProject(Path.Combine(output,"Cove"),"Cove",true,512,0);
        File.WriteAllText(Path.Combine(game.Scripts,"Turn.cs"),"""
            using Cosmic;
            using System.Numerics;
            [Script(9553)]
            public sealed class Turn : Behaviour
            {
                [Expose(1)] public float Rate=.2f;
                public override void FixedUpdate(ScriptContext item)
                {
                    item.Local=Matrix4x4.CreateRotationY(Rate/120)*item.Local;
                }
            }
            """);
        string folder=Path.Combine(output,"Evidence");
        return Program.Launch(["--project",game.Root,"--trust-project","--raster","--cache",
            Path.Combine(repo,"out","Phase3","Cache"),"--check",folder],async host=>
        {
            var s=host.Session;
            var log=new List<object>();
            string Art(string name)=>Path.Combine(repo,"out","Phase3","External",name,name+".glb");
            void Step(string name,object result)
            {
                log.Add(new{name,result});
                File.WriteAllText(Path.Combine(folder,"Content.json"),JsonSerializer.Serialize(log,Json));
                Console.WriteLine("Passed "+name);
            }
            try
            {
                Require(s.Ready && s.Project.State.Count==0 && s.Assets.Count==9,"Expected an empty scene and source primitives.");
                Step("Created",new{game.Id,s.Project.State.Count,s.Project.Library,s.CompilerOutput,s.ActiveCode});
                var source=Art("Lantern");
                Require(Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(source)))==
                    "A79458C4B02D695187A952F23A63B8BF278E7BC3D316A3C2A314F2D6974181F1","Unexpected external Lantern bytes.");
                var operations=host.ProjectPane.Operations;
                var project=s.Project;
                string Stamp()=>s.Tools.Status().Revision;
                string Hash(string file)=>Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(file)));
                var recipe=Hash(game.Assets);
                var unchanged=project.Library.Digest;
                try
                {
                    await operations.Import(new(source),"Lantern",_=>Task.FromResult(false),default);
                    throw new Exception("Abandoned model accepted");
                }
                catch (OperationCanceledException) {}
                Require(recipe==Hash(game.Assets) && unchanged==project.Library.Digest && !Directory.EnumerateDirectories(
                    game.Cache,".model-*").Any(),"A cancelled draft altered the game");
                Step("Cancelled stage",new{recipe,unchanged});
                var pulses=new List<double>();
                var started=Stopwatch.GetTimestamp();
                var import=operations.Import(new(source),"Lantern",r=>{Step("Review",r);return Task.FromResult(true);},default);
                var pulse=started;
                do
                {
                    await Task.Delay(1);
                    pulses.Add(Stopwatch.GetElapsedTime(pulse).TotalMilliseconds);
                    pulse=Stopwatch.GetTimestamp();
                } while (!import.IsCompleted);
                var accepted=await import ?? throw new Exception("No accepted model.");
                Step("Response",new{total=Stopwatch.GetElapsedTime(started).TotalMilliseconds,heartbeat=Pace.Times(pulses)});
                Require(s.Assets.Count==13 && s.Project.Library.Models==1,"Unexpected external model.");
                Step("Accept",new{accepted.Backup,accepted.Warning,s.Project.Library});
                var art=host.ProjectPane.Pictures;
                await Until(()=>art.Completed>=7 || art.Failures>0,"Thumbnails did not arrive.");
                Require(art.Failures==0,"Preview failed");
                var cache=art.Cache ?? throw new Exception("No cache");
                await Task.Delay(250);
                Step("Cache",new{art.Hits,art.Completed,art.Failures,storage=cache.Scan()});
                var sample=cache.Scan().Entries.First().Key;
                using (var loaded=cache.TryRead(sample) ?? throw new Exception("No verified cache entry."))
                    Step("Protection",await Task.Run(()=>CacheCheck(output,loaded.Bgra)));
                await Flush();
                StudioWindow.Capture(host.Shell,Path.Combine(folder,"Content.png"));
                var model=project.ModelAt(0);
                var placed=await s.Tools.PlaceModel(game,Stamp(),0,model.Id,
                    [new(Local:Matrix4x4.CreateScale(.08f)*Matrix4x4.CreateTranslation(1.75f,.2f,-1))],default);
                s.Refresh();
                var root=placed.Instances.FirstId;
                var target=Enumerable.Range(1,(int)placed.Instances.Stride-1)
                    .Select(n=>project.Find(root+(ulong)n)).First(o=>o.Mesh!=null);
                s.Edits.Component(Stamp(),root,"9553");
                s.Tools.PatchScriptFields(Stamp(),[new(root.ToString(),"9553",[new(1,Number:1.75f)])]);
                s.Refresh();
                s.Edits.Assign(new(target.Id,Stamp(),RefKind.Material),new(RefKind.Material,4,"Copper"));
                s.Select(root);
                host.Scene.FrameSelected();
                await Until(()=>host.Scene.Displayed==host.Scene.CameraVersion && host.Scene.Shown.Stamp==project.State.Revision,
                    "Imported object did not render.");
                await Flush();
                StudioWindow.Capture(host.Shell,Path.Combine(folder,"Placed.png"));
                var initial=project.WorldDigest(project.State.Revision);
                void CheckArt()
                {
                    Require(project.WorldDigest(project.State.Revision)==initial && project.ModelAt(0).Id==model.Id &&
                        project.Find(target.Id).Mesh?.Materials[0]==4 && project.Find(root).Local.M41==1.75f &&
                        project.GetScriptFields(root,9553).Single().Number==1.75f,"Lost a binding or placement");
                }
                var relocation=await operations.Transfer(model.File,"Harbour/Lighting",null,default);
                CheckArt();
                Step("Moved",relocation);
                string location=Path.Combine(game.Root,"Assets",relocation.Destination);
                Require(!File.Exists(Path.Combine(game.Root,"Assets",relocation.Source)) && Hash(location)==Hash(source) &&
                    relocation.Library.Digest==project.Library.Digest && relocation.Archived.Length==1,"File move did not complete");
                var stored=project.Library.Digest;
                var previous=Hash(game.Assets);
                File.Move(location,location+".offline");
                var missing=await operations.Check(default);
                Require(missing.Length==1 && missing[0].Index==model.File,"Missing dependency not identified");
                await host.ProjectPane.Check();
                await Flush();
                Require(host.ProjectPane.Category==Shelf.Missing && host.ProjectPane.Matches.Count==1,"Missing view");
                StudioWindow.Capture(host.Shell,Path.Combine(folder,"Missing.png"));
                try {await operations.Reload(default);throw new Exception("Reloaded a missing asset");}
                catch (Exception e) when (e.Message.Contains("Missing file",StringComparison.OrdinalIgnoreCase))
                {Step("Rejected missing source",new{missing,e.Message});}
                Require(stored==project.Library.Digest && previous==Hash(game.Assets),"Lost accepted library");
                CheckArt();
                var fixedSource=await operations.Transfer(model.File,"Harbour/Restored",source,default);
                CheckArt();
                Require((await operations.Check(default)).Length==0,"Relink failed");
                Step("Relinked",fixedSource);
                var edited=Path.Combine(game.Root,"Assets",fixedSource.Destination);
                var before=project.Origin(AssetKind.Material,7).Inputs;
                TintLantern(edited);
                await operations.Reload(default);
                Require(before!=project.Origin(AssetKind.Material,7).Inputs,"Changed material not recooked");
                CheckArt();
                Step("Reimport",new{project.Library,root,child=target.Id,initial});
                host.Invoke("undo");
                Require(project.Find(target.Id).Mesh!.Materials[0]==7,"Assignment history lost during reimport");
                host.Invoke("redo");
                CheckArt();
                await s.Save();
                await s.Open(game.Scene);
                CheckArt();
                Step("Reopened",new{model.Id,hash=Hash(game.Scene)});
                var savedProject=Hash(game.Assets);
                var expectedRevision=Stamp();
                try
                {
                    await operations.Transfer(model.File,"Harbour/Conflicting",null,default,()=>
                        File.AppendAllText(Path.Combine(game.Root,"Assets","Harbour","Conflicting","Lantern.glb"),"Changed"));
                    throw new Exception("Stale source replaced a valid library.");
                }
                catch (Exception e) when (e.Message.Contains("changed during review",StringComparison.OrdinalIgnoreCase))
                {Step("Stopped concurrent source change",e.Message);}
                Require(Stamp()==expectedRevision && Hash(game.Assets)==savedProject && File.Exists(edited),"Active library changed");
                Require(await operations.CheckTransfers()==1 && await operations.CheckTransfers()==0 &&
                    s.Activity.Entries().Any(x=>x.State==ActivityState.Interrupted && x.Detail.Contains("Conflicting")),
                    "Interrupted transfer did not appear once in Activity.");
                Step("Journal",s.Activity.Entries().First(e=>e.Title=="Incomplete source transfer"));
                CheckArt();
                await BrowseContent(host,folder,model,root,target.Id,Step);
                var sidecars=await operations.Transfer(1,"PrimitivesV2",null,default);
                Require(sidecars.Archived.Length==2 && (await operations.Check(default)).Length==0,"Sidecars did not move.");
                Step("glTF and buffer",sidecars);
                var water=Art("WaterBottle");
                Require(Hash(water)=="B337E526FD6A162013C2984AEEC163F5FBB4F717252724DFC3F3458BD51DF94B","Unexpected bottle.");
                var bottle=await operations.Import(new(water),"Water bottle",_=>Task.FromResult(true),default);
                Require(bottle!=null && s.Project.Library.Models==2,"Second model did not import");
                Step("Bottle",bottle!.Model);
                CheckArt();
                await BlenderContent(repo,folder,host,CheckArt,root,Step);
            }
            catch (Exception e) {File.WriteAllText(Path.Combine(folder,"Failed.txt"),e.ToString());throw;}
        });
    }

    // Simulate a material edit in a DCC export in the disposable game only.
    private static void TintLantern(string path)
    {
        var source=File.ReadAllBytes(path);
        var length=BitConverter.ToInt32(source,12);
        var root=JsonNode.Parse(source.AsSpan(20,length))!.AsObject();
        root["materials"]![0]!["pbrMetallicRoughness"]!["baseColorFactor"]=new JsonArray(.46,.93,.91,1);
        byte[] json=JsonSerializer.SerializeToUtf8Bytes(root);
        int next=(json.Length+3)&~3;
        using var output=new BinaryWriter(File.Create(path));
        output.Write(source,0,8);
        output.Write(source.Length-length+next);
        output.Write(next);
        output.Write(source,16,4);
        output.Write(json);
        for (int i=json.Length;i<next;i++) output.Write((byte)32);
        output.Write(source,20+length,source.Length-20-length);
    }
}

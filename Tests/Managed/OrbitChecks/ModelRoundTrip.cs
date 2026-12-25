using Cosmic.Studio;
using Cosmic.Tools;
using System.Diagnostics;
using System.Numerics;
using System.Text.Json;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Use the ordinary library and double-click placement paths. Reopen in
    // a second Studio process so neither the viewport nor a live project can
    // provide a stale copy of the model, material slots or hierarchy.
    private sealed record ImportedRoot(uint Index,Guid Model,ulong Root,uint Instances);

    private static void ModelTimings(string evidence,string phase)
    {
        using var process=Process.GetCurrentProcess();
        File.WriteAllBytes(Path.Combine(evidence,phase+".json"),JsonSerializer.SerializeToUtf8Bytes(new
        {
            elapsedSeconds=(DateTime.UtcNow-process.StartTime.ToUniversalTime()).TotalSeconds,
            cpuSeconds=process.TotalProcessorTime.TotalSeconds,process.PeakWorkingSet64,process.PeakPagedMemorySize64,
            process.WorkingSet64,process.PrivateMemorySize64
        },Json));
    }

    // The catalog of placeable assemblies is editor metadata. Player packs
    // retain the actual meshes, materials and scene instances instead.
    private static byte[] ModelCatalog(Project project)=>JsonSerializer.SerializeToUtf8Bytes(
        Enumerable.Range(0,(int)project.Library.Models).Select(i=>project.ModelAt((uint)i)),Json);

    private static IEnumerable<AssetInfo> ModelAssets(Project project)=>
        Enumerable.Range(0,(int)project.State.AssetCount).Select(i=>project.AssetAt((uint)i));

    private static object? ModelMotion(Project project)
    {
        if (project.Character is not {} rig) return null;
        static float[] Box(VisualBounds b)=>[b.Minimum.X,b.Minimum.Y,b.Minimum.Z,b.Maximum.X,b.Maximum.Y,b.Maximum.Z];
        return new {
            rig.Mesh,rig.Parts,rig.Clips,rig.Sources,rig.Bones,rig.Joints,
            Rest=Box(project.CharacterBounds()),
            Poses=rig.Clips.Select(c=>Box(project.CharacterBounds(c.Index,c.DurationSeconds*.375)))
        };
    }

    private static byte[] ModelSnapshot(Project project)
    {
        var state=project.State;
        var library=project.Library;
        return JsonSerializer.SerializeToUtf8Bytes(new {
            library.Digest,library.ChartDensity,library.TextureSize,
            World=project.WorldDigest(state.Revision).ToString("x16"),
            Motion=ModelMotion(project),
            Assets=ModelAssets(project),
            Objects=Enumerable.Range(0,(int)state.Count).Select(i=>
            {
                var obj=project.At((uint)i);
                return new {
                    obj.Id,obj.Parent,obj.Name,obj.Mesh,obj.Camera,obj.LightProfile,
                    Light=obj.Light is {} light ? new { light.Range,light.Radius,
                        light.Intensity.X,light.Intensity.Y,light.Intensity.Z } : null
                };
            })
        },Json);
    }

    private static async Task VerifyModelExport(Session s,string output,byte[] saved,bool raster)
    {
        await ExportModel(s,output,saved);
        await VerifyModelPlayer(output,raster,s.Token);
    }

    private static async Task ExportModel(Session s,string output,byte[] saved)
    {
        string At(string name)=>Path.Combine(output,name);
        var game=s.Game!;
        string published=At("Published");
        var build=await game.Export(s.Tools,s.Tools.Status().Revision,null,published,s.Token);
        Require(build.Packed,"Game export did not include a model pack.");
        using var scripts=new ScriptSource(Path.Combine(published,"Scripts","Game.dll"));
        using var packed=scripts.Open(Path.Combine(published,"Assets","Game.scene.json"),null,
            Path.Combine(published,"Assets","Game.cpack"),game.Id,
            motion:game.Animation is null ? null : Path.Combine(published,"Assets","Game.crig"));
        var exported=ModelSnapshot(packed);
        File.WriteAllBytes(At("Packed.json"),exported);
        Require(packed.Library.Packed && saved.SequenceEqual(exported),
            "Export changed models, bindings or transforms.");
    }

    private static async Task VerifyModelPlayer(string output,bool raster,CancellationToken token,long? memoryBudget=null)
    {
        string At(string name)=>Path.Combine(output,name);
        var run=new ProcessStartInfo(Path.Combine(output,"Published","Play.exe"))
        {
            UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,RedirectStandardError=true,
            WorkingDirectory=output,ArgumentList={"--frames","3","--verify","--size","640x360","--mute",
                "--diagnostics","--validation","--no-checkpoints","--pipeline-cache",At("PlayerCache"),
                "--capture",At("Player.png")}
        };
        if (raster) run.ArgumentList.Add("--raster");
        // A post-shutdown caller can run on Studio's old UI thread.
        // Drain both streams and finish without its stopped dispatcher.
        int exitCode;
        var clock=Stopwatch.StartNew();
        long peak=0;
        using (var writer=TextWriter.Synchronized(new StreamWriter(At("Player.log")){AutoFlush=true}))
        {
            async Task Drain(StreamReader pipe)
            {
                while (await pipe.ReadLineAsync().ConfigureAwait(false) is { } line)
                    writer.WriteLine(line);
            }
            using var player=Process.Start(run)!;
            var stdout=Drain(player.StandardOutput);
            var stderr=Drain(player.StandardError);
            try
            {
                var exit=player.WaitForExitAsync(token);
                if (memoryBudget is {} limit)
                {
                    while (await Task.WhenAny(exit,Task.Delay(200,token)).ConfigureAwait(false)!=exit)
                    {
                        token.ThrowIfCancellationRequested();
                        player.Refresh();
                        if (player.HasExited) break;
                        peak=Math.Max(peak,player.PeakWorkingSet64);
                        if (peak>limit) throw new InvalidOperationException($"Player working set exceeded {limit} bytes.");
                    }
                }
                await exit.ConfigureAwait(false);
            }
            finally
            {
                if (!player.HasExited)
                {
                    player.Kill();
                    await player.WaitForExitAsync().ConfigureAwait(false);
                }
                await Task.WhenAll(stdout,stderr).ConfigureAwait(false);
                if (memoryBudget.HasValue)
                    File.WriteAllBytes(At("PlayerUsage.json"),JsonSerializer.SerializeToUtf8Bytes(
                        new {Seconds=clock.Elapsed.TotalSeconds,PeakWorkingSet=peak,Limit=memoryBudget.Value},Json));
            }
            exitCode=player.ExitCode;
        }
        var log=File.ReadAllText(At("Player.log"));
        Require(exitCode==0 && log.Contains("Device diagnostics:") && log.Contains("Headless replay matched") &&
            log.Contains("Validation errors: 0") && !log.Contains("VUID-") && File.Exists(At("Player.png")),
            "Standalone model verification failed. "+log);
    }

    private static int ModelRoundTrip(string output,string? template,string[] inputs,bool raster,
                                      string? sourceCamera=null)
    {
        string At(string name)=>Path.Combine(output,name);
        string directory=At("Project");
        if (template!=null)
        {
            if (Path.Exists(output)) throw new IOException("Choose a fresh model test directory.");
            Directory.CreateDirectory(output);
            GameStarter.Find(template).Create(directory,"Model review",default).GetAwaiter().GetResult();
        }
        else ProjectInspection.Inspect(Path.Combine(directory,"Game.cosmicproject"));
        string evidence=At(template==null ? "Reopen" : "Import");
        string[] render=raster ? ["--raster"] : [];
        int status=Program.Launch(["--project",directory,"--trust-project","--validation",..render,"--cache",
            At("Cache"),"--profile",At("Profile"),"--check",evidence],async host=>
        {
            var s=host.Session;
            ModelTimings(evidence,"Started");
            var p=s.Project;
            var game=s.Game!;
            var browser=host.ProjectPane;
            var view=host.Scene;
            Require(s.Ready && browser.Operations.Editable,"Model library did not open. "+s.CompilerOutput);
            async Task Rendered()
            {
                await Until(()=>view.Failed || view.Loaded && view.Displayed==view.CameraVersion &&
                    view.Shown.Stamp==p.State.Revision,"No matching scene frame.",180);
                Require(!view.Failed && view.Shown.Errors==0,"Failed to render the placed model.");
                await Flush();
            }
            async Task CheckFrame(ImportedRoot entry)
            {
                await Rendered();
                Require(p.ModelAt(entry.Index).Id==entry.Model && s.Selection.Single()==entry.Root,
                    "The saved selection belongs to another model.");
                var bounds=p.Bounds(p.State.Revision,entry.Root);
                var pose=view.ActiveCamera!.Value;
                var camera=JsonSerializer.SerializeToUtf8Bytes(view.Snapshot(),Json);
                File.WriteAllBytes(Path.Combine(evidence,$"Frame-{entry.Index}.json"),camera);
                var stored=JsonSerializer.Deserialize<ViewState>(camera,Json);
                float distance=Vector3.Distance(pose.Target,pose.Eye);
                float radius=Vector3.Distance(bounds.Maximum,bounds.Minimum)*.5f;
                Require(bounds.MeshCount==entry.Instances && stored?.Unpack()==pose &&
                    Vector3.Distance(pose.Target,bounds.Center)<=1e-5f*Math.Max(1,radius) &&
                    pose.NearClip<=distance-radius && pose.FarClip>=distance+radius,
                    "The scene camera lost the assembly bounds or its saved viewpoint.");
                StudioWindow.Capture(host.Shell,Path.Combine(evidence,$"Frame-{entry.Index}.png"));
            }
            await Rendered();
            ModelTimings(evidence,"Rendered");
            if (template!=null)
            {
                var placements=new List<ImportedRoot>();
                var oldIds=sourceCamera==null ? null : Enumerable.Range(0,(int)p.State.Count)
                    .Select(i=>p.At((uint)i).Id).ToHashSet();
                foreach (string input in inputs)
                {
                    uint count=p.State.Count;
                    uint index=p.Library.Models;
                    var previousAssets=ModelAssets(p).ToHashSet();
                    string label=Path.GetFileNameWithoutExtension(input);
                    var added=await browser.Operations.Import(new(Path.GetFullPath(input)),label,review=>
                    {
                        Require(review.Index==index && review.Instances>0 && review.Meshes>0 &&
                            review.Budget.PayloadBytes>=review.Budget.PreviousPayloadBytes,
                            "Import review lost geometry or prior assets.");
                        File.WriteAllBytes(Path.Combine(evidence,$"Review-{index}.json"),
                            JsonSerializer.SerializeToUtf8Bytes(review,Json));
                        return Task.FromResult(true);
                    },s.Token) ?? throw new InvalidDataException("Model import was cancelled.");
                    var model=added.Model;
                    Require(p.Library.Models==index+1 && p.Library.Digest==model.Digest &&
                        p.State.Count==count,"Import changed the scene before placement.");
                    Require(previousAssets.IsSubsetOf(ModelAssets(p)),"Import changed a previous asset's ID or metadata.");
                    browser.Browse(Shelf.Models);
                    await browser.Activate(browser.Matches.Single(x=>x.Model?.Id==model.Id));
                    Require(p.State.Count==count+model.Objects,"Placement omitted part of the assembly.");
                    var entry=new ImportedRoot(index,model.Id,s.Selection.Single(),model.Instances);
                    // Double-click places each assembly at the origin. Exercise the
                    // editor transform as well so earlier models cannot hide later ones.
                    if (placements.Count!=0)
                    {
                        var previous=p.Bounds(p.State.Revision,placements[^1].Root);
                        var current=p.Bounds(p.State.Revision,entry.Root);
                        var gap=.1f*Vector3.Distance(current.Minimum,current.Maximum);
                        var at=p.Find(entry.Root).Local.Translation;
                        s.Position(entry.Root,at.X+previous.Maximum.X+gap-current.Minimum.X,at.Y,at.Z);
                        view.FrameSelected();
                    }
                    await CheckFrame(entry);
                    placements.Add(entry);
                }
                if (oldIds!=null)
                {
                    var choices=Enumerable.Range(0,(int)p.State.Count).Select(i=>p.At((uint)i))
                        .Where(x=>x.Camera!=null && x.Name==sourceCamera && !oldIds.Contains(x.Id)).ToArray();
                    Require(choices.Length==1,$"Expected one imported camera named '{sourceCamera}', got {choices.Length}.");
                    var obj=choices.Single();
                    var id=obj.Id.ToString();
                    var lens=obj.Camera!;
                    var primary=lens with { Settings=lens.Settings with { Output=CameraOutput.Primary,Priority=uint.MaxValue } };
                    s.Edit((t,r)=>t.SetComponents(r,id,t.Get(id).Objects[0].Components with { Camera=primary }));
                    await Rendered();
                    Require(p.Find(obj.Id).Camera==primary,"Studio did not activate the source lens.");
                }
                await s.Save();
                ProjectInspection.Inspect(game.Manifest);
                File.WriteAllBytes(At("Roots.json"),JsonSerializer.SerializeToUtf8Bytes(placements,Json));
                File.WriteAllBytes(At("Catalog.json"),ModelCatalog(p));
                File.WriteAllBytes(At("Saved.json"),ModelSnapshot(p));
            }
            else
            {
                var saved=File.ReadAllBytes(At("Saved.json"));
                var reopened=ModelSnapshot(p);
                File.WriteAllBytes(At("Reopened.json"),reopened);
                Require(File.ReadAllBytes(At("Catalog.json")).SequenceEqual(ModelCatalog(p)) &&
                    saved.SequenceEqual(reopened),"Studio changed models, bindings or transforms on reopen.");
                var entries=JsonSerializer.Deserialize<ImportedRoot[]>(File.ReadAllBytes(At("Roots.json")),Json)!;
                var previous=File.ReadAllBytes(At(Path.Combine("Import",$"Frame-{entries[^1].Index}.json")));
                Require(JsonSerializer.Deserialize<ViewState>(previous,Json)?.Unpack()==view.ActiveCamera,
                    "Studio did not restore the last scene viewpoint.");
                foreach (var entry in entries)
                {
                    s.Select(entry.Root);
                    view.FrameSelected();
                    await CheckFrame(entry);
                }
                await ExportModel(s,output,saved);
            }
            Require((await browser.Operations.Check(s.Token,true)).Length==0,"Imported sources did not verify.");
            foreach (var failure in s.Activity.Entries().Where(row=>row.State==ActivityState.Failed))
                throw new InvalidOperationException(failure.Title+" failed. "+failure.Detail);
            ModelTimings(evidence,"Verified");
            Console.WriteLine($"Verified {p.Library.Models} imported models and {p.State.Count} objects in {evidence}.");
        });
        if (status==0 && template==null)
        {
            // Release Studio's model library, render targets and GPU residency
            // before loading the same full-resolution scene in the Player.
            ModelTimings(evidence,"BeforePlayer");
            VerifyModelPlayer(output,raster,CancellationToken.None).GetAwaiter().GetResult();
            ModelTimings(evidence,"AfterPlayer");
        }
        return status;
    }
}

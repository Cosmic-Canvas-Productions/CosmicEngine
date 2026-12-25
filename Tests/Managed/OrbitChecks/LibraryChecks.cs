using System.Numerics;
using System.Runtime.InteropServices;
using System.Text.Json;
using Cosmic.Studio;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // This uses only generated glTF and the standard Studio library. It
    // exercises the UI path without external artwork or a DCC installation.
    private static int LibraryChecks(string output,string? fbx=null)
    {
        if (Path.Exists(output)) throw new IOException("Use a new game folder.");
        Directory.CreateDirectory(output);
        var game=GameWorkspace.NewStudioProject(Path.Combine(output,"Lab"),"Lab",true,32,0);
        string source=Path.Combine(output,"Array.gltf");
        const string buffer="Positions.data";
        const string label="wheel, front";
        ReadOnlySpan<float> vertices=[0,0,0,1,0,0,0,1,0];
        File.WriteAllBytes(Path.Combine(output,buffer),MemoryMarshal.AsBytes(vertices).ToArray());
        var nodes=Enumerable.Range(0,12).Select(i=>new {mesh=0,translation=new[] {2*(i%4),2*(i/4),0}}).ToArray();
        File.WriteAllText(source,$$"""
            {"asset":{"version":"2.0"},"buffers":[{"uri":"{{buffer}}","byteLength":36},{"uri":"unused.bin","byteLength":36}],
             "bufferViews":[{"buffer":0,"byteLength":36},{"buffer":1,"byteLength":36}],
             "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
                          {"bufferView":1,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}],
             "materials":[{"name":"Paint"}],
             "meshes":[{"name":"{{label}}","primitives":[{"attributes":{"POSITION":0},"material":0}]},
                       {"name":"Unrelated","primitives":[{"attributes":{"POSITION":1},"material":0}]}],
             "nodes":{{JsonSerializer.Serialize(nodes.Cast<object>().Append(new {mesh=1}))}},
             "scenes":[{"nodes":[0,1,2,3,4,5,6,7,8,9,10,11]},{"nodes":[12]}],"scene":0}
            """);
        string folder=Path.Combine(output,"Evidence");
        return Program.Launch(["--project",game.Root,"--trust-project","--raster","--cache",
            Path.Combine(output,"Cache"),"--check",folder],async host=>
        {
            var s=host.Session;
            var browser=host.ProjectPane;
            var operations=browser.Operations;
            var project=s.Project;
            var broken=Path.Combine(output,"NoGeometry.gltf");
            File.WriteAllText(broken,"{}");
            long first=s.Activity.Entries().Select(x=>x.Id).DefaultIfEmpty().Max();
            for (int attempt=0;attempt<2;attempt++)
                await s.TryAsync(()=>operations.Import(new(broken),"Broken",_=>Task.FromResult(true),default));
            var failures=s.Activity.Entries().Where(x=>x.Id>first && x.State==ActivityState.Failed).ToArray();
            Require(failures.Length==2 && failures.All(x=>x.Title=="Import Broken"),
                "A failed job should have one actionable row per attempt");
            s.Try(()=>throw new IOException(failures[0].Detail));
            Require(s.Activity.Entries().Any(x=>x.Id>first && x.Title=="Attention"),
                "Independent errors with equal text must still be recorded");
            var names=ProjectPane.MeshNames(label+"\r\n\n");
            Require(names.SequenceEqual([label]),"Punctuation in mesh selector changed");
            var published=await operations.Import(new(source,0,names),"Array",review=>
            {
                Require(review is { Objects:13, Instances:12, Meshes:1 },"Incorrect instance counts");
                var budget=review.Budget;
                Require(budget.PreviousPayloadBytes==project.Library.PayloadBytes &&
                    budget.PayloadBytes>=budget.PreviousPayloadBytes && budget.CookedBytes>=budget.PayloadBytes &&
                    budget.ResourceBytes<=budget.ResourceCapacity && budget.ChartBytes<=budget.ChartCapacity &&
                    budget.GeometryStreams>0 && budget.PixelStreams>0,"Invalid pending model totals");
                string message=ProjectPane.ReviewText(review with { Warnings=Enumerable.Range(1,81).Select(i=>"detail "+i).ToArray() });
                Require(message.Contains("12 mesh instances") && message.Contains("detail 81") &&
                    message.Contains("Cooked resources") && message.Contains("Lighting charts"),
                    "Review lost the conversion budget, warnings or counts");
                return Task.FromResult(true);
            },default);
            Require(published!=null && project.Library.Models==1,"Selected scene did not import");
            ProjectInspection.Inspect(game.Manifest);
            browser.Browse(Shelf.Models);
            var view=browser.Details(browser.Matches.Single());
            await Until(()=>view.PreviewReady,"Full model preview");
            Require(view.Instances==12,"Only part of the assembly reached the preview");
            await Flush();
            StudioWindow.Capture((Avalonia.Controls.Control)view.Content!,Path.Combine(folder,"Assembly.png"));
            view.Close();
            var model=project.ModelAt(0);
            var moved=await operations.Transfer(model.File,"Moved",null,default);
            Require(moved.Archived.Length==2,"Did not move precisely the selected source set");
            var used=Path.Combine(game.Root,"Assets","Moved",buffer);
            var bytes=File.ReadAllBytes(used);
            bytes[0]^=1;
            File.WriteAllBytes(used,bytes);
            Require((await operations.Check(default)).Length==0,"Quick check changed semantics");
            var issues=await operations.Check(default,true);
            Require(issues.Length==1 && issues[0].Path.EndsWith(buffer,StringComparison.Ordinal) &&
                issues[0].Problem.Contains("Content changed"),"Equal-length file edit escaped full verification");
            await browser.Verify();
            Require(browser.Category==Shelf.Missing && browser.Matches.Count==1,"Digest mismatch not discoverable");
            var relink=await operations.Transfer(project.ModelAt(0).File,"Relinked",source,default);
            Require((await operations.Check(default,true)).Length==0 && project.Library.Models==1 &&
                relink.Library.Digest==project.Library.Digest,
                "Relink did not restore file verification");
            ProjectInspection.Inspect(game.Manifest);
            var placed=await s.Tools.PlaceModel(game,s.Tools.Status().Revision,0,model.Id,
                [new(Local:Matrix4x4.Identity)],default);
            Require(placed.Instances.Stride==13,"Placement does not match model preview");
            var placements=Enumerable.Range((int)project.State.Count-13,13)
                .Select(i=>project.At((uint)i)).Where(item=>item.Mesh!=null).ToArray();
            Require(placements.Length==12,"Expected twelve rigid placements before motion authoring");
            var fabric=placements[0].Id;
            var plant=placements[1].Id;
            var beforeMotion=project.State.Revision;
            var dialog=new MeshMotionWindow(null,value=>project.SetMeshMotion(beforeMotion,fabric,value));
            dialog.Mode.SelectedIndex=2;
            dialog.Pins.Text="0, 0";
            dialog.Axis.Axis[0].Text="1";
            dialog.Axis.Axis[1].Text="0";
            dialog.Wind.Axis[2].Text="3.5";
            dialog.AddContact(FabricContact.Sphere(new(0,0,-1),.2f));
            dialog.AddContact(FabricContact.Plane(Vector3.UnitZ,-.3f));
            dialog.Show();
            await Flush();
            dialog.Accept();
            Require(project.State.Revision==beforeMotion && !string.IsNullOrEmpty(dialog.Message.Text),
                "A duplicate anchor was applied or lost its error");
            dialog.Pins.Text="0";
            StudioWindow.Capture((Avalonia.Controls.Control)dialog.Content!,Path.Combine(folder,"MeshMotion.png"));
            dialog.Accept();
            var value=project.ReadMeshMotion(project.State.Revision,fabric);
            Require(value is { Kind:MeshMotionKind.Cloth,Contacts.Length:2 } && value.Pins.SequenceEqual([0u]) &&
                value.Wind.Z==3.5f && value.Contacts[1].Offset==-.3f,"Studio cloth settings did not reach the project");
            project.Undo(project.State.Revision);
            Require(project.ReadMeshMotion(project.State.Revision,fabric)==null,"Motion undo failed");
            project.Redo(project.State.Revision);
            var leaves=new MeshMotionWindow(null,m=>project.SetMeshMotion(project.State.Revision,plant,m));
            leaves.Mode.SelectedIndex=1;
            leaves.Weather.IsChecked=true;
            leaves.Accept();
            string motionPath=Path.Combine(output,"Simulated.scene.json");
            project.SaveNew(project.State.Revision,motionPath);
            using (var cold=new Project(motionPath,libraryFile:game.Assets))
            {
                Require(cold.ReadMeshMotion(cold.State.Revision,fabric) is { Kind:MeshMotionKind.Cloth,Contacts.Length:2 } &&
                    cold.ReadMeshMotion(cold.State.Revision,plant) is { Kind:MeshMotionKind.Wind,SceneWind:true } &&
                    cold.ReadMeshMotion(cold.State.Revision,placements[2].Id)==null,"Placements did not retain independent motion");
            }
            project.Undo(project.State.Revision);
            project.Undo(project.State.Revision);
            project.Undo(project.State.Revision);
            if (fbx!=null)
            {
                var before=s.Tools.Lighting(s.Tools.Status().Revision);
                var lamp=await operations.Import(new(fbx),"Studio lamp",review=>
                {
                    Require(review is { Lights:1, Instances:2, Meshes:1 },"Incorrect FBX instance or light count");
                    return Task.FromResult(true);
                },default) ?? throw new InvalidDataException("FBX import was cancelled");
                var second=project.ModelAt(lamp.Model.Index);
                var replacement=await operations.Transfer(second.File,"Restored",fbx,default);
                Require(replacement.Library.Digest==project.Library.Digest && project.Library.Models==2 &&
                    (await operations.Check(default,true)).Length==0,
                    "FBX relink did not preserve the library");
                var instance=await s.Tools.PlaceModel(game,s.Tools.Status().Revision,lamp.Model.Index,second.Id,
                    [new(Local:Matrix4x4.Identity)],default);
                Require(instance.Instances.Stride==lamp.Model.Objects && s.Tools.Lighting(s.Tools.Status().Revision)==before,
                    "Lit FBX placement changed the environment or lost objects");
                ProjectInspection.Inspect(game.Manifest);
            }
        });
    }
}

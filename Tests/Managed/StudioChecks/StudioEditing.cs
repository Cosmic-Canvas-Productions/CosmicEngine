using Cosmic.Studio;
using Cosmic.Tools;
using System.Numerics;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task StudioEditing(string folder)
    {
        if (Path.Exists(folder)) throw new IOException("Use a new editing test directory.");
        Directory.CreateDirectory(folder);
        var game=GameWorkspace.Create(Path.Combine(folder,"Lighthouse"),"Lighthouse",ProjectTemplate.Empty);
        File.WriteAllText(Path.Combine(game.Scripts,"Beam.cs"),"""
            using Cosmic;
            [Script(1701)]
            public sealed class Beam : Behaviour
            {
                [Expose(1)] public float Gain;
                [Expose(2)] public ObjectReference Peer;
                public override void FixedUpdate(ScriptContext item) {}
            }
            """);
        var options=new Options(game.Scene,game.Assets,null,game.AssemblyPath,true,null,game.Saves,null,
            folder,true,false,false){Workspace=game,AllowProjectCopies=true};
        using var s=new Session(options);
        await s.Start();
        Require(s.StartupIssue==null,s.StartupIssue+" "+s.CompilerOutput);
        var p=s.Project;
        Revision Stamp()=>p.State.Revision;
        var beam=new LightSettings(.21f,.54f,true);
        var source=p.CreateBatch(Stamp(),[
            new("Beacon",Local:Matrix4x4.CreateTranslation(2,1,-1)),
            new("First",ParentIndex:0,Light:new(Vector3.One,10,.1f),Scripts:[1701],
                Fields:[new(1701,1,2.5f),ScriptField.Draft(1701,2,2)]) {LightProfile=beam},
            new("Second",ParentIndex:1,Scripts:[1701],Fields:[ScriptField.Draft(1701,2,1)])]);
        using var draft=p.CapturePrefab(Stamp(),source,"Beacon");
        var edited=JsonNode.Parse(draft.Encode())!;
        edited["cosmicPrefab"]=8;
        edited["objects"]![0]!["visible"]=false;
        edited["objects"]![1]!["inheritVisibility"]=false;
        edited["objects"]![1]!["selectable"]=false;
        // These details cannot be recovered from LightSettings alone.
        var precise=edited["objects"]![1]!["light"]!;
        precise["spot"]!["innerRadians"]=Math.BitIncrement((double)beam.InnerRadians);
        precise["emission"]=new JsonObject {["volumetric"]=false,["decayStart"]=.25};
        edited["objects"]![2]!["hoverable"]=false;
        edited["objects"]![2]!["visible"]=false;
        using var prefab=Prefab.Decode(JsonSerializer.SerializeToUtf8Bytes(edited));
        p.Undo(Stamp());
        var canonical=prefab.Encode();
        string digest=Convert.ToHexString(SHA256.HashData(canonical));
        Directory.CreateDirectory(game.Prefabs);
        var original=Path.Combine(game.Prefabs,"Beacon.cosmicprefab");
        File.WriteAllBytes(original,canonical);
        Require(ProjectInspection.Inspect(game.Manifest).SceneFormat==11,
            "A prefab-only node state did not raise the scene reader requirement.");
        var instance=(await game.PlacePrefab(s.Tools,s.Tools.Status().Revision,prefab.Name,digest,[new()],s.Token)).Instances;
        ulong root=instance.FirstId, light=root+1;
        s.Refresh();
        PlacementBook.Difference[] Changes()
        {
            s.Refresh();
            return s.Placements.Compare(s.Placements.Origin(root)!);
        }
        void CheckInitial()
        {
            using var branch=p.CapturePrefab(Stamp(),root,prefab.Name,prefab.Id);
            Require(branch.Encode().SequenceEqual(canonical),"The original node flags changed during placement or recovery.");
            Require(Changes().Length==0 && p.Find(light).LightProfile==beam &&
                p.GetScriptFields(light,1701).Single(f=>f.Id==2).Target==light+1 &&
                p.GetScriptFields(light+1,1701).Single().Target==light,"Failed to restore the placement baseline.");
        }
        CheckInitial();
        var added=p.CreateBatch(Stamp(),[new("Unrelated object",Parent:light)]);
        var world=p.Find(added).World;
        var extra=Changes().Single();
        Require(extra.Object==added && extra.Kind=="Added branch","The added branch did not appear.");
        extra.Restore!();
        Require(p.Find(added).Parent==0 && p.Find(added).World==world,"Detachment changed the extra branch.");
        CheckInitial();
        p.Undo(Stamp());
        Require(p.Find(added).Parent==light,"Undo did not reattach the branch.");
        p.Undo(Stamp());
        var lamp=p.Find(light);
        p.SetComponents(Stamp(),light,null,null,lamp.Light,new(.19f,.32f,false));
        var changed=Changes().Single();
        Require(changed.Kind=="Light" && changed.Initial.Contains("Moving") && changed.Current.Contains("Stationary"),
            "The spot and mobility were omitted from the comparison.");
        changed.Restore!();
        CheckInitial();
        p.SetComponents(Stamp(),light,null,null,null);
        Changes().Single().Restore!();
        CheckInitial();
        p.Undo(Stamp());
        Require(p.Find(light).Light==null,"Restoration left an intermediate point light in history.");
        p.Redo(Stamp());
        p.SetScripts(Stamp(),light,[]);
        Changes().Single().Restore!();
        CheckInitial();
        p.Undo(Stamp());
        Require(p.Find(light).Scripts.Length==0,"Attachment and field restoration split into multiple edits.");
        p.Redo(Stamp());
        p.Erase(Stamp(),light);
        var missing=Changes();
        Require(missing.Length==2 && missing.All(d=>d.Restore!=null),"Missing placement members were not recoverable.");
        await s.Save();
        var disk=SceneStorage.Read(game.Scene).Scene;
        var index=Directory.EnumerateFiles(Path.Combine(game.Root,"Settings","Placement"),disk.Digest+".json",
            SearchOption.AllDirectories).Single();
        var metadata=File.ReadAllBytes(index);
        var latest=JsonSerializer.Deserialize<PlacementData.Manifest>(metadata,PlacementData.Options)!;
        Require(latest.Version==3 && latest.Records.Single().Members[2].NodeData?.GetProperty("hoverable").GetBoolean()==false,
            "The sealed placement did not record local flags.");
        var member=latest.Records.Single().Members[1];
        Require(latest.Records.Single().ExactLights==true &&
                member.NodeData?.GetProperty("light").GetProperty("spot").GetProperty("innerRadians").GetDouble()==
                    Math.BitIncrement((double)beam.InnerRadians),"The saved placement rounded a native beam.");
        // Earlier v3 manifests had node flags but no extra lamp data.
        var oldNode=JsonNode.Parse(member.NodeData!.Value.GetRawText())!.AsObject();
        oldNode.Remove("light");
        var oldRow=member with {NodeData=JsonSerializer.SerializeToElement(oldNode)};
        var v3=latest with {Records=latest.Records.Select(r=>r with {
            ExactLights=null,Members=r.Members.Select(row=>row.Id==light ? oldRow : row).ToArray()}).ToArray()};
        v3=v3 with {Proof=PlacementData.Proof(v3)};
        File.WriteAllBytes(index,JsonSerializer.SerializeToUtf8Bytes(v3,PlacementData.Options));
        var repaired=s.Placements.Read(disk);
        Require(repaired.Records.Single().ExactLights==true &&
            s.Placements.Store(disk,repaired,false,s.Token)!=null && File.ReadAllBytes(index).SequenceEqual(metadata),
            "An old placement did not recover its lamp data from the exact source.");
        // A previously saved baseline has no node data. Supply it only
        // from the original asset, checking both the digest and identity.
        var legacy=latest with {Version=2,Records=latest.Records.Select(r=>r with {
            ExactLights=null,Members=r.Members.Select(row=>row with {NodeData=null}).ToArray()}).ToArray()};
        legacy=legacy with {Proof=PlacementData.Proof(legacy)};
        File.WriteAllBytes(index,JsonSerializer.SerializeToUtf8Bytes(legacy,PlacementData.Options));
        Require(s.Placements.Read(disk).Records.Single().Members[1].NodeData?.GetProperty("selectable").GetBoolean()==false,
            "Could not recover a legacy baseline from the matching source.");
        edited["objects"]![0]!["hoverable"]=false;
        File.WriteAllBytes(original,JsonSerializer.SerializeToUtf8Bytes(edited));
        var pending=s.Placements.Read(disk);
        Require(pending.Records.Single().Members.All(row=>row.NodeData==null) &&
            pending.Records.Single().PendingNodes==true,"A revised prefab supplied another revision's node data.");
        Require(s.Placements.Store(disk,pending,false,s.Token)!=null,
            "An unchanged scene could not preserve its pending baseline.");
        void CheckUnresolved()
        {
            var deleted=Changes();
            Require(deleted.Length==2 && deleted.All(change=>change.Kind=="Object" && change.Restore==null &&
                    change.Current.Contains("original",StringComparison.OrdinalIgnoreCase)),
                "An unresolved legacy placement offered to recreate members without their original node properties.");
        }
        await s.Open(game.Scene);
        CheckUnresolved();
        var unavailable=Path.Combine(folder,"Unavailable.cosmicprefab");
        File.Move(original,unavailable);
        try
        {
            await s.Open(game.Scene);
            CheckUnresolved();
            p.Rename(Stamp(),root,"Still editable");
            Changes().Single(d=>d.Kind=="Name").Restore!();
            CheckUnresolved();
            await s.Save();
        }
        finally { File.Move(unavailable,original); }
        File.WriteAllBytes(original,canonical);
        var recovered=s.Placements.Read(disk);
        Require(recovered.Records.Single().PendingNodes==null &&
            recovered.Records.Single().Members[2].NodeData?.GetProperty("hoverable").GetBoolean()==false,
            "Returning the original did not recover an unresolved legacy placement.");
        Require(s.Placements.Store(disk,recovered,false,s.Token)!=null && File.ReadAllBytes(index).SequenceEqual(metadata),
            "The original node data did not survive an unchanged-scene save.");
        // A self-contained baseline must work even with no source on disk.
        File.Move(original,unavailable);
        try
        {
            await s.Open(game.Scene);
            Changes().First().Restore!();
            CheckInitial();
            p.Undo(Stamp());
            Require(Changes().Length==2,"A source-free restoration was not a single undo.");
            await s.Save();
        }
        finally { File.Move(unavailable,original); }
        // Restore the sealed placement with the canonical source absent.
        File.WriteAllBytes(original,JsonSerializer.SerializeToUtf8Bytes(edited));
        await s.Open(game.Scene);
        Changes().First().Restore!();
        File.WriteAllBytes(original,canonical);
        CheckInitial();
        s.Placements.Replace(v3.Records);
        var unknownLamp=Changes().Single();
        Require(unknownLamp.Kind=="Light" && unknownLamp.Restore==null &&
                unknownLamp.Current.Contains("unavailable",StringComparison.OrdinalIgnoreCase),
            "An old baseline claimed equality despite missing the original beam.");
        s.Placements.Replace(latest.Records);
        CheckInitial();
        p.Undo(Stamp());
        Require(Changes().Length==2,"A restored branch could not be undone as a unit.");
        p.Redo(Stamp());
        CheckInitial();
        await s.Save();
        await s.Open(game.Scene);
        CheckInitial();
        Require(ProjectInspection.Inspect(game.Manifest).SceneFormat==11,"Saved node flags were not inspectable.");
        Console.WriteLine("Placement comparison, legacy recovery, node flags, script links, spotlight profiles, undo and reopen passed.");
        await VerifyDocumentCopies(s,root);
        var book=new TakeLibrary(s);
        var first=book.Publish(Take.New("Beacon sweep",null),null,s.Tools.Status().Revision,s.Token);
        var generated=game.ReadScript(first.Source);
        Require(GameWorkspace.Generator("\uFEFF"+generated.Text)==GeneratedSource.Timeline,"Timeline marker not recognized.");
        Reject(()=>game.WriteScript(generated.Path,generated.Digest,"// Removed generated controller"),"Generated timeline");
        var hand=game.ReadScript("Scripts/Beam.cs");
        var saved=game.WriteScript(hand.Path,hand.Digest,hand.Text+"\n// Independent handwritten file");
        Reject(()=>game.WriteScript(hand.Path,saved.Digest,generated.Text),"Generated timeline");
        var updated=book.Publish(first.Take with {Name="Sweep again"},first,s.Tools.Status().Revision,s.Token);
        Require(book.Open(updated.Take.Id,s.Token).Digest==updated.Digest,"The timeline publisher could not update a controller.");
        game.VerifyTimelines(null,s.Token);
        string controller=Path.Combine(game.Root,updated.Source);
        var good=game.ReadScript(updated.Source);
        File.WriteAllText(controller,good.Text.ReplaceLineEndings("\r\n"),new System.Text.UTF8Encoding(true));
        game.VerifyTimelines(null,s.Token);
        File.AppendAllText(controller,"\n// local changes\n");
        var modified=game.ReadScript(updated.Source);
        var pair=game.CompareTimeline(modified.Path,modified.Text,null);
        Require(!pair.Matches && pair.Text==good.Text,"Comparison did not recover the generated version.");
        try {game.VerifyTimelines(null,s.Token);throw new Exception("Export accepted divergent controller text.");}
        catch (InvalidDataException ex) when (ex.Message.Contains("differ",StringComparison.Ordinal)) {}
        Require(game.ReadScript(updated.Source)==modified,"Review overwrote a modified controller.");
        Console.WriteLine("Generated code protection, publisher, comparison, BOM, line endings and export preflight passed.");
    }

    private static async Task VerifyDocumentCopies(Session s,ulong root)
    {
        var game=s.Game!;
        var p=s.Project;
        var tools=s.Tools;
        string Stamp()=>tools.Status().Revision;
        Directory.CreateDirectory(game.Saves);
        var home=SceneStorage.Read(game.Scene).Scene;
        var level=await game.CreateLevel(tools,Stamp(),"none","Harbour",false,s.Token);
        var edit=tools.EditLevels(game.Id,Stamp());
        var registered=game.ReadLevel(edit,level.Id).Scene;
        await s.Placements.Remember(registered,s.Placements.Snapshot(),level.Id);

        async Task Interrupted(string name)
        {
            p.Rename(p.State.Revision,root,name);
            s.Refresh();
            using var recovery=new Recovery(p,s.Options,s.Token,s.Report,s.Placements);
            var value=s.Versions.SavedState;
            recovery.Poll(value,true,p.State.Revision,0);
            recovery.Poll(value,true,p.State.Revision,RecoverySchedule.QuietMs);
            Require(recovery.Busy,"Expected an in-progress recovery capture.");
            await Task.Run(recovery.Dispose);
        }
        await Interrupted("Edited Start");
        await s.Open(registered.FileName,discardAt:Stamp());
        Require(p.State.EditLevelId==level.Id && s.Placements.Origin(root)!=null,"Registered level identity was lost.");
        await Interrupted("Edited Harbour");
        var saved=await tools.SaveCopy(Stamp(),s.Token);
        var mcp=tools.Copy(saved.File);
        await s.Open(mcp.FileName,copyDigest:mcp.Digest,discardAt:Stamp());
        Require(p.State.EditLevelId==level.Id && s.Placements.Origin(root)!=null &&
            s.Placements.Compare(s.Placements.Origin(root)!).Single().Kind=="Name","MCP copy discarded the level or comparison.");
        var start=tools.ExportLevels(Stamp());
        Require(start.Document==level.Id && game.CaptureExport(start,s.Token).Document==level.Id,
            "The copied secondary level became Start during export.");
        p.Play(p.State.Revision);
        Require(p.State.LevelId==level.Id,"Play launched the copy as Start.");
        p.Stop(p.State.Revision);
        s.Refresh();
        using var store=new RecoveryStore(s.Options);
        var offers=store.Candidates(s.Token);
        Require(offers.Length==2,"Interrupted sessions were merged.");
        var copies=offers.ToDictionary(scene=>s.Placements.Read(scene,true).Level!.Value);
        foreach (var id in new[]{0u,level.Id})
        {
            var disk=copies[id];
            await s.Open(disk.FileName,disk,Stamp());
            Require(s.Dirty && s.Document==null && p.State.EditLevelId==id && s.Placements.Origin(root)!=null &&
                p.Find(root).Name==(id==0 ? "Edited Start" : "Edited Harbour"),
                "Restoration lost the active document, edit or comparison, or granted write access.");
        }
        var output=Path.Combine(game.Saves,"Independent.scene.json");
        await s.Save(output);
        await s.Open(output,discardAt:Stamp());
        Require(p.State.EditLevelId==level.Id && s.Placements.Origin(root)!=null,"Save As lost recovery provenance.");
        for (int i=0;i<5;i++)
        {
            p.Rename(p.State.Revision,root,"Harbour "+i);
            s.Refresh();
            await s.Save();
        }
        var area=Path.Combine(game.Root,"Settings","Placement");
        Require(Directory.EnumerateDirectories(area).All(dir=>Directory.GetFiles(dir,"*.json").Length<=2),
            "Distinct saves retained unbounded placement snapshots.");
        string unknown=Path.Combine(game.Saves,"Unknown.scene.json");
        File.Copy(output,unknown);
        try {await s.Open(unknown);throw new Exception("Unidentified scene silently assumed the Start role.");}
        catch (UnresolvedLevel) {}
        await s.Open(unknown,asLevel:level.Id);
        Require(p.State.EditLevelId==level.Id && SceneStorage.Matches(registered) && SceneStorage.Matches(home),
            "Assigning a detached copy changed the registered document.");
        await s.Open(game.Scene);
        Console.WriteLine("Independent crash sessions, registered levels, MCP and local copies, play, export and retention passed.");
    }
}

using Cosmic.Tools;
using System.IO;

namespace Cosmic.StudioChecks;

[Script(108234),RequiresSound(41)]
public sealed class BrakeSensor : Behaviour
{
    [Expose(7,Asset=AssetKind.Sound)] public AssetReference Brake;
    public override void OnStart(ScriptContext item)
    {
        if (Brake.IsSet) item.Sound.Play(Brake.Id,true);
    }
}

internal static partial class Checks
{
    private static void AudioBankChecks(string output)
    {
        var root=Directory.CreateDirectory(Path.Combine(output,"Bank-"+Guid.NewGuid().ToString("N"))).FullName;
        var game=GameWorkspace.Create(Path.Combine(root,"Delivery & Σ"),"Freight",ProjectTemplate.Empty);
        string Silence(string name,uint frames)=>
            Cosmic.TestAssets.SilentWave.Write(Path.Combine(root,name+".wav"),frames,overwrite:true);
        static void Deny(Action attempt,string detail)
        {
            try { attempt(); }
            catch (Exception e) when (e is IOException or ArgumentException or InvalidDataException or InvalidOperationException
                or ModelContextProtocol.McpException)
            {
                if (!e.ToString().Contains(detail,StringComparison.OrdinalIgnoreCase)) throw;
                return;
            }
            throw new InvalidOperationException("Accepted invalid sound edit "+detail);
        }

        string source=Silence("Voice",1200);
        string wheel=Silence("Wheel",1357);
        string music=Silence("Hold",2295);
        var assembly=typeof(BrakeSensor).Assembly;
        using var project=new Project(game.Id,game.Scene,assembly,true,catalogFile:game.Assets);
        var tools=new SceneTools(project,game.Saves,null,project.Actions,null);
        WaveReview Run(BankEdit edit,string? fingerprint=null)=>
            game.StudioSounds(tools,tools.Status().Revision,edit,fingerprint,default,_=>{});
        BankEdit initial=BankEdit.Install([new WaveSource(41,"Warnings",source),
            new WaveSource(42,"Brake",wheel) { Storage=SoundStorage.Mapped },new WaveSource(1,"Retire",music)],8);
        var preview=Run(initial);
        Require(project.Sounds==null && !File.Exists(game.AudioFile),"Review published a bank");
        var first=Run(initial,preview.Fingerprint);
        Require(project.Sounds?.FileHash==first.FileHash && first.MappedBytes==1357*4 &&
                game.AudioStatus(first.FileHash).State=="current","Initial bank not active");
        Deny(()=>Run(initial),"already contains");
        project.CreateBatch(project.State.Revision,[new("Driver",Scripts:[108234],Fields:[ScriptField.Asset(108234,7,42)])]);
        ulong driver=project.At(project.State.Count-1).Id;
        Require(project.DescribeScript(108234).Single().Asset==AssetKind.Sound &&
                project.SoundUses().Count==2,"Typed sound metadata was lost");
        Span<ulong> ids=stackalloc ulong[1];
        Require(project.AssetUsers(AssetKind.Sound,42,0,ids).Count==1 && ids[0]==driver,"Missing asset user");
        Deny(()=>project.SetScriptFields(project.State.Revision,driver,108234,[ScriptField.Asset(108234,7,77)]),"sound");
        var prefabs=Directory.CreateDirectory(game.Prefabs).FullName;
        using (var prefab=project.CapturePrefab(project.State.Revision,driver,"Freight"))
        {
            File.WriteAllBytes(Path.Combine(prefabs,"Van.cosmicprefab"),prefab.Encode());
            using var mapped=project.RemapPrefab(project.State.Revision,prefab,[
                new(AssetKind.Script,108234,108234),new(AssetKind.Sound,42,41)]);
            Deny(()=>project.RemapPrefab(project.State.Revision,prefab,[
                new(AssetKind.Script,108234,108234),new(AssetKind.Sound,42,777)]),"sound");
        }
        project.Play(project.State.Revision);
        project.Advance(project.State.Revision,1);
        Deny(()=>project.ReplaceSounds(project.State.Revision,first.FileHash,game.AudioFile),"Edit");
        // Use the last saved scene for the user profile. The live editor
        // assembly also contains independent test games with their own state.
        using var priorGame=new Project(game.Id,game.Scene,catalogFile:game.Assets);
        game.LoadSounds(priorGame);
        priorGame.Play(priorGame.State.Revision);
        priorGame.Advance(priorGame.State.Revision,2);
        var saved=priorGame.CaptureState(priorGame.State.Revision);
        priorGame.Stop(priorGame.State.Revision);
        var user=Directory.CreateDirectory(Path.Combine(game.Root,"UserData")).FullName;
        var slot=GameSaveSlot.OpenProfile(user,"qa",game.Id,7);
        var written=slot.Commit(default,saved);
        project.Stop(project.State.Revision);

        BankEdit recook=new(true,[],[],[],[],0);
        var unchanged=Run(recook);
        Require(unchanged.Checkpoints is [{Compatible:true,Slot:"7",Profile:"qa"}] &&
                unchanged.References.Length>=4 && unchanged.FileHash==first.FileHash,"Missing saved mixer or prefab uses");
        var prohibited=recook with { Retire=[42] };
        var blocked=Run(prohibited);
        Require(blocked.Missing.SequenceEqual(["42"]),"Retirement skipped typed references");
        Deny(()=>Run(prohibited,blocked.Fingerprint),"missing sound");
        var edit=recook with { Add=[new WaveSource(0,"Reverse",source)],
            Replace=[new WaveSource(42,"Brake",music) { Storage=SoundStorage.Mapped }],Retire=[1], Voices=16 };
        var approved=Run(edit);
        Require(approved.Checkpoints is [{Compatible:false}] && approved.Retired.SequenceEqual(["1"]) &&
                approved.Clips.Select(x=>x.Id).SequenceEqual(["2","41","42"]),"IDs were renumbered or reused");
        Silence("Hold",2599);
        Deny(()=>Run(edit,approved.Fingerprint),"changed");
        var replacement=Run(edit);
        Deny(()=>game.StudioSounds(tools,tools.Status().Revision,edit,replacement.Fingerprint,default,_=>{},
            ()=>Silence("Hold",2655)),"changed");
        Require(project.Sounds?.FileHash==first.FileHash && game.AudioStatus(first.FileHash).Fresh,
                "A late source edit changed the installed bank");
        Silence("Hold",2599);
        // Verify that a save made after review also invalidates publication.
        written=slot.Commit(written.Revision,saved);
        Deny(()=>Run(edit,replacement.Fingerprint),"changed");
        replacement=Run(edit);
        Deny(()=>game.StudioSounds(tools,tools.Status().Revision,edit,replacement.Fingerprint,default,_=>{},
            ()=>project.CreateBatch(project.State.Revision,[new("Late edit")])),"stale scene revision");
        Require(project.Sounds?.FileHash==first.FileHash && game.AudioStatus(first.FileHash).Fresh,
                "A late scene edit changed the installed bank");
        replacement=Run(edit);
        string sidecar=Path.Combine(game.Root,"Assets","Audio","Sources","Keep.txt");
        File.WriteAllText(sidecar,"Unrelated file");
        if (OperatingSystem.IsWindows())
        {
            bool refused=false;
            using (var pin=new FileStream(game.AudioFile,FileMode.Open,FileAccess.Read,FileShare.Read))
            {
                try { Run(edit,replacement.Fingerprint); }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException or ModelContextProtocol.McpException)
                {
                    refused=true;
                }
            }
            Require(refused && project.Sounds?.FileHash==first.FileHash && game.AudioStatus(first.FileHash).Fresh,
                    "Publication failure did not restore the previous recipe and bank");
        }
        var final=Run(edit,replacement.Fingerprint);
        Require(project.Sounds?.FileHash==final.FileHash && File.ReadAllText(sidecar)=="Unrelated file" &&
                project.Sounds.Voices==16 && project.Sounds.TryFind(42,out var brake) && brake.Frames==2599 &&
                slot.Read().Revision==written.Revision,"Existing project or prior checkpoint was damaged");
        Deny(()=>Run(recook with { Add=[new WaveSource(1,"Reuse",music)] }),"retired");
        project.Play(project.State.Revision);
        Require(project.ReadSound(project.State.Revision).Last.Active==1,"Updated asset unavailable on Play");
        project.Stop(project.State.Revision);

        var selection=tools.ExportLevels(tools.Status().Revision);
        Require(game.CaptureExport(selection,default).Audio==final.FileHash,"Export did not pin the installed audio");
        string receipt=Path.Combine(game.Root,"Assets","Audio","Revision.json");
        string legacy=Path.Combine(root,"Receipt.json");
        File.Move(receipt,legacy);
        Require(game.AudioStatus(final.FileHash).State=="unverified" &&
                game.CaptureExport(selection,default).Audio==final.FileHash && !File.Exists(receipt),
                "A matching legacy bank could not export without mutating its sources");
        File.Move(legacy,receipt);

        string folder=Path.GetDirectoryName(sidecar)!;
        File.Copy(wheel,Path.Combine(folder,"41.wav"),true);
        Require(game.AudioStatus(final.FileHash).Changed.Contains("41.wav"),"WAVE revision missing");
        Deny(()=>game.CaptureExport(selection,default),"changed");
        var dirty=Run(recook);
        var fixedBank=Run(recook,dirty.Fingerprint);
        Require(fixedBank.FileHash!=final.FileHash && game.AudioStatus(fixedBank.FileHash).Fresh,"Recook failed");
        File.AppendAllText(Path.Combine(folder,"Bank.json"),"\n");
        Require(game.AudioStatus(fixedBank.FileHash).Changed.Contains("Bank.json"),"Recipe revision missing");
        Deny(()=>game.CaptureExport(tools.ExportLevels(tools.Status().Revision),default),"changed");
        var rebuilt=game.RecookSounds(fixedBank.FileHash.ToUpperInvariant(),default);
        Require(rebuilt.FileHash==fixedBank.FileHash && game.AudioStatus(rebuilt.FileHash).Fresh,
                "Byte-identical recook did not refresh the source receipt");
        var dialogue=Enumerable.Range(0,257).Select(i=>new WaveSource(0,$"Γραμμή {i:D3}",source)
            { Storage=SoundStorage.Auto }).ToArray();
        var expanded=recook with { Add=dialogue };
        var large=Run(expanded);
        var reverse=Run(expanded with { Add=dialogue.Reverse().ToArray() });
        Require(large.Fingerprint==reverse.Fingerprint && large.Clips.Length==260,"Selection order changed IDs or blocked dialogue");
        Run(expanded,large.Fingerprint);
        Require(game.SoundInventory(project.Sounds!.FileHash,default).Clips.Length==260,"Large recipe did not reopen");
        Console.WriteLine("Audio editing passed 260 clips, typed references, prefabs, saves, rollback, source freshness and export pinning");
    }
}

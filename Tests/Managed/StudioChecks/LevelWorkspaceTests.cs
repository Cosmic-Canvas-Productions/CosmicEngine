using Cosmic.Tools;
using ModelContextProtocol;
using System.IO;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task TestLevelWorkspace(string root)
    {
        new WindowsProfile("At capacity",false,false,128,0,null).Validate();
        foreach (var unreachable in new uint[] { 129,4096 })
        {
            try { new WindowsProfile("Unreachable",false,false,unreachable,0,null).Validate(); }
            catch (InvalidDataException ex) when (ex.Message.Contains("128",StringComparison.Ordinal)) { continue; }
            throw new InvalidOperationException($"Build profile accepted {unreachable} additional levels");
        }
        if (Path.Exists(root)) throw new IOException("Choose a fresh workspace for level checks");
        Directory.CreateDirectory(root);
        var game=GameWorkspace.Create(Path.Combine(root,"Night & Ω"),"Gate",ProjectTemplate.DeskFan);
        string rotor=Path.Combine(game.Scripts,"Rotor.cs");
        File.WriteAllLines(rotor,File.ReadAllLines(rotor).Where(line=>
            !line.StartsWith("// Exported copies keep",StringComparison.Ordinal) && line!="[assembly: SaveOnExit(0)]"));
        File.WriteAllText(Path.Combine(game.Scripts,"Service.cs"),"""
            using Cosmic;
            [Script(2)]
            public sealed class Service : Behaviour
            {
                public override void OnStart(ScriptContext item)
                {
                    if (!item.Levels.Enabled) return;
                    if (item.Levels.Current==1 && item.GameTick==0 && !item.Levels.TryPrepare(0))
                        throw new Exception("No start scene");
                    if (item.Levels.Current==0 && item.GameTick==3 && !item.Levels.TryPrepare(1))
                        throw new Exception("No return");
                }
                public override void FixedUpdate(ScriptContext item)
                {
                    if (item.GameTick==3 && !item.Levels.TryEnter(0) ||
                        item.GameTick==8 && !item.Levels.TryEnter(1))
                        throw new Exception("Entry failed");
                }
            }
            """);
        using var source=new ScriptSource(game.AssemblyPath,deferred:true);
        using var project=new Project(game.Id,game.Scene,catalogFile:game.Assets);
        var tools=new SceneTools(project,game.Saves,null,project.Actions,null,source);
        var activation=await game.Start(tools);
        Require(activation.Succeeded,activation.Output+activation.Issue);
        string Stamp()=>tools.Status().Revision;
        Revision Now()=>project.State.Revision;
        LevelEdit Edit()=>tools.EditLevels(game.Id,Stamp());
        string Index()=>Edit().Version;
        string assets=Path.GetDirectoryName(game.Scene)!;
        string levels=Path.Combine(assets,"Levels");
        string manifest=Path.Combine(assets,"Game.levels.json");
        string Scene(uint id)=>game.LevelFile(Edit(),id);
        int rejected=0;
        async Task Refuse(Func<Task> run,string why="")
        {
            try { await run(); }
            catch (Exception problem) when (problem is InvalidOperationException or ArgumentException or
                IOException or InvalidDataException or UnauthorizedAccessException or McpException or OperationCanceledException)
            {
                Require(problem.Message.Contains(why,StringComparison.OrdinalIgnoreCase),
                    "Unexpected refusal. "+problem);
                ++rejected;
                return;
            }
            throw new Exception("Unexpected success. "+why);
        }
        void Deny(Action action,string why="")=>Refuse(()=>{ action();return Task.CompletedTask; },why)
            .GetAwaiter().GetResult();

        project.Rename(Now(),1,"Day");
        project.SetScripts(Now(),2,[2]);
        var file=SceneStorage.Read(game.Scene).Scene;
        var saved=game.SaveLevel(tools,Stamp(),Index(),0,file,default);
        Require(saved.Warning==null && SceneStorage.Matches(saved.Scene),"Starting scene did not save");
        byte[] home=File.ReadAllBytes(game.Scene);
        project.Rename(Now(),1,"Night");
        var oldState=project.State;
        var token=Stamp();
        var original=game.Capture().Digest;
        foreach (var bad in new[] { "",new string('x',81)," Start","Start","Bad\nname","Name ","\ud800" })
            await Refuse(()=>game.CreateLevel(tools,token,"none",bad,false,default));
        await Refuse(()=>game.CreateLevel(tools,token,"none","Canceled",false,new(true)),"cancel");
        Require(!File.Exists(manifest),"Invalid level created the registry");

        // A second editor loaded the previous index before the first add.
        using var peer=new Project(game.Id,game.Scene,catalogFile:game.Assets);
        var peerTools=new SceneTools(peer,null,null,peer.Actions,null);
        var first=await game.CreateLevel(tools,token,"none","Night shift",false,default);
        string idOne=first.Version;
        Require(first is { Id:1,Warning:null } && first.State.Revision==Stamp() && Stamp()!=token &&
            Index()==idOne && project.State==(oldState with { EditLevelId=0 }) && project.GameLevels.Count==1 &&
            project.Find(1).Name=="Night" && File.ReadAllBytes(game.Scene).SequenceEqual(home),"Cloning edited the source");
        await Refuse(()=>game.CreateLevel(peerTools,peerTools.Status().Revision,"none","Late",true,default),"changed on disk");
        await Refuse(()=>game.CreateLevel(tools,token,idOne,"Old revision",true,default),"Stale");
        await Refuse(()=>game.CreateLevel(tools,Stamp(),"none","Old list",true,default),"level list changed");
        await Refuse(()=>game.CreateLevel(tools,Stamp(),idOne,"night SHIFT",false,default),"already uses");
        await Refuse(()=>game.RenameLevel(tools,Stamp(),idOne,0,"Start again",default),"registered");
        using (game.Lease())
            await Refuse(()=>game.CreateLevel(tools,Stamp(),idOne,"Busy",true,default));
        project.Undo(Now());
        Require(project.Find(1).Name=="Day","Registration discarded undo");
        project.Redo(Now());
        Require(project.Find(1).Name=="Night","Registration discarded redo");
        string next=Path.Combine(levels,"2.scene.json");
        if (OperatingSystem.IsWindows())
        {
            // The new scene can move, but the index cannot replace its
            // open predecessor. The staged scene must be rolled back.
            byte[] baseline=File.ReadAllBytes(manifest);
            using (File.OpenRead(manifest))
                await Refuse(()=>game.CreateLevel(tools,Stamp(),idOne,"Locked",true,default));
            Require(!File.Exists(next) && baseline.SequenceEqual(File.ReadAllBytes(manifest)) &&
                project.GameLevels.Count==1 && Index()==idOne,"Failed publication left a visible level");
        }
        File.WriteAllText(next,"Never replace this unregistered file");
        var blank=await game.CreateLevel(tools,Stamp(),idOne,"Empty",true,default);
        Require(blank.Id==3 && File.ReadAllText(next)=="Never replace this unregistered file",
            "A new scene replaced a pre-existing file");
        var empty=game.ReadLevel(Edit(),blank.Id);
        using (var document=project.PrepareScene(Now(),empty.Bytes))
            Require(document.ObjectCount==1,"Expected a single default camera");
        var registry=File.ReadAllBytes(manifest);
        File.AppendAllText(manifest," ");
        try
        {
            await Refuse(()=>game.RenameLevel(tools,Stamp(),blank.Version,1,"Changed",default),"changed on disk");
            Deny(()=>game.ReadLevel(Edit(),1),"changed on disk");
        }
        finally { File.WriteAllBytes(manifest,registry); }
        var originalScene=File.ReadAllBytes(Scene(1));
        string old=Stamp();
        string one=Scene(1);
        var renamed=await game.RenameLevel(tools,old,blank.Version,1,"Blue harbour Ω",default);
        Require(renamed.Id==1 && Index()==renamed.Version && Stamp()!=old && one==Scene(1) &&
            project.GameLevels[0]==new GameLevel(1,"Blue harbour Ω") && File.ReadAllBytes(one).SequenceEqual(originalScene),
            "Renaming a level changed the file or failed to publish");
        await Refuse(()=>game.RenameLevel(tools,Stamp(),Index(),3,"BLUE HARBOUR Ω",default),"already uses");
        Require(game.RegisteredDocument(Edit(),one)==1 &&
            game.RegisteredDocument(Edit(),game.Scene)==0 &&
            game.RegisteredDocument(Edit(),next)==null,"Unregistered source acquired write permission");

        DiskScene Open(uint id)
        {
            var copy=game.ReadLevel(Edit(),id);
            using var pending=project.PrepareScene(Now(),copy.Bytes);
            tools.InstallScene(pending,id);
            return copy.Scene;
        }
        var active=Open(1);
        Require(tools.Status().EditLevelId=="1" && project.Find(1).Name=="Night","Wrong document after opening");
        Deny(()=>game.SaveLevel(tools,Stamp(),Index(),1,saved.Scene,default),"open this level");
        Deny(()=>game.SaveLevel(tools,Stamp(),Index(),0,active,default),"open this level");
        project.Rename(Now(),1,"Unsaved night");
        project.Select(Now(),1);
        string previous=Stamp();
        var edit=project.State;
        ulong digest=project.WorldDigest(Now());
        project.Play(Now());
        Require(project.State is { EditLevelId:1,LevelId:1,RunTick:0 },"Play did not start in the open level");
        await Refuse(()=>game.CreateLevel(tools,Stamp(),renamed.Version,"During play",true,default),"Stop play");
        project.Advance(Now(),3);
        Require(project.Find(1).Name=="Day" && project.State is { LevelId:0,EditLevelId:1,RunTick:3 },
            "Going to ID zero from a secondary level did not load the saved start scene");
        project.Advance(Now(),5);
        Require(project.State is { LevelId:1,RunTick:8 } && project.Find(1).Name=="Unsaved night",
            "A return to the edit level used stale disk bytes");
        project.Advance(Now(),4);
        ulong finish=project.WorldDigest(Now());
        project.Stop(Now());
        Require(project.WorldDigest(Now())==digest && project.State.EditLevelId==1 &&
            project.State.Selection==edit.Selection && project.State.CanUndo && Stamp()!=previous,
            "Stopping secondary play damaged the edit session");
        project.Play(Now());
        var replay=InputReplay.Capture(project.Actions,new TickInput[12],finish);
        Require(project.AdvanceReplay(Now(),replay)==finish,"Replay from a secondary scene diverged");
        project.Stop(Now());
        project.Undo(Now());
        Require(project.Find(1).Name=="Night","Undo across secondary play failed");
        project.Redo(Now());
        Require(project.Find(1).Name=="Unsaved night","Redo across secondary play failed");

        // A live export must install the unsaved document only in the
        // edited slot. A stale input or incompatible checkpoint policy
        // cannot publish a game. No source file is written by export.
        var inputs=game.CaptureExport(tools.ExportLevels(Stamp()),default);
        Require(inputs.Document==1 && inputs.SavedHome!=null && inputs.Levels.Length==2,"Export forgot its home input");
        string failed=Path.Combine(root,"Rejected");
        string export=Path.Combine(root,"Together");
        File.AppendAllText(game.Scene," ");
        try
        {
            await Refuse(()=>game.Export(tools,Stamp(),inputs.Digest,failed,default),"sources changed");
        }
        finally { File.WriteAllBytes(game.Scene,home); }
        try
        {
            await Refuse(()=>game.Export(tools,Stamp(),inputs.Digest,failed,default,step=>
            {
                if (step==ExportStep.Publish) File.AppendAllText(Scene(3)," ");
            }),"sources changed");
        }
        finally { File.WriteAllBytes(Scene(3),empty.Bytes); }
        string code=File.ReadAllText(rotor);
        try
        {
            File.WriteAllText(rotor,code.Replace("[Script(1)]","[assembly: SaveOnExit(0)]\n[assembly: SaveOnCheckpoint(1)]\n[Script(1)]",StringComparison.Ordinal));
            string policy=game.CaptureExport(tools.ExportLevels(Stamp()),default).Digest;
            await Refuse(()=>game.Export(tools,Stamp(),policy,failed,default),"Automatic checkpoints");
        }
        finally { File.WriteAllText(rotor,code); }
        Require(!Path.Exists(failed) && !Directory.EnumerateDirectories(root,".cosmic-game-*").Any(),
            "Canceled route export leaked a game");
        var build=await game.Export(tools,Stamp(),inputs.Digest,export,default);
        Require(build.Sources==inputs.Digest && build.Verification.Contains("Verified 2 additional levels") &&
            File.ReadAllBytes(Path.Combine(export,"Assets","Game.scene.json")).SequenceEqual(home) &&
            File.ReadAllBytes(game.Scene).SequenceEqual(home) && File.ReadAllBytes(one).SequenceEqual(originalScene),
            "Wrong home scene in a multi-level export");
        using (var json=JsonDocument.Parse(File.ReadAllBytes(Path.Combine(export,"Assets","Levels","1.scene.json"))))
            Require(json.RootElement.GetProperty("objects").EnumerateArray().Single(item=>
                item.GetProperty("id").GetString()=="1").GetProperty("name").GetString()=="Unsaved night",
                "The exporter lost the live document");
        File.AppendAllText(one," ");
        try { Deny(()=>game.SaveLevel(tools,Stamp(),Index(),1,active,default),"changed on disk"); }
        finally { File.WriteAllBytes(one,originalScene); }
        var update=game.SaveLevel(tools,Stamp(),Index(),1,active,default);
        Require(update.Warning==null && SceneStorage.Matches(update.Scene) &&
            update.Scene.Backup!=null && File.ReadAllBytes(update.Scene.Backup).SequenceEqual(originalScene),
            "The previous level was lost");
        Open(0);
        Require(project.Find(1).Name=="Day" && project.State.EditLevelId==0,"Start scene overwritten");
        Open(1);
        Require(project.Find(1).Name=="Unsaved night" && !project.State.CanUndo,"The saved level did not reopen");
        Deny(()=>game.SaveLevel(tools,Stamp(),Index(),1,active,default),"changed on disk");
        using var reopened=new Project(game.Id,game.Scene,catalogFile:game.Assets);
        Require(reopened.GameLevels.SequenceEqual(project.GameLevels) && reopened.State.EditLevelId==0 &&
            game.Capture().Digest==original && File.ReadAllBytes(game.Scene).SequenceEqual(home) &&
            !Directory.EnumerateFiles(assets,"*.part",SearchOption.AllDirectories).Any(),
            "The project did not reopen cleanly");
        Console.WriteLine($"Level workspace passed {rejected} rejections, two editors, clone, blank, rename, " +
            $"undo, play at ID 1, return, replay, unsaved level export, backups and reopen. Route={finish:x16}");
    }
}

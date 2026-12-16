using Cosmic;
using Cosmic.Tools;
using System.Globalization;
using System.Runtime.Loader;
using System.Text.Json;

try
{
    if (args is ["--import-audio",_,"--source",_] or
        ["--recook-audio",_, "--expected",_])
    {
        using var cancel=new CancellationTokenSource();
        void Interrupt(object? sender,ConsoleCancelEventArgs e) { e.Cancel=true; cancel.Cancel(); }
        Console.CancelKeyPress+=Interrupt;
        try
        {
            var game=GameWorkspace.Open(args[1]);
            var audio=args[0]=="--import-audio" ? game.ImportSounds(args[3],cancel.Token) :
                game.RecookSounds(args[3],cancel.Token);
            Console.WriteLine(JsonSerializer.Serialize(new { audio.FileHash,audio.Voices,audio.DecodedBytes,
                clips=audio.Clips.Count, file=game.AudioFile }));
            return 0;
        }
        finally { Console.CancelKeyPress-=Interrupt; }
    }
    if (args is ["--create-project",var folderPath,"--name",var title,"--source" or "--character",var modelPath,..])
    {
        using var cancel=new CancellationTokenSource();
        void Interrupt(object? sender,ConsoleCancelEventArgs e) { e.Cancel=true; cancel.Cancel(); }
        Console.CancelKeyPress+=Interrupt;
        try
        {
            if (args[4]=="--character")
            {
                var request=CharacterImport.Parse(modelPath,args.AsSpan(6));
                var result=await GameWorkspace.FromCharacter(folderPath,title,request,cancel.Token);
                var game=result.Workspace;
                Console.WriteLine(JsonSerializer.Serialize(new{file=game.Manifest,id=game.Id,name=game.Name,
                    clips=result.Character.Clips.Count,joints=result.Character.Joints,sceneryObjects=result.SceneryObjects,
                    report=result.Summary,importMs=result.ImportMilliseconds}));
            }
            else
            {
                var request=ModelImport.Parse(modelPath,args.AsSpan(6));
                var result=await GameWorkspace.FromModel(folderPath,title,request,cancel.Token);
                var game=result.Workspace;
                Console.WriteLine(JsonSerializer.Serialize(new{file=game.Manifest,id=game.Id,name=game.Name,
                    report=result.Summary,importMs=result.ImportMilliseconds}));
            }
        }
        finally { Console.CancelKeyPress-=Interrupt; }
        return 0;
    }
    if (args is ["--list-templates"])
    {
        Console.WriteLine(GameStarter.Describe());
        return 0;
    }
    if (args is ["--create-project", ..])
    {
        if (args is not ["--create-project",var destination,"--name",var name,"--template",var selection])
            throw new ArgumentException("Use --create-project NEW_FOLDER --name TITLE with --template ID, --character MODEL [--scenery] [--node INDEX] [--pose-slots N] or --source MODEL [--mesh NAME ...] [--scene INDEX] [--size PIXELS] [--density NUMBER] [--approximate]. Use --list-templates for template IDs");
        var template=GameStarter.Find(selection);
        using var cancel=new CancellationTokenSource();
        void Interrupt(object? sender,ConsoleCancelEventArgs e) { e.Cancel=true; cancel.Cancel(); }
        Console.CancelKeyPress+=Interrupt;
        try
        {
            var game=await template.Create(destination,name,cancel.Token);
            Console.WriteLine(JsonSerializer.Serialize(new{file=game.Manifest,id=game.Id,name=game.Name}));
        }
        finally { Console.CancelKeyPress-=Interrupt; }
        return 0;
    }
    if (args is ["--export-project", ..])
    {
        if (args is not ["--export-project",var trusted,"--destination",var folder,..])
            throw new ArgumentException("Use --export-project TRUSTED_PROJECT --destination NEW_FOLDER [--scene FILE] [--stream]");
        string? levelScene=null;
        bool indexed=false;
        var budget=GameStreaming.Default;
        HashSet<string> selected=new(StringComparer.Ordinal);
        for (int i=4;i<args.Length;++i)
        {
            string flag=args[i];
            if (!selected.Add(flag)) throw new ArgumentException("Repeated export argument "+flag);
            if (flag=="--stream") { indexed=true; continue; }
            if (++i==args.Length) throw new ArgumentException("Missing export argument after "+flag);
            if (flag=="--scene") { levelScene=args[i]; continue; }
            if (!uint.TryParse(args[i],NumberStyles.None,CultureInfo.InvariantCulture,out uint mib))
                throw new ArgumentException("Expected a whole number of MiB for "+flag);
            budget=flag switch
            {
                "--asset-limit-mib" => budget with { AssetMiB=mib },
                "--upload-limit-mib" => budget with { UploadMiB=mib },
                "--gpu-limit-mib" => budget with { GpuMiB=mib },
                "--preload-limit-mib" => budget with { PreloadMiB=mib },
                _ => throw new ArgumentException("Unknown export argument "+flag)
            };
        }
        if (!indexed && selected.Any(key=>key!="--scene"))
            throw new ArgumentException("Asset limits require --stream");
        budget.Validate();
        using var cancel=new CancellationTokenSource();
        void Interrupt(object? sender,ConsoleCancelEventArgs e) { e.Cancel=true; cancel.Cancel(); }
        Console.CancelKeyPress+=Interrupt;
        try
        {
            var result=await GameWorkspace.ExportSaved(trusted,folder,cancel.Token,levelScene,indexed ? budget : null);
            Console.WriteLine(JsonSerializer.Serialize(result,new JsonSerializerOptions(JsonSerializerDefaults.Web)));
        }
        finally { Console.CancelKeyPress-=Interrupt; }
        return 0;
    }
    string? path = null, assembly = null, output = null, catalog = null, library = null, previewCache = null;
    string? motion=null,sounds=null;
    uint? motionLimit=null,poseSlots=null;
    string? bindings = null, playback = null, body = null;
    string? saveRoot = null, saveId = null, saveSlot = null, writeVersion = null;
    bool checkpointInfo = false, resumeCheckpoint = false, allowWrites = false;
    bool physics = false, contacts = false, showPhysicsSettings = false;
    (string Id, string Script)? observation = null;
    ProfileMode profile = ProfileMode.Off;
    string? tickCsv = null;
    bool diagnostics = false, replaceScripts = false, stdio = false, preview = false, inspect = false;
    var inspector = new InspectorOptions();
    uint ticks = 0;
    int? at = null;
    for (int i = 0; i < args.Length; ++i)
    {
        string Next() => ++i < args.Length ? args[i] : throw new ArgumentException("Missing option value");
        string Once(string? value) => value == null ? Next() : throw new ArgumentException("Duplicate inspector option");
        switch (args[i])
        {
            case "--inspect" when !inspect: inspect = true; break;
            case "--physics-settings" when !showPhysicsSettings: showPhysicsSettings = true; break;
            case "--physics" when !physics: physics = true; break;
            case "--contacts" when !physics: contacts = true; physics = true; break;
            case "--body" when !physics: body = Next(); physics = true; break;
            case "--observe" when observation == null: observation = (Next(), Next()); break;
            case "--component": inspector.Script = Once(inspector.Script); break;
            case "--object": inspector.ObjectId = Once(inspector.ObjectId); break;
            case "--set": inspector.Set(Next()); break;
            case "--reset": inspector.Changes.Add((Next(), null)); break;
            case "--attach" when !inspector.Attach: inspector.Attach = true; break;
            case "--detach" when !inspector.Detach: inspector.Detach = true; break;
            case "--save-as": inspector.Destination = Once(inspector.Destination); break;
            case "--scene": path = Path.GetFullPath(Next()); break;
            case "--scripts" when assembly == null: assembly = Path.GetFullPath(Next()); break;
            case "--reload-scripts" when !replaceScripts: replaceScripts = true; break;
            case "--bindings": bindings = Path.GetFullPath(Once(bindings)); break;
            case "--replay": playback = Path.GetFullPath(Once(playback)); break;
            case "--catalog": catalog = Path.GetFullPath(Next()); break;
            case "--library": library = Path.GetFullPath(Next()); break;
            case "--motion" when motion==null: motion=Path.GetFullPath(Next()); break;
            case "--audio" when sounds==null: sounds=Path.GetFullPath(Next()); break;
            case "--pose-slots" when poseSlots==null:
                if (!uint.TryParse(Next(),NumberStyles.None,CultureInfo.InvariantCulture,out uint slots) || slots is 0 or >4096)
                    throw new ArgumentException("Choose a capacity of 1–4096 pose slots");
                poseSlots=slots;
                break;
            case "--motion-limit-mib" when motionLimit==null:
                if (!uint.TryParse(Next(),NumberStyles.None,CultureInfo.InvariantCulture,out uint cap) || cap is 0 or >65536)
                    throw new ArgumentException("Choose a motion budget of 1–65536 MiB");
                motionLimit=cap;
                break;
            case "--save-directory": output = Path.GetFullPath(Next()); break;
            case "--checkpoint-directory": saveRoot = Path.GetFullPath(Once(saveRoot)); break;
            case "--game-id": saveId = Once(saveId); break;
            case "--checkpoint-slot": saveSlot = Once(saveSlot); break;
            case "--allow-checkpoint-writes" when !allowWrites: allowWrites = true; break;
            case "--checkpoint-info" when !checkpointInfo: checkpointInfo = true; break;
            case "--resume-checkpoint" when !resumeCheckpoint: resumeCheckpoint = true; break;
            case "--write-checkpoint": writeVersion = Once(writeVersion); break;
            case "--profile-csv": tickCsv = TickCapture.CheckDestination(Once(tickCsv)); break;
            case "--profile" when profile == ProfileMode.Off:
                profile = SceneTools.ProfileChoice(Next());
                if (profile == ProfileMode.Off) throw new ArgumentException("Use --profile phases or scripts");
                break;
            case "--diagnostics" when !diagnostics: diagnostics = true; break;
            case "--stdio": stdio = true; break;
            case "--preview": preview = true; break;
            case "--preview-cache": previewCache = Path.GetFullPath(Next()); break;
            case "--at-tick" when at == null:
                if (!int.TryParse(Next(), NumberStyles.None, CultureInfo.InvariantCulture, out var tick) ||
                    tick > InputReplay.MaximumTicks)
                    throw new ArgumentException("Supply a replay tick from zero to the end of the recording");
                at = tick;
                break;
            case "--ticks" when ticks == 0:
                if (!uint.TryParse(Next(), NumberStyles.None, CultureInfo.InvariantCulture, out ticks) || ticks is 0 or > 65536)
                    throw new ArgumentException("Use a tick count between 1 and 65536");
                break;
            default: throw new ArgumentException($"Unknown argument {args[i]}");
        }
    }
    if (motion!=null && (library==null || catalog!=null || preview ||
        !Path.GetExtension(library).Equals(".cpack",StringComparison.OrdinalIgnoreCase) ||
        !Path.GetExtension(motion).Equals(".crig",StringComparison.OrdinalIgnoreCase)))
        throw new ArgumentException("Supply --library MODEL.cpack with --motion FILE.crig. Use Studio for animated frames.");
    if (motion==null && (motionLimit!=null || poseSlots!=null)) throw new ArgumentException("Animation limits require --motion");
    bool assets = catalog != null || library != null;
    if (replaceScripts && (!stdio || assembly == null))
        throw new ArgumentException("Use --reload-scripts with --scripts and --stdio");
    if (tickCsv != null && profile == ProfileMode.Off)
        throw new ArgumentException("Use --profile-csv with --profile phases or scripts");
    if (profile != ProfileMode.Off && (stdio || inspect || (ticks == 0 && playback == null)))
        throw new ArgumentException("Use --profile phases or scripts with --ticks or local --replay");
    if (diagnostics && (assembly == null || inspect || (!stdio && ticks == 0 && playback == null)))
        throw new ArgumentException("Use --diagnostics with --scripts and --ticks, --replay or --stdio");
    if (at != null && (playback == null || stdio))
        throw new ArgumentException("Use --at-tick with a local --replay");
    if (showPhysicsSettings && (physics || observation != null || stdio || inspect))
        throw new ArgumentException("Use --physics-settings by itself or with --ticks or --replay");
    if (physics && (stdio || inspect || observation != null || (ticks == 0 && playback == null)))
        throw new ArgumentException("Choose --physics, --contacts or --body ID with --ticks or --replay");
    if (observation != null && (stdio || inspect || assembly == null || (ticks == 0 && playback == null)))
        throw new ArgumentException("Use --observe OBJECT SCRIPT with --scripts and either --ticks or --replay");
    if (playback != null && (inspect || ticks != 0))
        throw new ArgumentException("Use --replay separately from --inspect and --ticks");
    if ((inspect && (stdio || ticks != 0)) || (!inspect && inspector.Any))
        throw new ArgumentException("Use --inspect [--object ID] [--component SCRIPT] separately from --stdio or --ticks");
    inspector.Check();
    if (path == null || (catalog != null && library != null) || (stdio && ticks != 0) ||
        (!stdio && output != null) || (preview && (!stdio || !assets)) || (!preview && previewCache != null))
        throw new ArgumentException("Use --scene FILE [--catalog FILE | --library FILE [--motion FILE.crig]] [--audio GAME.caudio] [--scripts TRUSTED.dll] " +
            "[--bindings FILE] [--diagnostics] [--profile phases|scripts [--profile-csv FILE]] [--inspect | --physics-settings | --ticks N [--observe OBJECT SCRIPT | --physics-settings | --physics | --contacts | --body ID] | " +
            "--replay FILE [--at-tick N] [--observe OBJECT SCRIPT | --physics-settings | --physics | --contacts | --body ID] | " +
            "--stdio [--reload-scripts] [--replay FILE] [--save-directory DIR] [--preview [--preview-cache DIR]]]");
    if (output != null && !Directory.Exists(output)) throw new DirectoryNotFoundException("Missing save directory");

    Guid saveGame = default;
    CheckpointStore? checkpoints = null;
    if (saveRoot != null || saveId != null || saveSlot != null || allowWrites || checkpointInfo ||
        resumeCheckpoint || writeVersion != null)
    {
        if (saveRoot == null || saveSlot == null || !Guid.TryParseExact(saveId,"D",out saveGame) ||
            saveGame == Guid.Empty || !Directory.Exists(saveRoot))
            throw new ArgumentException("Supply --game-id UUID --checkpoint-directory EXISTING_DIR --checkpoint-slot N");
        bool checkpointRun = resumeCheckpoint || writeVersion != null;
        bool validMode = stdio ? !checkpointInfo && !checkpointRun && assembly != null
            : checkpointInfo ? !allowWrites && !checkpointRun && ticks == 0 && !showPhysicsSettings
                             : !allowWrites && checkpointRun && assembly != null && ticks != 0;
        if (!validMode || inspect || playback != null)
            throw new ArgumentException("Choose --checkpoint-info, --scripts DLL --stdio [--allow-checkpoint-writes], " +
                "or --scripts DLL --ticks N [--resume-checkpoint] [--write-checkpoint VERSION]");
        checkpoints = new CheckpointStore(new GameSaveSlot(saveRoot,saveGame,CheckpointStore.Parse(saveSlot)),
                                          allowWrites || writeVersion != null);
        if (checkpointInfo)
        {
            Console.WriteLine(JsonSerializer.Serialize(checkpoints.Describe(await checkpoints.Read(default))));
            return 0;
        }
    }

    // Reserve standard output for protocol messages, even when a component
    // writes to Console. The SDK opens the standard streams directly.
    var jsonOutput = Console.Out;
    Console.SetOut(Console.Error);
    using var source = replaceScripts ? new ScriptSource(assembly!) : null;
    var scripts=assembly==null || source!=null ? null : AssemblyLoadContext.Default.LoadFromAssemblyPath(assembly);
    uint motionMiB=motionLimit ?? GameAnimation.Default.MotionMiB;
    using var project = source?.Open(path,catalog,library,saveGame,motion:motion,motionMiB:motionMiB,poseSlots:poseSlots ?? 0) ??
        (motion!=null ? Project.OpenCharacter(saveGame,path,library!,motion,scripts,motionLimitBytes:(ulong)motionMiB<<20,poseSlots:poseSlots ?? 0) :
            new Project(saveGame,path,scripts,catalogFile:catalog,libraryFile:library));
    if (sounds!=null) project.LoadSounds(sounds);
    var applyBindings = bindings == null ? null : GameActions.ReadBindings(bindings);
    var actions = applyBindings?.Invoke(project.Actions) ?? project.Actions;
    var replay = playback == null ? null : InputReplay.Load(playback, actions);
    var tools = new SceneTools(project,output,preview ? new ScenePreview(previewCache) : null,actions,replay,
                               source,applyBindings) { Checkpoints = checkpoints };
    if (inspect)
    {
        tools.Inspect(inspector, jsonOutput);
        return 0;
    }
    if (!stdio)
    {
        string payload;
        if (profile != ProfileMode.Off) project.SetProfile(project.State.Revision,0,profile);
        SaveLoad previous = checkpoints == null ? default : await checkpoints.Read(default);
        if (writeVersion != null) checkpoints!.Match(previous,writeVersion);
        if (previous.Revision.Recovered)
            Console.Error.WriteLine($"Checkpoint {previous.Revision.Latest} is damaged. Using {previous.Revision.Selected}.");
        try
        {
            if (replay != null)
            {
                int position = at ?? replay.Ticks;
                if (position > replay.Ticks)
                    throw new ArgumentException($"The recording ends at tick {replay.Ticks}");
                project.Play(project.State.Revision);
                if (position == replay.Ticks)
                {
                    ulong world = project.AdvanceReplay(project.State.Revision, replay);
                    var state = project.State;
                    Console.Error.WriteLine($"Replay matched {state.Count} matrices at tick {state.RunTick} world={world:x16}");
                }
                else
                {
                    if (position > 0) project.AdvanceRecorded(project.State.Revision, replay, position);
                    Console.Error.WriteLine($"Replay at tick {position} of {replay.Ticks}. Final poses remain unchecked.");
                }
            }
            else if (ticks > 0)
            {
                if (resumeCheckpoint)
                    project.Play(project.State.Revision,previous.Snapshot ?? throw new InvalidOperationException("Checkpoint is empty"));
                else project.Play(project.State.Revision);
                project.Advance(project.State.Revision, ticks);
            }
            // Serialize while the world is live, but only publish the
            // response after all components stopped successfully.
            payload = observation is { } watch ? tools.InspectLive(watch.Id, watch.Script)
                : showPhysicsSettings ? JsonSerializer.Serialize(tools.PhysicsOptions(tools.Status().Revision),
                                                                 new JsonSerializerOptions { WriteIndented = true })
                : physics ? JsonSerializer.Serialize(tools.Physics(tools.Status().Revision,body,0,128,contacts),
                                                      new JsonSerializerOptions { WriteIndented = true })
                : JsonSerializer.Serialize(tools.List(0, 128), new JsonSerializerOptions { WriteIndented = true });
            var saved = writeVersion == null ? null : project.CaptureState(project.State.Revision,checkpoints!.Limits);
            if (project.State.Playing) project.Stop(project.State.Revision);
            if (saved != null)
            {
                var receipt = await checkpoints!.Write(previous.Revision,saved,default);
                Console.Error.WriteLine(JsonSerializer.Serialize(receipt));
            }
        }
        catch
        {
            // Neither shutdown nor diagnostics may obscure the original error.
            try { if (project.State.Playing) project.Stop(project.State.Revision); } catch { }
            if (diagnostics)
            {
                try { tools.WriteDiagnostics(Console.Error); } catch { }
            }
            if (profile != ProfileMode.Off)
            {
                try { tools.WriteProfile(Console.Error,tickCsv); }
                catch (Exception problem) { Console.Error.WriteLine("Tick profile failed. "+problem.Message); }
            }
            throw;
        }
        if (diagnostics && project.ExitUI is { } ui)
            Console.Error.WriteLine(FormattableString.Invariant(
                $"Game UI tick={ui.Tick} hash={ui.Hash:x16} commands={ui.Commands} text={ui.TextUnits} buttons={ui.Buttons}"));
        if (diagnostics && project.LastSound is { } report)
            Console.Error.WriteLine(FormattableString.Invariant(
                $"Audio ticks={report.Ticks} hash={report.Hash:x16} peak={report.Peak:G9} clipped={report.Clipped} ignored={report.Ignored}"));
        if (diagnostics) tools.WriteDiagnostics(Console.Error);
        if (profile != ProfileMode.Off) tools.WriteProfile(Console.Error,tickCsv);
        jsonOutput.WriteLine(payload);
        return 0;
    }

    await tools.Serve(diagnostics);
    return 0;
}
catch (Exception error)
{
    Console.Error.WriteLine($"Cosmic: {error.Message}");
    return 1;
}

using Cosmic;
using System.Globalization;
using System.Numerics;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;

[assembly: DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]

internal static unsafe partial class Program
{
    private const string Library = "CosmicNative";
    [Flags] private enum Mode : uint { Validate = 1, Raster = 2, WindowCheck = 4, Diagnostics = 8, Imported = 16, ApplyAt = 32, Inspect = 64, HasSolver = 128, Authored = 256, LiveReplay = 512, Reference = 1024, PreferVolume = 2048, Reloadable = 4096, HardwareRays = 8192, SoftwareRays = 16384, SurfaceCache = 32768, PipelineStatistics = 65536, SerialPipelines = 131072 }
    [StructLayout(LayoutKind.Sequential)]
    private readonly record struct Settings(uint Width, uint Height, uint Frames, Mode Flags, uint ReloadFrame,
                                            uint InputTicks, nint Inputs, nint ReloadSource, nint Bindings,
                                            uint BindingCount, uint RecordingCapacity, nint Recording, nint Title,
                                            nint Profile, nint Pools, uint PoolCount, uint Quality,
                                            nint Runtime=0, nint Drive=0, nint Motion=0, nint ReadUi=0, nint HitUi=0,
                                            int TapX=-1,int TapY=-1,nint Film=0,nint Application=0,ulong GameOrigin=0);
    private readonly record struct Step(uint Ticks,Vector2 Move,string[]? Held,string[]? Taps,InputDetails? Extra);
    [StructLayout(LayoutKind.Sequential)]
    private readonly record struct Report(ulong Frames, ulong Ticks, ulong Retries, ulong Dropped, ulong Digest);

    [LibraryImport(Library)] private static partial void cosmic_player_report_entry();
    [LibraryImport(Library)] private static partial uint cosmic_player_version();
    [LibraryImport(Library,StringMarshalling=StringMarshalling.Utf8)]
    private static partial int cosmic_player_open_cached_library(string scene,string library,string cache,
                                                                  uint workers,out nint runtime);
    [LibraryImport(Library)] private static partial int cosmic_player_motion_slots(RuntimeHandle owner,ulong* meshes,uint count);
    private static void ConfigureMovement(Project project,MotionReserve[]? moving)
    {
        var assets=MotionReserve.Expand(moving);
        if (assets.Length==0) return;
        fixed (ulong* ids=assets)
            Native.Check(cosmic_player_motion_slots(project.PlayerBindings.Owner,ids,(uint)assets.Length));
    }
    [LibraryImport(Library)] private static partial uint cosmic_player_ui_buffer_size();
    [LibraryImport(Library)] private static partial uint cosmic_player_settings_size();

    // Independent replay through the headless project. Compare every bit of
    // every world transform, including children with no attached scripts.
    private static void Verify(string scene, string catalog, Mode flags, Report report,
                               System.Reflection.Assembly? trusted, Step[] steps, GameActions actions, InputReplay? replay,
                               PlayerSave? save, SaveSnapshot? captured,LevelLibrary? levels,Project.PlayerLibraryOpener? open,
                               string? audio,string? audioHash,SoundReport? mix,UiSummary? ui,
                               int tapX,int tapY,int width,int height,uint holdFrames,GameDataFiles files,
                               Guid gameId,ulong seed,string? identity,InputReplay? recorded,uint workers)
    {
        bool imported = flags.HasFlag(Mode.Imported);
        using var project=Project.OpenPlayer(gameId,scene,trusted,false,catalog,imported,levels,open,workers);
        project.ReplaySeed=seed;
        project.ReplayBuild=identity;
        if (replay!=null) project.PrepareReplay(replay,save?.Restore);
        project.PlayerBindings.Scripts.DataFiles=files;
        if (audio!=null) LoadSounds(project,audio,audioHash);
        if (save?.Restore is { } restored) project.Play(project.State.Revision,restored);
        else project.Play(project.State.Revision);
        void Advance(uint ticks,TickInput sample=default)
        {
            while (ticks!=0)
            {
                uint count=Math.Min(ticks,65536u);
                project.AdvanceInput(project.State.Revision,count,sample);
                ticks-=count;
                sample=sample.Continue();
            }
        }
        ulong? verified = null;
        if (replay != null)
            verified = project.AdvanceReplay(project.State.Revision, replay);
        else if (flags.HasFlag(Mode.WindowCheck))
        {
            // Resolve the test gestures independently from the human-readable
            // bindings. D and W are held across a pause and single step, then
            // released before a complete Space tap, if the game claims Space.
            static bool Held(ActionDefinition a) => a.Controls.Contains("Key.D") || a.Controls.Contains("Key.W");
            int Axis(string direction) => Held(actions.Movement.Single(a => a.Name == direction)) ? 1 : 0;
            Vector2 move = new(Axis("MoveRight") - Axis("MoveLeft"), Axis("MoveUp") - Axis("MoveDown"));
            string[] held = actions.Buttons.Where(Held).Select(a => a.Name).ToArray();
            string[] taps = actions.Buttons.Where(a => a.Controls.Contains("Key.Space")).Select(a => a.Name).ToArray();
            if (tapX<0)
            {
                project.Advance(project.State.Revision,13,move,project.Actions.Sample(held));
                Advance((uint)report.Ticks-13,new(default,project.Actions.Sample(taps:taps)));
            }
            else
            {
                project.Advance(project.State.Revision,9,move,project.Actions.Sample(held));
                var target=project.HitTestControl(project.State.Revision,width,height,tapX+.5f,tapY+.5f)
                    ?? throw new InvalidOperationException("The headless window tap missed");
                var point=new PointerSample(new((tapX+.5f)/width,(tapY+.5f)/height),default,default);
                uint end=9+holdFrames*4;
                for (uint tick=10;tick<=report.Ticks;++tick)
                {
                    bool down=tick<=end;
                    if (holdFrames!=0 && !down) point=point with {Position=new(-1,-1)};
                    var buttons=project.Actions.Sample(tick<=13 ? held : null,tick==14 ? taps : null);
                    if (target.Mode==UiInputMode.Shared && (down || tick==end+1 && holdFrames>0))
                    {
                        // Sources sharing one logical action do not re-trigger an existing hold.
                        if (tick==14 && down)
                            buttons=project.Actions.Sample(taps:taps.Where(a=>actions.Id(a)!=target.Action).ToArray());
                        if (down) buttons=buttons.WithHeld(target.Action);
                    }
                    var sample=new TickInput(tick<=13 ? move : default,buttons){Pointer=point};
                    if (holdFrames==0 && tick==10) sample=target.Tap(sample);
                    else if (holdFrames>0 && tick<=end+1)
                        sample=sample.WithInteractions([target.Interact(down,tick==10,!down)]);
                    project.AdvanceInput(project.State.Revision,1,sample);
                }
            }
        }
        else
        {
            uint remaining = checked((uint)report.Ticks);
            foreach (var step in steps)
            {
                var sample=new TickInput(step.Move,project.Actions.Sample(step.Held,step.Taps));
                Advance(step.Ticks,step.Extra?.Apply(project.Actions,sample) ?? sample);
                remaining -= step.Ticks;
            }
            Advance(remaining);
        }
        var state = project.State;
        if ((verified ?? project.WorldDigest(state.Revision)) != report.Digest || state.RunTick != report.Ticks)
            throw new InvalidOperationException("The headless and rendered worlds disagree");
        if (recorded!=null && !recorded.Checks.IsEmpty)
            InputReplay.Compare(recorded.Checks[^1],project.ReadReplayCheck(recorded.Ticks));
        if (captured != null) CompareCheckpoint(captured,project.CaptureState(state.Revision,save?.Store.Limits));
        VerifySound(project,mix);
        if (project.ReadUI(state.Revision)!=ui)
            throw new InvalidOperationException("The headless and rendered game UI disagree");
        Console.WriteLine($"Headless replay matched all {state.Count} world matrices at tick {report.Ticks}");
    }

    private static uint Number(string value, uint maximum)
    {
        if (!uint.TryParse(value, NumberStyles.None, CultureInfo.InvariantCulture, out var result) ||
            result == 0 || result > maximum) throw new ArgumentException($"Expected an integer between 1 and {maximum}");
        return result;
    }

    // Retain one pair per authored run, independent of the requested duration.
    private readonly record struct InputRun(int End,TickInput First,TickInput Held);
    private static (Step[], InputRun[]) ReadInput(string? path, uint frames, uint frameTicks, bool unattended, GameActions actions)
    {
        if (path == null) return ([], []);
        if (!unattended || frames == 0) throw new ArgumentException("Use --input with offscreen --frames");
        using var file = File.OpenRead(path);
        if (file.Length is < 2 or > 4 * 1024 * 1024) throw new ArgumentException("Invalid input recording size");
        using var recording = JsonDocument.Parse(file, new JsonDocumentOptions { MaxDepth = 8, AllowDuplicateProperties = false });
        var options=new JsonSerializerOptions
        {
            PropertyNamingPolicy=JsonNamingPolicy.CamelCase,RespectRequiredConstructorParameters=true,
            RespectNullableAnnotations=true,UnmappedMemberHandling=System.Text.Json.Serialization.JsonUnmappedMemberHandling.Disallow
        };
        var root = recording.RootElement;
        int ticks = checked((int)(frames*frameTicks));
        if (root.ValueKind != JsonValueKind.Array || root.GetArrayLength() < 1 || root.GetArrayLength() > ticks)
            throw new ArgumentException($"Supply between 1 and {ticks} input steps");
        static string[] Names(JsonElement list)
        {
            if (list.ValueKind != JsonValueKind.Array || list.GetArrayLength()>GameActions.MaximumId)
                throw new ArgumentException($"Expected an array of up to {GameActions.MaximumId} button names");
            return list.EnumerateArray().Select(v =>
                v.ValueKind == JsonValueKind.String ? v.GetString()! : throw new ArgumentException("Expected button name")).ToArray();
        }
        var steps = new Step[root.GetArrayLength()];
        var inputs = new InputRun[steps.Length];
        int current = 0, index = 0;
        foreach (var item in root.EnumerateArray())
        {
            uint count = 0;
            Vector2 move = default;
            string[]? held = null, taps = null;
            InputDetails? extra=null;
            foreach (var property in item.EnumerateObject())
            {
                switch (property.Name)
                {
                    case "ticks": count = property.Value.GetUInt32(); break;
                    case "horizontal": move.X = property.Value.GetSingle(); break;
                    case "vertical": move.Y = property.Value.GetSingle(); break;
                    case "held": held = Names(property.Value); break;
                    case "taps": taps = Names(property.Value); break;
                    case "extra": extra=property.Value.Deserialize<InputDetails>(options);break;
                    default: throw new ArgumentException($"Unknown input property '{property.Name}'");
                }
            }
            if (count == 0 || count > ticks-current || !(Math.Abs(move.X) <= 1 && Math.Abs(move.Y) <= 1))
                throw new ArgumentException("Input steps must fit the tick budget with both axes in [-1,1]");
            var sample=new TickInput(move,actions.Sample(held,taps));
            if (extra!=null) sample=extra.Apply(actions,sample);
            steps[index++]=new(count,move,held,taps,extra);
            current += (int)count;
            inputs[index-1]=new(current,sample,sample.Continue());
        }
        return (steps, inputs);
    }

    private static int Main(string[] args)
    {
        long entry=System.Diagnostics.Stopwatch.GetTimestamp();
        var entryUtc=DateTime.UtcNow;
        ulong Offset()=>checked((ulong)System.Diagnostics.Stopwatch.GetElapsedTime(entry).Ticks*100);
        string? staged = null, stagedCsv = null;
        try
        {
            // The local supervisor can observe a managed startup failure before
            // the manifest, game code or a native trace recorder is available.
            if (Environment.GetEnvironmentVariable("COSMIC_REPORT_TOKEN") is {Length:32})
            {
                try { cosmic_player_report_entry(); }
                catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException or BadImageFormatException)
                {
                    // Report attachment is optional. Preserve normal loading diagnostics.
                }
            }
            ResolveGameLibraries();
            // Report the compiled contract without resolving a project,
            // initializing a device, or running any gameplay code.
            if (args is ["--check-layout"])
            {
                CheckLayout();
                Console.WriteLine(JsonSerializer.Serialize(new
                {
                    scriptAbi=cosmic_player_version(),
                    playerSettingsBytes=sizeof(Settings)
                }));
                return 0;
            }
            if (args is ["--authored",..]) return CaptureAuthored(args,ref staged);
            string? scene=null,catalog=null,sample=null,displayName=null;
            string? assembly = null, capture = null, cache = null, csv = null, input = null, reloadSource = null, bindings = null;
            string? recording = null, playback = null;
            string? sourceCache=null;
            ulong? replaySeed=null;
            string? audio=null, audioOutput=null;
            string? filmFolder=null;
            uint? fps=null,writers=null,imagesMiB=null,pixelsMiB=null;
            bool mute=false;
            var progress = new SaveOptions();
            var stream = new StreamOptions();
            var motion = new MotionOptions();
            ProfileMode mode=ProfileMode.Off;
            string? timings=null;
            string? telemetryPath=null;
            uint frames = 0, width, height, reloadFrame = 0;
            string? windowEvents=null;
            uint? quality=null,resolution=null;
            bool choseGi=false,choseRays=false;
            int tapX=-1,tapY=-1;
            uint holdFrames=0;
            Mode flags = 0;
            bool verify = false, snapshot = false, provider = false, visible = false;
            uint? requestedWorkers=null;
            if (GameHost && args is ["--verify-build" or "--verify-startup","--workers",var verificationWorkers])
            {
                requestedWorkers=Number(verificationWorkers,Project.MaximumWorkerLimit);
                args=[args[0]];
            }
            bool inspect=GameHost && args is ["--verify-build"];
            bool startup=GameHost && args is ["--verify-startup"];
            if (startup) args=["--frames","1","--verify","--size","640x360","--raster","--no-checkpoints","--mute","--diagnostics"];
            if (inspect || startup)
            {
                // A background verifier has no console code page. Keep
                // names and file diagnostics intact in the parent's pipes.
                if (Console.IsOutputRedirected)
                    Console.SetOut(new StreamWriter(Console.OpenStandardOutput(),new UTF8Encoding(false)) { AutoFlush=true });
                if (Console.IsErrorRedirected)
                    Console.SetError(new StreamWriter(Console.OpenStandardError(),new UTF8Encoding(false)) { AutoFlush=true });
            }
            var built=GameHost ? BuiltGame.Read(AppContext.BaseDirectory,inspect || startup,LocalAppHost()) : null;
            ulong manifestReady=Offset();
            var window=built?.Window ?? GameWindow.Default;
            width=window.Width;
            height=window.Height;
            if (built!=null)
            {
                scene=HostPath.File(AppContext.BaseDirectory,BuiltGame.Scene);
                if (built.Content=="pack") flags|=Mode.Imported;
                if (built.Streaming!=null) stream.Use(built.Streaming);
                if (built.Animation!=null) motion.Use(built.Animation);
                if (built.Audio) audio=HostPath.File(AppContext.BaseDirectory,BuiltGame.Bank);
                catalog=HostPath.File(AppContext.BaseDirectory,built.Content=="pack" ? BuiltGame.Pack : BuiltGame.Catalog);
            }
            for (int i = 0; !inspect && i < args.Length; ++i)
            {
                if (built!=null && args[i] is "--scene" or "--scripts" or "--library" or "--catalog" or "--sample" or "--title" or
                    "--audio" or "--snapshot" or "--reload-at" or "--apply-at" or "--reload-from" or "--content-cache" or
                    "--motion" or "--character-source" or "--pose-slots" or "--motion-limit-mib" or "--solver-limit-mib" or
                    "--stream-index" or "--asset-limit-mib" or "--upload-limit-mib" or "--gpu-limit-mib" or "--preload-limit-mib")
                    throw new ArgumentException("The contents of an exported game are fixed");
                string Value() => ++i < args.Length ? args[i] : throw new ArgumentException("Missing option value");
                switch (args[i])
                {
                    case "--checkpoint-directory": progress.DirectoryName = Path.GetFullPath(SaveOptions.Once(progress.DirectoryName,Value())); break;
                    case "--checkpoint-import": progress.ImportPath = Path.GetFullPath(SaveOptions.Once(progress.ImportPath,Value())); break;
                    case "--checkpoint-export": progress.ExportPath = Path.GetFullPath(SaveOptions.Once(progress.ExportPath,Value())); break;
                    case "--checkpoint-slot": progress.Slot = SaveOptions.Once(progress.Slot,Value()); break;
                    case "--checkpoint-profile": progress.ProfileName = SaveOptions.Once(progress.ProfileName,Value()); break;
                    case "--checkpoint-restore": progress.RestoreMode = SaveOptions.Once(progress.RestoreMode,Value()); break;
                    case "--trust-checkpoint-clip-order" when !progress.TrustLegacyClips: progress.TrustLegacyClips = true; break;
                    case "--checkpoint-max-records": progress.MaxRecords = SaveOptions.Once(progress.MaxRecords,Value()); break;
                    case "--checkpoint-max-bytes": progress.MaxBytes = SaveOptions.Once(progress.MaxBytes,Value()); break;
                    case "--game-id": progress.Game = SaveOptions.Once(progress.Game,Value()); break;
                    case "--write-checkpoint": progress.Expected = SaveOptions.Once(progress.Expected,Value()); break;
                    case "--resume-checkpoint" when !progress.Resume: progress.Resume = true; break;
                    case "--checkpoint-info" when !progress.Info: progress.Info = true; break;
                    case "--use-save-profile" when !progress.Profile: progress.Profile = true; break;
                    case "--no-checkpoints" when !progress.Off: progress.Off = true; break;
                    case "--scene" when scene==null: scene = Path.GetFullPath(Value()); break;
                    case "--workers" when requestedWorkers==null:
                        requestedWorkers=Number(Value(),Project.MaximumWorkerLimit);
                        break;
                    case "--sample" when sample==null: sample=Value(); break;
                    case "--title" when displayName==null:
                        displayName=Value();
                        if (string.IsNullOrWhiteSpace(displayName) || displayName.Length>80 ||
                            displayName.Trim()!=displayName || displayName.Any(char.IsControl))
                            throw new ArgumentException("Supply a printable game title of 1–80 characters");
                        break;
                    case "--motion" when !motion.Enabled: motion.File=Path.GetFullPath(Value()); break;
                    case "--character-source" when !motion.Enabled: motion.Source=true; break;
                    case "--pose-slots" when motion.Slots==null: motion.Slots=Number(Value(),4096); break;
                    case "--audio" when audio==null: audio=Path.GetFullPath(Value()); break;
                    case "--audio-out" when audioOutput==null: audioOutput=Path.GetFullPath(Value()); break;
                    case "--mute": mute=true; break;
                    case "--film" when filmFolder==null: filmFolder=Path.GetFullPath(Value()); break;
                    case "--film-fps" when fps==null: fps=Number(Value(),InputReplay.Hertz); break;
                    case "--film-workers" when writers==null: writers=Number(Value(),4); break;
                    case "--film-images-mib" when imagesMiB==null: imagesMiB=Number(Value(),1048576); break;
                    case "--film-pixels-mib" when pixelsMiB==null: pixelsMiB=Number(Value(),2048); break;
                    case "--motion-limit-mib" when motion.Motion==null: motion.Motion=Number(Value(),65536); break;
                    case "--solver-limit-mib" when motion.Solver==null: motion.Solver=Number(Value(),65536); break;
                    case "--stream-index" when stream.Index==null: stream.Index=Path.GetFullPath(Value()); break;
                    case "--asset-limit-mib" when stream.Payload==null: stream.Payload=Number(Value(),65536); break;
                    case "--upload-limit-mib" when stream.Upload==null: stream.Upload=Number(Value(),65536); break;
                    case "--gpu-limit-mib" when stream.Device==null: stream.Device=Number(Value(),65536); break;
                    case "--preload-limit-mib" when stream.Preload==null:
                        string ceiling=Value();
                        stream.Preload=ceiling=="0" ? 0 : Number(ceiling,65536);
                        break;
                    case "--content-cache" when sourceCache==null: sourceCache=Path.GetFullPath(Value()); break;
                    case "--catalog":
                    case "--library":
                        if (provider) throw new ArgumentException("Choose one asset provider");
                        provider = true;
                        if (args[i] == "--library") flags |= Mode.Imported;
                        catalog = Path.GetFullPath(Value());
                        break;
                    case "--reload-at":
                    case "--apply-at":
                        if (reloadFrame != 0) throw new ArgumentException("Choose one scheduled reload");
                        if (args[i] == "--apply-at") flags |= Mode.ApplyAt;
                        reloadFrame = Number(Value(), 16384);
                        break;
                    case "--scripts" when assembly==null: assembly = Path.GetFullPath(Value()); break;
                    case "--seed" when replaySeed==null:
                        replaySeed=ulong.Parse(Value(),NumberStyles.None,CultureInfo.InvariantCulture);
                        break;
                    case "--record":
                        if (recording != null) throw new ArgumentException("Choose one recording destination");
                        recording = Path.GetFullPath(Value());
                        break;
                    case "--replay-live":
                        flags|=Mode.LiveReplay;
                        goto case "--replay";
                    case "--replay":
                        if (playback != null) throw new ArgumentException("Choose one recording");
                        playback = Path.GetFullPath(Value());
                        break;
                    case "--input":
                        if (input != null) throw new ArgumentException("Choose one input recording");
                        input = Path.GetFullPath(Value());
                        break;
                    case "--bindings":
                        if (bindings != null) throw new ArgumentException("Choose one binding file");
                        bindings = Path.GetFullPath(Value());
                        break;
                    case "--reload-from":
                        if (reloadSource != null) throw new ArgumentException("Choose one replacement library");
                        reloadSource = Path.GetFullPath(Value());
                        break;
                    case "--capture": capture = Path.GetFullPath(Value()); break;
                    case "--pipeline-cache": cache = Path.GetFullPath(Value()); break;
                    case "--benchmark-csv": csv = Path.GetFullPath(Value()); break;
                    case "--trace" when telemetryPath==null: telemetryPath=Path.GetFullPath(Value()); break;
                    case "--frames": frames = Number(Value(), InputReplay.MaximumTicks); break;
                    case "--window-events" when windowEvents==null:
                        windowEvents=Path.GetFullPath(Value());
                        flags|=Mode.WindowCheck;
                        break;
                    case "--fullscreen": window=window with {Fullscreen=true}; break;
                    case "--windowed": window=window with {Fullscreen=false}; break;
                    case "--display":
                        string monitor=Value();
                        window=window with {Display=monitor=="0" ? 0u : Number(monitor,256)};
                        break;
                    case "--developer-keys": window=window with {DeveloperKeys=true}; break;
                    case "--no-developer-keys": window=window with {DeveloperKeys=false}; break;
                    case "--escape-exits": window=window with {EscapeExits=true}; break;
                    case "--game-escape": window=window with {EscapeExits=false}; break;
                    case "--max-catch-up": window=window with {MaxCatchUp=Number(Value(),120)}; break;
                    case "--size":
                        (width,height)=ImageSize(Value());
                        break;
                    case "--validation": flags |= Mode.Validate; break;
                    case "--raster" when !choseRays: flags|=Mode.Raster; choseRays=true; break;
                    case "--rays" when !choseRays: flags|=ParseRays(Value()); choseRays=true; break;
                    case "--path-trace": flags|=Mode.Reference; break;
                    case "--gi" when !choseGi: flags |= ParseGi(Value()); choseGi=true; break;
                    case "--quality" when !quality.HasValue: quality=ParseQuality(Value()); break;
                    case "--render-scale" when !resolution.HasValue: resolution=ParseRenderScale(Value()); break;
                    case "--diagnostics": flags |= Mode.Diagnostics; break;
                    case "--pipeline-statistics": flags |= Mode.PipelineStatistics; break;
                    case "--serial-pipelines": flags |= Mode.SerialPipelines; break;
                    case "--profile" when mode==ProfileMode.Off:
                        mode=Value() switch
                        {
                            "phases"=>ProfileMode.Phases,"scripts"=>ProfileMode.Scripts,
                            _=>throw new ArgumentException("Use --profile phases or scripts")
                        };
                        break;
                    case "--profile-csv" when timings==null:
                        timings=TickCapture.CheckDestination(Value());
                        break;
                    case "--visible" when !visible: visible=true; break;
                    case "--window-check": flags |= Mode.WindowCheck; break;
                    case "--window-hold-frames" when holdFrames==0:
                        holdFrames=Number(Value(),16384);
                        break;
                    case "--window-tap" when tapX<0:
                        if (!int.TryParse(Value(),NumberStyles.None,CultureInfo.InvariantCulture,out tapX) ||
                            !int.TryParse(Value(),NumberStyles.None,CultureInfo.InvariantCulture,out tapY))
                            throw new ArgumentException("Supply two nonnegative pixel coordinates");
                        break;
                    case "--verify": verify = true; break;
                    case "--snapshot": snapshot = true; break;
                    default: throw new ArgumentException($"Unknown argument {args[i]}");
                }
            }
            uint workers=requestedWorkers ?? Project.DefaultWorkerLimit;
            // Only a bundled sample supplies defaults. An explicit provider
            // or scene never opts into that sample's gameplay assembly.
            string? sampleScripts=null;
            if (built==null && (sample!=null || (scene==null && catalog==null && assembly==null)))
            {
                var selection=BundledGame(sample);
                scene??=selection.Scene;
                catalog??=selection.Catalog;
                sampleScripts=selection.Scripts;
                displayName??=selection.Name;
            }
            if (scene==null || catalog==null)
                throw new ArgumentException("Use --scene FILE with --catalog FILE or --library FILE. Add --scripts TRUSTED.dll for game code.");
            string game=built?.Name ?? displayName ?? "Cosmic";
            bool liveReplay=flags.HasFlag(Mode.LiveReplay);
            if (visible && (frames==0 || flags.HasFlag(Mode.WindowCheck) || playback!=null || filmFolder!=null ||
                input!=null || snapshot || capture!=null || reloadFrame!=0 || audioOutput!=null || (verify && recording==null)))
                throw new ArgumentException("Use --visible with --frames for interactive timing. To verify, also specify --record.");
            if (csv!=null && frames>65536) throw new ArgumentException("Benchmark CSV history supports up to 65,536 frames.");
            uint frameTicks=FilmCapture.Step(filmFolder,fps,writers,imagesMiB,pixelsMiB);
            if (filmFolder!=null)
            {
                if (liveReplay || flags.HasFlag(Mode.WindowCheck) || snapshot || reloadFrame!=0 || reloadSource!=null ||
                    recording!=null || audioOutput!=null || capture!=null || csv!=null || (frames==0 && playback==null))
                    throw new ArgumentException("Use --film with --frames or --replay. It writes its own images, controls and audio.");
                verify=true;
            }
            if ((ulong)frames*frameTicks>InputReplay.MaximumTicks)
                throw new ArgumentException("Requested run exceeds 24 hours of simulation.");
            if (audio!=null && snapshot)
                throw new ArgumentException("Audio requires gameplay");
            ValidateIntegrator(flags,resolution??0);
            if (audioOutput!=null && (audio==null || liveReplay || flags.HasFlag(Mode.WindowCheck) ||
                (frames==0 && playback==null) || progress.Info))
                throw new ArgumentException("Use --audio-out with a sound bank and an offscreen --frames or --replay run");
            if (liveReplay && (flags.HasFlag(Mode.WindowCheck) || csv!=null || reloadFrame!=0 || reloadSource!=null))
                throw new ArgumentException("Live replay uses elapsed time. Frame benchmarks, window checks and scheduled reloads require fixed frames.");
            bool customCheck=windowEvents!=null;
            if (customCheck && (frames==0 || tapX>=0 || playback!=null || (verify && input==null)))
                throw new ArgumentException("Use --window-events with --frames. Supply an independent --input tape to verify. Use --window-tap only with the built-in check.");
            var events=ReadWindowEvents(windowEvents,frames);
            if (!customCheck && flags.HasFlag(Mode.WindowCheck) && frames < 6)
                throw new ArgumentException("--window-check requires at least six frames");
            if (tapX>=0 && (!flags.HasFlag(Mode.WindowCheck) || tapX>=width || tapY>=height))
                throw new ArgumentException("Use --window-tap X Y inside a --window-check viewport");
            if (holdFrames>0 && (tapX<0 || frames<holdFrames+6))
                throw new ArgumentException("Use --window-hold-frames with --window-tap and at least six additional frames");
            if (recording != null && (snapshot || File.Exists(recording) || Directory.Exists(recording) ||
                !Directory.Exists(Path.GetDirectoryName(recording)) ||
                !InputReplay.SupportsPath(recording)))
                throw new ArgumentException("Supply a new .creplay or .replay path in an existing directory for --record");
            if (playback != null && (input != null || snapshot || recording != null || frames != 0))
                throw new ArgumentException("--replay determines its own duration and controls");
            if (timings!=null && (mode==ProfileMode.Off ||
                string.Equals(timings,csv,StringComparison.OrdinalIgnoreCase) ||
                string.Equals(timings,cache,StringComparison.OrdinalIgnoreCase)))
                throw new ArgumentException("Use --profile with --profile-csv and distinct output files");
            if (mode!=ProfileMode.Off && (progress.Info || snapshot))
                throw new ArgumentException("Tick profiling requires game execution");
            if (telemetryPath!=null && (progress.Info ||
                !telemetryPath.EndsWith(".json",StringComparison.OrdinalIgnoreCase) ||
                !Directory.Exists(Path.GetDirectoryName(telemetryPath)) || Path.Exists(telemetryPath) ||
                new[]{cache,capture,csv,timings,filmFolder,recording,audioOutput}
                    .Contains(telemetryPath,StringComparer.OrdinalIgnoreCase)))
                throw new ArgumentException("Use --trace with a new, distinct .json path in an existing directory");
            CheckLayout();
            // Artwork can be swapped independently of the level, game scripts,
            // checkpoints and mixer. Published hashes and indexed page tables
            // describe a fixed pack for the whole run.
            string? blocked=built!=null ? "Exported content is verified as a unit." :
                !flags.HasFlag(Mode.Imported) ? "Select --library with a game library." :
                stream.Index!=null ? "The stream index pins the pack. Omit --stream-index to preview artwork." :
                snapshot || liveReplay || filmFolder!=null ? "Use a gameplay preview or fixed-frame replay." : null;
            if (blocked==null) flags|=Mode.Reloadable;
            else if (reloadFrame!=0) throw new ArgumentException("Cannot reload artwork. "+blocked);
            if (flags.HasFlag(Mode.Diagnostics))
                Console.WriteLine(blocked==null ?
                    "Artwork reload enabled. Keep mesh and material IDs, slots, rig and clips compatible. Gameplay and audio continue." :
                    "Artwork reload unavailable. "+blocked);
            var trusted = built!=null ? LoadBuild(built) : snapshot ? null :
                (assembly ?? sampleScripts) is { } path
                    ? new ScriptImage.Context(new ScriptImage(path,default,false),collectible:false).LoadGame() : null;
            ulong scriptsReady=Offset();
            if (inspect)
            {
                motion.Resolve(stream,flags.HasFlag(Mode.Imported),catalog,false,built!.Levels!=null);
                CheckBuild(built!,scene,catalog,flags,trusted!,motion,
                    motion.Opener ?? stream.Select(built!.Levels,flags.HasFlag(Mode.Imported),catalog),workers);
                return 0;
            }
            if (progress.Info && (capture != null || csv != null || input != null || frames != 0 ||
                reloadFrame != 0 || verify || flags.HasFlag(Mode.WindowCheck)))
                throw new ArgumentException("Use --checkpoint-info independently of player controls");
            var levels=built!=null ? built.Levels : snapshot ? null :
                LevelLibrary.Discover(Path.GetDirectoryName(scene)!);
            motion.Resolve(stream,flags.HasFlag(Mode.Imported),catalog,snapshot,levels!=null,loose:built==null);
            var save = progress.Open(built,trusted,assembly != null,frames == 0,
                                     recording != null || playback != null || filmFolder!=null,snapshot,!verify && !flags.HasFlag(Mode.WindowCheck),
                                     out Guid traceGame);
            if (progress.Info) return 0;
            InputReplay? replay=null;
            if (playback!=null && traceGame!=Guid.Empty)
            {
                // Preserve unbound scene recordings. An identified recording
                // must match the game ID supplied by the caller.
                replay=InputReplay.Load(playback,new GameActions(trusted));
                if (replay.Origin?.Game==Guid.Empty) traceGame=Guid.Empty;
            }
            Guid gameId=built?.Id ?? save?.Game ?? traceGame;
            stream.TraceFirstOpen=telemetryPath!=null;
            var open=motion.Opener ?? stream.Select(levels,flags.HasFlag(Mode.Imported),catalog,built==null ? null : save?.Restore?.LevelId);
            if (sourceCache is { } trustedDirectory)
            {
                // Only a trusted launcher may supply this path. Never discover
                // a conversion cache next to an arbitrary downloaded model.
                if (open!=null || snapshot || !flags.HasFlag(Mode.Imported) || Path.GetExtension(catalog)!=".json")
                    throw new ArgumentException("Use --content-cache with a trusted source --library and no custom loader.");
                open=(string level,string sourceFile,uint count,out nint owner)=>
                    cosmic_player_open_cached_library(level,sourceFile,trustedDirectory,count,out owner);
            }
            if (built!=null) cache??=GameCache(built.Id);
            byte[]? title=built==null && displayName==null ? null : Encoding.UTF8.GetBytes(game+'\0');
            bool diagnostics=flags.HasFlag(Mode.Diagnostics);
            string? audioHash=built?.Audio==true ? built.Files.Single(f=>f.Path==BuiltGame.Bank).Sha256 : null;
            // Loose scripts need the same field migration as exported games,
            // verification and travel. Source libraries may also supply a rig
            // without a separate motion argument, even in a fixed-frame run.
            bool produceInput=recording!=null || (filmFolder!=null && playback==null);
            bool plainScene=built==null && trusted==null && levels==null && !motion.NeedsProject &&
                (open==null || snapshot) && audio==null;
            ulong opening=Offset();
            using var gameRun=plainScene && !produceInput && playback==null && replaySeed==null && frames!=0 && !visible ? null :
                Project.OpenPlayer(gameId,scene,trusted,diagnostics,catalog,flags.HasFlag(Mode.Imported),levels,open,workers);
            if (gameRun!=null && built==null && flags.HasFlag(Mode.Imported) && (diagnostics || telemetryPath!=null))
            {
                ulong elapsed=Offset()-opening;
                var loaded=gameRun.Library;
                Console.WriteLine(FormattableString.Invariant(
                    $"Player project open {elapsed/1e6:F3} ms, conversion cache {loaded.Cache.State}, {loaded.Cache.AcceptedBytes} cache bytes read, {loaded.Cache.WrittenBytes} written, {loaded.DecodedImages} images decoded, {loaded.ChartsBaked} charts baked"));
            }
            motion.BindSource(gameRun,catalog);
            if (audio!=null) LoadSounds(gameRun!,audio,audioHash);
            string? loadedAudioHash=gameRun?.Sounds?.FileHash;
            var dispatcher=gameRun?.PlayerBindings.Scripts ?? new Dispatcher(trusted,diagnostics);
            if (gameRun!=null && flags.HasFlag(Mode.Imported))
                ConfigureMovement(gameRun,built==null ? MotionReserve.Measure(scene,levels,
                    ()=>dispatcher.PoolRules.ToArray(),default) : built.MeshMotion);
            var files=new GameDataFiles(levels?.Root ?? Path.GetDirectoryName(Path.GetFullPath(scene))!,
                built==null ? null : built.Resources?.Data ?? []);
            dispatcher.DataFiles=files;
            built?.Resources?.CheckActions(dispatcher.Actions);
            var controllers=dispatcher.AnimationTypes;
            var lifetime=gameRun?.PlayerBindings.Owner;
            save?.Prepare(dispatcher);
            var actions = bindings == null ? dispatcher.Actions : dispatcher.Actions.WithBindings(bindings);
            if (playback!=null) replay??=InputReplay.Load(playback,actions);
            if (gameRun!=null)
            {
                if (built!=null && (produceInput || replay!=null))
                    gameRun.ReplayBuild=Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(
                        JsonSerializer.SerializeToUtf8Bytes(built.Files)));
                if (replaySeed is {} chosen) gameRun.ReplaySeed=chosen;
                if (replay!=null)
                {
                    if (replaySeed!=null && replay.Origin is {} origin && origin.Seed!=replaySeed)
                        throw new ArgumentException("The selected seed differs from the recording.");
                    gameRun.PrepareReplay(replay,save?.Restore);
                }
            }
            if (replay != null) frames = ((uint)replay.Ticks + frameTicks-1) / frameTicks;
            using var film=filmFolder==null ? null : new FilmCapture(filmFolder,width,height,frames,frameTicks,
                                                                       writers,imagesMiB,pixelsMiB,cache,timings);
            if (film!=null && audio!=null) audioOutput=film.Audio;
            using var waveform=audioOutput==null ? null : new SoundCapture(audioOutput,
                replay==null ? (ulong)frames*frameTicks : (ulong)replay.Ticks);
            var driver=gameRun==null ? null : new PlayerDriver(gameRun,diagnostics,
                liveReplay || visible || (frames==0 && playback==null),produceInput)
                {Capture=waveform,Recorder=produceInput ? new(actions) : null,Playback=replay};
            if (reloadSource != null && (reloadFrame == 0 || flags.HasFlag(Mode.WindowCheck)))
                throw new ArgumentException("--reload-from requires an offscreen scheduled reload");
            if (reloadFrame != 0)
            {
                if (snapshot || !flags.HasFlag(Mode.Imported) || reloadFrame > frames)
                    throw new ArgumentException("A scheduled reload requires a library and a frame within the run");
                if (flags.HasFlag(Mode.ApplyAt) && flags.HasFlag(Mode.WindowCheck))
                    throw new ArgumentException("--apply-at requires offscreen playback");
                if (!flags.HasFlag(Mode.ApplyAt) && reloadFrame == frames)
                    throw new ArgumentException("--reload-at must start before the last frame");
            }
            if (verify && frames == 0 && recording == null) throw new ArgumentException("--verify requires --frames, --record or --replay");
            if (snapshot && (assembly != null || verify || frames == 0 || capture == null || flags.HasFlag(Mode.WindowCheck)))
                throw new ArgumentException("--snapshot requires a frozen scene and an offscreen capture without scripts");
            if (csv != null && (frames == 0 || !Path.GetExtension(csv).Equals(".csv", StringComparison.OrdinalIgnoreCase)
                || !Directory.Exists(Path.GetDirectoryName(csv)) || File.Exists(csv)))
                throw new ArgumentException("Supply --frames and a new CSV path in an existing directory");
            if (csv != null) stagedCsv = Path.Combine(Path.GetDirectoryName(csv)!, $"Cosmic-{Guid.NewGuid():N}.csv");
            if (capture!=null) staged=StageImage(capture,frames);
            byte[]? replacement = reloadSource == null ? null : Encoding.UTF8.GetBytes(reloadSource + '\0');
            var (steps, authored) = ReadInput(input, frames, frameTicks, !snapshot && (!flags.HasFlag(Mode.WindowCheck) || customCheck), actions);
            uint inputTicks=replay!=null ? (uint)replay.Ticks : authored.Length==0 || customCheck ? 0u : frames*frameTicks;
            uint recordingLimit=produceInput ? InputReplay.MaximumTicks : 0u;
            var controls = actions.Compile();
            var history=mode==ProfileMode.Off ? Array.Empty<TickSample>() :
                GC.AllocateArray<TickSample>(Project.ProfileHistory,pinned:true);
            if (audio!=null && !mute && (liveReplay || visible || frames==0))
            {
                try
                {
                    gameRun!.StartSoundOutput();
                    if (diagnostics && gameRun.SoundOutputFormat is { } device)
                        Console.WriteLine($"Audio device {device.Driver} rate={device.Rate} channels={device.Channels} frames={device.BufferFrames}");
                }
                catch (IOException error) { Console.Error.WriteLine("Audio output unavailable. "+error.Message); }
            }
            var source=new PlayerInput(actions,dispatcher,driver,authored,replay,customCheck);
            var handle=GCHandle.Alloc((object?)driver ?? dispatcher);
            var inputHandle=GCHandle.Alloc(source);
            bool retained=false;
            Report report;
            try
            {
                lifetime?.DangerousAddRef(ref retained);
                byte* error = stackalloc byte[1024];
                fixed (WindowEvent* tape=events)
                fixed (ControlBinding* map = controls)
                fixed (byte* file = replacement)
                fixed (byte* name = title)
                fixed (TickSample* records = history)
                fixed (Native.PoolRule* rules = dispatcher.PoolRules)
                fixed (ulong* scripts = controllers)
                fixed (byte* rig = motion.PathBytes)
                fixed (byte* folder = film?.Folder)
                fixed (byte* application = Encoding.UTF8.GetBytes(AppContext.BaseDirectory+"\0"))
                {
                    PlayerProfile profile=new() { Mode=mode,Capacity=(uint)history.Length,Ticks=records };
                    var animation=motion.Describe(rig,scripts,controllers.Length,false,gameRun);
                    var filmSettings=film==null ? default : film.Settings(folder);
                    var settings = new Settings(width, height, frames, flags, reloadFrame, inputTicks,
                                                0, (nint)file, (nint)map, (uint)controls.Length,
                                                recordingLimit, 0, (nint)name,
                                                mode==ProfileMode.Off ? 0 : (nint)(&profile),
                                                driver==null ? (nint)rules : 0,
                                                driver==null ? (uint)dispatcher.PoolRules.Length : 0,(quality ?? 0) | (resolution ?? 0),
                                                lifetime?.DangerousGetHandle() ?? 0,
                                                driver==null ? 0 : (nint)(delegate* unmanaged[Cdecl]<nint,RunPhase,CompactTick*,ulong*,int>)&PlayerDriver.Drive,
                                                rig==null && scripts==null ? 0 : (nint)(&animation),
                                                !dispatcher.HasUI ? 0 : (nint)(delegate* unmanaged[Cdecl]<nint,UiBuffer*,int>)&ReadUI,
                                                !dispatcher.HasUI ? 0 : (nint)(delegate* unmanaged[Cdecl]<nint,int,int,float,float,int>)&HitUI,tapX,tapY,
                                                film==null ? 0 : (nint)(&filmSettings),(nint)application,
                                                save?.Restore?.Tick ?? 0);
                    var inputProvider=source.Describe(inputHandle,holdFrames);
                    var options=DescribeWindow(window,tape,events.Length,
                        customCheck && authored.Length!=0 ? (uint)authored[^1].End : 0u,visible);
                    options.ProcessToEntryNs=ulong.MaxValue;
                    options.ManifestNs=manifestReady;
                    options.ScriptsNs=scriptsReady;
                    if (telemetryPath!=null)
                    {
                        try
                        {
                            using var process=System.Diagnostics.Process.GetCurrentProcess();
                            var delta=entryUtc-process.StartTime.ToUniversalTime();
                            if (delta.Ticks>=0) options.ProcessToEntryNs=checked((ulong)delta.Ticks*100);
                        }
                        catch (Exception ex) when (ex is System.ComponentModel.Win32Exception or InvalidOperationException or
                            NotSupportedException or OverflowException) { }
                    }
                    options.NativeCallNs=Offset();
                    int code=cosmic_player_run_configured(scene,catalog,staged,cache,stagedCsv,in settings,
                        driver==null ? &Dispatcher.Dispatch : null,GCHandle.ToIntPtr(handle),out report,error,1024,
                        telemetryPath,&inputProvider,workers,in options);
                    if (source.Failure is {} inputError)
                        System.Runtime.ExceptionServices.ExceptionDispatchInfo.Throw(inputError);
                    if (code!=0 && profile.Page.Count>0)
                    {
                        try { ReportTicks(timings,history,profile,false); }
                        catch (Exception problem) { Console.Error.WriteLine("Tick profile failed. "+problem.Message); }
                    }
                    if (driver?.Failure is { } failure)
                        System.Runtime.ExceptionServices.ExceptionDispatchInfo.Throw(failure);
                    dispatcher.Check(code, code == 0 ? null : Marshal.PtrToStringUTF8((nint)error) ?? "Player error");
                    source.VerifyHold();
                    if (mode!=ProfileMode.Off)
                    {
                        if (profile.Page.Latest!=report.Ticks) throw new InvalidDataException("Player profile count mismatch");
                        ReportTicks(timings,history,profile,true);
                    }
                }
            }
            finally
            {
                if (retained) lifetime!.DangerousRelease();
                inputHandle.Free();
                handle.Free();
                // Native startup and shutdown can both fail. Always join
                // writes from earlier successful ticks before process exit.
                save?.Writer?.Drain();
            }
            Console.WriteLine($"{game} frames={report.Frames} ticks={report.Ticks} retries={report.Retries} " +
                              $"droppedTicks={report.Dropped} world={report.Digest:x16}");
            var mix=gameRun?.LastSound;
            if (mix is { } sound) ReportSound(sound);
            if (diagnostics && driver?.Delivery is { } delivery)
                Console.WriteLine($"Audio delivery accepted={delivery.Accepted} rejected={delivery.Rejected} played={delivery.Played} missing={delivery.Missing} underruns={delivery.Underruns} callbacks={delivery.Callbacks} failures={delivery.Failures}");
            if (flags.HasFlag(Mode.Diagnostics)) Console.WriteLine($"Managed fixed callback bytes={gameRun?.ScriptAllocatedBytes ?? dispatcher.AllocatedBytes}");
            if (flags.HasFlag(Mode.Validate)) Console.WriteLine("Validation errors: 0");
            if (replay != null && (report.Digest != replay.ExpectedWorld || report.Ticks != (ulong)replay.Ticks))
                throw new InvalidOperationException($"Replay diverged. Expected world {replay.ExpectedWorld:x16} after {replay.Ticks} ticks");
            var traceResult=driver?.TraceResult;
            if (produceInput && (traceResult==null || traceResult.Ticks!=(long)report.Ticks || traceResult.ExpectedWorld!=report.Digest))
                throw new InvalidOperationException("The finished recording does not cover the session.");
            if ((replay ?? traceResult) is {} evidence)
                Console.WriteLine(evidence.Origin is {} origin ?
                    $"Replay checks={evidence.Checks.Length} seed={origin.Seed} contributors={evidence.Checks[^1].Contributors} "+
                    $"gameplay={evidence.Checks[^1].Gameplay:x16} startTick={origin.RestoredTick ?? 0}" :
                    "Legacy input only. Verification covers the final world with no saved game identity or gameplay checks.");
            // A level activation can replace the dispatcher, even during
            // startup. Only the final committed world owns the exit snapshot.
            var completed=gameRun==null ? dispatcher : gameRun.PlayerBindings.Scripts;
            var final=completed.ExitSnapshot;
            if (completed.ExitUI is { } ui)
                Console.WriteLine($"Game UI tick={ui.Tick} hash={ui.Hash:x16} commands={ui.Commands} text={ui.TextUnits} buttons={ui.Buttons}");
            if (verify)
            {
                ulong seed=gameRun?.ReplaySeed ?? 0;
                string? identity=gameRun?.ReplayBuild;
                // Release the player and its retained pages before the independent pass.
                gameRun?.Dispose();
                Verify(scene, reloadSource ?? catalog, customCheck ? flags & ~Mode.WindowCheck : flags, report, trusted, steps, actions,
                       flags.HasFlag(Mode.WindowCheck) ? null : replay ?? traceResult,
                       save,final,levels,open,audio,loadedAudioHash,mix,completed.ExitUI,
                       tapX,tapY,(int)width,(int)height,holdFrames,files,gameId,
                       seed,identity,traceResult,workers);
            }
            if (recording != null)
            {
                traceResult!.SaveNew(recording);
                Console.WriteLine($"Recorded {report.Ticks} ticks to {recording}");
            }
            if (csv != null)
            {
                File.Move(stagedCsv!, csv, false);
                stagedCsv = null;
                Console.WriteLine($"Saved {csv}");
            }
            if (capture != null)
            {
                File.Move(staged!, capture, false);
                staged = null;
                Console.WriteLine($"Saved {capture}");
            }
            waveform?.Publish(report.Ticks,film==null);
            film?.Publish(replay??traceResult!,game,mix,completed.ExitUI);
            save?.Publish(final,report.Ticks);
            return 0;
        }
        catch (Exception error)
        {
            Console.Error.WriteLine($"Cosmic Player: {error.Message}");
            return 1;
        }
        finally
        {
            if (staged != null && File.Exists(staged)) File.Delete(staged);
            if (stagedCsv != null && File.Exists(stagedCsv)) File.Delete(stagedCsv);
        }
    }
}

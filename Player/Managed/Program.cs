using Cosmic;
using System.Globalization;
using System.Numerics;
using System.Runtime.InteropServices;
using System.Runtime.Loader;
using System.Text;
using System.Text.Json;

[assembly: DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]

internal static unsafe partial class Program
{
    private const string Library = "CosmicNative";
    [Flags] private enum Mode : uint { Validate = 1, Raster = 2, WindowCheck = 4, Diagnostics = 8, Imported = 16, ApplyAt = 32, Inspect = 64, HasSolver = 128, Authored = 256, LiveReplay = 512, Reference = 1024, PreferVolume = 2048 }
    [StructLayout(LayoutKind.Sequential)]
    private readonly record struct Settings(uint Width, uint Height, uint Frames, Mode Flags, uint ReloadFrame,
                                            uint InputTicks, nint Inputs, nint ReloadSource, nint Bindings,
                                            uint BindingCount, uint RecordingCapacity, nint Recording, nint Title,
                                            nint Profile, nint Pools, uint PoolCount, uint Quality,
                                            nint Runtime=0, nint Drive=0, nint Motion=0, nint ReadUi=0, nint HitUi=0,
                                            int TapX=-1,int TapY=-1,nint Film=0,nint Application=0,ulong GameOrigin=0);
    private readonly record struct Step(uint Ticks, Vector2 Move, string[]? Held, string[]? Taps);
    [StructLayout(LayoutKind.Sequential)]
    private readonly record struct Report(ulong Frames, ulong Ticks, ulong Retries, ulong Dropped, ulong Digest);

    [LibraryImport(Library)] private static partial uint cosmic_player_version();
    [LibraryImport(Library)] private static partial uint cosmic_player_ui_buffer_size();
    [LibraryImport(Library)] private static partial uint cosmic_player_settings_size();
    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    private static partial int cosmic_player_run(string scene, string catalog, string? capture, string? cache, string? csv, in Settings settings,
        delegate* unmanaged[Cdecl]<nint, Native.Call*, int> callback, nint context,
        out Report report, byte* error, uint length);
    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    private static partial int cosmic_player_trace(string scene, string catalog, string? capture, string? cache, string? csv, in Settings settings,
        delegate* unmanaged[Cdecl]<nint, Native.Call*, int> callback, nint context,
        out Report report, byte* error, uint length, string telemetryPath);

    // Independent replay through the headless project. Compare every bit of
    // every world transform, including children with no attached scripts.
    private static void Verify(string scene, string catalog, Mode flags, Report report,
                               System.Reflection.Assembly? trusted, Step[] steps, GameActions actions, InputReplay? replay,
                               PlayerSave? save, SaveSnapshot? captured,LevelLibrary? levels,Project.PlayerLibraryOpener? open,
                               string? audio,string? audioHash,SoundReport? mix,UiSummary? ui,
                               int tapX,int tapY,int width,int height)
    {
        bool imported = flags.HasFlag(Mode.Imported);
        using var project=Project.OpenPlayer(save?.Game ?? Guid.Empty,scene,trusted,false,catalog,imported,levels,open);
        if (audio!=null) LoadSounds(project,audio,audioHash);
        if (save?.Restore is { } restored) project.Play(project.State.Revision,restored);
        else project.Play(project.State.Revision);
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
            if (tapX<0) project.Advance(project.State.Revision,13,move,project.Actions.Sample(held));
            else
            {
                project.Advance(project.State.Revision,9,move,project.Actions.Sample(held));
                int action=project.HitTestUI(project.State.Revision,width,height,tapX+.5f,tapY+.5f);
                if (action==0) throw new InvalidOperationException("The headless window tap missed");
                var input=project.Actions.Sample(held) with { Pulses=ButtonState.Mask(action) };
                project.Advance(project.State.Revision,4,move,input);
            }
            project.Advance(project.State.Revision, (uint)report.Ticks - 13, default, project.Actions.Sample(taps: taps));
        }
        else
        {
            uint remaining = checked((uint)report.Ticks);
            foreach (var step in steps)
            {
                project.Advance(project.State.Revision, step.Ticks, step.Move,
                                project.Actions.Sample(step.Held, step.Taps));
                remaining -= step.Ticks;
            }
            if (remaining > 0) project.Advance(project.State.Revision, remaining);
        }
        var state = project.State;
        if ((verified ?? project.WorldDigest(state.Revision)) != report.Digest || state.RunTick != report.Ticks)
            throw new InvalidOperationException("The headless and rendered worlds disagree");
        if (captured != null) CompareCheckpoint(captured,project.CaptureState(state.Revision));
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

    // Expand once on the pinned heap. Fixed ticks index immutable input
    // directly, including across render retries. Unspecified tail is idle.
    private static (Step[], TickInput[]) ReadInput(string? path, uint frames, uint frameTicks, bool unattended, GameActions actions)
    {
        if (path == null) return ([], []);
        if (!unattended || frames == 0) throw new ArgumentException("Use --input with offscreen --frames");
        using var file = File.OpenRead(path);
        if (file.Length is < 2 or > 4 * 1024 * 1024) throw new ArgumentException("Invalid input recording size");
        using var recording = JsonDocument.Parse(file, new JsonDocumentOptions { MaxDepth = 4, AllowDuplicateProperties = false });
        var root = recording.RootElement;
        int ticks = checked((int)(frames*frameTicks));
        if (root.ValueKind != JsonValueKind.Array || root.GetArrayLength() < 1 || root.GetArrayLength() > ticks)
            throw new ArgumentException($"Supply between 1 and {ticks} input steps");
        static string[] Names(JsonElement list)
        {
            if (list.ValueKind != JsonValueKind.Array || list.GetArrayLength() > 64)
                throw new ArgumentException("Expected an array of up to 64 button names");
            return list.EnumerateArray().Select(v =>
                v.ValueKind == JsonValueKind.String ? v.GetString()! : throw new ArgumentException("Expected button name")).ToArray();
        }
        var steps = new Step[root.GetArrayLength()];
        var inputs = GC.AllocateArray<TickInput>(ticks, pinned: true);
        int current = 0, index = 0;
        foreach (var item in root.EnumerateArray())
        {
            uint count = 0;
            Vector2 move = default;
            string[]? held = null, taps = null;
            foreach (var property in item.EnumerateObject())
            {
                switch (property.Name)
                {
                    case "ticks": count = property.Value.GetUInt32(); break;
                    case "horizontal": move.X = property.Value.GetSingle(); break;
                    case "vertical": move.Y = property.Value.GetSingle(); break;
                    case "held": held = Names(property.Value); break;
                    case "taps": taps = Names(property.Value); break;
                    default: throw new ArgumentException($"Unknown input property '{property.Name}'");
                }
            }
            if (count == 0 || count > ticks-current || !(Math.Abs(move.X) <= 1 && Math.Abs(move.Y) <= 1))
                throw new ArgumentException("Input steps must fit the tick budget with both axes in [-1,1]");
            var sample = actions.Sample(held, taps);
            steps[index++] = new(count, move, held, taps);
            inputs.AsSpan(current, (int)count).Fill(new(move, new(sample.Held)));
            inputs[current] = new(move, sample);
            current += (int)count;
        }
        return (steps, inputs);
    }

    private static int Main(string[] args)
    {
        string? staged = null, stagedCsv = null;
        try
        {
            if (args is ["--authored",..]) return CaptureAuthored(args,ref staged);
            var scene = Path.Combine(AppContext.BaseDirectory, "Assets", "Observatory.scene.json");
            var catalog = Path.Combine(AppContext.BaseDirectory, "Assets", "Orbit.assets.json");
            string? assembly = null, capture = null, cache = null, csv = null, input = null, reloadSource = null, bindings = null;
            string? recording = null, playback = null;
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
            uint frames = 0, width = 1280, height = 720, reloadFrame = 0;
            uint? quality=null,resolution=null;
            bool choseGi=false;
            int tapX=-1,tapY=-1;
            Mode flags = 0;
            bool verify = false, snapshot = false, provider = false;
            bool inspect=GameHost && args is ["--verify-build"];
            if (inspect)
            {
                // A background verifier has no console code page. Keep
                // names and file diagnostics intact in the parent's pipes.
                if (Console.IsOutputRedirected)
                    Console.SetOut(new StreamWriter(Console.OpenStandardOutput(),new UTF8Encoding(false)) { AutoFlush=true });
                if (Console.IsErrorRedirected)
                    Console.SetError(new StreamWriter(Console.OpenStandardError(),new UTF8Encoding(false)) { AutoFlush=true });
            }
            var built=GameHost ? BuiltGame.Read(AppContext.BaseDirectory,inspect) : null;
            if (built!=null)
            {
                scene=Path.Combine(AppContext.BaseDirectory,BuiltGame.Scene);
                if (built.Content=="pack") flags|=Mode.Imported;
                if (built.Streaming!=null) stream.Use(built.Streaming);
                if (built.Animation!=null) motion.Use(built.Animation);
                if (built.Audio) audio=Path.Combine(AppContext.BaseDirectory,BuiltGame.Bank);
                catalog=Path.Combine(AppContext.BaseDirectory,built.Content=="pack" ? BuiltGame.Pack : BuiltGame.Catalog);
            }
            for (int i = 0; !inspect && i < args.Length; ++i)
            {
                if (built!=null && args[i] is "--scene" or "--scripts" or "--library" or "--catalog" or
                    "--audio" or "--snapshot" or "--reload-at" or "--apply-at" or "--reload-from" or
                    "--motion" or "--pose-slots" or "--motion-limit-mib" or "--solver-limit-mib" or
                    "--stream-index" or "--asset-limit-mib" or "--upload-limit-mib" or "--gpu-limit-mib" or "--preload-limit-mib")
                    throw new ArgumentException("The contents of an exported game are fixed");
                string Value() => ++i < args.Length ? args[i] : throw new ArgumentException("Missing option value");
                switch (args[i])
                {
                    case "--checkpoint-directory": progress.DirectoryName = Path.GetFullPath(SaveOptions.Once(progress.DirectoryName,Value())); break;
                    case "--checkpoint-slot": progress.Slot = SaveOptions.Once(progress.Slot,Value()); break;
                    case "--game-id": progress.Game = SaveOptions.Once(progress.Game,Value()); break;
                    case "--write-checkpoint": progress.Expected = SaveOptions.Once(progress.Expected,Value()); break;
                    case "--resume-checkpoint" when !progress.Resume: progress.Resume = true; break;
                    case "--checkpoint-info" when !progress.Info: progress.Info = true; break;
                    case "--use-save-profile" when !progress.Profile: progress.Profile = true; break;
                    case "--no-checkpoints" when !progress.Off: progress.Off = true; break;
                    case "--scene": scene = Path.GetFullPath(Value()); break;
                    case "--motion" when motion.File==null: motion.File=Path.GetFullPath(Value()); break;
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
                    case "--scripts": assembly = Path.GetFullPath(Value()); break;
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
                    case "--size":
                        (width,height)=ImageSize(Value());
                        break;
                    case "--validation": flags |= Mode.Validate; break;
                    case "--raster": flags |= Mode.Raster; break;
                    case "--gi" when !choseGi: flags |= ParseGi(Value()); choseGi=true; break;
                    case "--quality" when !quality.HasValue: quality=ParseQuality(Value()); break;
                    case "--render-scale" when !resolution.HasValue: resolution=ParseRenderScale(Value()); break;
                    case "--diagnostics": flags |= Mode.Diagnostics; break;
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
                    case "--window-check": flags |= Mode.WindowCheck; break;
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
            bool liveReplay=flags.HasFlag(Mode.LiveReplay);
            uint frameTicks=FilmCapture.Step(filmFolder,fps,writers,imagesMiB,pixelsMiB);
            if (filmFolder!=null)
            {
                if (liveReplay || flags.HasFlag(Mode.WindowCheck) || snapshot || reloadFrame!=0 || reloadSource!=null ||
                    recording!=null || audioOutput!=null || capture!=null || csv!=null || (frames==0 && playback==null))
                    throw new ArgumentException("Use --film with --frames or --replay. It writes its own images, controls and audio.");
                verify=true;
            }
            if (frames*frameTicks>InputReplay.MaximumTicks)
                throw new ArgumentException("Requested duration exceeds 65536 simulation ticks");
            if (audio!=null && (snapshot || reloadFrame!=0))
                throw new ArgumentException("Audio requires gameplay and a fixed asset provider");
            if (audioOutput!=null && (audio==null || liveReplay || flags.HasFlag(Mode.WindowCheck) ||
                (frames==0 && playback==null) || progress.Info))
                throw new ArgumentException("Use --audio-out with a sound bank and an offscreen --frames or --replay run");
            if (liveReplay && (flags.HasFlag(Mode.WindowCheck) || csv!=null || reloadFrame!=0 || reloadSource!=null))
                throw new ArgumentException("Live replay uses elapsed time. Frame benchmarks, window checks and scheduled reloads require fixed frames.");
            if (flags.HasFlag(Mode.WindowCheck) && frames < 6)
                throw new ArgumentException("--window-check requires at least six frames");
            if (tapX>=0 && (!flags.HasFlag(Mode.WindowCheck) || tapX>=width || tapY>=height))
                throw new ArgumentException("Use --window-tap X Y inside a --window-check viewport");
            if (recording != null && (snapshot || File.Exists(recording) || Directory.Exists(recording) ||
                !Directory.Exists(Path.GetDirectoryName(recording)) ||
                !Path.GetExtension(recording).Equals(".creplay", StringComparison.OrdinalIgnoreCase)))
                throw new ArgumentException("Supply a new .creplay path in an existing directory for --record");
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
            var trusted = built!=null ? LoadBuild(built) : snapshot ? null :
                assembly != null ? AssemblyLoadContext.Default.LoadFromAssemblyPath(assembly) :
                flags.HasFlag(Mode.Imported) ? null :
                AssemblyLoadContext.Default.LoadFromAssemblyPath(Path.Combine(AppContext.BaseDirectory,"Orbit.dll"));
            if (inspect)
            {
                motion.Resolve(stream,flags.HasFlag(Mode.Imported),catalog,false,false,built!.Levels!=null);
                CheckBuild(built!,scene,catalog,flags,trusted!,motion,
                    motion.Opener ?? stream.Select(built!.Levels,flags.HasFlag(Mode.Imported),catalog));
                return 0;
            }
            if (progress.Info && (capture != null || csv != null || input != null || frames != 0 ||
                reloadFrame != 0 || verify || flags.HasFlag(Mode.WindowCheck)))
                throw new ArgumentException("Use --checkpoint-info independently of player controls");
            var levels=built!=null ? built.Levels : snapshot ? null :
                LevelLibrary.Discover(Path.GetDirectoryName(scene)!);
            if (levels!=null && reloadFrame!=0) throw new ArgumentException("Registered levels use one shared asset provider");
            motion.Resolve(stream,flags.HasFlag(Mode.Imported),catalog,reloadFrame!=0,snapshot,levels!=null);
            var save = progress.Open(built,trusted,assembly != null,frames == 0,
                                     recording != null || playback != null || filmFolder!=null,snapshot,!verify && !flags.HasFlag(Mode.WindowCheck));
            if (progress.Info) return 0;
            stream.TraceFirstOpen=telemetryPath!=null;
            var open=motion.Opener ?? stream.Select(levels,flags.HasFlag(Mode.Imported),catalog,built==null ? null : save?.Restore?.LevelId);
            if (built!=null) cache??=GameCache(built.Id);
            byte[]? title=built==null ? null : Encoding.UTF8.GetBytes(built.Name+'\0');
            bool diagnostics=flags.HasFlag(Mode.Diagnostics);
            string? audioHash=built?.Audio==true ? built.Files.Single(f=>f.Path==BuiltGame.Bank).Sha256 : null;
            using var gameRun=levels==null && motion.File==null && audio==null ? null :
                Project.OpenPlayer(built?.Id ?? save?.Game ?? Guid.Empty,scene,trusted,diagnostics,catalog,flags.HasFlag(Mode.Imported),levels,open);
            if (audio!=null) LoadSounds(gameRun!,audio,audioHash);
            string? loadedAudioHash=gameRun?.Sounds?.FileHash;
            var dispatcher=gameRun?.PlayerBindings.Scripts ?? new Dispatcher(trusted,diagnostics);
            var controllers=dispatcher.AnimationTypes;
            var lifetime=gameRun?.PlayerBindings.Owner;
            save?.Prepare(dispatcher);
            var actions = bindings == null ? dispatcher.Actions : dispatcher.Actions.WithBindings(bindings);
            var replay = playback == null ? null : InputReplay.Load(playback, actions);
            if (replay != null) frames = ((uint)replay.Ticks + frameTicks-1) / frameTicks;
            using var film=filmFolder==null ? null : new FilmCapture(filmFolder,width,height,frames,frameTicks,
                                                                       writers,imagesMiB,pixelsMiB,cache,timings);
            if (film!=null && audio!=null) audioOutput=film.Audio;
            bool produceInput=recording!=null || (film!=null && replay==null);
            using var waveform=audioOutput==null ? null : new SoundCapture(audioOutput);
            var driver=gameRun==null ? null : new PlayerDriver(gameRun,diagnostics,
                liveReplay || (frames==0 && playback==null),produceInput) { Capture=waveform };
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
            if (csv != null) stagedCsv = Path.Combine(Path.GetDirectoryName(csv)!, $"Orbit-{Guid.NewGuid():N}.csv");
            if (capture!=null) staged=StageImage(capture,frames);
            byte[]? replacement = reloadSource == null ? null : Encoding.UTF8.GetBytes(reloadSource + '\0');
            var (steps, authored) = ReadInput(input, frames, frameTicks, !snapshot && !flags.HasFlag(Mode.WindowCheck), actions);
            ReadOnlySpan<TickInput> inputs = replay == null ? authored : replay.Samples;
            var recorded = !produceInput ? Array.Empty<TickInput>() :
                GC.AllocateArray<TickInput>(frames != 0 ? (int)(frames*frameTicks) : InputReplay.MaximumTicks, pinned: true);
            var controls = actions.Compile();
            var history=mode==ProfileMode.Off ? Array.Empty<TickSample>() :
                GC.AllocateArray<TickSample>(Project.ProfileHistory,pinned:true);
            if (audio!=null && !mute && (liveReplay || frames==0))
            {
                try
                {
                    gameRun!.StartSoundOutput();
                    if (diagnostics && gameRun.SoundOutputFormat is { } device)
                        Console.WriteLine($"Audio device {device.Driver} rate={device.Rate} channels={device.Channels} frames={device.BufferFrames}");
                }
                catch (IOException error) { Console.Error.WriteLine("Audio output unavailable. "+error.Message); }
            }
            var handle=GCHandle.Alloc((object?)driver ?? dispatcher);
            bool retained=false;
            Report report;
            try
            {
                lifetime?.DangerousAddRef(ref retained);
                byte* error = stackalloc byte[1024];
                fixed (TickInput* data = inputs)
                fixed (TickInput* trace = recorded)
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
                    var animation=motion.Describe(rig,scripts,controllers.Length,false);
                    var filmSettings=film==null ? default : film.Settings(folder);
                    var settings = new Settings(width, height, frames, flags, reloadFrame, (uint)inputs.Length,
                                                (nint)data, (nint)file, (nint)map, (uint)controls.Length,
                                                (uint)recorded.Length, (nint)trace, (nint)name,
                                                mode==ProfileMode.Off ? 0 : (nint)(&profile),
                                                driver==null ? (nint)rules : 0,
                                                driver==null ? (uint)dispatcher.PoolRules.Length : 0,(quality ?? 0) | (resolution ?? 0),
                                                lifetime?.DangerousGetHandle() ?? 0,
                                                driver==null ? 0 : (nint)(delegate* unmanaged[Cdecl]<nint,RunPhase,TickInput*,ulong*,int>)&PlayerDriver.Drive,
                                                rig==null && scripts==null ? 0 : (nint)(&animation),
                                                !dispatcher.HasUI ? 0 : (nint)(delegate* unmanaged[Cdecl]<nint,UiBuffer*,int>)&ReadUI,
                                                !dispatcher.HasUI ? 0 : (nint)(delegate* unmanaged[Cdecl]<nint,int,int,float,float,int>)&HitUI,tapX,tapY,
                                                film==null ? 0 : (nint)(&filmSettings),(nint)application,
                                                save?.Restore?.Tick ?? 0);
                    int code = telemetryPath == null
                        ? cosmic_player_run(scene, catalog, staged, cache, stagedCsv, in settings,
                            driver==null ? &Dispatcher.Dispatch : null, GCHandle.ToIntPtr(handle), out report, error, 1024)
                        : cosmic_player_trace(scene, catalog, staged, cache, stagedCsv, in settings,
                            driver==null ? &Dispatcher.Dispatch : null, GCHandle.ToIntPtr(handle), out report, error, 1024,telemetryPath);
                    if (code!=0 && profile.Page.Count>0)
                    {
                        try { ReportTicks(timings,history,profile,false); }
                        catch (Exception problem) { Console.Error.WriteLine("Tick profile failed. "+problem.Message); }
                    }
                    if (driver?.Failure is { } failure)
                        System.Runtime.ExceptionServices.ExceptionDispatchInfo.Throw(failure);
                    dispatcher.Check(code, code == 0 ? null : Marshal.PtrToStringUTF8((nint)error) ?? "Player error");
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
                handle.Free();
                // Native startup and shutdown can both fail. Always join
                // writes from earlier successful ticks before process exit.
                save?.Writer?.Drain();
            }
            string game = built?.Name ?? (flags.HasFlag(Mode.Imported) ? "Cosmic" : "Orbit");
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
            var traceResult = !produceInput ? null :
                InputReplay.Capture(actions, recorded.AsSpan(0, checked((int)report.Ticks)), report.Digest);
            // A level activation can replace the dispatcher, even during
            // startup. Only the final committed world owns the exit snapshot.
            var completed=gameRun==null ? dispatcher : gameRun.PlayerBindings.Scripts;
            var final=completed.ExitSnapshot;
            if (completed.ExitUI is { } ui)
                Console.WriteLine($"Game UI tick={ui.Tick} hash={ui.Hash:x16} commands={ui.Commands} text={ui.TextUnits} buttons={ui.Buttons}");
            if (verify)
            {
                // Release the player and its retained pages before the independent pass.
                gameRun?.Dispose();
                Verify(scene, reloadSource ?? catalog, flags, report, trusted, steps, actions,
                       frames == 0 ? traceResult : replay,save,final,levels,open,audio,loadedAudioHash,mix,completed.ExitUI,
                       tapX,tapY,(int)width,(int)height);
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

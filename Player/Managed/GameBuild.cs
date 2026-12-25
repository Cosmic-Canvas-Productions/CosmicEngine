using Cosmic;
using System.Reflection;
using System.Runtime.InteropServices;

internal static unsafe partial class Program
{
    private static (string Name,string Scene,string Catalog,string Scripts) BundledGame(string? requested)
    {
        var metadata=typeof(Program).Assembly.GetCustomAttributes<AssemblyMetadataAttribute>()
            .Where(item=>item.Key.StartsWith("Cosmic.Sample",StringComparison.Ordinal))
            .ToDictionary(item=>item.Key,item=>item.Value,StringComparer.Ordinal);
        if (metadata.GetValueOrDefault("Cosmic.Sample") is not { Length:>0 } name ||
            (requested!=null && !string.Equals(name,requested,StringComparison.OrdinalIgnoreCase)))
            throw new ArgumentException("No matching sample is bundled. Supply --scene with --catalog or --library.");
        string Local(string part)=>HostPath.File(AppContext.BaseDirectory,metadata["Cosmic.Sample."+part]!);
        return (name,Local("Scene"),Local("Catalog"),Local("Scripts"));
    }

    // Older builds use the historical apphost name. Current exports
    // select the game through their own runtime configuration.
    // Load only the two engine libraries next to this installation. The
    // Win32 loader's default search can fail before the full path reaches
    // MAX_PATH. The absolute device form also handles UNC game directories.
    private static void ResolveGameLibraries()
    {
        if (!OperatingSystem.IsWindows()) return;
        static nint Resolve(string name,Assembly assembly,DllImportSearchPath? search)=>
            name is "CosmicNative" or "CosmicPhysics"
                ? NativeLibrary.Load(HostPath.Native(Path.Combine(AppContext.BaseDirectory,name+".dll"))) : 0;
        NativeLibrary.SetDllImportResolver(typeof(Program).Assembly,Resolve);
        NativeLibrary.SetDllImportResolver(typeof(Behaviour).Assembly,Resolve);
    }

    private static bool GameHost=>AppContext.GetData(BuiltGame.LaunchProperty) is "1" ||
        string.Equals(Path.GetFileName(Environment.ProcessPath),"Play.exe",StringComparison.OrdinalIgnoreCase);

    private static string? LocalAppHost()
    {
        string? path=Environment.ProcessPath;
        if (path==null || !OperatingSystem.IsWindows() ||
            !string.Equals(Path.GetDirectoryName(path),Path.TrimEndingDirectorySeparator(AppContext.BaseDirectory),
                StringComparison.OrdinalIgnoreCase)) return null;
        return Path.GetFileName(path);
    }

    private static Assembly LoadBuild(BuiltGame game)
    {
        var image=new ScriptImage(HostPath.File(AppContext.BaseDirectory,BuiltGame.Entry),default,false);
        if (image.Name!="Game" || image.Digest!=game.Scripts || image.NativeDigest!=game.Native)
            throw new InvalidDataException("Game libraries differ from the exported build");
        return new ScriptImage.Context(image,collectible:false).LoadGame();
    }

    private static string GameCache(Guid id)
    {
        string local=Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        if (string.IsNullOrEmpty(local)) throw new IOException("Unable to find the local game cache folder");
        return Path.Combine(local,"Cosmic","Games",id.ToString("N"),"Pipelines");
    }

    // Inspect each saved document with the same schema and immutable
    // asset provider. The callbacks never construct a behaviour, step
    // physics, open a window or create a graphics device.
    private sealed class BuildInspector(Project project,LevelLibrary? levels,bool checkpoint,bool saveOnExit)
    {
        private int index;
        internal Exception? Error { get; private set; }

        [UnmanagedCallersOnly(CallConvs=[typeof(System.Runtime.CompilerServices.CallConvCdecl)])]
        internal static int Next(nint context,RunPhase phase,CompactTick* input,ulong* digest)
        {
            BuildInspector? reader=null;
            try
            {
                if (phase!=RunPhase.InspectNext || input!=null || digest==null) return 1;
                reader=GCHandle.FromIntPtr(context).Target as BuildInspector;
                if (reader==null) return 1;
                return reader.Advance(*digest) ? 2 : 0;
            }
            catch (Exception error)
            {
                if (reader!=null) reader.Error=error;
                return 1;
            }
        }

        private bool Advance(ulong digest)
        {
            var state=project.State;
            if (state.Playing || digest!=project.WorldDigest(state.Revision))
                throw new InvalidDataException("Asset binding changed the authored scene");
            try
            {
                project.ValidateAttachments(state.Revision);
                if (checkpoint || saveOnExit)
                {
                    var capacity=project.InspectCheckpointCapacity(state.Revision);
                    if (checkpoint && capacity.Records==0)
                        throw new InvalidDataException("SaveOnCheckpoint requires at least one save record. "+
                            "Add a persistent behaviour or shared game state, or remove the checkpoint policy.");
                    if (capacity.Records!=0 && !capacity.FitsMinimum)
                        throw new InvalidDataException($"Automatic save needs {capacity.Records} records and "+
                            $"at least {capacity.MinimumBytes} bytes. Limits are {capacity.Limits.MaxRecords} "+
                            $"records and {capacity.Limits.MaxBytes} bytes including payloads.");
                }
            }
            catch (Exception error) when (error is InvalidDataException or InvalidOperationException)
            {
                throw new InvalidDataException($"Level {Current} failed verification. {error.Message}",error);
            }
            if (levels==null || index==levels.Levels.Count) return false;
            uint id=levels.Levels[index++].Id;
            try
            {
                string path=levels.FileName(id);
                LevelLibrary.Regular(Path.GetDirectoryName(path)!,true);
                LevelLibrary.Regular(path);
                using var input=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read);
                if (input.Length is <1 or >Project.MaximumSceneBytes)
                    throw new InvalidDataException("Invalid level length");
                byte[] bytes=System.Buffers.ArrayPool<byte>.Shared.Rent((int)input.Length);
                try
                {
                    var data=bytes.AsSpan(0,(int)input.Length);
                    input.ReadExactly(data);
                    string hash=Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(data));
                    if (!string.Equals(hash,levels.Get(id).Sha256,StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException("Level changed during verification");
                    using var next=project.PrepareScene(state.Revision,data);
                    project.CommitScene(next);
                }
                finally { System.Buffers.ArrayPool<byte>.Shared.Return(bytes); }
                return true;
            }
            catch (Exception error) when (error is InvalidDataException or IOException or
                UnauthorizedAccessException or ArgumentException or InvalidOperationException)
            {
                throw new InvalidDataException($"Level {id} failed verification. {error.Message}",error);
            }
        }

        internal int Visited=>index;
        internal uint Current=>index==0 ? 0 : levels!.Levels[index-1].Id;
    }

    private static void CheckBuild(BuiltGame game,string scene,string catalog,Mode flags,Assembly assembly,MotionOptions motion,
                                   Project.PlayerLibraryOpener? open,uint workers)
    {
        if (game.Physics)
        {
            PhysicsNative.Prepare();
            flags|=Mode.HasSolver;
        }
        // Validate the interactive policy before publishing the game. A
        // combined in-play and exit policy must own exactly one local slot.
        var exit=assembly.GetCustomAttribute<SaveOnExitAttribute>();
        var requests=assembly.GetCustomAttribute<SaveOnCheckpointAttribute>();
        if (exit!=null && requests!=null && exit.Slot!=requests.Slot)
            throw new InvalidDataException("Automatic checkpoints must use the same slot");
        using var project=Project.OpenPlayer(game.Id,scene,null,false,catalog,flags.HasFlag(Mode.Imported),game.Levels,open,workers);
        if (game.Audio)
            LoadSounds(project,HostPath.File(AppContext.BaseDirectory,BuiltGame.Bank),
                game.Files.Single(item=>item.Path==BuiltGame.Bank).Sha256);
        project.ReloadScripts(project.State.Revision,assembly);
        ConfigureMovement(project,game.MeshMotion);
        game.Resources?.CheckActions(project.Actions);
        var state=project.State;
        ulong expected=project.WorldDigest(state.Revision);
        var reader=new BuildInspector(project,game.Levels,requests!=null,exit!=null);
        var controllers=project.PlayerBindings.Scripts.AnimationTypes;
        var owner=project.PlayerBindings.Owner;
        var handle=GCHandle.Alloc(reader);
        bool retained=false;
        try
        {
            owner.DangerousAddRef(ref retained);
            ReadOnlySpan<Native.PoolRule> pools=project.PoolRules;
            fixed (Native.PoolRule* rules=pools)
            fixed (ulong* scripts=controllers)
            fixed (byte* rig=motion.PathBytes)
            {
                var animation=motion.Describe(rig,scripts,controllers.Length,true,project);
                var settings=new Settings(1280,720,0,flags|Mode.Inspect,0,0,0,0,0,0,0,0,0,0,
                    (nint)rules,(uint)pools.Length,0,owner.DangerousGetHandle(),
                    (nint)(delegate* unmanaged[Cdecl]<nint,RunPhase,CompactTick*,ulong*,int>)&BuildInspector.Next,
                    rig==null && scripts==null ? 0 : (nint)(&animation));
                byte* error=stackalloc byte[1024];
                int code=cosmic_player_run_workers(scene,catalog,null,null,null,in settings,null,GCHandle.ToIntPtr(handle),
                    out var report,error,1024,null,null,workers);
                if (reader.Error!=null) System.Runtime.ExceptionServices.ExceptionDispatchInfo.Throw(reader.Error);
                if (code!=0)
                    throw new InvalidDataException($"Level {reader.Current} failed verification. "+
                        (Marshal.PtrToStringUTF8((nint)error) ?? "Asset verification failed"));
                if (report.Digest!=expected || reader.Visited!=project.GameLevels.Count)
                    throw new InvalidDataException("Incomplete verification or changed world");
            }
        }
        finally
        {
            if (retained) owner.DangerousRelease();
            handle.Free();
        }
        Console.WriteLine($"Verified {game.Name}, {game.Files.Length} game files, {state.Count} objects, world={expected:x16}");
        if (project.Sounds is { } sounds)
            Console.WriteLine($"Verified audio clips={sounds.Clips.Count} voices={sounds.Voices} bytes={sounds.DecodedBytes} sha256={sounds.FileHash} "+
                $"resident={sounds.ResidentBytes} mapped={sounds.MappedBytes}");
        if (reader.Visited>0) Console.WriteLine($"Verified {reader.Visited} additional levels with one asset provider");
    }
}

using Cosmic;
using System.Reflection;
using System.Runtime.InteropServices;

internal static unsafe partial class Program
{
    // The sample player only loads an external script assembly when
    // explicitly requested. Exported games have a separate apphost name.
    private static bool GameHost=>string.Equals(Path.GetFileName(Environment.ProcessPath),
        "Play.exe",StringComparison.OrdinalIgnoreCase);

    private static Assembly LoadBuild(BuiltGame game)
    {
        var image=new ScriptImage(Path.Combine(AppContext.BaseDirectory,BuiltGame.Entry),default,false);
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
    private sealed class BuildInspector(Project project,LevelLibrary? levels)
    {
        private int index;
        internal Exception? Error { get; private set; }

        [UnmanagedCallersOnly(CallConvs=[typeof(System.Runtime.CompilerServices.CallConvCdecl)])]
        internal static int Next(nint context,RunPhase phase,TickInput* input,ulong* digest)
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
                                   Project.PlayerLibraryOpener? open)
    {
        if (game.Physics)
        {
            PhysicsNative.Prepare();
            flags|=Mode.HasSolver;
        }
        // Validate the interactive policy before publishing the game. A
        // combined in-play and exit policy must own exactly one local slot.
        if (assembly.GetCustomAttribute<SaveOnExitAttribute>() is { } exit &&
            assembly.GetCustomAttribute<SaveOnCheckpointAttribute>() is { } requests && exit.Slot!=requests.Slot)
            throw new InvalidDataException("Automatic checkpoints must use the same slot");
        using var project=Project.OpenPlayer(game.Id,scene,null,false,catalog,flags.HasFlag(Mode.Imported),game.Levels,open);
        if (game.Audio)
            LoadSounds(project,Path.Combine(AppContext.BaseDirectory,BuiltGame.Bank),
                game.Files.Single(item=>item.Path==BuiltGame.Bank).Sha256);
        project.ReloadScripts(project.State.Revision,assembly);
        var state=project.State;
        ulong expected=project.WorldDigest(state.Revision);
        var reader=new BuildInspector(project,game.Levels);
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
                var animation=motion.Describe(rig,scripts,controllers.Length,true);
                var settings=new Settings(1280,720,0,flags|Mode.Inspect,0,0,0,0,0,0,0,0,0,0,
                    (nint)rules,(uint)pools.Length,0,owner.DangerousGetHandle(),
                    (nint)(delegate* unmanaged[Cdecl]<nint,RunPhase,TickInput*,ulong*,int>)&BuildInspector.Next,
                    rig==null && scripts==null ? 0 : (nint)(&animation));
                byte* error=stackalloc byte[1024];
                int code=cosmic_player_run(scene,catalog,null,null,null,in settings,null,GCHandle.ToIntPtr(handle),
                    out var report,error,1024);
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
            Console.WriteLine($"Verified audio clips={sounds.Clips.Count} voices={sounds.Voices} bytes={sounds.DecodedBytes} sha256={sounds.FileHash}");
        if (reader.Visited>0) Console.WriteLine($"Verified {reader.Visited} additional levels with one asset provider");
    }
}

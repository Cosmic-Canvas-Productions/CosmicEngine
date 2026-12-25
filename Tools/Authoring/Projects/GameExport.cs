using ModelContextProtocol;
using System.Diagnostics;
using System.Security.Cryptography;
using System.Text.Json.Nodes;

namespace Cosmic.Tools;

internal enum ExportStep { Scene, Player, Scripts, Verify, Publish, Waiting }

internal sealed record ExportedGame(string Directory,string Name,string Revision,string Sources,
    string Scripts,string Manifest,int Files,long Bytes,bool Packed,bool Physics,double Milliseconds,string Verification,
    GameStreaming? Streaming=null,GameAnimation? Animation=null,string? AudioHash=null,string? Profile=null,string? Settings=null);

internal sealed partial class SceneTools
{
    private Revision ExportRevision(string revision)
    {
        var current=Expected(revision);
        if (current.Playing) throw new McpException("Stop play before exporting a game");
        return current.Revision;
    }

    internal void WriteBuild(string revision,string folder,bool imported,CancellationToken cancel,
                             Func<uint[]>? stageLevels=null)
    {
        var expected=Access(()=>ExportRevision(revision));
        project.WriteBuild(expected,folder,imported,cancel,stageLevels);
    }

    // Windows can reject the directory rename while a reader has a child
    // open, even with delete sharing. Never wait or hash under the scene gate.
    internal async Task CommitBuild(string revision,string scratch,string destination,
        Action verifyInputs,Action<bool> verifyStage,CancellationToken cancel)
    {
        for (int attempt=0;;++attempt)
        {
            cancel.ThrowIfCancellationRequested();
            if (Path.Exists(destination)) throw new IOException("Choose a new game output folder");
            if (attempt!=0) RequireEditing(revision);
            try
            {
                verifyStage(attempt!=0);
                verifyInputs();
                Access(()=>
                {
                    _=ExportRevision(revision);
                    cancel.ThrowIfCancellationRequested();
                    Directory.Move(scratch,destination);
                    return true;
                });
                return;
            }
            catch (Exception error) when (attempt<6 && OperatingSystem.IsWindows() &&
                   error is IOException or UnauthorizedAccessException &&
                   unchecked((uint)error.HResult) is 0x80070005 or 0x80070020 or 0x80070021 &&
                   !Path.Exists(destination) && Directory.Exists(scratch))
            {
                await Task.Delay(16<<attempt,cancel).ConfigureAwait(false);
            }
        }
    }
}

internal sealed partial class GameWorkspace
{
    internal static async Task<ExportedGame> ExportSaved(string projectPath,string destination,
        CancellationToken cancel,string? scene=null,GameStreaming? streaming=null,string? profile=null,string? localProfile=null)
    {
        cancel.ThrowIfCancellationRequested();
        var game=OpenForUse(projectPath);
        game.StudioProfileRoot=localProfile;
        string saved=scene==null ? game.Scene : Path.GetFullPath(scene);
        string DiskFile(string path)
        {
            Regular(path);
            using var input=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read|FileShare.Delete);
            return BuiltGame.Hash(input,cancel);
        }
        string document=DiskFile(saved),assets=DiskFile(game.Assets);
        void VerifySavedFiles()
        {
            if (DiskFile(saved)!=document || DiskFile(game.Assets)!=assets)
                throw new IOException("The saved scene or asset manifest changed during export");
        }
        var opener=game.Animation==null ? null : Project.CharacterOpener(game.Motion,(ulong)game.Animation.MotionMiB<<20,game.Animation.Slots);
        using var project=Project.OpenPlayer(game.Id,saved,null,false,game.Assets,game.Imported,game.ExportIndex(),opener);
        game.LoadSounds(project,cancel);
        var tools=new SceneTools(project,null,null,project.Actions,null);
        return await game.BuildGame(tools,tools.Status().Revision,null,destination,cancel,VerifySavedFiles,streaming:streaming,profile:profile)
            .ConfigureAwait(false);
    }

    // An agent cannot choose its output path or replace a previous export.
    // The local dialog may also select an existing parent outside Builds.
    internal string NextExport() => Path.Combine(ExportFolder,
        $"Windows-{DateTime.UtcNow:yyyyMMdd-HHmmss}-{Guid.NewGuid():N}");

    internal Task<ExportedGame> Export(SceneTools tools,string revision,string? sources,
        string destination,CancellationToken cancel,Action<ExportStep>? report=null,GameStreaming? streaming=null,
        string? profile=null,DiskScene? savedDocument=null)=>
        Task.Run(()=>BuildGame(tools,revision,sources,destination,cancel,report:report,streaming:streaming,
            profile:profile,savedDocument:savedDocument),cancel);

    internal static string RuntimeRoot=>Path.GetFullPath(Path.Combine(AppContext.BaseDirectory,"..","..",".."));
    internal static string HostConfiguration=>new DirectoryInfo(AppContext.BaseDirectory).Name;
    internal static string ToolDirectory
    {
        get
        {
            // Standalone builds carry the importer compiled with their own
            // native reader. A sibling CLI may be from another build. Kits
            // which bundle a single copy keep it in the packaged CLI.
            string local = AppContext.BaseDirectory;
            string importer = OperatingSystem.IsWindows() ? "CosmicImport.exe" : "CosmicImport";
            string kit = Path.Combine(RuntimeRoot,"bin","Cosmic.Tools",HostConfiguration);
            return File.Exists(Path.Combine(local,importer)) ? local : kit;
        }
    }

    private static bool CopyPlayer(string folder,CancellationToken cancel)
    {
        var player=Path.Combine(RuntimeRoot,"bin","Cosmic.Player",HostConfiguration);
        bool physics=File.Exists(Path.Combine(player,"CosmicPhysics.dll"));
        foreach (var path in BuiltGame.Runtime(physics))
        {
            cancel.ThrowIfCancellationRequested();
            string source=path.StartsWith("licenses/",StringComparison.Ordinal)
                ? HostPath.File(RuntimeRoot,path)
                : HostPath.File(player,path=="Play.exe" ? "Cosmic.Player.exe" : path);
            Regular(source);
            string destination=HostPath.File(folder,path);
            if (path==BuiltGame.RuntimeConfig)
            {
                // Select the exported game independently of the executable
                // name. A loose player never runs code from a nearby manifest.
                var config=JsonNode.Parse(ReadFile(source,1<<20))?.AsObject() ??
                    throw new InvalidDataException("Missing player runtime configuration");
                var runtime=config["runtimeOptions"]?.AsObject() ??
                    throw new InvalidDataException("Missing player runtime options");
                runtime["configProperties"]??=new JsonObject();
                runtime["configProperties"]![BuiltGame.LaunchProperty]="1";
                using var output=new FileStream(destination,FileMode.CreateNew,FileAccess.Write,FileShare.None);
                System.Text.Json.JsonSerializer.Serialize(output,config);
            }
            else File.Copy(source,destination);
        }
        using var api=File.OpenRead(typeof(Behaviour).Assembly.Location);
        using var installed=File.OpenRead(Path.Combine(folder,"Cosmic.dll"));
        if (!SHA256.HashData(api).AsSpan().SequenceEqual(SHA256.HashData(installed)))
            throw new InvalidDataException("This editor and player come from different builds");
        return physics;
    }

    private static void CleanTemporary(string folder)
    {
        try { Directory.Delete(folder,recursive:true); }
        catch (Exception error) when (CacheIssue(error))
        { Console.Error.WriteLine("Unable to remove temporary export folder. "+error.Message); }
    }

    private async Task<ExportedGame> BuildGame(SceneTools tools,string revision,string? sources,
        string destination,CancellationToken cancel,Action? verifySaved=null,Action<ExportStep>? report=null,
        GameStreaming? streaming=null,string? profile=null,DiskScene? savedDocument=null)
    {
        long start=Stopwatch.GetTimestamp();
        cancel.ThrowIfCancellationRequested();
        ArgumentException.ThrowIfNullOrWhiteSpace(destination);
        string target=Path.TrimEndingDirectorySeparator(Path.GetFullPath(destination));
        string? parent=Path.GetDirectoryName(target);
        var comparison=OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal;
        bool local=string.Equals(parent,ExportFolder,comparison);
        if (parent==null || (!local && !Directory.Exists(parent)))
            throw new DirectoryNotFoundException("Choose a parent folder that already exists");
        if (Path.Exists(target)) throw new IOException("Choose a new game output folder");
        tools.RequireEditing(revision);

        // A build of the saved sources is independent of an IDE's bin
        // directory and of Studio's last compatible fallback assembly.
        using var lease=Lease();
        var settings=ReadProfiles(Root);
        var selected=settings.Settings.Select(profile);
        if (selected.Streaming!=null && streaming!=null && selected.Streaming!=streaming)
            throw new InvalidDataException("Stream limits conflict with the selected build profile.");
        streaming??=selected.Streaming;
        void CheckProfile()
        {
            if (ReadProfiles(Root).Digest!=settings.Digest) throw new IOException("Build profiles changed. Review before exporting.");
            if (selected.RequireSaved && verifySaved==null && (savedDocument==null || !SceneStorage.Matches(savedDocument)))
                throw new IOException("Save the current scene and check for external edits before using "+selected.Name+".");
        }
        CheckProfile();
        var screens=VerifyScreens(cancel);
        VerifyTimelines(tools.TimelineRig,cancel);
        var registry=tools.ExportLevels(revision);
        var plan=PlanBuild(tools,revision,registry,streaming!=null,cancel);
        if (selected.Problem(plan) is {} problemText) throw new InvalidDataException(problemText);
        if (streaming!=null)
        {
            streaming.Validate();
            if (plan.Estimate==null)
                throw new InvalidDataException("Indexed export requires a model or character library");
            if (Animation?.UploadMiB is {} limit && plan.Estimate.MinimumUploadMiB>limit)
                throw new InvalidDataException($"Set character upload to at least {plan.Estimate.MinimumUploadMiB} MiB for level {plan.Estimate.UploadId}.");
        }
        string inputs=plan.Digest;
        if (sources!=null && sources!=inputs)
            throw new McpException("Project sources changed. Inspect them again");
        if (streaming!=null && plan.Estimate!.Problem(streaming) is { } problem)
            throw new McpException(problem);
        void CheckInputs(bool final=false)
        {
            CheckProfile();
            VerifyScreens(cancel);
            VerifyTimelines(tools.TimelineRig,cancel);
            if (final ? CaptureExport(registry,cancel).Digest!=inputs : Capture(cancel).Digest!=plan.Code)
                throw new McpException("Project sources changed during export. Inspect them again");
            tools.RequireEditing(revision);
        }

        if (local)
        {
            Directory.CreateDirectory(ExportFolder);
            Regular(ExportFolder,true);
        }
        EnsureBuilds();
        string scratch=Path.Combine(parent,".cosmic-game-"+Guid.NewGuid().ToString("N"));
        string compiler=Path.Combine(Builds,".export-"+Guid.NewGuid().ToString("N"));
        if (Path.Exists(scratch) || Path.Exists(compiler)) throw new IOException("Export directory collision");
        Directory.CreateDirectory(scratch);
        bool published=false;
        try
        {
            Directory.CreateDirectory(Path.Combine(scratch,"Assets"));
            Directory.CreateDirectory(Path.Combine(scratch,"licenses"));
            string scripts=Directory.CreateDirectory(Path.Combine(scratch,"Scripts")).FullName;
            report?.Invoke(ExportStep.Scene);
            LevelLibrary.Entry[] publishedLevels=[];
            uint[] StageLevels()
            {
                publishedLevels=CopyLevels(plan,scratch,cancel);
                return publishedLevels.Select(level=>level.Id).ToArray();
            }
            tools.WriteBuild(revision,scratch,Imported,cancel,streaming==null ? null : StageLevels);
            if (streaming==null) publishedLevels=CopyLevels(plan,scratch,cancel);
            if (plan.Audio!=null) CopySounds(scratch,plan.Audio,cancel);
            var resources=CopyResources(plan,screens,scratch,cancel);
            report?.Invoke(ExportStep.Player);
            bool physics=CopyPlayer(scratch,cancel);
            tools.RequireEditing(revision);
            report?.Invoke(ExportStep.Scripts);
            ScriptImage image;
            Directory.CreateDirectory(compiler);
            try
            {
                var compilation=await ProjectCompiler.Run(this,Path.GetRelativePath(Root,compiler),cancel)
                    .ConfigureAwait(false);
                if (compilation.ExitCode!=0)
                    throw new InvalidDataException("Could not compile game scripts."+Environment.NewLine+compilation.Output);
                CheckInputs();
                string file=Path.Combine(compiler,"Game.dll");
                Regular(compiler,true);
                Regular(file);
                image=new ScriptImage(file,cancel,inspect:false);
                if (image.Name!="Game") throw new InvalidDataException("The project must produce Game.dll");
                image.WriteBundle(scripts,cancel);
            }
            finally { CleanTemporary(compiler); }

            report?.Invoke(ExportStep.Verify);
            var animation=Animation;
            var bindings=Imported ? image.AnimationBindings(cancel) : null;
            if (animation!=null || bindings is { Pools.Length:>0 })
            {
                var measured=PlanBuild(tools,revision,registry,streaming!=null,cancel,bindings);
                if (measured.Digest!=inputs) throw new IOException("Project changed during compilation.");
                plan=measured;
            }
            if (animation!=null)
            {
                var estimate=plan.Estimate!;
                var pose=estimate.Character!.Value;
                if (streaming!=null && estimate.Problem(streaming) is { } poseProblem)
                    throw new InvalidDataException(poseProblem);
                ulong upload=streaming==null ? pose.UploadBytes : estimate.UploadBytes;
                if (animation.UploadMiB is {} ceiling && upload>((ulong)ceiling<<20))
                    throw new InvalidDataException($"The character upload needs {(upload+1048575)>>20} MiB at {pose.Slots} poses.");
                if (pose.SolverBytes>((ulong)animation.SolverMiB<<20))
                    throw new InvalidDataException($"Level {estimate.PeakPoseLevel} needs {pose.MinimumSlots} poses. "+
                        $"Set the solver budget to at least {(pose.SolverBytes+1048575)>>20} MiB.");
                animation=animation with { Slots=pose.Slots };
            }
            var build=BuiltGame.Write(scratch,Id,Name,Imported,physics,inputs,image,cancel,streaming,animation,plan.Audio!=null,resources,selected.Window);
            if (plan.Data!=null)
            {
                var publishedData=build.Files.ToDictionary(item=>item.Path,StringComparer.Ordinal);
                foreach (var copy in plan.Data)
                    if (publishedData["Assets/"+copy.Target].Sha256!=copy.Sha256)
                        throw new InvalidDataException("Staged game data differs from the review. "+copy.Target);
            }
            if (plan.Audio!=null && build.Files.Single(item=>item.Path==BuiltGame.Bank).Sha256!=plan.Audio)
                throw new InvalidDataException("Staged sound bank differs from the active game");
            if (Animation!=null && !EditableLibrary && (build.Files.Single(item=>item.Path==BuiltGame.Pack).Sha256!=plan.Pack ||
                build.Files.Single(item=>item.Path==BuiltGame.Motion).Sha256!=plan.Motion))
                throw new InvalidDataException("The saved character changed. Reopen the project before exporting");
            if ((build.Levels?.Levels.Count ?? 0)!=publishedLevels.Length || (build.Levels!=null &&
                !build.Levels.Levels.Select(level=>build.Levels.Get(level.Id)).SequenceEqual(publishedLevels)))
                throw new InvalidDataException("The level list changed while staging the game");
            string manifest;
            long bytes=build.Files.Sum(file=>file.Bytes);
            using (var file=File.OpenRead(Path.Combine(scratch,BuiltGame.Manifest)))
            {
                manifest=BuiltGame.Hash(file,cancel);
                bytes+=file.Length;
            }
            if (selected.MaximumMiB>0 && bytes>((long)selected.MaximumMiB<<20))
                throw new InvalidDataException($"The game needs {bytes:N0} bytes. Profile {selected.Name} allows {selected.MaximumMiB} MiB.");
            var check=await ProjectCompiler.CheckGame(scratch,cancel).ConfigureAwait(false);
            if (check.ExitCode!=0)
                throw new InvalidDataException("The exported player rejected this game."+Environment.NewLine+check.Output);
            if (selected.VerifyStartup)
            {
                var startup=await ProjectCompiler.CheckGame(scratch,cancel,startup:true).ConfigureAwait(false);
                if (startup.ExitCode!=0)
                    throw new InvalidDataException("The exported game failed its startup check."+Environment.NewLine+startup.Output);
                check=check with {Output=check.Output+Environment.NewLine+startup.Output,
                    Milliseconds=check.Milliseconds+startup.Milliseconds};
            }
            report?.Invoke(ExportStep.Publish);
            void Recheck()
            {
                verifySaved?.Invoke();
                CheckInputs(final:true);
                if (local) Regular(ExportFolder,true);
            }
            void RecheckStage(bool retry)
            {
                if (retry) report?.Invoke(ExportStep.Waiting);
                cancel.ThrowIfCancellationRequested();
                build.Recheck(scratch,manifest,cancel);
            }
            var audioRecord=plan.Audio is { } audio ? new PublishedSound(Path.GetFileName(target),audio,
                build.Files.Single(x=>x.Path==BuiltGame.Bank).Bytes) : null;
            await tools.CommitBuild(revision,scratch,target,Recheck,RecheckStage,cancel).ConfigureAwait(false);
            published=true;
            if (audioRecord!=null) Volatile.Write(ref publishedSound,audioRecord);
            return new(target,Name,revision,inputs,image.Digest,manifest,build.Files.Length+1,bytes,
                Imported,physics,Stopwatch.GetElapsedTime(start).TotalMilliseconds,check.Output,streaming,animation,plan.Audio,
                selected.Name,settings.Digest);
        }
        finally { if (!published) CleanTemporary(scratch); }
    }
}

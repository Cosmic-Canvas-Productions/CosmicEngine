using Cosmic.Tools;
using System.IO;

namespace Cosmic.Studio;

internal sealed record Options(string Scene, string? Catalog, string? Library, string? Scripts, bool Reload,
    string? Bindings, string? Saves, string? Cache, string? Check, bool Stdio, bool Validation, bool Raster)
{
    internal GameWorkspace? Workspace { get; init; }
    internal string AssetsDirectory=>Path.GetDirectoryName(Path.GetFullPath(Library ?? Catalog ?? Scene))
        ?? throw new InvalidDataException("A graphics asset directory is required");
    internal bool TrustEditorCode {get;init;}
    internal bool Advanced {get;init;}
    internal bool Safe {get;init;}
    internal bool NoUserPackages {get;init;}
    internal bool AllowPackageChanges {get;init;}
    internal bool AgentReadOnly {get;init;}
    internal bool AllowWorkspaces {get;init;}
    internal bool AllowProposals {get;init;}
    internal bool AllowAudio {get;init;}
    // Agent and verification runs still mix the game audio offline.
    internal bool LocalSoundOutput=>!Stdio && Check==null;
    internal bool AllowMaterials {get;init;}
    internal bool AllowRepositoryRead {get;init;}
    internal bool AllowSettings {get;init;}
    internal bool AllowSave {get;init;}
    internal bool AllowEditorAuthoring {get;init;}
    internal bool AllowSourceRead {get;init;}
    internal bool AllowBuild {get;init;}
    internal string? PackageRegistry {get;init;}
    internal string? Profile {get;init;}
    // Only an explicitly supplied launch directory can be reused by a
    // different project. An implicit Library/Viewport is project-local.
    internal string? LaunchCache { get; init; }
    internal bool AllowProjectAuthoring { get; init; }
    internal bool AllowLevelWrites { get; init; }
    internal bool AllowProjectExport { get; init; }
    internal bool AllowPrefabWrites { get; init; }
    internal bool AllowModelImports { get; init; }
    internal uint? CheckpointSlot { get; init; }
    internal bool AllowCheckpointWrites { get; init; }
    internal bool AllowProjectCopies { get; init; }
    internal DiskScene? MainFile { get; init; }

    internal static Options Read(string[] args)
    {
        Dictionary<string,string> paths = new(StringComparer.Ordinal);
        uint? checkpoint = null;
        HashSet<string> flags = new(StringComparer.Ordinal);
        for (int i = 0; i < args.Length; i++)
        {
            var key = args[i];
            switch (key)
            {
                case "--project" or "--scene" or "--catalog" or "--library" or "--scripts" or "--bindings" or
                     "--save-directory" or "--cache" or "--check":
                case "--profile" or "--package-registry":
                    if (++i == args.Length || string.IsNullOrWhiteSpace(args[i]) ||
                        args[i].StartsWith("--", StringComparison.Ordinal) || !paths.TryAdd(key,Path.GetFullPath(args[i])))
                        throw new ArgumentException($"Supply a single path for {key}");
                    break;
                case "--checkpoint-slot" when checkpoint == null && i + 1 < args.Length:
                    checkpoint = CheckpointStore.Parse(args[++i]);
                    break;
                case "--allow-checkpoint-writes" or "--allow-prefab-writes" or "--allow-model-imports" or
                     "--trust-project" or "--allow-project-authoring" or "--allow-project-copies" or
                     "--allow-project-export" or "--allow-level-writes" or
                     "--reload-scripts" or "--stdio" or "--validation" or "--raster":
                case "--trust-editor-code" or "--allow-avalonia" or "--safe-mode" or "--no-user-packages" or "--allow-package-changes":
                case "--mcp-read-only" or "--allow-agent-workspaces" or "--allow-agent-proposals" or "--allow-project-save" or "--allow-editor-authoring"
                    or "--allow-source-read" or "--allow-project-build" or "--allow-audio-imports" or "--allow-material-writes" or "--allow-repository-read"
                    or "--allow-project-settings":
                    if (!flags.Add(key)) throw new ArgumentException($"Duplicate argument {key}");
                    break;
                default: throw new ArgumentException($"Unknown argument {key}");
            }
        }
        var scene = paths.GetValueOrDefault("--scene");
        var catalog = paths.GetValueOrDefault("--catalog");
        var library = paths.GetValueOrDefault("--library");
        var scripts = paths.GetValueOrDefault("--scripts");
        var output = paths.GetValueOrDefault("--save-directory");
        bool authoring=flags.Contains("--allow-project-authoring");
        bool copies=flags.Contains("--allow-project-copies");
        bool levels=flags.Contains("--allow-level-writes");
        bool export=flags.Contains("--allow-project-export");
        bool write=flags.Contains("--allow-checkpoint-writes");
        bool prefabs=flags.Contains("--allow-prefab-writes");
        bool models=flags.Contains("--allow-model-imports");
        bool readOnly=flags.Contains("--mcp-read-only"),workspaces=flags.Contains("--allow-agent-workspaces");
        bool propose=flags.Contains("--allow-agent-proposals");
        bool audio=flags.Contains("--allow-audio-imports");
        bool materials=flags.Contains("--allow-material-writes");
        bool repository=flags.Contains("--allow-repository-read");
        bool settings=flags.Contains("--allow-project-settings");
        if (settings && (readOnly || !flags.Contains("--allow-source-read") && !authoring))
            throw new ArgumentException("Shared settings require source read access and a writable session.");
        if (repository && !flags.Contains("--allow-source-read") && !authoring)
            throw new ArgumentException("Repository inspection requires --allow-source-read or --allow-project-authoring.");
        bool save=flags.Contains("--allow-project-save"),editor=flags.Contains("--allow-editor-authoring");
        bool read=flags.Contains("--allow-source-read"),build=flags.Contains("--allow-project-build");
        if ((readOnly || propose || workspaces || save || editor || read || build || audio || materials || flags.Contains("--allow-package-changes")) && !flags.Contains("--stdio"))
            throw new ArgumentException("MCP grants require --stdio.");
        if ((save || editor || read || build || audio || materials || flags.Contains("--allow-package-changes")) && !paths.ContainsKey("--project"))
            throw new ArgumentException("Project-specific MCP grants require --project.");
        if (editor && !flags.Contains("--trust-editor-code"))
            throw new ArgumentException("Editor source authoring is code execution. Supply --trust-editor-code as well.");
        if (readOnly && (save || editor || authoring || build || copies || levels || export || write || prefabs || models || audio || materials || flags.Contains("--allow-package-changes")))
            throw new ArgumentException("Do not combine --mcp-read-only with write or execution permissions.");
        if (write && checkpoint==null)
            throw new ArgumentException("Choose --checkpoint-slot N before allowing checkpoint writes");
        if (paths.TryGetValue("--project",out string? manifest))
        {
            if (!flags.Contains("--trust-project") || ((authoring || copies || export || levels || prefabs || models || checkpoint!=null) && !flags.Contains("--stdio")) ||
                scene!=null || catalog!=null || library!=null || scripts!=null || output!=null ||
                flags.Contains("--reload-scripts"))
                throw new ArgumentException("Use --project Game.cosmicproject --trust-project " +
                    "[--stdio [--allow-project-authoring] [--allow-project-copies] [--allow-project-export] [--allow-level-writes] [--allow-prefab-writes] [--allow-model-imports] [--checkpoint-slot N [--allow-checkpoint-writes]]] [--bindings FILE] [--cache DIR] [--validation] [--raster]");
            var game=GameWorkspace.OpenForUse(manifest);
            if (materials && !game.EditableLibrary)
                throw new ArgumentException("Publishing materials requires an editable project asset library.");
            if (models && !game.EditableLibrary)
                throw new ArgumentException("Model imports require a project with an editable source library");
            return new(game.Scene,game.Imported ? null : game.Assets,game.Imported ? game.Assets : null,
                game.AssemblyPath,true,paths.GetValueOrDefault("--bindings"),game.Saves,
                paths.GetValueOrDefault("--cache") ?? game.ViewCache,paths.GetValueOrDefault("--check"),
                flags.Contains("--stdio"),flags.Contains("--validation"),flags.Contains("--raster"))
                { Workspace=game,AllowProjectAuthoring=authoring,AllowProjectCopies=copies,AllowProjectExport=export,
                    TrustEditorCode=flags.Contains("--trust-editor-code"),Advanced=flags.Contains("--allow-avalonia"),
                    Safe=flags.Contains("--safe-mode"),NoUserPackages=flags.Contains("--no-user-packages"),
                    AllowPackageChanges=flags.Contains("--allow-package-changes") && flags.Contains("--stdio"),
                    AgentReadOnly=readOnly,AllowWorkspaces=workspaces,AllowProposals=propose,AllowSave=save,AllowEditorAuthoring=editor,
                    AllowSourceRead=read || authoring,AllowBuild=build || authoring,AllowAudio=audio,AllowMaterials=materials,
                    AllowRepositoryRead=repository,
                    AllowSettings=settings,
                    PackageRegistry=paths.GetValueOrDefault("--package-registry"),
                    Profile=paths.GetValueOrDefault("--profile"),
                    AllowLevelWrites=levels,
                    CheckpointSlot=checkpoint,AllowCheckpointWrites=write,AllowPrefabWrites=prefabs,AllowModelImports=models,
                    LaunchCache=paths.GetValueOrDefault("--cache") };
        }
        if (authoring || copies || export || levels || prefabs || models || checkpoint!=null || flags.Contains("--trust-project"))
            throw new ArgumentException("Project permissions require --project");
        if (scene == null || (catalog == null) == (library == null) || (flags.Contains("--reload-scripts") && scripts == null))
            throw new ArgumentException("Use --scene FILE (--catalog FILE | --library FILE) " +
                "[--scripts TRUSTED.dll [--reload-scripts]] [--save-directory DIR] [--bindings FILE] " +
                "[--cache DIR] [--stdio] [--validation] [--raster] [--check NEW_DIRECTORY]");
        if (output != null && !Directory.Exists(output)) throw new DirectoryNotFoundException("Missing save directory");
        return new(scene,catalog,library,scripts,flags.Contains("--reload-scripts"),paths.GetValueOrDefault("--bindings"),
            output,paths.GetValueOrDefault("--cache"),paths.GetValueOrDefault("--check"),flags.Contains("--stdio"),
            flags.Contains("--validation"),flags.Contains("--raster"))
            {
                Safe=flags.Contains("--safe-mode"),NoUserPackages=flags.Contains("--no-user-packages"),
                AgentReadOnly=readOnly,AllowWorkspaces=workspaces,AllowProposals=propose,
                Profile=paths.GetValueOrDefault("--profile"),
                LaunchCache=paths.GetValueOrDefault("--cache") };
    }
}

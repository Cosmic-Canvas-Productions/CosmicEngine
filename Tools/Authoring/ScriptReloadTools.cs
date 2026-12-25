using Cosmic;
using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;

namespace Cosmic.Tools;

internal sealed record ScriptBuildStatus(Snapshot State, string Name, string Active, string? OnDisk,
                                         int Assemblies, int PendingUnloads, int UnloadErrors, string? Issue);
internal sealed record ScriptChange(Snapshot State, bool Changed, string Active, int Assemblies,
                                    int PendingUnloads, int UnloadErrors, ScriptMigration Migration);

internal sealed partial class SceneTools
{
    private static bool ScriptReadError(Exception error) => error is IOException or BadImageFormatException
        or UnauthorizedAccessException or ArgumentException or InvalidOperationException or NotSupportedException;

    // Disk work must not lock the scene or run game code. The returned
    // fingerprint always refers to the bytes actually inspected.
    [McpServerTool(Name = "scene_script_status", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Inspect the active trusted C# build and the managed build on disk. Check issue before replacing scripts. No path is accepted and no candidate code is loaded. On success use onDisk and state.revision with scene_reload_scripts.")]
    public async Task<ScriptBuildStatus> ScriptStatus(CancellationToken cancellationToken)
    {
        var source = scriptUpdates ?? throw new McpException("Script replacement is disabled");
        ScriptImage? image = null;
        string? issue = null;
        try { image = await Task.Run(() => source.Capture(cancellationToken,inspect:true),cancellationToken); }
        catch (Exception error) when (ScriptReadError(error)) { issue = "Could not read the game build. " + error.Message; }
        return Access(() =>
        {
            var active = source.Current;
            if (image != null && active != null)
            {
                if (active.Name != image.Name) issue = "The game assembly name changed";
                else if (active.NativeDigest != image.NativeDigest)
                    issue = "Native game libraries changed. Restart the host";
            }
            return new ScriptBuildStatus(Describe(project.State),active?.Name ?? "Game",active?.Digest ?? "",image?.Digest,
                                         active?.Assemblies ?? 0,source.Pending,source.RetirementErrors,issue);
        });
    }

    [McpServerTool(Name = "scene_reload_scripts", OpenWorld = false, UseStructuredContent = true)]
    [Description("Replace the operator-selected trusted C# game build in edit mode. This loads executable code. First use scene_script_status and supply its state.revision and onDisk digest. A changed build advances the scene revision. Selection, undo and redo survive. Explicit FormerField declarations can migrate saved values and history. Inspect migration before saving. Start play separately to run the new behaviours.")]
    public Task<ScriptChange> ReloadScripts(string revision, string onDisk, CancellationToken cancellationToken)=>
        ReplaceBuild(revision,onDisk,null,null,cancellationToken);

    internal async Task<ScriptChange> ReplaceBuild(string revision,string onDisk,ScriptImage? candidate,
        Action? verify,CancellationToken cancellationToken)
    {
        var source = scriptUpdates ?? throw new McpException("Script replacement is disabled");
        if (onDisk is not { Length:64 }) throw new McpException("Supply the inspected script digest");
        try
        {
            ScriptChange result;
            using (var update = Access(() =>
            {
                var before = Expected(revision);
                if (before.Playing) throw new McpException("Stop play before replacing scripts");
                return source.Begin(project,before.Revision);
            }))
            {
                var proposed = await Task.Run(() => update.Prepare(onDisk,cancellationToken,candidate),cancellationToken);
                if (proposed != null && replay != null && !replay.Compatible(proposed))
                    throw new McpException("The selected recording requires the previous game actions");
                verify?.Invoke();
                result = Mutate(() =>
                {
                    var before = Expected(revision);
                    cancellationToken.ThrowIfCancellationRequested();
                    // Resolve the current operator settings under the command gate
                    // so a completed build cannot replace a newer controls map.
                    var mapped = proposed == null ? null : applyBindings?.Invoke(proposed) ?? proposed;
                    update.Publish();
                    if (mapped != null) actions = mapped;
                    var after = project.State;
                    return new ScriptChange(Describe(after),before.Revision!=after.Revision,source.Current!.Digest,
                                            source.Current.Assemblies,source.Pending,source.RetirementErrors,
                                            before.Revision!=after.Revision ? project.LastScriptMigration : default);
                });
            }
            return result with { UnloadErrors = source.RetirementErrors };
        }
        catch (Exception error) when (ScriptReadError(error) || error is TypeLoadException or MissingMemberException
                                      or InvalidProgramException or System.Reflection.ReflectionTypeLoadException)
        {
            throw new McpException("Could not load the game build. " + error.Message,error);
        }
    }
}

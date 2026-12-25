using ModelContextProtocol.Server;
using System.Reflection;
using System.Runtime.CompilerServices;

[assembly: InternalsVisibleTo("Cosmic.Tools")]
[assembly: InternalsVisibleTo("Cosmic.Transport")]
[assembly: InternalsVisibleTo("Cosmic.Studio")]
[assembly: InternalsVisibleTo("Cosmic.StudioChecks")]
[assembly: InternalsVisibleTo("Cosmic.OrbitChecks")]

namespace Cosmic.Tools;

internal sealed partial class SceneTools
{
    // One session gate covers complete editor actions and MCP calls. The
    // real-time driver takes it once per elapsed batch. Rendering never
    // holds this gate and locks the project only to publish a snapshot.
    internal object Commands => gate;
    internal void ClockStopped()=>Invalidated?.Invoke();
    internal GameActions Controls => actions;
    internal Func<GameActions>? LiveControls {get;set;}
    internal void SetControlOverrides(GameActions expected,Func<GameActions,GameActions> resolve)
    {
        lock (Commands)
        {
            if (project.State.Playing || expected!=actions)
                throw new InvalidOperationException("The controls changed. Review them again while stopped.");
            var next=resolve(project.Actions);
            applyBindings=resolve;
            actions=next;
        }
    }
    internal bool ExternalScriptTools { get; init; }=true;
    internal bool LateAudio {get;init;}
    internal bool LateReplay {get;init;}
    private bool ending;

    // Called with Commands held after the final dirty check. Awaiting a
    // canceled transport alone cannot block a command already in flight.
    internal void SealSession()
    {
        if (!Monitor.IsEntered(gate)) throw new SynchronizationLockException();
        ending=true;
    }

    internal McpServerOptions ServerOptions(bool diagnostics, IEnumerable<McpServerTool>? extra)
    {
        bool assets = project.State.HasCatalog;
        var options = new McpServerOptions
        {
            ServerInfo = new() { Name = "Cosmic", Version = ReleaseProfile.Current.Version },
            ToolCollection = new()
        };
        foreach (var method in typeof(SceneTools).GetMethods(BindingFlags.Instance | BindingFlags.Public))
        {
            if (method.GetCustomAttribute<McpServerToolAttribute>() == null) continue;
            if (output == null && method.Name is nameof(SaveCopy) or nameof(LoadLevel)) continue;
            if (!LevelEditing && project.GameLevels.Count==0 && method.Name==nameof(LevelStatus)) continue;
            if (method.Name==nameof(AudioStatus) && project.Sounds==null && !LateAudio) continue;
            if (method.Name==nameof(GameInterface) && scriptUpdates==null && !project.HasUI) continue;
            if (Checkpoints == null &&
                method.Name is nameof(CheckpointStatus) or nameof(RestoreCheckpoint)) continue;
            if (Checkpoints?.Writable != true && method.Name == nameof(SaveCheckpoint)) continue;
            if (preview == null && method.Name == nameof(SceneTools.Preview)) continue;
            if (!diagnostics && method.Name is nameof(SceneTools.Logs) or nameof(SceneTools.Timings)
                or nameof(SceneTools.TimingSummary) or nameof(SceneTools.SetProfiling)
                or nameof(SceneTools.ReadTrace) or nameof(SceneTools.SetTrace)) continue;
            if ((scriptUpdates == null || !ExternalScriptTools) &&
                method.Name is nameof(SceneTools.ScriptStatus) or nameof(SceneTools.ReloadScripts)) continue;
            if (scriptUpdates==null && project.GameObservationCount==0 && method.Name==nameof(GameProgress)) continue;
            if (scriptUpdates == null && !project.HasObservations &&
                method.Name is nameof(SceneTools.Observe) or nameof(SceneTools.ObserveBatch)) continue;
            if (replay == null && !LateReplay && method.Name is nameof(SceneTools.Inputs) or nameof(SceneTools.Replay)) continue;
            if (scriptUpdates == null && project.ScriptTypes.Count == 0 &&
                method.Name is nameof(SceneTools.SetScriptFields) or nameof(SceneTools.SetScriptFieldsBatch)
                    or nameof(SceneTools.PatchScriptFields) or nameof(SceneTools.Actions)) continue;
            if (!assets && method.Name is nameof(SceneTools.Assets) or nameof(SceneTools.ReloadAssets)) continue;
            if (!project.HasLibrary && method.IsDefined(typeof(LibraryToolAttribute))) continue;
            options.ToolCollection.Add(McpServerTool.Create(method, this));
        }
        if (extra!=null) foreach (var tool in extra) options.ToolCollection.Add(tool);
        return options;
    }
}

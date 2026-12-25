using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;

namespace Cosmic.Tools;

internal sealed record CheckpointPlay(Snapshot State, CheckpointInfo Checkpoint)
{
    public RestoreReport? Restoration { get; init; }
}

internal sealed partial class SceneTools
{
    internal CheckpointStore? Checkpoints { get; init; }

    // Set by a real-time host. Consult only under the scene command gate,
    // both before reading the slot and when sampling the script state.
    internal Func<bool>? PlayingContinuously { get; set; }
    internal Func<bool>? CheckpointFrozen {get;set;}

    private SceneState CheckPaused(string revision)
    {
        var current = Expected(revision);
        if (!current.Playing || PlayingContinuously?.Invoke() == true)
            throw new McpException("Pause play before saving a checkpoint");
        if (CheckpointFrozen?.Invoke()==true)
            throw new McpException("Checkpoint writes are frozen during recording, replay and reference runs.");
        if (current.EnteringLevel.HasValue)
            throw new McpException("Finish entering the next level before saving");
        if (current.InLevel && !current.LevelId.HasValue)
            throw new McpException("Return to the starting scene or a registered level before saving");
        return current;
    }

    private async Task<T> UseSlot<T>(CheckpointStore? selected,Func<CheckpointStore,Task<T>> run)
    {
        try
        {
            var slot=Access(()=>selected ?? throw new McpException("Checkpoint access is disabled"));
            return await slot.Execute(() => run(slot)).ConfigureAwait(false);
        }
        catch (SaveException error)
        {
            throw new McpException($"Checkpoint {error.Reason}. {error.Message}",error);
        }
        catch (Exception error) when (error is InvalidOperationException or ArgumentException)
        {
            throw new McpException(error.Message,error);
        }
    }

    [McpServerTool(Name = "checkpoint_status", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Inspect the designated local checkpoint without changing play. A recovered slot selected an older intact save. levelId names the saved level, with 0 for Start. Older saves also reopen in Start. Use version in the next checkpoint command.")]
    public Task<CheckpointInfo> CheckpointStatus(CancellationToken cancellationToken) =>
        InspectSlot(Checkpoints,cancellationToken);

    // Studio's local operator may choose a slot independently of the
    // explicitly granted stdio capability. Neither accepts a client path.
    internal Task<CheckpointInfo> InspectSlot(CheckpointStore? selected,CancellationToken cancel) =>
        UseSlot(selected,async slot => slot.Describe(await slot.Read(cancel).ConfigureAwait(false)));

    [McpServerTool(Name = "checkpoint_save", OpenWorld = false, UseStructuredContent = true)]
    [Description("Save the active registered level and participating C# scripts at the current play revision. Pause real-time play first. Supply version from checkpoint_status. The operation retains the last valid save and returns the captured game tick.")]
    public Task<CheckpointWrite> SaveCheckpoint(string revision,string version,CancellationToken cancellationToken) =>
        SaveToSlot(Checkpoints,revision,version,cancellationToken);

    internal Task<CheckpointWrite> SaveToSlot(CheckpointStore? selected,string revision,string version,
        CancellationToken cancellationToken) =>
        UseSlot(selected,async slot =>
        {
            if (!slot.Writable) throw new McpException("Writing this checkpoint is disabled");
            Access(() => CheckPaused(revision));
            var previous = await slot.Read(cancellationToken).ConfigureAwait(false);
            slot.Match(previous,version);
            var data = Access(() =>
            {
                cancellationToken.ThrowIfCancellationRequested();
                return project.CaptureState(CheckPaused(revision).Revision,slot.Limits);
            });
            return await slot.Write(previous.Revision,data,cancellationToken).ConfigureAwait(false);
        });

    [McpServerTool(Name = "checkpoint_restore", OpenWorld = false, UseStructuredContent = true)]
    [Description("Start a fresh play session in the saved level. Supply the edit revision and version from checkpoint_status. Session ticks restart at zero. Participating scripts resume their saved game tick.")]
    public Task<CheckpointPlay> RestoreCheckpoint(string revision,string version,CancellationToken cancellationToken,
        [Description("exact, compatible (apply declared moves, initialize additions and cancel obsolete prefetch), or reset-sound (compatible with a fresh mixer)")]
        string mode="exact",
        [Description("Allow index-only legacy character saves after confirming the original clip order.")]
        bool trustLegacyClipOrder=false)
    {
        RestoreOptions options;
        try { options=CheckpointStore.Policy(mode,trustLegacyClipOrder); }
        catch (ArgumentException error) { throw new McpException("Use exact, compatible or reset-sound",error); }
        return RestoreFromSlot(Checkpoints,revision,version,cancellationToken,options);
    }

    internal Task<CheckpointPlay> RestoreFromSlot(CheckpointStore? selected,string revision,string version,
        CancellationToken cancellationToken,RestoreOptions options=RestoreOptions.Exact,string? localArchive=null) =>
        UseSlot(selected,async slot =>
        {
            if (Access(() => Expected(revision)).Playing)
                throw new McpException("Stop play before restoring a checkpoint");
            var previous = await slot.Read(cancellationToken).ConfigureAwait(false);
            slot.Match(previous,version);
            var data = localArchive==null ? previous.Snapshot ?? throw new McpException("This checkpoint is empty") :
                await Task.Run(()=>SaveSnapshot.ReadArchive(slot.GameId,localArchive,slot.Limits),cancellationToken)
                    .ConfigureAwait(false);
            var edit=Access(()=>Expected(revision)).Revision;
            PreparedRestore pending;
            try
            {
                pending=await project.PrepareRestoreAsync(edit,data.ForRestore(options),cancellationToken).ConfigureAwait(false);
            }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException or InvalidDataException)
            {
                throw new McpException("The saved level could not be prepared. Check the level list and scene files.",error);
            }
            await using var release=pending.ConfigureAwait(false);
            return Mutate(() =>
            {
                cancellationToken.ThrowIfCancellationRequested();
                BeforePlay?.Invoke();
                project.Restore(Expected(revision).Revision,pending,cancellationToken);
                StartClock();
                return new CheckpointPlay(Describe(project.State),slot.Describe(previous)) { Restoration=project.Restoration };
            });
        });
}

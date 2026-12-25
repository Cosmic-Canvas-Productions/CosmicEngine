namespace Cosmic.Tools;

// Automatic capacity follows the loaded controllers for review and is
// recomputed against the compiled metadata before staging a manifest.
// GPU allocation also depends on the device, resolution and render path.
internal sealed record StreamEstimate(ulong StartBytes,ulong LargestBytes,ulong UploadBytes,ulong OverlapBytes,
    ulong TogetherBytes,ulong CombinedUploadBytes,uint FirstId,uint SecondId,uint UploadId)
{
    public bool UploadIsLowerBound { get; init; }
    public CharacterCapacity? Character { get; init; }
    public uint PeakPoseLevel { get; init; }
    public bool ControllersKnown { get; init; }
    internal static StreamEstimate From(Native.StreamCosts stats,LevelLibrary.Entry[] levels)
    {
        if (stats.Levels!=levels.Length+1 || stats.First>=stats.Levels || stats.Second>=stats.Levels ||
            stats.UploadLevel>=stats.Levels) throw new InvalidDataException("Incomplete stream estimate");
        uint Id(uint ordinal)=>ordinal==0 ? 0 : levels[ordinal-1].Id;
        return new(stats.Entry,stats.Largest,stats.Upload,stats.Overlap,stats.Together,
            stats.CombinedUpload,Id(stats.First),Id(stats.Second),Id(stats.UploadLevel));
    }

    private static uint MiB(ulong bytes)=>checked((uint)((bytes+1048575)>>20));
    public uint MinimumAssetMiB=>MiB(OverlapBytes);
    public uint MinimumUploadMiB=>MiB(UploadBytes);
    public uint PreloadAssetMiB=>MiB(TogetherBytes);
    public uint PreloadUploadMiB=>MiB(CombinedUploadBytes);

    internal bool Preloads(GameStreaming limits)=>!UploadIsLowerBound && TogetherBytes!=0 && limits.PreloadMiB>=PreloadAssetMiB &&
        limits.AssetMiB>=PreloadAssetMiB && limits.UploadMiB>=PreloadUploadMiB;

    // These messages contain only the project's public level IDs and costs.
    internal string? Problem(GameStreaming limits)
    {
        if (limits.AssetMiB<MinimumAssetMiB)
        {
            string where=FirstId==SecondId ? $"level {FirstId}" : $"levels {FirstId} and {SecondId}";
            return $"Set CPU assets to at least {MinimumAssetMiB} MiB for {where}.";
        }
        if (limits.UploadMiB<MinimumUploadMiB)
            return $"Set Upload to at least {MinimumUploadMiB} MiB for level {UploadId}.";
        return null;
    }
}

internal sealed partial class SceneTools
{
    internal StreamMeasure MeasureModels(string revision,CancellationToken cancel,AnimationLayout? compiled=null)
    {
        Revision expected=Access(()=>ExportRevision(revision));
        return project.MeasureModels(expected,cancel,compiled);
    }
}

internal sealed partial class GameWorkspace
{
    internal ExportInputs PlanBuild(SceneTools tools,string revision,ExportSelection registry,
                                   bool measure,CancellationToken cancel,AnimationLayout? compiled=null)
    {
        // All libraries need light admission, even when no stream cost is requested.
        using var cost=Imported ? tools.MeasureModels(revision,cancel,compiled) : null;
        var plan=CaptureExport(registry,cancel,cost,measure || Animation!=null);
        if (cost is { Character:true } && plan.Estimate is {} estimate)
        {
            var pose=cost.Capacity(out uint ordinal);
            uint peak=ordinal==0 ? 0u : plan.Levels[checked((int)ordinal-1)].Id;
            estimate=estimate with
            {
                Character=pose,PeakPoseLevel=peak,ControllersKnown=cost.KnownScripts,
                UploadIsLowerBound=!cost.KnownScripts && Animation!.Slots==0 && estimate.UploadBytes!=0
            };
            plan=plan with { Estimate=estimate };
        }
        if (cost!=null) tools.RequireEditing(revision);
        return plan;
    }
}

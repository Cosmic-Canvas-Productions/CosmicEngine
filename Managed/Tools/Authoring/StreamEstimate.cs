namespace Cosmic.Tools;

// All sizes are exact for the verified logical bindings of this revision.
// GPU allocation also depends on the device, resolution and render path.
internal sealed record StreamEstimate(ulong StartBytes,ulong LargestBytes,ulong UploadBytes,ulong OverlapBytes,
    ulong TogetherBytes,ulong CombinedUploadBytes,uint FirstId,uint SecondId,uint UploadId)
{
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

    internal bool Preloads(GameStreaming limits)=>TogetherBytes!=0 && limits.PreloadMiB>=PreloadAssetMiB &&
        limits.AssetMiB>=PreloadAssetMiB && limits.UploadMiB>=PreloadUploadMiB;

    // These messages contain only the project's public level IDs and costs.
    internal string? Problem(GameStreaming limits)
    {
        if (TogetherBytes==0) return "Reference a model in the game before streaming assets.";
        if (limits.AssetMiB<MinimumAssetMiB)
        {
            string where=FirstId==SecondId ? $"level {FirstId}" : $"levels {FirstId} and {SecondId}";
            return $"Set CPU assets to at least {MinimumAssetMiB} MiB for {where}.";
        }
        if (limits.UploadMiB<MinimumUploadMiB)
            return $"Set Upload to at least {MinimumUploadMiB} MiB for level {UploadId}.";
        if (!Preloads(limits) && StartBytes==0)
            return "Start has no model. Add a model or allow the entire game to preload.";
        return null;
    }
}

internal sealed partial class SceneTools
{
    internal StreamMeasure MeasureModels(string revision,CancellationToken cancel)
    {
        Revision expected=Access(()=>ExportRevision(revision));
        return project.MeasureModels(expected,cancel);
    }
}

internal sealed partial class GameWorkspace
{
    internal ExportInputs PlanBuild(SceneTools tools,string revision,ExportSelection registry,
                                   bool measure,CancellationToken cancel)
    {
        using var cost=measure && EditableLibrary && registry.Index!=null ? tools.MeasureModels(revision,cancel) : null;
        var plan=CaptureExport(registry,cancel,cost);
        if (cost!=null) tools.RequireEditing(revision);
        return plan;
    }
}

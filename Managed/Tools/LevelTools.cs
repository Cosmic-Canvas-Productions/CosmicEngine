using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;
using System.Diagnostics;

namespace Cosmic.Tools;

internal sealed record LevelChange(Snapshot State,string Solver,bool CleanupFailed,LevelUsage Usage,
                                   double PreparationMilliseconds,double ActivationMilliseconds);

internal sealed record RegisteredLevel(string Id,string Name);
internal sealed record Crossing(string Id,string RunTick,string GameTick,string Result,string Solver,LevelUsage Usage,
                                double WaitMilliseconds,double ActivationMilliseconds,LevelTiming Timing);
internal sealed record LevelPage(Snapshot State,RegisteredLevel[] Levels,Crossing? Last,
                                string Total,Crossing[] Recent);

internal sealed partial class SceneTools
{
    internal bool LevelEditing { get; init; }

    [McpServerTool(Name="play_levels", ReadOnly=true, OpenWorld=false, UseStructuredContent=true)]
    [Description("Inspect registered gameplay levels and the last scripted crossing at this revision. ID 0 is the game's home scene. editLevelId identifies the scene used to begin play. gameTick includes the saved clock. runTick counts steps since play or restore. tick counts only the current level. During a real-time load, enteringLevel identifies the pending destination. The current level stays visible. Timing separates prefetch lead, time before execution, worker preparation and the remaining host delay. These are elapsed milliseconds. They do not measure CPU occupancy. Pass recent from 0 to 32 to also copy the newest attempts in time order. total counts attempts since play, restore or scene replacement. Only game scripts issue registered crossings.")]
    public LevelPage LevelStatus(string revision,int recent=0) => Access(() =>
    {
        var current=Expected(revision);
        if (!LevelEditing && project.GameLevels.Count==0) throw new McpException("No levels are registered");
        if (recent is <0 or >Project.LevelHistory)
            throw new McpException($"Choose between 0 and {Project.LevelHistory} recent crossings");
        var list=project.GameLevels.Select(x=>new RegisteredLevel(Number(x.Id),x.Name)).ToArray();
        // Always copy the last result and total in the same project read.
        Span<LevelVisit> samples=stackalloc LevelVisit[Math.Max(1,recent)];
        var window=project.ReadRecentLevelVisits(samples);
        static Crossing DescribeVisit(in LevelVisit v) => new(Number(v.Id),Number(v.RunTick),Number(v.GameTick),
            v.Result.ToString(),v.Solver.ToString(),v.Usage,v.WaitMilliseconds,v.ActivationMilliseconds,v.Timing);
        Crossing[] history=recent==0 || window.Count==0 ? [] : new Crossing[window.Count];
        for (int i=0;i<history.Length;++i) history[i]=DescribeVisit(samples[i]);
        var last=history.Length!=0 ? history[^1] : window.Count!=0 ? DescribeVisit(samples[0]) : null;
        return new LevelPage(Describe(current),list,last,Number(window.Total),history);
    });

    internal Func<Revision,DiskScene,LevelBudget,CancellationToken,Task<LevelChange>>? StudioLevel { get; set; }
    private bool loadingLevel;

    private SceneState LevelSource(string revision)
    {
        var current=Expected(revision);
        if (!current.Playing || PlayingContinuously?.Invoke()==true)
            throw new McpException("Pause play before loading a level");
        return current;
    }

    internal Task<PreparedLevel> PrepareCopy(Revision stamp,DiskScene entry,LevelBudget budget,
                                              CancellationToken cancel) =>
        project.PrepareLevelFileAsync(stamp,entry.FileName,entry.Digest,budget,cancel);

    internal LevelChange CommitLevel(Revision expected,PreparedLevel target,long started,CancellationToken cancel) =>
        Mutate(() =>
        {
            cancel.ThrowIfCancellationRequested();
            long ready=Stopwatch.GetTimestamp();
            var result=project.ActivateLevel(expected,target);
            double activation=Stopwatch.GetElapsedTime(ready).TotalMilliseconds;
            return new LevelChange(Describe(project.State),result.Solver.ToString(),result.PreviousCleanup!=null,
                target.Usage,Stopwatch.GetElapsedTime(started,ready).TotalMilliseconds,activation);
        });

    [McpServerTool(Name="play_load_level", Destructive=true, OpenWorld=false, UseStructuredContent=true)]
    [Description("Replace paused play with a verified scene_save_copy from this session using its file name. Starts a new generation at tick zero. play_end restores the original edit world. If requirePrepared is true, reject any solver rebuild during activation. cleanupFailed reports an outgoing shutdown error after a successful switch.")]
    public async Task<LevelChange> LoadLevel(string revision,string file,CancellationToken cancellationToken,
                                              bool requirePrepared=false)
    {
        var budget=new LevelBudget { Physics=requirePrepared ? LevelPhysics.RequirePrepared : LevelPhysics.Prepare };
        long started=Stopwatch.GetTimestamp();
        var job=Access(() =>
        {
            if (!CanSave) throw new McpException("Scene copies are disabled for this session");
            var state=LevelSource(revision);
            if (loadingLevel) throw new McpException("A level is already loading");
            var entry=Copy(file);
            loadingLevel=true;
            return (Stamp:state.Revision,Entry:entry,Host:StudioLevel);
        });
        try
        {
            // A Studio host also stages its hierarchy and owns publication on
            // the UI thread. Never await the dispatcher with Commands held.
            if (job.Host!=null)
                return await job.Host(job.Stamp,job.Entry,budget,cancellationToken).ConfigureAwait(false);
            var pending=Access(() =>
            {
                _=LevelSource(revision);
                return PrepareCopy(job.Stamp,job.Entry,budget,cancellationToken);
            });
            await using var target=await pending.ConfigureAwait(false);
            return CommitLevel(job.Stamp,target,started,cancellationToken);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or InvalidDataException)
        {
            throw new McpException("Cannot verify the saved scene copy",error);
        }
        catch (Exception error) when (error is ArgumentException or InvalidOperationException)
        {
            throw new McpException(error.Message,error);
        }
        finally { lock (gate) loadingLevel=false; }
    }
}

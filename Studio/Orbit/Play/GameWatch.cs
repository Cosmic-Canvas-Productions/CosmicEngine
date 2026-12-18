using Cosmic.Tools;

namespace Cosmic.Studio;

// Listener notifications are only hints. Verify the complete source graph
// before compiling and again before publication. A save is never a request
// to switch Play worlds. Manual builds remain available outside Play.
internal sealed class GameWatch : IDisposable
{
    private readonly Session s;
    private readonly GameWorkspace game;
    private readonly FileSystemWatcher scripts,root;
    private readonly DispatcherTimer timer=new(){Interval=TimeSpan.FromMilliseconds(430)};
    private int queued;
    private bool checking,rerun,disposed;
    internal bool Enabled {get;set;}=true;
    internal bool Busy=>checking || timer.IsEnabled;
    internal GameWatch(Session session,GameWorkspace workspace)
    {
        s=session;
        game=workspace;
        timer.Tick+=Tick;
        scripts=new(game.Scripts){IncludeSubdirectories=true};
        root=new(game.Root);
        try
        {
            foreach (var watcher in new[]{scripts,root})
            {
                watcher.NotifyFilter=NotifyFilters.LastWrite|NotifyFilters.Size|NotifyFilters.FileName|NotifyFilters.DirectoryName;
                watcher.Changed+=Changed;
                watcher.Created+=Changed;
                watcher.Deleted+=Changed;
                watcher.Renamed+=Renamed;
                watcher.Error+=Overflow;
                watcher.EnableRaisingEvents=true;
            }
        }
        catch {Dispose(); throw;}
    }
    private void Overflow(object sender,ErrorEventArgs args)
    {
        s.Report("Source watcher interrupted. Checking inputs. "+args.GetException().Message,true);
        Schedule();
    }
    private static bool GameFile(string? name)=>name!=null &&
        (name.EndsWith(".cs",StringComparison.OrdinalIgnoreCase) || name.Equals("Game.csproj",StringComparison.OrdinalIgnoreCase));
    private void Changed(object sender,FileSystemEventArgs e)
    {
        if (GameFile(e.Name) || sender==scripts && e.ChangeType!=WatcherChangeTypes.Changed) Schedule();
    }
    private void Renamed(object sender,RenamedEventArgs e)
    {
        if (sender==scripts || GameFile(e.Name) || GameFile(e.OldName)) Schedule();
    }
    private void Schedule()
    {
        if (Interlocked.Exchange(ref queued,1)!=0) return;
        Dispatch.UIThread.Post(()=>
        {
            Interlocked.Exchange(ref queued,0);
            if (disposed || !Enabled || !s.State.Playing) return;
            timer.Stop();
            timer.Start();
        });
    }
    private async void Tick(object? sender,EventArgs args)
    {
        timer.Stop();
        if (disposed || !Enabled || !s.State.Playing) return;
        if (checking) {rerun=true;return;}
        if (s.Compiling) {timer.Start();return;}
        checking=true;
        var token=s.Token;
        var identity=s.Tools.RunIdentity;
        try
        {
            var code=await Task.Run(()=>game.Capture(token),token);
            if (disposed || !Enabled || !s.Tools.SamePlaySession(identity)) return;
            if (s.Compiling) {rerun=true;return;}
            if (s.PendingCode is {} queuedBuild ? queuedBuild.Session==identity && code.Digest==queuedBuild.Sources :
                code.Digest==game.AcceptedSources) return;
            await s.Compile();
        }
        catch (OperationCanceledException) { }
        catch (Exception ex) {if (!disposed) s.Error(ex);}
        finally
        {
            checking=false;
            if (rerun && !disposed) {rerun=false;timer.Start();}
        }
    }
    public void Dispose()
    {
        disposed=true;
        timer.Stop();
        timer.Tick-=Tick;
        scripts.Dispose();
        root.Dispose();
    }
}

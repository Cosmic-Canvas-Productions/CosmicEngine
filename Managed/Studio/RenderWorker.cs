using System.Diagnostics;
using System.Windows.Threading;

namespace Cosmic.Studio;

// One producer, one in-flight frame and one display buffer. The render
// thread keeps the renderer and all of its native resources until close.
// A busy UI cannot build up a queue of completed frames.
internal sealed class RenderWorker : IDisposable
{
    internal readonly record struct Job(DisplayRequest Request, Revision Stamp, ulong View, bool Playing, ulong Probe,
        DragPose Gesture,bool Game,ReadOnlyMemory<UiTarget> Targets=default);
    private readonly Thread worker;
    private readonly bool prepareProject;
    private readonly AutoResetEvent ready = new(false);
    private readonly CancellationTokenSource stop = new();
    private readonly Project project;
    private readonly Options options;
    private readonly System.Windows.Threading.Dispatcher dispatcher;
    private readonly Action<Job,DisplayFrame,uint[],double> present;
    private readonly Action<Exception> fail;
    private Job pending;
    private bool busy;
    private readonly Action completed;
    private DisplayFrame frame;
    private uint[] pixels = [];
    private double elapsed;

    internal RenderWorker(Options options, Project project, System.Windows.Threading.Dispatcher dispatcher,
        Action<Job,DisplayFrame,uint[],double> present, Action<Exception> fail,bool prepareProject)
    {
        this.project = project;
        this.options = options;
        this.dispatcher = dispatcher;
        this.present = present;
        this.fail = fail;
        this.prepareProject = prepareProject;
        completed = Present;
        worker = new Thread(Run) { Name="Cosmic viewport", IsBackground=true };
        worker.Start();
    }

    internal bool Submit(Job job)
    {
        if (busy) return false;
        busy = true;
        pending = job;
        ready.Set();
        return true;
    }

    private void Present()
    {
        if (stop.IsCancellationRequested) return;
        try { present(pending,frame,pixels,elapsed); }
        catch (Exception error) { fail(error); }
        finally { busy = false; }
    }

    private void Run()
    {
        Display? display = null;
        Exception? preparationError=null;
        try
        {
            // Build immutable graphics resources on their owner thread
            // while the SDK checks the trusted project. Do not draw, read
            // input or advance any temporal history before script startup.
            if (prepareProject && !stop.IsCancellationRequested)
            {
                try
                {
                    display=new(options);
                    display.Sync(project,new DisplayRequest(Shell.ViewWidth,Shell.ViewHeight,0,1),stop.Token);
                }
                catch (Exception error)
                {
                    display?.Dispose();
                    display=null;
                    preparationError=error;
                }
            }
            while (true)
            {
                ready.WaitOne();
                if (stop.IsCancellationRequested) break;
                try
                {
                    long start = Stopwatch.GetTimestamp();
                    if (preparationError is { } problem)
                    {
                        preparationError=null;
                        throw new InvalidOperationException("Could not prepare the viewport",problem);
                    }
                    display ??= new(options);
                    var request = pending.Request;
                    int count = checked((int)(request.Width*request.Height));
                    if (pixels.Length!=count) pixels = GC.AllocateUninitializedArray<uint>(count,pinned:true);
                    display.Sync(project,request,stop.Token,pending.Gesture,pending.Game);
                    if (stop.IsCancellationRequested) break;
                    frame = display.Draw(request,pixels);
                    // The view retains ownership until Present returns.
                    pending=pending with { Targets=display.Targets };
                    elapsed = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
                    dispatcher.InvokeAsync(completed,DispatcherPriority.Render);
                }
                catch (Exception error)
                {
                    display?.Dispose();
                    display = null;
                    if (stop.IsCancellationRequested) break;
                    dispatcher.InvokeAsync(() => { busy = false; if (!stop.IsCancellationRequested) fail(error); });
                }
            }
        }
        finally { display?.Dispose(); }
    }

    public void Dispose()
    {
        stop.Cancel();
        ready.Set();
        worker.Join();
        ready.Dispose();
        stop.Dispose();
    }
}

using System.Runtime.InteropServices;
using System.IO;
using System.Runtime.Loader;
using Cosmic.Tools;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;

[assembly: DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]
[assembly: System.Runtime.CompilerServices.InternalsVisibleTo("Cosmic.StudioChecks")]

namespace Cosmic.Studio;

internal static class Program
{
    [STAThread]
    public static int Main(string[] args)
    {
        Console.SetOut(Console.Error);
        LaunchStatus? launch=null;
        bool observing=args.Contains("--launch-status") || args.Contains("--launch-id");
        string stage="arguments";
        try
        {
            launch=LaunchStatus.Begin(ref args);
            stage="project";
            var options = Options.Read(args);
            launch?.Opening(options);
            using var library=options.Workspace?.ReusePrefabs();
            using var source = options.Reload ? new ScriptSource(options.Scripts!,deferred:options.Workspace!=null) : null;
            // Hold the authored file against in-place edits and replacement
            // between hashing and the native open. Release it before compiling.
            using var main=options.Workspace==null ? null : File.OpenRead(options.Scene);
            if (main!=null) options=options with { MainFile=new(options.Scene,
                Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(main))) };
            using var project = source?.Open(options.Scene,options.Catalog,options.Library,
                    options.Workspace?.Id ?? default, options.Workspace is {EditableLibrary:true} imported ? imported.Cache : null,
                    options.Workspace is {Animation:not null} actor ? actor.Motion : null,options.Workspace?.Animation?.MotionMiB ?? 256,
                    options.Workspace?.Animation?.Slots ?? 0) ??
                new Project(options.Scene,options.Scripts == null ? null :
                    AssemblyLoadContext.Default.LoadFromAssemblyPath(options.Scripts),
                    catalogFile:options.Catalog,libraryFile:options.Library);
            main?.Dispose();
            options.Workspace?.LoadSounds(project);
            var map = options.Bindings == null ? null : GameActions.ReadBindings(options.Bindings);
            var output=options.Workspace!=null && !options.AllowProjectCopies ? null : options.Saves;
            // Project startup is deferred until the first compatible game
            // assembly is available. ReplaceBuild applies bindings to that
            // complete action set during initial load and every rebuild.
            var actions=options.Workspace!=null ? project.Actions : map?.Invoke(project.Actions) ?? project.Actions;
            var tools = new SceneTools(project,output,null,actions,
                null,source,map)
            {
                ExternalScriptTools=options.Workspace==null,
                LevelEditing=options.Workspace!=null,
                Checkpoints=options.CheckpointSlot is { } slot
                    ? options.Workspace!.Checkpoints(slot,options.AllowCheckpointWrites) : null
            };
            stage="graphics";
            return Run(options,project,tools,launch);
        }
        catch (Exception error)
        {
            launch?.Failed(error,stage);
            Console.Error.WriteLine($"Studio failed. {error}");
            if (!observing && !args.Contains("--check") && !args.Contains("--stdio"))
                MessageBox.Show(error.GetBaseException().Message,"Cosmic Studio",MessageBoxButton.OK,MessageBoxImage.Error);
            return 1;
        }
        finally { launch?.Dispose(); }
    }

    internal static int Run(Options options, Project project, SceneTools tools,LaunchStatus? launch=null)
    {
        if (options.Check!=null)
        {
            if (Directory.Exists(options.Check)) throw new IOException("Use a new check directory");
            Directory.CreateDirectory(options.Check);
        }
        var app = new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        using var cancel = new CancellationTokenSource();
        using var shell = new Shell(options,project,tools,prepareProject:options.Workspace!=null);
        if (launch!=null)
        {
            void Presented()
            {
                shell.Presented-=Presented;
                launch.Frame();
            }
            shell.Presented+=Presented;
            shell.Failed+=error=>launch.Failed(error,"graphics");
        }
        Task<ProjectBuild>? starting=null;
        Task? server = null;
        Exception? failure = null;
        var ui=app.Dispatcher;
        bool captured=false,prepared=options.Workspace==null;
        void CompleteCheck()
        {
            if (captured && !options.Stdio && (launch==null || prepared))
                _=ui.InvokeAsync(()=>app.Shutdown());
        }
        void Failed(Exception error)
        {
            if (failure!=null) return;
            failure=error;
            app.Shutdown(1);
        }
        void StartServer()
        {
            if (!options.Stdio) return;
            server = Task.Run(async () =>
            {
                try { await tools.Serve(true,cancel.Token,shell.StudioTools()); }
                catch (OperationCanceledException) when (cancel.IsCancellationRequested) { }
                catch (Exception error) { Console.Error.WriteLine(error); _ = ui.InvokeAsync(()=>Failed(error)); return; }
                if (!cancel.IsCancellationRequested)
                    _ = ui.InvokeAsync(() => { if (options.Check!=null) app.Shutdown(); else shell.Disconnected(); });
            });
        }
        // Show the window immediately. The renderer owns graphics startup
        // while the compiler works. Neither an interactive edit nor the
        // first MCP request may race the initial script publication.
        if (options.Workspace is { } workspace)
        {
            app.Startup+=async (_,_) =>
            {
                try
                {
                    string? warning=null;
                    try
                    {
                        starting=workspace.Start(tools,cancel.Token);
                        var result=await starting;
                        if (result.Issue!=null) Console.Error.WriteLine(result.Issue);
                    }
                    catch (Exception error) when (error is IOException or InvalidDataException or UnauthorizedAccessException)
                    {
                        warning=error.Message;
                        Console.Error.WriteLine("Opened for repair. "+warning);
                    }
                    if (cancel.IsCancellationRequested || ui.HasShutdownStarted) return;
                    shell.ProjectReady(warning);
                    launch?.Scripts(warning ?? (workspace.Last is { Succeeded:false } failed
                        ? failed.Issue ?? "Scripts need repair" : null));
                    prepared=true;
                    CompleteCheck();
                    StartServer();
                }
                catch (OperationCanceledException) when (cancel.IsCancellationRequested) { }
                catch (Exception error) { if (!cancel.IsCancellationRequested) Failed(error); }
            };
        }
        else StartServer();
        if (options.Check==null)
        {
            var work=SystemParameters.WorkArea;
            var window=new Window
            {
                Content=shell, Title="Cosmic Studio   |   "+(options.Workspace?.Name ?? Path.GetFileNameWithoutExtension(options.Scripts) ??
                    Path.GetFileName(options.Scene)), Background=Brushes.Black, MinWidth=935, MinHeight=610,
                Width=Math.Min(1640,work.Width*.94), Height=Math.Min(1010,work.Height*.94),
                WindowStartupLocation=WindowStartupLocation.CenterScreen
            };
            window.Deactivated += (_,_) => shell.CancelInput();
            bool reviewed=false, reviewing=false;
            window.Closing += async (_,e) =>
            {
                if (reviewed) return;
                if (shell.Preparing)
                {
                    cancel.Cancel();
                    return;
                }
                e.Cancel=true;
                if (reviewing) return;
                reviewing=true;
                try
                {
                    if (!await shell.ConfirmClose(() =>
                        MessageBox.Show(window,"Save the scene before closing?","Unsaved scene",
                            MessageBoxButton.YesNoCancel,MessageBoxImage.Question))) return;
                    reviewed=true;
                    window.IsEnabled=false;
                    _=window.Dispatcher.InvokeAsync(window.Close,DispatcherPriority.Send);
                }
                catch (Exception error)
                {
                    MessageBox.Show(window,error.Message,"Unable to close",MessageBoxButton.OK,MessageBoxImage.Error);
                }
                finally { reviewing=false; }
            };
            window.Closed += (_,_) => app.Shutdown();
            window.Show();
            Console.Error.WriteLine("Studio window shown");
        }
        else
        {
            shell.Failed += Failed;
            const int w=1660, h=982;
            shell.Measure(new Size(w,h));
            shell.Arrange(new Rect(0,0,w,h));
            shell.UpdateLayout();
            int number=0;
            var timeout=new DispatcherTimer { Interval=TimeSpan.FromSeconds(options.Workspace==null ? 120 : 240) };
            timeout.Tick += (_,_) => Failed(new TimeoutException("Timed out waiting for the first viewport frame"));
            timeout.Start();
            shell.Presented += () =>
            {
                timeout.Stop();
                if (number++!=0) return;
                shell.UpdateLayout();
                var bitmap=new RenderTargetBitmap(w,h,96,96,PixelFormats.Pbgra32);
                bitmap.Render(shell);
                var encoder=new PngBitmapEncoder();
                encoder.Frames.Add(BitmapFrame.Create(bitmap));
                using (var file=File.Open(Path.Combine(options.Check,"Studio.png"),FileMode.CreateNew)) encoder.Save(file);
                Console.Error.WriteLine($"Studio ready   {shell.ReadyMessage}");
                captured=true;
                CompleteCheck();
            };
        }
        int code;
        try { code=app.Run(); }
        finally
        {
            cancel.Cancel();
            // The background startup has no dispatcher dependency. Finish
            // it before releasing the project or the assembly it owns.
            if (starting!=null && !starting.IsCompleted)
            {
                try { starting.GetAwaiter().GetResult(); }
                catch (OperationCanceledException) { }
                catch (Exception error) { failure??=error; }
            }
            shell.Dispose();
            if (server!=null) server.GetAwaiter().GetResult();
        }
        if (failure!=null) throw new InvalidOperationException("Studio session failed",failure);
        if (Host.cosmic_view_errors()!=0) throw new InvalidOperationException("Vulkan validation failed at shutdown");
        return code;
    }
}

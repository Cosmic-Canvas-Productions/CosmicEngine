using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Avalonia.Controls.ApplicationLifetimes;
using Avalonia.Controls.Primitives;
using Avalonia.Controls.Presenters;
using Avalonia.Styling;
using Avalonia.Themes.Fluent;
using Cosmic.Tools;

[assembly: DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]
[assembly: InternalsVisibleTo("Cosmic.OrbitChecks")]
[assembly: InternalsVisibleTo("Cosmic.StudioChecks")]

namespace Cosmic.Studio;

internal static class Program
{
    [STAThread]
    public static int Main(string[] args)=>args switch
    {
        _ when args.Contains("--launch-status") || args.Contains("--launch-id")=>Launch(args),
        ["package",..var command]=>Cosmic.Tools.Packages.PackageCli.Run(command).GetAwaiter().GetResult(),
        ["storage","--profile",var profile]=>StorageOverview.Run(profile),
        [] or ["--start",..] or ["--inspect",..]=>Start(args),
        ["--project",..] when !args.Contains("--trust-project")=>Start(args),
        _=>Launch(args)
    };
    internal static int Start(string[] args,Func<ProjectStart,Task>? inspect=null,Func<StudioWindow,Task>? check=null,
        string? evidence=null)
    {
        Console.SetOut(Console.Error);
        try {return Desktop(new(null,check,StartRequest.Read(args,evidence),inspect));}
        catch(Exception e) {Console.Error.WriteLine(e);return 1;}
    }
    private static int Desktop(OrbitApplication app)
    {
        try
        {
            return AppBuilder.Configure(()=>app).UseWin32().UseSkia().UseHarfBuzz()
                .StartWithClassicDesktopLifetime([],ShutdownMode.OnMainWindowClose);
        }
        finally
        {
            app.Dispose();
            if (Host.cosmic_view_errors()!=0) throw new InvalidOperationException("Vulkan validation failed at shutdown.");
        }
    }
    internal static int Launch(string[] args,Func<StudioWindow,Task>? check=null)
    {
        Console.SetOut(Console.Error);
        LaunchStatus? launch=null;
        try
        {
            launch=LaunchStatus.Begin(ref args);
            var options=Options.Read(args);
            launch?.Opening(options);
            if (options.Check!=null)
            {
                if (Path.Exists(options.Check)) throw new IOException("Please use a new check directory.");
                Directory.CreateDirectory(options.Check);
            }
            return Desktop(new(new Session(options),check,launch:launch));
        }
        catch (Exception e)
        {
            launch?.Failed(e,"startup");
            Console.Error.WriteLine(e);
            return 1;
        }
        finally {launch?.Dispose();}
    }
}

internal sealed class OrbitApplication(Session? initial,Func<StudioWindow,Task>? check,
    StartRequest? request=null,Func<ProjectStart,Task>? inspect=null,LaunchStatus? launch=null):Application, IDisposable
{
    private Session? current=initial;
    private StudioWindow? window;
    private Task? server;
    private readonly CancellationTokenSource disconnect=new();
    public override void Initialize()
    {
        RequestedThemeVariant=ThemeVariant.Dark;
        Styles.Add(new FluentTheme());
        var editorStyles=new Uri("avares://AvaloniaEdit/Themes/Fluent/AvaloniaEdit.xaml");
        Styles.Add(new Avalonia.Markup.Xaml.Styling.StyleInclude(editorStyles){Source=editorStyles});
        Styles.Add(new Style(x=>x.OfType<ListBoxItem>())
        {
            Setters={new Setter(TemplatedControl.PaddingProperty,new Thickness(5,0)),
                new Setter(Layoutable.MinHeightProperty,25d),
                new Setter(ContentControl.HorizontalContentAlignmentProperty,HorizontalAlignment.Stretch)}
        });
        Styles.Add(new Style(x=>x.OfType<ListBoxItem>().Class(":selected").Template().OfType<ContentPresenter>().Name("PART_ContentPresenter"))
        {
            Setters={new Setter(ContentPresenter.BackgroundProperty,Active),new Setter(ContentPresenter.ForegroundProperty,Fore)}
        });
        Styles.Add(new Style(x=>x.OfType<Button>().Class(":disabled").Template().OfType<ContentPresenter>().Name("PART_ContentPresenter"))
        {
            Setters={new Setter(ContentPresenter.BackgroundProperty,Brushes.Transparent),
                new Setter(ContentPresenter.ForegroundProperty,Dim),new Setter(Visual.OpacityProperty,.85)}
        });
        Resources["SystemAccentColor"]=Color.Parse("#e4e4e6");
        Resources["SystemControlHighlightAccentBrush"]=Active;
        Resources["ListBoxItemBackgroundSelected"]=Active;
        Resources["ListBoxItemBackgroundSelectedPointerOver"]=Brush("#515156");
        Resources["TextControlBackgroundFocused"]=Inset;
        Resources["TextControlForegroundFocused"]=Fore;
        Resources["TextControlBorderBrushFocused"]=Fore;
    }

    public override void OnFrameworkInitializationCompleted()
    {
        if (ApplicationLifetime is not IClassicDesktopStyleApplicationLifetime desktop)
            throw new InvalidOperationException("Studio requires a desktop lifetime.");
        if (request!=null)
        {
            var start=new ProjectStart(request,options=>
            {
                var session=new Session(options);
                try
                {
                    Attach(desktop,session);
                    current=session;
                    window!.Show();
                }
                catch {session.Dispose();throw;}
            });
            desktop.MainWindow=start;
            if (inspect!=null) start.ShowActivated=false;
            start.Opened+=async (_,_) =>
            {
                try
                {
                    await start.Initialize();
                    if (inspect!=null)
                    {
                        await inspect(start);
                        if (current==null) desktop.Shutdown();
                    }
                }
                catch(Exception e) {Console.Error.WriteLine(e);desktop.Shutdown(1);}
            };
        }
        else Attach(desktop,current!);
        base.OnFrameworkInitializationCompleted();
    }
    private void Attach(IClassicDesktopStyleApplicationLifetime desktop,Session session)
    {
        window=new(session);
        if (launch!=null)
        {
            // A saved layout can start in either viewport. Report only the
            // first presented frame, independently of script compilation.
            void FirstFrame(WorldView view)
            {
                window.Scene.Presented-=FirstFrame;
                window.Game.Presented-=FirstFrame;
                launch.Frame();
            }
            window.Scene.Presented+=FirstFrame;
            window.Game.Presented+=FirstFrame;
            window.Scene.RenderFailed+=error=>launch.Failed(error,"graphics");
            window.Game.RenderFailed+=error=>launch.Failed(error,"graphics");
        }
        desktop.MainWindow=window;
        if (session.Options.Check!=null || check!=null) window.ShowActivated=false;
        window.Opened+=async (_,_) =>
        {
            window.OpenedAt=System.Diagnostics.Stopwatch.GetTimestamp();
            try
            {
                await session.TryAsync(window.Packages.Start);
                await session.Start();
                await session.TryAsync(()=>window.ProjectPane.Operations.CheckTransfers());
                await session.TryAsync(window.Extensions.Start);
                session.Try(window.Workspaces.Start);
                window.ServicesAt=System.Diagnostics.Stopwatch.GetTimestamp();
                if (desktop.MainWindow==null || session.Closed) return;
                launch?.Scripts(session.StartupIssue);
                if (session.Options.Stdio) StartServer(desktop,session);
                if (session.Options.Check is { } folder)
                {
                    using var timeout=new CancellationTokenSource(TimeSpan.FromMinutes(3));
                    while (!window.Scene.Loaded && window.Scene.Root.IsVisible && TopLevel.GetTopLevel(window.Scene.Root)!=null)
                    {
                        if (window.Scene.Failed) throw new InvalidOperationException("Vulkan startup failed.");
                        await Task.Delay(20,timeout.Token);
                    }
                    await Dispatch.UIThread.InvokeAsync(()=>{},DispatcherPriority.Background);
                    Console.Error.WriteLine($"Cosmic Studio ready  {session.Title} · {session.State.Count} objects · scale {window.RenderScaling} · {window.Screens.ScreenCount} display(s)");
                    // A UI evidence capture should include visible previews.
                    // Interactive launch and time to first scene are independent.
                    while (window.ProjectPane.Pictures.PendingTiles>0) await Task.Delay(10,timeout.Token);
                    await Dispatch.UIThread.InvokeAsync(()=>{},DispatcherPriority.Background);
                    StudioWindow.Capture(window.Shell,Path.Combine(folder,"Studio.png"));
                    if (check!=null) await check(window);
                    if (!session.Options.Stdio) desktop.Shutdown();
                }
                else if (check!=null) await check(window);
            }
            catch (Exception e)
            {
                launch?.Failed(e,"startup");
                Console.Error.WriteLine(e);
                desktop.Shutdown(1);
            }
        };
    }

    private void StartServer(IClassicDesktopStyleApplicationLifetime desktop,Session session)
    {
        var link=window!.Link=new AgentLink(window);
        var agent=new OrbitAgent(window);
        server=Task.Run(async ()=>
        {
            using var stop=CancellationTokenSource.CreateLinkedTokenSource(disconnect.Token,link.Token);
            try { await session.Tools.Serve(true,stop.Token,agent.Registrations(),link.Configure); }
            catch (OperationCanceledException) when (stop.IsCancellationRequested) {}
            catch (Exception e) {Console.Error.WriteLine(e);Dispatch.UIThread.Post(()=>session.Error(e));}
            if (!disconnect.IsCancellationRequested) Dispatch.UIThread.Post(()=>
            {
                link.Disconnect();
                session.Report("MCP disconnected");
                if (session.Options.Check!=null) desktop.Shutdown();
            });
        });
    }

    public void Dispose()
    {
        disconnect.Cancel();
        window?.Link?.Disconnect();
        if (server!=null) server.GetAwaiter().GetResult();
        window?.Dispose();
        current?.Dispose();
        disconnect.Dispose();
    }
}

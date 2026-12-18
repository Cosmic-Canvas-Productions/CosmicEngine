using Cosmic.Tools;
using Cosmic.Studio;
using Cosmic.TestAssets;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static int Pair(string[] args)
    {
        var options=Options.Read(args);
        if (options.Check==null || Path.Exists(options.Check)) throw new IOException("Use a new check directory.");
        Directory.CreateDirectory(options.Check);
        using var source=new ScriptSource(options.Scripts!);
        using var project=source.Open(options.Scene,options.Catalog,options.Library);
        var tools=new SceneTools(project,options.Saves,null,project.Actions,null,source);
        var app=new Application {ShutdownMode=ShutdownMode.OnExplicitShutdown};
        using var shell=new Shell(options,project,tools);
        var window=new Window {Content=shell,Width=1660,Height=982,WindowStyle=WindowStyle.None,ShowActivated=false,
            WindowStartupLocation=WindowStartupLocation.CenterScreen,Title="WPF Studio comparison"};
        void Click(string name)=>((Button)shell.FindName(name)).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        void Edit(float value)
        {
            tools.Position(tools.Status().Revision,"13",value,0,0);
            shell.RefreshScene(false);
        }
        var pair=new StudioPair("WPF",options.Check,i=>((ListBox)shell.FindName("SceneTree")).SelectedIndex=i,
            Edit,shell.UpdateLayout,()=>Click("Play"),()=>Click("Stop"),shell.SessionClock.Key,shell.SessionClock.Cancel,
            ()=>shell.SessionClock.Dropped);
        bool ready=false;
        shell.Presented+=async ()=>
        {
            if (ready) {pair.Arrived(shell.DisplayMilliseconds);return;}
            ready=true;
            try
            {
                await pair.Run(VisualTreeHelper.GetDpi(shell).DpiScaleX);
                app.Shutdown();
            }
            catch(Exception e){Console.Error.WriteLine(e);app.Shutdown(1);}
        };
        shell.Failed+=e=>{Console.Error.WriteLine(e);app.Shutdown(1);};
        return app.Run(window);
    }
}

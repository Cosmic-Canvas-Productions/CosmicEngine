using Cosmic.Tools;
using Cosmic.Studio;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Threading;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Hidden Studio layout and real display readback. This measures the
    // displayed bitmap becoming available, excluding the desktop compositor
    // and monitor. Avoid sending any timing or protocol traffic per frame.
    private readonly record struct Arrival(ulong Tick,ulong Current,ulong Dropped,
        double RunningMs,double IntervalMs,double WorkerMs,long UIBytes,int Gen0,int Gen1,int Gen2);
    private static void StudyFrames(string root,string bin,string output,string game,int frames)
    {
        if (frames is <30 or >100000 || Directory.Exists(output))
            throw new ArgumentException("Supply 30..100000 frames and a fresh output directory");
        Directory.CreateDirectory(output);
        string script=game=="Switchyard" ? "Switchyard.Game" : game;
        var scene = Path.Combine(root,"Samples","Games",game,"Assets","Game.scene.json");
        bool procedural=game=="Relay" || game=="Orbit";
        if (game=="Orbit") scene=Path.Combine(root,"Samples","Games","Orbit","Observatory.scene.json");
        var assets = procedural ? Path.Combine(root,"Samples","Games","Orbit","Orbit.assets.json") :
            Path.Combine(root,"Samples","Games",game,"Assets","Game.library.json");
        var dll=Path.Combine(bin,script,Cosmic.Tools.GameWorkspace.HostConfiguration,script+".dll");
        using var source=new ScriptSource(dll);
        var options=new Options(scene,procedural ? assets : null,procedural ? null : assets,dll,true,
            null,output,Path.Combine(Path.GetDirectoryName(output)!,"StudioCache"),null,false,false,false);
        using var project=source.Open(scene,options.Catalog,options.Library);
        var tools=new SceneTools(project,output,null,project.Actions,null,source);
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        var data=new Arrival[frames];
        var opened=Stopwatch.GetTimestamp();
        using var shell=new Shell(options,project,tools);
        const int w=1660,h=982;
        shell.Measure(new Size(w,h));
        shell.Arrange(new Rect(0,0,w,h));
        shell.UpdateLayout();
        var timeout=new DispatcherTimer { Interval=TimeSpan.FromSeconds(120) };
        Exception? failure=null;
        void Fail(Exception error) { failure=error; app.Shutdown(1); }
        timeout.Tick+=(_,_)=>Fail(new TimeoutException("Timed out waiting for Studio"));
        shell.Failed+=Fail;
        timeout.Start();
        void Click(string name)
        {
            var button=(Button)shell.FindName(name);
            Require(button.IsEnabled,"Disabled button "+name);
            button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        }
        int count=0;
        long start=0,last=0,bytes=0;
        double cold=0;
        shell.Presented+=()=>
        {
            try
            {
                long now=Stopwatch.GetTimestamp();
                if (start==0)
                {
                    cold=Stopwatch.GetElapsedTime(opened,now).TotalMilliseconds;
                    last=start=now;
                    bytes=GC.GetAllocatedBytesForCurrentThread();
                    Click("Play");
                    shell.SessionClock.Key(44,true);
                    shell.SessionClock.Key(4,true);
                    return;
                }
                if (count==frames) return;
                var state=project.State;
                var stamp=shell.CurrentFrame.Stamp;
                Require(state.Playing && stamp.Generation==state.Revision.Generation &&
                    stamp.Tick<=state.Revision.Tick && (count==0 || stamp.Tick>=data[count-1].Tick),
                    "Inconsistent frame during continuous play");
                var total=GC.GetAllocatedBytesForCurrentThread();
                data[count++]=new(stamp.Tick,state.Revision.Tick,shell.SessionClock.DroppedFor(stamp),
                    Stopwatch.GetElapsedTime(start,now).TotalMilliseconds,Stopwatch.GetElapsedTime(last,now).TotalMilliseconds,
                    shell.DisplayMilliseconds,total-bytes,GC.CollectionCount(0),GC.CollectionCount(1),GC.CollectionCount(2));
                // Drive the same key state changes that a user could
                // generate, without affecting input to any visible windows.
                if (count==2) shell.SessionClock.Key(44,false);
                if (count%30==0)
                {
                    var cycle=count/30%4;
                    shell.SessionClock.Cancel();
                    shell.SessionClock.Key(cycle switch { 0=>4u, 1=>26u, 2=>7u, _=>22u },true);
                }
                last=now;
                bytes=total;
                timeout.Stop();
                if (count!=frames) { timeout.Start(); return; }
                Click("Stop");
                Require(!project.State.Playing && data[^1].Tick>0,"Continuous clock failed");
                app.Shutdown();
            }
            catch (Exception error) { Fail(error); }
        };
        app.Run();
        if (failure!=null) throw new InvalidOperationException("Studio timing run failed",failure);
        Require(count==frames,"Incomplete timing run");
        using var file=new StreamWriter(Path.Combine(output,"Frames.csv"));
        file.WriteLine("Game,Index,Tick,Current,Dropped,RunningMs,IntervalMs,WorkerMs,UIBytes,Gen0,Gen1,Gen2");
        for (int i=0;i<frames;i++)
        {
            var row=data[i];
            file.WriteLine(FormattableString.Invariant(
                $"{game},{i},{row.Tick},{row.Current},{row.Dropped},{row.RunningMs:F6},{row.IntervalMs:F6},{row.WorkerMs:F6},{row.UIBytes},{row.Gen0},{row.Gen1},{row.Gen2}"));
        }
        Console.WriteLine(string.Create(CultureInfo.InvariantCulture,
            $"Studio {game} openToFirstMs={cold:F3} playToFirstMs={data[0].RunningMs:F3} frames={count} lastTick={data[^1].Tick} elapsedMs={data[^1].RunningMs:F3} dropped={data[^1].Dropped}"));
    }
}

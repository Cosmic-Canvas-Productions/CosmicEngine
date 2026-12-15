using Cosmic.Studio;
using Cosmic.Tools;
using System.IO;
using System.Runtime.Loader;
using System.Windows;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void AudioEditor(string root,string output)
    {
        if (Path.Exists(output)) throw new IOException("Choose a new monitor check directory");
        Directory.CreateDirectory(output);
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        var game=GameWorkspace.Open(root);
        var assembly=AssemblyLoadContext.Default.LoadFromAssemblyPath(game.AssemblyPath);
        using var project=new Project(game.Id,game.Scene,assembly,true,catalogFile:game.Assets);
        game.LoadSounds(project);
        var tools=new SceneTools(project,game.Saves,null,project.Actions,null);
        string Now()=>tools.Status().Revision;
        using var stream=new PlayStream(project,tools);
        var panel=new SoundMonitor(project,tools,stream);
        Require(panel.Clips.Items.Count==2 && panel.Clips.SelectedIndex==0 &&
                panel.Example.Text=="context.Sound.OneShot(2UL);" && !panel.Listen.IsEnabled,
                "Invalid offline audio monitor");
        panel.Clips.SelectedIndex=1;
        Require(panel.Example.Text=="context.Sound.OneShot(18446744073709551615UL);","Lost the high sound ID");
        var edit=tools.AudioStatus(Now());
        Require(edit.Total==2 && edit.Mix==null && edit.Rate==48000 && edit.Clips[1].Id=="18446744073709551615",
                "Edit sound page mismatch");
        EditorPicture(output,panel,"Bank",790,510);
        tools.Play(Now());
        tools.Step(Now(),39);
        panel.Collect();
        panel.Display();
        var report=project.ReadSound(project.State.Revision);
        var reading=tools.AudioStatus(Now(),1,1);
        Require(report.Last.Active==2 && report.Last.Peak>0 && report.Last.Stolen==0 &&
                panel.Report==report && reading.Mix?.Hash==report.Hash.ToString("x16") &&
                reading.Clips.Length==1 && reading.Clips[0].Id==edit.Clips[1].Id && project.SoundOutput==null,
                "Sound page did not reflect the live audio");
        EditorPicture(output,panel,"Playing",790,510);
        EditorPicture(output,panel,"Small",620,423);
        var selected=panel.Clips.ItemContainerGenerator.ContainerFromIndex(1) as FrameworkElement;
        Require(selected!=null && selected.TranslatePoint(new Point(0,selected.ActualHeight),panel.Clips).Y<=panel.Clips.ActualHeight,
                "Second sound was cut off in the compact monitor");
        tools.Step(Now(),1);
        panel.Collect();
        panel.Display();
        Require(panel.Report?.Ticks==40 && panel.Clips.SelectedIndex==1,"Lost selection on a meter refresh");
        tools.Stop(Now());
        panel.Collect();
        panel.Display();
        Require(panel.Report==null && project.SoundOutput==null && project.ScriptAllocatedBytes==0,"Sound cleanup failed");
        Console.WriteLine($"Audio monitor passed two clips, 64-bit IDs, no device and tick 39 hash={report.Hash:x16}");
        app.Shutdown();
    }
}

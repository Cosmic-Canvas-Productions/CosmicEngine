using Cosmic.Studio;
using Cosmic.Tools;
using System.IO;
using System.Runtime.Loader;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Styling;
using Avalonia.Themes.Fluent;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void PrepareAudioUI()
    {
        AppBuilder.Configure<Application>().UseWin32().UseSkia().UseHarfBuzz().SetupWithoutStarting();
        Application.Current!.Styles.Add(new FluentTheme());
        Application.Current.RequestedThemeVariant=ThemeVariant.Dark;
    }

    private static void AudioEditor(string root,string output)
    {
        if (Path.Exists(output)) throw new IOException("Choose a new monitor check directory");
        Directory.CreateDirectory(output);
        PrepareAudioUI();
        var game=GameWorkspace.Open(root);
        var assembly=AssemblyLoadContext.Default.LoadFromAssemblyPath(game.AssemblyPath);
        using var project=new Project(game.Id,game.Scene,assembly,true,
            catalogFile:game.Imported ? null : game.Assets,libraryFile:game.Imported ? game.Assets : null);
        game.LoadSounds(project);
        var tools=new SceneTools(project,game.Saves,null,project.Actions,null);
        string Now()=>tools.Status().Revision;
        using var stream=new PlayStream(project,tools);
        var panel=new SoundMonitor(project,tools,stream){ShowActivated=false};
        panel.Show();
        void Picture(string name,int width,int height)
        {
            panel.Width=width;
            panel.Height=height;
            panel.Body.Measure(new(width,height));
            panel.Body.Arrange(new Rect(0,0,width,height));
            StudioWindow.Capture(panel.Body,Path.Combine(output,name+".png"));
        }
        Require(panel.Clips.Items.Count==2 && panel.Clips.SelectedIndex==0 &&
                panel.Example.Text=="context.Sound.OneShot(2UL);" && !panel.Listen.IsEnabled,
                "Invalid offline audio monitor");
        panel.Clips.SelectedIndex=1;
        Require(panel.Example.Text=="context.Sound.OneShot(18446744073709551615UL);","Lost the high sound ID");
        var edit=tools.AudioStatus(Now());
        Require(edit.Total==2 && edit.Mix==null && edit.Rate==48000 && edit.Clips[1].Id=="18446744073709551615",
                "Edit sound page mismatch");
        Picture("Bank",790,510);
        tools.Play(Now());
        tools.Step(Now(),39);
        panel.RefreshMeter();
        var report=project.ReadSound(project.State.Revision);
        var reading=tools.AudioStatus(Now(),1,1);
        Require(report.Last.Active==2 && report.Last.Peak>0 && report.Last.Stolen==0 &&
                panel.Report==report && reading.Mix?.Hash==report.Hash.ToString("x16") &&
                reading.Clips.Length==1 && reading.Clips[0].Id==edit.Clips[1].Id && project.SoundOutput==null,
                "Sound page did not reflect the live audio");
        Picture("Playing",790,510);
        Picture("Small",620,423);
        var selected=panel.Clips.ContainerFromIndex(1);
        Require(selected!=null && selected.TranslatePoint(new Point(0,selected.Bounds.Height),panel.Clips)?.Y<=panel.Clips.Bounds.Height,
                "Second sound was cut off in the compact monitor");
        tools.Step(Now(),1);
        panel.RefreshMeter();
        Require(panel.Report?.Ticks==40 && panel.Clips.SelectedIndex==1,"Lost selection on a meter refresh");
        tools.Stop(Now());
        panel.RefreshMeter();
        Require(panel.Report==null && project.SoundOutput==null && project.ScriptAllocatedBytes==0,"Sound cleanup failed");
        Console.WriteLine($"Audio monitor passed two clips, 64-bit IDs, no device and tick 39 hash={report.Hash:x16}");
        panel.Close();
    }
}

using Cosmic.Studio;
using Cosmic.Tools;
using System.IO;
using System.Runtime.Loader;
using Avalonia.Controls;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Use a fresh process for each named backend. Check the opened driver
    // before ever supplying a block, including on the recovery path.
    private static void AudioDevice(string root)
    {
        string? driver=Environment.GetEnvironmentVariable("SDL_AUDIO_DRIVER");
        Require(driver is "cosmic-missing-driver" or "dummy","A test audio driver is required");
        bool available=driver=="dummy";
        PrepareAudioUI();
        var game=GameWorkspace.Open(root);
        var assembly=AssemblyLoadContext.Default.LoadFromAssemblyPath(game.AssemblyPath);
        using var project=new Project(game.Id,game.Scene,assembly,true,
            catalogFile:game.Imported ? null : game.Assets,libraryFile:game.Imported ? game.Assets : null);
        game.LoadSounds(project);
        var tools=new SceneTools(project,game.Saves,null,project.Actions,null);
        using var stream=new PlayStream(project,tools) { AllowOutput=true };
        var panel=new SoundMonitor(project,tools,stream);
        string Now()=>tools.Status().Revision;
        void Inspect(bool live)
        {
            panel.RefreshMeter();
            Require(stream.Running==live,"Device failure changed the game clock");
            Require(panel.Listen.IsChecked==stream.OutputEnabled,"Output toggle disagrees with the device");
            if (live && available && stream.OutputEnabled)
            {
                Require(project.SoundOutputFormat is { Driver:"dummy", Rate:>0, Channels:>0, BufferFrames:>0 } &&
                    project.SoundOutput is { Failures:0 } && ToolTip.GetTip(panel.Device) is string hint && hint.Contains("dummy"),
                    "Expected the test device and its live statistics");
            }
            else Require(project.SoundOutputFormat==null && project.SoundOutput==null &&
                    panel.Device.Text is { } status && !status.StartsWith("Underruns",StringComparison.Ordinal),"A closed output stayed active in Studio");
        }
        tools.Play(Now());
        for (int pass=0;pass<3;++pass)
        {
            stream.EnableOutput(true);
            Inspect(false);
            Require(stream.OutputEnabled && panel.Device.Text=="Ready for play","Did not arm output while paused");
            stream.Resume(Now());
            Inspect(true);
            Require(stream.OutputEnabled==available && (stream.OutputError==null)==available,
                    "Unexpected audio startup status");
            for (int i=0;i<13;++i)
            {
                if (i==6)
                {
                    if (available)
                    {
                        Require(SpinWait.SpinUntil(()=>project.SoundOutput is { Played:>0, Callbacks:>0 },
                                TimeSpan.FromSeconds(5)),"No stereo frames reached the test driver");
                        project.PauseSoundOutput();
                        project.StartSoundOutput();
                    }
                    stream.EnableOutput(false);
                    Inspect(true);
                    Require(!stream.OutputEnabled && panel.Device.Text=="Offline mix","Mute left the device active");
                    stream.EnableOutput(true);
                    Inspect(true);
                    Require(stream.OutputEnabled==available,"Reopening audio changed availability");
                }
                Require(stream.Advance(8_333_334).Count==1,"Unexpected fixed update count");
                var tick=project.ReadSound(project.State.Revision);
                Require(tick.HasSamples && tick.Last.Submitted==(available ? SoundCatalog.FramesPerTick : 0),
                        "An audio block was lost or sent to an unavailable backend");
            }
            stream.Pause();
            Inspect(false);
        }
        var result=project.ReadSound(project.State.Revision);
        Require(result.Ticks==39 && result.Hash==0xc1be3385b3017bf4UL && project.ScriptAllocatedBytes==0,
                "Live controls changed the offline mix");
        tools.Stop(Now());
        Inspect(false);
        Console.WriteLine($"Studio output {driver} passed 3 starts, 3 mutes, 3 retries and 3 pauses at hash={result.Hash:x16}");
        panel.Close();
    }
}

using System.Windows;

namespace Cosmic.Studio;

public partial class Shell
{
    private Window? soundWindow;
    private SoundMonitor? monitor;

    private void OpenSounds()=>Act(()=>
    {
        if (soundWindow!=null)
        {
            if (soundWindow.WindowState==WindowState.Minimized) soundWindow.WindowState=WindowState.Normal;
            soundWindow.Activate();
            return;
        }
        var form=CreateSoundMonitor();
        var window=Popup(form,"Audio monitor   |   "+title,798,584,true);
        window.MinWidth=Math.Min(640,window.Width);
        window.MinHeight=Math.Min(476,window.Height);
        monitor=form;
        soundWindow=window;
        window.Closed+=(_,_)=>Forget();
        try { window.Show(); }
        catch { Forget(); throw; }
        void Forget()
        {
            if (soundWindow!=window) return;
            monitor=null;
            soundWindow=null;
        }
    });

    internal SoundMonitor CreateSoundMonitor()=>new(project,tools,player.Stream);
}

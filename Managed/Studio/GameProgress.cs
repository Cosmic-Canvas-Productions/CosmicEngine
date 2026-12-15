using System.Windows;

namespace Cosmic.Studio;

public partial class Shell
{
    private Window? gameProgressWindow;
    private GameProgressForm? gameProgressForm;

    private void OpenGameProgress()=>Act(()=>
    {
        if (gameProgressWindow!=null)
        {
            if (gameProgressWindow.WindowState==WindowState.Minimized)
                gameProgressWindow.WindowState=WindowState.Normal;
            gameProgressWindow.Activate();
            return;
        }
        var form=CreateGameProgress();
        var window=Popup(form,"Game progress   |   "+title,748,615,true);
        window.MinWidth=Math.Min(570,window.Width);
        window.MinHeight=Math.Min(385,window.Height);
        gameProgressForm=form;
        gameProgressWindow=window;
        window.Closed+=(_,_)=>Forget();
        try { window.Show(); }
        catch { Forget(); throw; }
        void Forget()
        {
            if (gameProgressWindow!=window) return;
            gameProgressForm=null;
            gameProgressWindow=null;
        }
    });

    internal GameProgressForm CreateGameProgress()=>new(project,tools);
}

using System.Windows;

namespace Cosmic.Studio;

public partial class Shell
{
    private Window? timingWindow;
    private Window? engineTraceWindow;
    private TimingForm? timingForm;
    private ProfileMode timingMode;

    private void OpenTiming()=>Act(()=>
    {
        if (timingWindow!=null)
        {
            if (timingWindow.WindowState==WindowState.Minimized) timingWindow.WindowState=WindowState.Normal;
            timingWindow.Activate();
            return;
        }

        var form=CreateTiming();
        var window=Popup(form,"Tick profiler   |   "+title,990,738,true);
        window.MinWidth=Math.Min(877,window.Width);
        window.MinHeight=Math.Min(679,window.Height);
        timingForm=form;
        timingWindow=window;
        window.Closed+=(_,_)=>Forget();
        try { window.Show(); }
        catch { Forget(); throw; }
        void Forget()
        {
            if (timingWindow==window)
            {
                timingForm=null;
                timingWindow=null;
            }
        }
    });

    internal TimingForm CreateTiming()
    {
        var form=new TimingForm(project,tools);
        form.OpenEngine.Click+=(_,_)=>OpenEngineTrace();
        return form;
    }

    private void OpenEngineTrace()=>Act(()=>
    {
        if (engineTraceWindow!=null)
        {
            if (engineTraceWindow.WindowState==WindowState.Minimized) engineTraceWindow.WindowState=WindowState.Normal;
            engineTraceWindow.Activate();
            return;
        }
        var window=Popup(new EngineTraceForm(tools),"Engine trace   |   "+title,1050,696,true);
        window.MinWidth=Math.Min(900,window.Width);
        window.MinHeight=Math.Min(556,window.Height);
        engineTraceWindow=window;
        window.Closed+=(_,_)=>engineTraceWindow=null;
        try { window.Show(); }
        catch { engineTraceWindow=null; throw; }
    });

    // Called at the same cadence as the console. Hold the scene gate
    // for the copy, release it before sorting or touching chart geometry.
    private void UpdateTiming()
    {
        var status=project.ReadProfile(0,[]);
        if (status.Mode!=timingMode)
        {
            timingMode=status.Mode;
            TimingState.Text=timingMode switch
            {
                ProfileMode.Phases=>"Profiler · Phases",
                ProfileMode.Scripts=>"Profiler · Scripts",
                _=>"Profiler"
            };
        }
        if (timingWindow?.WindowState!=WindowState.Minimized) timingForm?.Collect(status);
    }
}

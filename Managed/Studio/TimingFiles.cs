using Microsoft.Win32;
using System.IO;
using System.Windows;
using System.Windows.Controls;

namespace Cosmic.Studio;

internal partial class TimingForm
{
    private TickCapture? saved;
    private bool filePending;
    private string? notice;
    private const string Filter="Cosmic tick profiles (*.csv)|*.csv";
    internal bool FromFile=>saved!=null;

    private void WireFiles()
    {
        LoadTrace.Click+=async (_,_)=>await FileAction(async ()=>
        {
            var choose=new OpenFileDialog { Filter=Filter,Title="Open a Cosmic tick profile",CheckFileExists=true };
            if (choose.ShowDialog(Window.GetWindow(this))==true) await OpenCapture(choose.FileName);
        });
        SaveTrace.Click+=async (_,_)=>await FileAction(async ()=>
        {
            // Snapshot at the click. Capture and playback can continue
            // during the file dialog, including in a shared MCP session.
            var copy=CopyCapture();
            var choose=new SaveFileDialog { Filter=Filter,Title="Save to a new tick profile",
                AddExtension=true,DefaultExt=".csv",OverwritePrompt=false,
                FileName="Cosmic-Ticks-"+DateTime.Now.ToString("yyyyMMdd-HHmmss",Inv)+".csv" };
            if (choose.ShowDialog(Window.GetWindow(this))==true)
            {
                string path=choose.FileName;
                await Task.Run(()=>copy.SaveNew(path));
                notice="Saved "+Number(copy.Statistics.Count)+" samples to "+Path.GetFileName(path);
            }
        });
        ReturnLive.Click+=(_,_)=>FollowProject();
    }

    private async Task FileAction(Func<Task> action)
    {
        if (filePending) return;
        filePending=true;
        notice=issue=null;
        ShowControls();
        try { await action(); }
        catch (Exception problem) { issue=problem.Message; }
        finally
        {
            filePending=false;
            ShowControls();
        }
    }

    internal TickCapture CopyCapture()=>new(history.AsSpan(0,count));

    internal async Task OpenCapture(string file)
    {
        var trace=await Task.Run(()=>TickCapture.Load(file));
        saved=trace;
        TraceName.Text=Path.GetFileName(file);
        TraceName.ToolTip=Path.GetFullPath(file);
        issue=notice=null;
        DisplayFile();
    }

    private void DisplayFile()
    {
        var recorded=saved!.Samples;
        count=Math.Min(limit,recorded.Length);
        recorded[^count..].CopyTo(history);
        dirty=true;
        hold=false;
        Display();
    }

    internal void FollowProject()
    {
        if (filePending) return;
        // Never allow a stale offline selection to relabel live samples.
        if (!Monitor.TryEnter(tools.Commands))
        {
            Unavailable();
            return;
        }
        try
        {
            var status=project.ReadProfile(0,[]);
            saved=null;
            issue=notice=null;
            Collect(status,true);
        }
        finally { Monitor.Exit(tools.Commands); }
        Display();
    }
}

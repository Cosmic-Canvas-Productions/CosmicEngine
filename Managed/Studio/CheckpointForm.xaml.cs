using Cosmic.Tools;
using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;

namespace Cosmic.Studio;

internal partial class CheckpointForm : UserControl, IDisposable
{
    private readonly Shell shell;
    private static readonly Brush warning=new SolidColorBrush(Color.FromRgb(255,172,151));
    private CancellationTokenSource? active;
    private bool disposed;
    internal CheckpointReview? Review { get; private set; }
    internal bool Busy=>active!=null;
    internal bool Succeeded { get; private set; }

    internal CheckpointForm(Shell owner,string title,uint slot)
    {
        shell=owner;
        InitializeComponent();
        GameTitle.Text=title;
        GameTitle.ToolTip=title;
        Number.TextChanged+=(_,_)=>ClearReview();
        Number.Text=slot.ToString(CultureInfo.InvariantCulture);
        Number.PreviewKeyDown+=async (_,key)=>
        {
            if (key.Key!=Key.Enter) return;
            key.Handled=true;
            if (!key.IsRepeat) await Inspect();
        };
        Refresh.Click+=async (_,_)=>await Inspect();
        Submit.Click+=async (_,_)=>await Apply();
    }

    internal void Connect(Window dialog)
    {
        dialog.ContentRendered+=async (_,_)=>await Inspect();
        Dismiss.Click+=(_,_)=>dialog.Close();
        dialog.PreviewKeyDown+=(_,key)=>
        {
            if (key.Key!=Key.Escape) return;
            key.Handled=true;
            if (!key.IsRepeat) dialog.Close();
        };
        dialog.Closing+=(_,args)=>
        {
            if (active==null) return;
            args.Cancel=true;
            Cancel();
        };
    }

    internal void Cancel()
    {
        if (active==null || active.IsCancellationRequested) return;
        active.Cancel();
        Message("Canceling checkpoint operation…");
    }

    private void ClearReview()
    {
        Succeeded=false;
        Review=null;
        Submit.IsEnabled=false;
        Mode.Text="Project";
        CurrentTick.Text=SavedTick.Text="—";
        Selection.Text="";
        Selection.ToolTip=Bindings.ToolTip=Storage.ToolTip=null;
        Caption(SavedName,"Saved game",null);
        Caption(CurrentName,"Open scene",null);
        Storage.Text="No slot selected";
        Bindings.Text="Waiting for review";
        Message("Choose a slot from 0 to 4294967295 and review it first.");
    }

    private void Message(string text,bool issue=false)
    {
        Details.Text=text;
        Details.Foreground=issue ? warning : (Brush)FindResource("Soft");
        Details.ScrollToHome();
    }

    private void Describe(CheckpointInfo info)
    {
        Selection.Text=info.Tick==null ? "Available" :
            info.Recovered ? "Recovered version "+info.Selected : "Version "+info.Selected;
        bool separateSize=info.GameStates!=0 && info.Tick!=null;
        if (separateSize) Selection.Text+=$"   ·   {info.Bytes:N0} bytes";
        Selection.ToolTip=Selection.Text;
        SavedTick.Text=info.Tick==null ? "Empty" : Tick(info.Tick);
        SavedTick.ToolTip=SavedTick.Text;
        Storage.Text=info.Tick==null ? "Ready for a first save" :
            separateSize ? Progress(info) : $"{Progress(info)}    ·    {info.Bytes:N0} bytes";
        Storage.ToolTip=Storage.Text;
    }

    private static void Caption(TextBlock block,string label,string? level)
    {
        block.Text=level==null ? label : label+" · "+level;
        block.ToolTip=block.Text;
    }

    private static string Location(string id)=>id=="0" ? "Start" : "Level "+id;
    private static string Progress(CheckpointInfo info)=>info.LevelId is { } id
        ? Location(id)+" · "+Members(info.Records-1,info.GameStates) : Members(info.Records,info.GameStates);

    private static string Members(int count,int shared)
    {
        if (shared==0) return Scripts(count);
        string values=shared==1 ? "1 game value" : $"{shared:N0} game values";
        return count==shared ? values : Scripts(count-shared)+" · "+values;
    }

    private static string Scripts(int count)=>count==1 ? "1 script" : $"{count:N0} scripts";
    private static string Tick(string number)=>Tick(ulong.Parse(number,CultureInfo.InvariantCulture));
    private static string Tick(ulong number)=>$"Tick {number:N0}";

    internal Task Inspect()=>Run(false,async token=>
    {
        ClearReview();
        Message("Checking local progress…");
        var number=CheckpointStore.Parse(Number.Text);
        var review=await shell.InspectCheckpoint(this,number,token);
        if (disposed || Number.Text!=review.File.Slot) return;
        Review=review;
        var file=review.File;
        var playing=review.Scene.Playing;
        Mode.Text=playing ? "Paused" : "Editing";
        Describe(file);
        CurrentTick.Text=playing ? Tick(review.GameTick) : "Edit mode";
        CurrentTick.ToolTip=CurrentTick.Text;
        var level=review.Scene.LevelId;
        string? saved=file.Tick==null ? null : review.NameOf(file.LevelId);
        bool missing=file.LevelId!=null && saved==null;
        Caption(SavedName,"Saved game",missing ? "Missing level" : saved);
        Caption(CurrentName,"Open scene",review.NameOf(level ?? review.Scene.EditLevelId));
        Bindings.Text=!playing ? "Current scene and scripts" : level!=null
            ? Location(level)+" · "+Members(review.Participants,review.GameStates) :
              Members(review.Participants,review.GameStates)+(review.GameStates==0 ? " participating" : "");
        Bindings.ToolTip=Bindings.Text;
        Submit.Content=playing ? file.Tick==null ? "Save checkpoint" : "Save next version" : "Restore in play";
        Submit.IsEnabled=playing ? review.Participants!=0 || level!=null : file.Tick!=null && !missing;
        string notice=file.Recovered ? $"Version {file.Latest} is damaged. Using version {file.Selected}. " : "";
        Message(notice+(playing ?
            review.GameStates!=0 ? "Save game values and progress from this scene. The last valid version stays on disk." :
            level!=null && review.Participants==0 ? "Save the current level and game tick. No scripts in this level save their own state." :
            level!=null ? "Save the current level, game tick and participating scripts. The last valid version stays on disk." :
            review.Participants==0 ? "No active scripts implement ISaveState. Attach a participating script and start play again." :
            "Save the participating scripts at the paused game tick. The last valid version stays on disk." :
            file.Tick==null ? "Play the scene and pause to save your first checkpoint here." :
            missing ? "This checkpoint needs a level that is no longer registered in the project." :
            file.LevelId!=null ? "Reopen the saved level in a new paused session. Your edits and undo history stay intact." :
            "Load saved script data into a new paused session. The scene and its undo history stay intact. Press F5 to continue after closing this panel."),
            file.Recovered || missing);
    });

    internal Task Apply()=>Run(true,async token=>
    {
        var review=Review;
        Review=null;
        Submit.IsEnabled=false;
        if (review==null || Number.Text!=review.File.Slot)
            throw new InvalidOperationException("Review this slot again before continuing");
        string notice;
        bool issue=false;
        if (review.Scene.Playing)
        {
            Message("Saving the paused game…");
            var result=await shell.WriteCheckpoint(this,review,token);
            if (disposed) return;
            Describe(result.Checkpoint);
            Caption(SavedName,"Saved game",review.NameOf(result.Checkpoint.LevelId));
            notice=$"Saved version {result.Checkpoint.Selected} in slot {review.File.Slot} at game tick {result.Checkpoint.Tick}.";
            if (result.SyncPending) notice+=" Directory sync is pending.";
            if (result.CleanupPending) notice+=" Older files could not be retired.";
            issue=result.SyncPending || result.CleanupPending;
        }
        else
        {
            Message("Restoring saved scripts…");
            var result=await shell.ReadCheckpoint(this,review,token);
            if (disposed) return;
            Mode.Text="Restored";
            Caption(CurrentName,"Open scene",review.NameOf(result.State.LevelId));
            CurrentTick.Text=Tick(result.Checkpoint.Tick!);
            CurrentTick.ToolTip=CurrentTick.Text;
            Bindings.Text=Progress(result.Checkpoint)+" restored";
            Bindings.ToolTip=Bindings.Text;
            notice=$"Restored slot {review.File.Slot} at game tick {result.Checkpoint.Tick}. Play is paused.";
        }
        Succeeded=true;
        Message(review.Scene.Playing ? notice : notice+" Close this panel and press F5 to continue or F6 to step.",issue);
        shell.CheckpointMessage(this,notice,issue);
    });

    private async Task Run(bool applying,Func<CancellationToken,Task> action)
    {
        if (disposed || Busy) return;
        using var request=active=new CancellationTokenSource();
        Number.IsEnabled=Refresh.IsEnabled=false;
        Dismiss.Content="Cancel";
        Succeeded=false;
        try { await action(request.Token); }
        catch (OperationCanceledException) when (request.IsCancellationRequested)
        {
            if (!disposed) Message("Canceled. Review the slot again to continue.");
        }
        catch (Exception error)
        {
            if (disposed) return;
            Message(error.Message+" Review the slot again to continue.",true);
            if (applying) shell.CheckpointMessage(this,error.Message,true);
        }
        finally
        {
            active=null;
            if (!disposed)
            {
                Dismiss.Content="Close";
                Number.IsEnabled=Refresh.IsEnabled=true;
            }
        }
    }

    public void Dispose()
    {
        if (disposed) return;
        disposed=true;
        active?.Cancel();
        shell.EndCheckpointForm(this);
    }
}

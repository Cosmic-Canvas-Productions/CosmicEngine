using System.Globalization;
using System.Text.Json;

namespace Cosmic.Studio;

internal sealed partial class Session
{
    private sealed record HistoryLimits(uint Actions,ulong Bytes);
    private string HistoryFile=>Path.Combine(Profile.Workspace,"History.json");

    private void RestoreHistory()
    {
        try
        {
            if (StudioProfile.Read<HistoryLimits>(HistoryFile) is {} limits)
                Project.ConfigureHistory(Project.State.Revision,limits.Actions,limits.Bytes);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException or
                                  InvalidDataException or InvalidOperationException or ArgumentException)
        {
            Report("Using default undo limits · "+ex.Message,true);
        }
    }

    internal SceneHistory SetHistory(Revision revision,uint actions,ulong bytes,bool discard)
    {
        SceneHistory result;
        lock (Tools.Commands)
        {
            result=Project.ConfigureHistory(revision,actions,bytes,discard);
        }
        Refresh();
        try {StudioProfile.Store(HistoryFile,new HistoryLimits(actions,bytes));}
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or InvalidDataException)
        {
            Report("Changed undo limits for this session only · "+ex.Message,true);
        }
        return result;
    }
}

internal sealed class HistoryWindow : Window
{
    private readonly Session s;
    private readonly SceneHistory prior;
    private readonly Revision stamp;
    internal readonly TextBox CountBox=Entry();
    internal readonly TextBox BytesBox=Entry();
    internal readonly Button Commit;
    private readonly TextBlock notice=Label("",13);
    private readonly TextBlock length=Label("",13);
    private readonly CancellationTokenSource lifetime=new();
    private bool measuring;

    internal HistoryWindow(Session session)
    {
        s=session;
        lock (s.Tools.Commands)
        {
            stamp=s.Project.State.Revision;
            prior=s.Project.History;
        }
        Title="Scene and undo limits";
        Width=550;
        MinWidth=400;
        Background=PanelBg;
        ShowInTaskbar=false;
        WindowStartupLocation=WindowStartupLocation.CenterOwner;
        SizeToContent=SizeToContent.Height;
        CountBox.Text=prior.ActionLimit.ToString(CultureInfo.InvariantCulture);
        BytesBox.Text=prior.ByteLimit.ToString(CultureInfo.InvariantCulture);
        notice.TextWrapping=length.TextWrapping=TextWrapping.Wrap;
        var measure=ActionButton("Measure saved size",()=>_=Measure());
        var defaults=ActionButton("Defaults",()=>
        {
            CountBox.Text=Project.DefaultHistoryActions.ToString(CultureInfo.InvariantCulture);
            BytesBox.Text=Project.DefaultHistoryBytes.ToString(CultureInfo.InvariantCulture);
            Review();
        });
        Commit=ActionButton("Apply",()=>_=Apply());
        var controls=Row(defaults,ActionButton("Cancel",Close),Commit);
        controls.HorizontalAlignment=HorizontalAlignment.Right;
        var hint=Label("Applies to this workspace. Opening another scene clears the history. "+
            "Reducing limits keeps actions nearest the current edit, preferring undo on a tie.",13,Muted);
        hint.TextWrapping=TextWrapping.Wrap;
        var body=Column(
            Label($"Scene    ·    {s.State.Count:N0} of {Project.MaximumSceneObjects:N0} objects",15,Fore,true),
            measure,length,
            Label($"Undo {prior.Undo:N0}    ·    Redo {prior.Redo:N0}    ·    {prior.Bytes:N0} retained bytes",15,Fore,true),
            hint,Label("Maximum actions"),CountBox,Label("Maximum edit payload in bytes"),BytesBox,notice,controls);
        body.Spacing=8;
        Content=Surface(Scroll(body),PanelBg,18);
        MaxHeight=720;
        CountBox.TextChanged+=(_,_)=>Review();
        BytesBox.TextChanged+=(_,_)=>Review();
        KeyDown+=(_,eventArgs)=>{if (eventArgs.Key==Key.Escape) Close();};
        Closed+=(_,_)=>{lifetime.Cancel();lifetime.Dispose();};
        Review();
    }

    private async Task Measure()
    {
        if (measuring) return;
        measuring=true;
        var token=lifetime.Token;
        try
        {
            length.Text="Measuring saved scene…";
            int size=await Task.Run(()=>s.Project.MeasureAuthored(stamp,token),token);
            if (!token.IsCancellationRequested)
                length.Text=$"{size:N0} of {Project.MaximumSceneBytes:N0} bytes in the scene file.";
        }
        catch (Exception ex) {if (!token.IsCancellationRequested) length.Text=ex.Message;}
        finally {measuring=false;}
    }

    private SceneHistory Preview()
    {
        if (!uint.TryParse(CountBox.Text,NumberStyles.None,CultureInfo.InvariantCulture,out var actions) || actions==0 ||
            !ulong.TryParse(BytesBox.Text,NumberStyles.None,CultureInfo.InvariantCulture,out var bytes) || bytes==0)
            throw new ArgumentException("Enter positive whole numbers for both limits.");
        return s.Project.PreviewHistory(stamp,actions,bytes);
    }

    private void Review()
    {
        try
        {
            var next=Preview();
            notice.Text=$"Keep {next.Undo:N0} undo and {next.Redo:N0} redo actions. "+
                $"Discard {prior.Undo-next.Undo:N0} undo and {prior.Redo-next.Redo:N0} redo actions.";
            notice.Foreground=next.Undo!=prior.Undo || next.Redo!=prior.Redo ? Warn : Muted;
            Commit.IsEnabled=true;
        }
        catch (Exception ex) {notice.Text=ex.Message;notice.Foreground=Warn;Commit.IsEnabled=false;}
    }

    private async Task Apply()
    {
        try
        {
            var next=Preview();
            bool discard=prior.Undo!=next.Undo || prior.Redo!=next.Redo;
            if (discard && await Ask(this,"Discard older edits?",
                $"Changing limits will permanently discard {prior.Undo-next.Undo:N0} undo and "+
                $"{prior.Redo-next.Redo:N0} redo actions.","Cancel","Discard and apply")!=2) return;
            s.SetHistory(stamp,next.ActionLimit,next.ByteLimit,discard);
            Close();
        }
        catch (Exception ex) {notice.Text=ex.Message;notice.Foreground=Warn;}
    }
}

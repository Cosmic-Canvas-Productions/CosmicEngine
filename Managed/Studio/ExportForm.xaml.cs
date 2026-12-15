using Cosmic.Tools;
using Microsoft.Win32;
using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;

namespace Cosmic.Studio;

internal partial class ExportForm : UserControl, IDisposable
{
    private readonly Shell shell;
    private readonly CancellationTokenSource lifetime=new();
    private readonly Border[] bars;
    private ExportPlan? plan;
    private CancellationTokenSource? run;
    private bool disposed;
    private Task request=Task.CompletedTask;
    internal Task Measuring { get; private set; }=Task.CompletedTask;
    private static readonly Brush warning=new SolidColorBrush(Color.FromRgb(255,172,151));
    internal ExportedGame? Game { get; private set; }
    internal bool Busy=>run!=null;
    internal ExportStep? Step { get; private set; }

    internal ExportForm(Shell owner,GameWorkspace workspace)
    {
        shell=owner;
        InitializeComponent();
        bars=[SceneBar,PlayerBar,ScriptsBar,VerifyBar,PublishBar];
        GameTitle.Text=workspace.Name;
        GameTitle.ToolTip=workspace.Name;
        ParentFolder.Text=workspace.ExportFolder;
        FolderName.Text=$"Windows-{DateTime.Now:yyyyMMdd-HHmmss}";
        var defaults=GameStreaming.Default;
        AssetBudget.Text=defaults.AssetMiB.ToString(System.Globalization.CultureInfo.InvariantCulture);
        UploadBudget.Text=defaults.UploadMiB.ToString(System.Globalization.CultureInfo.InvariantCulture);
        GpuBudget.Text=defaults.GpuMiB.ToString(System.Globalization.CultureInfo.InvariantCulture);
        PreloadBudget.Text=defaults.PreloadMiB.ToString(System.Globalization.CultureInfo.InvariantCulture);
        StreamEnabled.Checked+=(_,_)=>
        {
            Limits.Opacity=1;
            if (plan?.StreamingCosts==null) Measuring=Prepare();
            else DescribeLimits();
        };
        StreamEnabled.Unchecked+=(_,_)=>{ Limits.Opacity=.55; DescribeLimits(); };
        foreach (var box in new[] { AssetBudget,UploadBudget,GpuBudget,PreloadBudget })
            box.TextChanged+=(_,_)=>DescribeLimits();
        Limits.Opacity=.55;
    }

    internal void Connect(Window dialog)
    {
        dialog.ContentRendered+=async (_,_)=>await Prepare();
        Browse.Click+=(_,_)=>
        {
            try
            {
                var folders=new OpenFolderDialog { Title="Choose the folder to create the game in" };
                if (folders.ShowDialog(dialog)==true) ParentFolder.Text=folders.FolderName;
            }
            catch (Exception error) { Detail(error.Message,true); }
        };
        Dismiss.Click+=(_,_)=>dialog.Close();
        dialog.PreviewKeyDown+=(_,key)=>
        {
            if (key.Key!=Key.Escape) return;
            key.Handled=true;
            if (!key.IsRepeat) dialog.Close();
        };
        dialog.Closing+=(_,e)=>
        {
            if (run==null) return;
            e.Cancel=true;
            Cancel();
        };
        Submit.Click+=async (_,_)=>
        {
            if (Game is { } finished)
            {
                try
                {
                    if (!Directory.Exists(finished.Directory)) throw new IOException("The game folder has moved");
                    using var explorer=Process.Start(new ProcessStartInfo(finished.Directory) { UseShellExecute=true });
                }
                catch (Exception error) { Detail(error.Message,true); }
                return;
            }
            if (plan==null) await Prepare();
            else await Write();
        };
    }

    private void Detail(string text,bool issue=false)
    {
        Message.Text=text;
        Message.Foreground=issue ? warning : (Brush)FindResource("Soft");
        Message.ScrollToHome();
    }

    internal async Task Prepare()
    {
        if (run!=null || disposed || Game!=null || !Measuring.IsCompleted) return;
        Submit.IsEnabled=StreamEnabled.IsEnabled=false;
        bool measure=StreamEnabled.IsChecked==true;
        if (measure) StreamHint.Text="Measuring model data across registered levels…";
        try
        {
            plan=await shell.PlanExport(lifetime.Token,measure);
            if (disposed) return;
            var scene=shell.CurrentPath is { } current ? Path.GetFileName(current) : "New scene";
            string source=plan.Modified ? "Applied changes included" : "Current scene";
            SceneTitle.Text=$"{scene}    ·    {source}    ·    {(plan.Animation!=null ? "Character and motion" : plan.Packed ? "Cooked assets" : "Gallery")}";
            SceneTitle.ToolTip=SceneTitle.Text;
            StreamPanel.Visibility=plan.StreamingDefaults==null ? Visibility.Collapsed : Visibility.Visible;
            if (plan.StreamingDefaults==null) StreamEnabled.IsChecked=false;
            Detail(plan.Levels==0 ?
                "Export uses the open scene and saved C# files. It compiles the project and checks the game before creating the final folder." :
                plan.EditLevelId!="0" ?
                    $"The game starts at level 0. Applied edits go to level {plan.EditLevelId}. Other levels and C# files come from disk." :
                    $"Export includes the open scene, saved C# files and {plan.Levels} registered "+
                    (plan.Levels==1 ? "level. " : "levels. ")+"Every scene is checked before publishing.");
            Submit.Content="Export game";
        }
        catch (Exception error)
        {
            if (disposed) return;
            plan=null;
            StreamHint.Text="Review the project and refresh before exporting.";
            Submit.Content="Refresh";
            Detail(error.Message,true);
        }
        finally
        {
            if (!disposed)
            {
                StreamEnabled.IsEnabled=Submit.IsEnabled=true;
                if (plan!=null) DescribeLimits();
            }
        }
    }

    private void Mark(ExportStep step)
    {
        Step=step;
        for (int i=0;i<bars.Length;i++)
            bars[i].Background=(Brush)FindResource(i<=(int)step ? "Mint" : "Rule");
        Detail(step switch
        {
            ExportStep.Scene=>"Writing the scene and its assets…",
            ExportStep.Player=>"Copying the Windows player and license notices…",
            ExportStep.Scripts=>"Compiling the saved C# files…",
            ExportStep.Verify=>"Checking the script bindings, assets and file hashes…",
            ExportStep.Publish=>"Checking for changes before publishing…",
            ExportStep.Waiting=>"Windows has a file open. Rechecking the game before retrying…",
            _=>throw new ArgumentOutOfRangeException(nameof(step))
        });
    }

    internal void Cancel()
    {
        if (run==null || run.IsCancellationRequested) return;
        Detail("Canceling export…");
        Dismiss.IsEnabled=false;
        request=run.CancelAsync();
    }

    private void DescribeLimits()
    {
        if (disposed || Game!=null || run!=null || !StreamEnabled.IsEnabled) return;
        Submit.IsEnabled=true;
        StreamHint.Foreground=(Brush)FindResource("Soft");
        StreamHint.ToolTip=null;
        if (StreamEnabled.IsChecked!=true)
        {
            StreamHint.Text="Preload keeps all levels ready if their assets fit. Set it to 0 to load each level on demand.";
            return;
        }
        if (plan?.StreamingCosts is not { } costs) return;
        string? issue=null;
        try
        {
            var limits=ReadStreaming()!;
            issue=costs.Problem(limits);
            if (issue==null)
            {
                string mode=costs.Preloads(limits) ? "Preload at launch" : "Load on demand";
                StreamHint.Text=$"{mode}    ·    Minimum CPU {costs.MinimumAssetMiB} MiB    ·    Upload {costs.MinimumUploadMiB} MiB"+
                    Environment.NewLine+$"Full preload needs {costs.PreloadAssetMiB} MiB of assets and {costs.PreloadUploadMiB} MiB to upload. Check GPU use in play.";
                string pair=costs.FirstId==costs.SecondId ? $"Level {costs.FirstId}" : $"Levels {costs.FirstId} and {costs.SecondId}";
                StreamHint.ToolTip=$"Peak overlap   {costs.OverlapBytes:N0} bytes   ·   {pair}"+
                    Environment.NewLine+$"Peak upload   {costs.UploadBytes:N0} bytes   ·   Level {costs.UploadId}";
                return;
            }
        }
        catch (InvalidDataException error) { issue=error.Message; }
        Submit.IsEnabled=false;
        StreamHint.Text=issue;
        StreamHint.Foreground=warning;
    }

    private GameStreaming? ReadStreaming()
    {
        if (StreamEnabled.IsChecked!=true || plan?.StreamingDefaults==null) return null;
        static uint Value(TextBox box,bool allowZero=false)
        {
            if (uint.TryParse(box.Text.Trim(),System.Globalization.NumberStyles.None,
                              System.Globalization.CultureInfo.InvariantCulture,out uint mib) &&
                mib<=65536 && (mib>0 || allowZero)) return mib;
            throw new InvalidDataException("Enter whole MiB values from 1 to 65536. Preload can also be zero.");
        }
        return new(Value(AssetBudget),Value(UploadBudget),Value(GpuBudget),Value(PreloadBudget,true));
    }

    internal async Task Write()
    {
        if (run!=null || disposed || Game!=null || plan==null || !Submit.IsEnabled || !Measuring.IsCompleted) return;
        string name=FolderName.Text.Trim();
        if (name.Length==0 || name.EndsWith('.') || name.IndexOfAny(Path.GetInvalidFileNameChars())>=0 ||
            !Path.IsPathFullyQualified(ParentFolder.Text))
        {
            Detail("Enter a new folder name and a full path to its parent folder.",true);
            return;
        }
        GameStreaming? streaming;
        try { streaming=ReadStreaming(); }
        catch (InvalidDataException error) { Detail(error.Message,true); return; }
        if (streaming!=null && plan.StreamingCosts?.Problem(streaming) is { } problem)
        {
            Detail(problem,true);
            return;
        }
        using var operation=CancellationTokenSource.CreateLinkedTokenSource(lifetime.Token);
        run=operation;
        Submit.IsEnabled=Fields.IsEnabled=false;
        Dismiss.Content="Cancel export";
        Mark(ExportStep.Scene);
        try
        {
            var progress=new Progress<ExportStep>(step=>
            {
                if (!disposed && run==operation && !operation.IsCancellationRequested) Mark(step);
            });
            var target=Path.GetFullPath(Path.Combine(ParentFolder.Text,name));
            Game=await shell.ExportGame(plan.Revision,plan.Sources,target,operation.Token,
                ((IProgress<ExportStep>)progress).Report,streaming);
            if (disposed) return;
            Mark(ExportStep.Publish);
            Detail($"Ready to play   ·   {Game.Files} files   ·   {Game.Bytes/1048576d:N1} MiB   ·   {Game.Milliseconds/1000:N1} s"+
                Environment.NewLine+Path.Combine(Game.Directory,"Play.exe"));
            Message.Foreground=(Brush)FindResource("Mint");
            Dismiss.Content="Close";
            Submit.Content="Open folder";
            Submit.IsDefault=false;
        }
        catch (OperationCanceledException) when (operation.IsCancellationRequested)
        {
            if (!disposed) Detail("Export canceled. No game was published.");
        }
        catch (Exception error)
        {
            if (disposed) return;
            // Keep the destination, but obtain fresh tokens before retrying.
            plan=null;
            Submit.Content="Refresh";
            Detail(error.Message,true);
        }
        finally
        {
            await request;
            run=null;
            if (!disposed)
            {
                Submit.IsEnabled=Dismiss.IsEnabled=true;
                if (Game==null)
                {
                    Fields.IsEnabled=true;
                    Dismiss.Content="Close";
                    foreach (var bar in bars) bar.Background=(Brush)FindResource("Rule");
                    Step=null;
                }
            }
        }
    }

    public void Dispose()
    {
        if (disposed) return;
        disposed=true;
        lifetime.Cancel();
        lifetime.Dispose();
    }
}

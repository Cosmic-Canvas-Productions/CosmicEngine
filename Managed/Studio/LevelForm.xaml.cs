using System.ComponentModel;
using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;

namespace Cosmic.Studio;

internal partial class LevelForm : UserControl,IDisposable
{
    private sealed record Display(string Id,string Name,bool Pinned,string Tag,string Hint);
    private readonly Shell owner;
    private Window? dialog;
    private LevelDirectory list;
    private CancellationTokenSource? active;
    private bool creating,updating,disposed;
    internal bool Busy=>active!=null;
    internal Func<MessageBoxResult>? ConfirmSwitch { get; set; }
    private Display? Choice=>Rows.SelectedItem as Display;
    private static Visibility Show(bool value)=>value ? Visibility.Visible : Visibility.Collapsed;

    internal LevelForm(Shell shell)
    {
        InitializeComponent();
        owner=shell;
        Summary.SizeChanged+=(_,_)=>LayoutSummary();
        list=owner.ProjectLevels();
        GameTitle.Text="Game levels";
        Rows.SelectionChanged+=(_,_)=>{ if (!updating) Choose(false); };
        Rows.MouseDoubleClick+=async (_,e)=>
        {
            if (e.OriginalSource is DependencyObject point &&
                ItemsControl.ContainerFromElement(Rows,point) is ListBoxItem && !creating && Primary.IsEnabled)
                await Submit(LevelOperation.Open);
        };
        SourceChoice.SelectionChanged+=(_,_)=>{ if (!updating) DescribeSource(); };
        LevelName.TextChanged+=(_,_)=>{ if (!updating) Buttons(); };
        AddLevel.Click+=(_,_)=>Choose(true);
        ApplyName.Click+=async (_,_)=>await Submit(LevelOperation.Rename);
        Back.Click+=(_,_)=>Choose(false);
        Primary.Click+=async (_,_)=>await Submit(creating ? LevelOperation.Create : LevelOperation.Open);
        SaveActive.Click+=async (_,_)=>await Submit(LevelOperation.Save);
        RefreshList.Click+=(_,_)=>Refresh();
        Dismiss.Click+=(_,_)=>CancelOrClose();
        PreviewKeyDown+=KeyPressed;
        Draw(list.ActiveId);
        Report("Play starts in the open level. Exported games start at ID 0.");
    }

    internal void Connect(Window window)
    {
        dialog=window;
        window.Closing+=Closing;
    }

    private void Closing(object? sender,CancelEventArgs e)
    {
        if (active==null) return;
        e.Cancel=true;
        CancelOrClose();
    }

    private void CancelOrClose()
    {
        if (active==null) { dialog?.Close(); return; }
        active.Cancel();
        Dismiss.IsEnabled=false;
        Report("Canceling the level operation…");
    }

    private async void KeyPressed(object sender,KeyEventArgs e)
    {
        if (e.Key==Key.Escape)
        {
            e.Handled=true;
            if (creating && !Busy) Choose(false);
            else CancelOrClose();
        }
        else if (e.Key==Key.S && Keyboard.Modifiers==ModifierKeys.Control && SaveActive.IsEnabled)
        {
            e.Handled=true;
            if (!e.IsRepeat) await Submit(LevelOperation.Save);
        }
        else if (e.Key==Key.Enter && !Busy && !e.IsRepeat)
        {
            if (LevelName.IsKeyboardFocusWithin && (creating ? Primary : ApplyName).IsEnabled)
            {
                e.Handled=true;
                await Submit(creating ? LevelOperation.Create : LevelOperation.Rename);
            }
            else if (!creating && Rows.IsKeyboardFocusWithin && Primary.IsEnabled)
            {
                e.Handled=true;
                await Submit(LevelOperation.Open);
            }
        }
    }

    private void Report(string message,bool failed=false)
    {
        Notice.Text=message;
        Notice.ToolTip=message;
        Notice.Foreground=failed ? Brushes.LightSalmon : (Brush)FindResource("Soft");
    }

    private void Draw(string? id)
    {
        var document=list.Entries.FirstOrDefault(e=>e.Id==list.ActiveId);
        ActiveCaption.Text=(document==null ? "Unregistered scene" : "Editing   /   "+document.Name)+
            (list.Modified ? "    •    Unsaved edits" : document==null ? "" : "    •    Saved");
        ActiveCaption.ToolTip=ActiveCaption.Text;
        CountLabel.Text=list.Entries.Length==1 ? "1 level" : list.Entries.Length+" levels";
        var data=list.Entries.Select(item=>new Display(item.Id,item.Name,item.Pinned,
            item.Id==list.ActiveId ? list.Modified ? "Open  •" : "Open" : item.Pinned ? "Pinned" : "",
            item.Name+"   ·   ID "+item.Id+(item.Pinned ? "   ·   Pinned to a saved version" : ""))).ToArray();
        updating=true;
        Rows.ItemsSource=data;
        Rows.SelectedItem=data.FirstOrDefault(e=>e.Id==id) ?? data[0];
        Rows.ScrollIntoView(Rows.SelectedItem);
        updating=false;
        Choose(false);
    }

    private void LayoutSummary()
    {
        if (Choice is not { } entry) return;
        // Keep the editable name in reach at the minimum window height.
        // Leave the pinned-file warning and the Start scene description visible.
        bool tight=Summary.ActualHeight<180;
        Details.Visibility=Show(!tight || !creating && (entry.Pinned || entry.Id=="0"));
        Heading.ToolTip=Details.Visibility==Visibility.Visible ? Heading.Text : Details.Text;
    }

    private void DescribeSource()
    {
        if (!creating) return;
        Details.Text=SourceChoice.SelectedIndex==0 ?
            "Copy all applied edits, including unsaved changes. The current scene stays open." :
            "Create a scene with one camera. The project keeps its scripts, input and assets.";
    }

    private void Choose(bool adding)
    {
        if (Busy || Choice is not { } entry) return;
        creating=adding;
        updating=true;
        IdChip.Visibility=Show(!adding);
        LevelId.Text="ID "+entry.Id;
        Heading.Text=adding ? "New level" : entry.Name;
        Heading.ToolTip=Heading.Text;
        NameGroup.Visibility=Show(adding || entry.Id!="0");
        LevelName.Text=adding ? "" : entry.Name;
        ApplyName.Visibility=Show(!adding);
        CodeGroup.Visibility=Show(!adding && list.Entries.Length>1);
        QuickStart.Visibility=Show(!adding && list.Entries.Length==1);
        SourceGroup.Visibility=Show(adding);
        Back.Visibility=Show(adding);
        Primary.Content=adding ? "_Create level" : "_Open level";
        Policy.Visibility=Show(adding && list.Entries.Length==1);
        SourceChoice.SelectedIndex=0;
        PrimaryHint.Text=adding ? "" : entry.Id==list.ActiveId ? "Currently editing" : "Play starts here after opening";
        if (adding) DescribeSource();
        else
        {
            Details.Text=entry.Id=="0" ? "The player starts here. The name and ID stay fixed." :
                entry.Pinned ? "The project pins this level to its saved version. Create a copy to save edits." :
                "Rename this level without changing its ID or the scripts that use it.";
            Example.Text="item.Levels.TryEnter("+entry.Id+");";
        }
        updating=false;
        Buttons();
        LayoutSummary();
        Summary.ScrollToTop();
        if (adding) LevelName.Focus();
    }

    private void Buttons()
    {
        Commands.IsEnabled=RefreshList.IsEnabled=!Busy;
        SaveActive.IsEnabled=!Busy && list.CanSave && list.Modified;
        Dismiss.Content=Busy ? "Cancel" : "_Close";
        Dismiss.IsEnabled=!Busy || !active!.IsCancellationRequested;
        bool full=list.Entries.Length>=LevelLibrary.MaximumLevels+1;
        AddLevel.IsEnabled=!creating && !full;
        AddLevel.ToolTip=full ? "The project already has 128 additional levels." : null;
        string name=LevelName.Text;
        bool valid=!string.IsNullOrWhiteSpace(name) && name==name.Trim() && !name.Any(char.IsControl) &&
            !list.Entries.Any(e=>(creating || e.Id!=Choice?.Id) && name.Equals(e.Name,StringComparison.OrdinalIgnoreCase));
        ApplyName.IsEnabled=!creating && Choice is { Id: not "0" } item && valid && name!=item.Name;
        Primary.IsEnabled=creating ? valid && !full : Choice!=null && Choice.Id!=list.ActiveId;
        if (creating || name!=Choice?.Name)
            LevelName.ToolTip=valid ? null : "Choose a unique name without leading or trailing spaces.";
        else LevelName.ToolTip=null;
        InvalidName.Text=LevelName.ToolTip==null || name.Length==0 ? "" : name.Trim()!=name ||
            name.Any(char.IsControl) ? "Check spacing" : "Name in use";
    }

    private void Refresh()
    {
        if (Busy) return;
        try
        {
            list=owner.ProjectLevels();
            Draw(Choice?.Id);
            Report("Refreshed the current Studio session.");
        }
        catch (Exception issue) { Report(issue.Message,true); }
    }

    private MessageBoxResult Ask()=>ConfirmSwitch?.Invoke() ?? MessageBox.Show(dialog!,
        "Save your edits before switching levels?","Unsaved scene",
        MessageBoxButton.YesNoCancel,MessageBoxImage.Question);

    internal async Task Submit(LevelOperation operation)
    {
        if (Busy || disposed || Choice is not { } entry) return;
        string? source=operation==LevelOperation.Save ? list.ActiveId : entry.Id;
        if (source==null) return;
        var request=new LevelRequest(operation,list.Revision,list.Version,
            uint.Parse(source,NumberStyles.None,CultureInfo.InvariantCulture),LevelName.Text,
            SourceChoice.SelectedIndex==1,list.SavedDigest);
        using var lifetime=new CancellationTokenSource();
        active=lifetime;
        Buttons();
        Report(operation switch
        {
            LevelOperation.Open=>"Opening level…",
            LevelOperation.Save=>"Saving level…",
            LevelOperation.Create=>"Creating level…",
            _=>"Renaming level…"
        });
        LevelReceipt? receipt=null;
        try
        {
            receipt=await owner.ChangeLevel(request,lifetime.Token,Ask);
        }
        catch (OperationCanceledException) { Report("Level operation canceled."); }
        catch (Exception issue) { Report(issue.Message,true); }
        finally
        {
            active=null;
            if (!disposed) Buttons();
        }
        if (disposed || receipt==null) return;
        try
        {
            list=owner.ProjectLevels();
            Draw(operation==LevelOperation.Save ? entry.Id : receipt.Id);
            if (receipt.Warning) Report("Another writer changed a file. Check the Studio console before continuing.",true);
            else
            {
                Report(operation switch
                {
                    LevelOperation.Create=>"Level created. Choose Open level to edit it.",
                    LevelOperation.Rename=>"Level renamed. Its ID is unchanged.",
                    LevelOperation.Save=>"Level saved. The previous version is in the project backup.",
                    _=>"Level opened."
                });
                if (operation==LevelOperation.Open) dialog?.Close();
            }
        }
        catch (Exception issue) { Report("Change applied. Refresh after completing the other operation. "+issue.Message,true); }
    }

    public void Dispose()
    {
        disposed=true;
        active?.Cancel();
        if (dialog!=null) dialog.Closing-=Closing;
    }
}

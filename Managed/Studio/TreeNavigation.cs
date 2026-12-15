using System.Windows;
using System.Windows.Input;
using System.Windows.Threading;

namespace Cosmic.Studio;

public partial class Shell
{
    private void FocusRow()
    {
        if (SceneTree.SelectedItem is not TreeRow item) return;
        SceneTree.ScrollIntoView(item);
        if (SceneTree.ItemContainerGenerator.ContainerFromItem(item) is HierarchyCell cell) cell.Focus();
        else
        {
            SceneTree.Focus();
            // The recycled container might not have arrived yet. Never
            // steal focus if the user moved on before the layout pass.
            Dispatcher.BeginInvoke(DispatcherPriority.Loaded,new Action(()=>
            {
                if (!closed && SceneTree.IsKeyboardFocusWithin && ReferenceEquals(SceneTree.SelectedItem,item) &&
                    SceneTree.ItemContainerGenerator.ContainerFromItem(item) is HierarchyCell ready)
                    ready.Focus();
            }));
        }
    }

    private async void SearchKey(object sender,KeyEventArgs e)
    {
        if (Keyboard.Modifiers!=ModifierKeys.None) return;
        if (e.Key==Key.Escape)
        {
            e.Handled=true;
            Search.Clear();
            FocusRow();
            return;
        }
        if (e.Key is not (Key.Enter or Key.Down)) return;
        e.Handled=true;
        var requested=Filtered;
        try
        {
            await requested;
            if (closed || requested!=Filtered || !Search.IsKeyboardFocusWithin || SceneTree.Items.Count==0) return;
            SceneTree.SelectedIndex=0;
            FocusRow();
        }
        catch (Exception error) { if (!closed) Error(error); }
    }

    internal bool NavigateBranch(Key key)
    {
        if (SceneTree.SelectedItem is not TreeRow row) return false;
        if (key==Key.F2 && !state.Playing && general!=null)
        {
            if (row.Id==inspectorId && general.FocusName()) PropertiesScroll.ScrollToTop();
            else WarnDraft();
            return true;
        }
        if (key is not (Key.Left or Key.Right) || Search.Text.Trim().Length!=0) return false;
        bool branch=index.HasChildren(row.Id);
        if (key==Key.Left && branch && collapsed.Add(row.Id) ||
            key==Key.Right && branch && collapsed.Remove(row.Id)) RebuildTree();
        else if (key==Key.Right)
        {
            if (!branch) return false;
            SceneTree.SelectedIndex=row.Row+1;
        }
        else
        {
            ulong parent=objects[row.Id].Parent;
            if (parent==0) return false;
            SceneTree.SelectedIndex=hierarchy.Find(parent);
        }
        FocusRow();
        return true;
    }
}

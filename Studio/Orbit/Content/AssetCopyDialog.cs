using Cosmic.Tools;

namespace Cosmic.Studio;

internal static class AssetCopyDialog
{
    internal static async Task Run(Session s,Window owner,AssetChange change)
    {
        if (s.Game is not {EditableLibrary:true} game || s.Extensions?.Safe==true || !s.Ready || s.State.Playing)
            throw new InvalidOperationException("Use an editable project in Edit mode.");
        if (s.Dirty || s.Writing || s.Edits.AllPending>0)
            throw new InvalidOperationException("Save your scene and finish pending edits before migrating assets.");
        if (change.Retire!=null)
        {
            var fields=s.Assets.Where(x=>x.Kind==AssetKind.Script).SelectMany(a=>
                s.Project.DescribeScript(a.Id).Where(f=>f.Kind==ScriptFieldKind.Text)
                 .Select(f=>new AssetFieldRule(a.Id,f.Id,f.Asset==AssetKind.Material))).ToArray();
            change=change with {Fields=fields};
        }
        var revision=s.Tools.Status().Revision;
        var path=await Prompt(owner,"Revise assets in a copy","New folder for the saved project",game.Root+" - Revised","Review");
        if (path==null) return;
        s.Tools.CheckReview(game,revision);
        var plan=await s.Activity.Run("Review asset migration",job=>
            AssetCopy.Review(game.Root,path,change,job.Token),s.Token,target:path,exclusive:true,revision:revision);
        if (!await Confirm(owner,plan)) return;
        s.Tools.CheckReview(game,revision);
        var file=await s.Activity.Run("Migrate assets in a copy",job=>
            AssetCopy.Publish(game.Root,path,change,plan.Id,job.Token),s.Token,target:path,exclusive:true,revision:revision);
        s.Report("Open the revised project separately · "+file);
    }

    internal static IEnumerable<string> Lines(AssetCopyPlan plan)
    {
        foreach (var conflict in plan.Conflicts) yield return "Resolve first · "+conflict;
        foreach (var note in plan.Notes) yield return note;
        foreach (var slot in plan.Slots)
        {
            yield return $"Mesh #{slot.Mesh} defaults · {string.Join(", ",slot.Previous)} → {string.Join(", ",slot.Current)}";
            yield return "    Keep slots · "+string.Join(", ",slot.From.Select(i=>i<0 ? "new" : (i+1).ToString()));
        }
        foreach (var r in plan.References)
            yield return $"{r.File} · {r.Name} #{r.Object} · {r.Kind} · {r.Before} → {r.After}";
        foreach (var file in plan.Files) yield return "Revised · "+file;
        foreach (var retained in plan.RetainedAtSource) yield return "Left at source · "+retained;
    }

    private static Task<bool> Confirm(Window owner,AssetCopyPlan plan)
    {
        var box=new Window {Title="Review asset changes",Width=800,Height=560,MinWidth=420,MinHeight=300,
            Background=PanelBg,WindowStartupLocation=WindowStartupLocation.CenterOwner,ShowInTaskbar=false};
        var apply=ActionButton("Create verified copy",()=>box.Close(true));
        apply.IsEnabled=plan.Conflicts.Length==0;
        var list=new ListBox {ItemsSource=Lines(plan).ToArray(),FontSize=13,
            ItemTemplate=new Avalonia.Controls.Templates.FuncDataTemplate<string>((line,_)=>
                new TextBlock {Text=line,TextWrapping=TextWrapping.Wrap,Foreground=Fore})};
        var title=Label($"Saved project · {plan.Slots.Length:N0} meshes · {plan.References.Length:N0} references · "+
            $"{plan.Conflicts.Length:N0} conflicts",15,Fore,true);
        var path=Label(plan.Destination,13,Muted);
        path.TextWrapping=TextWrapping.Wrap;
        var body=new DockPanel {LastChildFill=true};
        var header=Column(title,path);
        var actions=Row(ActionButton("Cancel",box.Close),apply);
        actions.HorizontalAlignment=HorizontalAlignment.Right;
        DockPanel.SetDock(header,Dock.Top);
        DockPanel.SetDock(actions,Dock.Bottom);
        body.Children.Add(header);
        body.Children.Add(actions);
        body.Children.Add(list);
        box.Content=Surface(body,PanelBg,16);
        box.KeyDown+=(_,e)=>{if (e.Key==Key.Escape) box.Close();};
        return box.ShowDialog<bool>(owner);
    }
}

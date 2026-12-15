using Cosmic.Tools;
using System.Windows;
using System.Windows.Controls;

namespace Cosmic.Studio;

public partial class Shell
{
    private void SetTab(int index)
    {
        tab=index;
        Tint(AssetTab,index==0);
        Tint(ScriptTab,index==1);
        Tint(ConsoleTab,index==2);
        Browser.Visibility=index==2 ? Visibility.Collapsed : Visibility.Visible;
        Journal.Visibility=index==2 ? Visibility.Visible : Visibility.Collapsed;
        RefreshAssets.Visibility=index==0 ? Visibility.Visible : Visibility.Collapsed;
        ModelButton.Visibility=index==0 && options.Workspace?.EditableLibrary==true ? Visibility.Visible : Visibility.Collapsed;
        SourceTools.Visibility=index==1 && options.Workspace!=null ? Visibility.Visible : Visibility.Collapsed;
        if (index==2)
        {
            ItemCount.Text=Number(messageCount);
            if (notices.Count>0) Journal.ScrollIntoView(notices[^1]);
            return;
        }
        var rows = new List<ResourceRow>();
        if (index==0)
            foreach (var asset in assets)
            {
                bool mesh=asset.Kind==AssetKind.Mesh;
                if (!mesh && asset.Kind!=AssetKind.Material) continue;
                rows.Add(new(asset.Id,asset.Name,asset.Source,mesh ? "Mesh" : "Material",
                    mesh ? "\uF158" : "\uE790",mesh ? "#95B9ED" : "#EFBA70",mesh ?
                    "Double-click to create an object with this mesh" :
                    "Double-click to assign this material to the selected object's first slot"));
            }
        else
            foreach (var (id,name) in scripts)
                rows.Add(new(id,name.Split('.').Last(),name,"C#","\uE943","#77E4C8",
                    "Double-click to attach this behaviour to the selected object"));
        Browser.ItemsSource=rows;
        ItemCount.Text=Number((ulong)rows.Count);
    }

    private void UseResource()
    {
        if (state.Playing || Browser.SelectedItem is not ResourceRow row) return;
        if (row.Action=="Mesh")
        {
            var mesh=assets.First(a => a.Id==row.Id && a.Kind==AssetKind.Mesh);
            Change(() =>
            {
                var id=Number(mesh.Id);
                var draft=project.HasLibrary ? new Draft(row.Label,ImportedMesh:id) :
                    new Draft(row.Label,Components:new(new Model(id,Enumerable.Repeat(
                        Number(assets.First(a=>a.Kind==AssetKind.Material).Id),(int)mesh.Slots).ToArray()),null,null));
                return tools.CreateBatch(stamp.Revision,[draft]).State;
            },"Added "+row.Label);
        }
        else if (inspected is not { } item) Note("Select","Choose an object in the hierarchy first");
        else if (row.Action=="C#") Attach(item,row.Id,stamp.Revision);
        else if (item.Mesh==null) Note("Select","Choose an object with a mesh");
        else Change(() =>
        {
            var parts=tools.Get(Number(item.Id)).Objects[0].Components;
            if (parts.Mesh==null) throw new InvalidOperationException("The selected mesh changed");
            parts.Mesh.Materials[0]=Number(row.Id);
            return tools.SetComponents(stamp.Revision,Number(item.Id),parts);
        },"Assigned "+row.Label);
    }

    private void Attach(SceneObject item, ulong script, string expected)
    {
        if (item.Scripts.Contains(script)) { Note("Scripts","This behaviour is already attached"); return; }
        Change(() => tools.Scripts(expected,Number(item.Id),item.Scripts.Append(script).Select(Number).ToArray()),
            "Attached "+scripts[script]);
    }
}

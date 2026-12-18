using Cosmic;
using Cosmic.Editor.UI;
using Cosmic.UI;

[Tool("museum.inventory","Collection overview")]
public sealed class InventoryTool : IEditorWindow
{
    public void Draw(IEditorContext context,IView view)
    {
        view.Label("Collection",true);
        view.Label("Choose a material to inspect. The inventory below shares the saved game layout.");
        var picker=new Component(new Element("choose",Kind.AssetPicker,new Layout(),
            new Appearance("Inspect materials…",Fill:0x244858ff,Size:15,Radius:5)));
        view.Component(picker,(_,_)=>context.PickAsset(context.Capture(),AssetKind.Material,
            item=>context.Report("Material "+item.Id+" · "+item.Name)),32);
        var inventory=context.ReadScreen("Inventory");
        view.Component(inventory,(name,action)=>context.Report("Selected "+name+" · Action "+action),380);
    }
}

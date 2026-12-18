using System;
using System.Linq;
using System.Numerics;
using Cosmic;
using Cosmic.Editor.UI;

namespace Workshop;

[Tool("workshop.align","Alignment")]
public sealed class Alignment : IEditorWindow
{
    public void Draw(IEditorContext context,IView view)
    {
        view.Label("Align a selection",true);
        view.Label("Move the selection along each parent’s Y axis. Undo restores the whole selection.");
        view.Button("Raise by 0.25 m",()=>
        {
            var selection=context.Capture();
            if (selection.Objects.Count==0) {context.Report("Select an object first.");return;}
            context.SetTransforms(selection,selection.Objects.Select(item=>
            {
                var local=item.Local;
                local.Translation+=new Vector3(0,.25f,0);
                return new ObjectTransform(item.Id,local);
            }).ToArray());
        });
        view.Button("Choose material for slot 0…",()=>
        {
            var selection=context.Capture();
            if (selection.Objects.Count!=1 || selection.Objects[0].MaterialSlots==0)
            {
                context.Report("Choose one object with a mesh.");
                return;
            }
            context.PickAsset(selection,AssetKind.Material,
                asset=>context.AssignMaterial(selection,selection.Objects[0].Id,0,asset));
        });
        view.Text("note","Review note","",note=>context.Report(note));
    }
}

[Tool("workshop.jewel","Jewel settings")]
public sealed class JewelDetails : ICustomInspector
{
    public ulong Script=>4109;
    public Section Describe(Schema schema)=>new("Jewel · motion",schema.Fields
        .Select(field=>new Property(field.Id,field.Name=="Height" ? "Lift height" : field.Name)).ToArray(),
        "Opening the shutters lifts the jewel.");
}

[Tool("workshop.recenter","Center on parent")]
public sealed class Center : IEditorCommand
{
    public void Execute(IEditorContext context)
    {
        var selection=context.Capture();
        if (selection.Objects.Count>0) context.Position(selection,selection.Objects[^1].Id,Vector3.Zero);
    }
}

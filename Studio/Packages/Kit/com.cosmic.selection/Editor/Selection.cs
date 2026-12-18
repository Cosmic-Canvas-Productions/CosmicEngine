using Cosmic.Editor.UI;
using System.Numerics;

namespace Cosmic.SelectionTools;

[Tool("cosmic.selection.coordinates","Selection coordinates")]
public sealed class Coordinates : IEditorWindow
{
    public void Draw(IEditorContext context,IView view)
    {
        view.Label("Local coordinates",true);
        view.Label("Coordinates are relative to the parent object.");
        view.Button("Read selection",()=>
        {
            var selection=context.Capture();
            context.Report(selection.Objects.Count==0 ? "No objects selected." :
                selection.Objects[^1].Name+"  "+selection.Objects[^1].Position);
        });
        view.Button("Center in parent",()=>
        {
            var selection=context.Capture();
            if (selection.Objects.Count!=1) { context.Report("Select one object.");return; }
            context.Position(selection,selection.Objects[0].Id,Vector3.Zero);
        });
    }
}

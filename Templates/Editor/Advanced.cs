using Avalonia.Controls;
using Avalonia.Media;
using Cosmic.Editor.Avalonia;
using Cosmic.Editor.UI;

namespace Workshop;

[Tool("workshop.readout","Selection readout")]
public sealed class Readout : IAvaloniaPanel
{
    public Control Create(IEditorContext context)
    {
        var result=new TextBlock {FontSize=22,Foreground=Brushes.White};
        void Read()
        {
            var selection=context.Capture();
            result.Text=selection.Objects.Count==0 ? "No selection" :
                selection.Objects[^1].Name+"  ·  "+selection.Objects[^1].Position;
        }
        var update=new Button {Content="Read selection"};
        update.Click+=(_,_)=>Read();
        Read();
        return new StackPanel {Spacing=12,Margin=new(20),Children={result,update}};
    }
}

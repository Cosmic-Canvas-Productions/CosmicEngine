namespace Cosmic.Tools;

internal sealed partial class SceneTools
{
    private static InputStep DescribeInput(GameActions mappings,TickInput sample,int count)
    {
        string[] Names(ButtonInput buttons,bool taps)=>mappings.Buttons
            .Where(a=>taps ? buttons.IsPulsed(a.Id) : buttons.IsHeld(a.Id)).Select(a=>a.Name).ToArray();
        InputDetails? extra=null;
        if (sample.PlayerCount>1 || sample.Gamepad!=default || sample.Pointer!=default ||
            !string.IsNullOrEmpty(sample.Text) || sample.Menu!=0 || sample.Binding.HasValue || !sample.Interactions.IsEmpty)
        {
            var rest=new InputPlayer[sample.PlayerCount-1];
            for (int i=1;i<sample.PlayerCount;i++)
            {
                var p=sample.Player(i);
                rest[i-1]=new(p.Move.X,p.Move.Y,Names(p.Buttons,false),Names(p.Buttons,true),InputPad.From(p.Gamepad));
            }
            var pt=sample.Pointer;
            var pointer=pt==default ? null : new InputPointer(pt.Position.X,pt.Position.Y,pt.Delta.X,pt.Delta.Y,
                pt.Wheel.X,pt.Wheel.Y,pt.Present);
            var menu=Enum.GetValues<MenuCommands>().Where(c=>(sample.Menu&c)!=0).Select(c=>c.ToString()).ToArray();
            extra=new(InputPad.From(sample.Gamepad),pointer,sample.Text,menu,rest,
                sample.Interactions.ToArray().Select(i=>new InputControl(Number(i.Owner),Number(i.Script),i.Element,
                    i.Action,i.Down,i.Pressed,i.Released)).ToArray(),sample.Binding);
        }
        return new(count,sample.Move.X,sample.Move.Y,Names(sample.Buttons,false),Names(sample.Buttons,true),extra);
    }
}

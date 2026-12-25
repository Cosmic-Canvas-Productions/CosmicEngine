using System.Globalization;

namespace Cosmic;

public sealed record InputPad(uint Connection,float LeftX,float LeftY,float RightX,float RightY,float LeftTrigger,float RightTrigger)
{
    internal GamepadSample Sample()=>new(Connection,new(LeftX,LeftY),new(RightX,RightY),LeftTrigger,RightTrigger);
    internal static InputPad? From(GamepadSample pad)=>pad.Connected ? new(pad.Connection,pad.Left.X,pad.Left.Y,
        pad.Right.X,pad.Right.Y,pad.LeftTrigger,pad.RightTrigger) : null;
}
public sealed record InputPointer(float X,float Y,float DeltaX=0,float DeltaY=0,float WheelX=0,float WheelY=0,bool Present=true)
{
    internal PointerSample Sample()=>new(new(X,Y),new(DeltaX,DeltaY),new(WheelX,WheelY),Present);
}
public sealed record InputPlayer(float Horizontal,float Vertical,string[]? Held=null,string[]? Taps=null,InputPad? Gamepad=null);
public sealed record InputControl(string Owner,string Script,string Element,int Action,bool Down,bool Pressed,bool Released);
/// <summary>Optional JSON fields shared by authored Player steps and MCP recording pages.</summary>
public sealed record InputDetails(InputPad? Gamepad=null,InputPointer? Pointer=null,string? Text=null,string[]? Menu=null,
    InputPlayer[]? AdditionalPlayers=null,InputControl[]? Interactions=null,BindingResult? Binding=null)
{
    public TickInput Apply(GameActions map,TickInput input)
    {
        static ulong Id(string value)=>ulong.TryParse(value,NumberStyles.None,CultureInfo.InvariantCulture,out ulong number)
            && value==number.ToString(CultureInfo.InvariantCulture) ? number :
            throw new ArgumentException("Expected a decimal object or script ID");
        if (AdditionalPlayers?.Length>=TickInput.MaximumPlayers ||
            Interactions?.Length>GameUI.CommandLimit || Menu?.Length>12)
            throw new ArgumentException("Expected up to seven additional players, 2048 interactions and twelve menu commands");
        var menu=MenuCommands.None;
        foreach (var name in Menu ?? [])
        {
            if (!Enum.TryParse<MenuCommands>(name,out var value) || !Enum.IsDefined(value) ||
                value==MenuCommands.None || (menu&value)!=0 || value.ToString()!=name)
                throw new ArgumentException("Unknown or duplicate menu command");
            menu|=value;
        }
        input=input with {Gamepad=Gamepad?.Sample() ?? default,Pointer=Pointer?.Sample() ?? default,
            Text=Text,Menu=menu,Binding=Binding};
        if (AdditionalPlayers is {} players)
            input=input.WithPlayers(players.Select(p=>p==null ? throw new ArgumentException("Expected player input") :
                new LocalSample(new(p.Horizontal,p.Vertical),map.Sample(p.Held,p.Taps),p.Gamepad?.Sample() ?? default)).ToArray());
        if (Interactions is {} interactions)
            input=input.WithInteractions(interactions.Select(i=>i==null ? throw new ArgumentException("Expected control input") :
                new UiInteraction(Id(i.Owner),Id(i.Script),i.Element,i.Action,i.Down,i.Pressed,i.Released)).ToArray());
        map.Validate(input);
        return input;
    }
}

using Cosmic.Editor.UI;

namespace Workshop;

// For a project script with [Script(5401)] and [Expose(1, Minimum=0, Maximum=20)].
[Tool("workshop.reach","Interaction distance")]
public sealed class ReachDrawer : IPropertyDrawer
{
    public ulong Script=>5401;
    public string Field=>"1";
    public Presentation Describe(Field field)=>new(Drawer.Slider,"Distance to activate the prop","m")
    {
        Header="Interaction"
    };
}

[Tool("workshop.instructions","Interaction text")]
public sealed class InstructionsDrawer : IPropertyDrawer
{
    public ulong Script=>5401;
    public string Field=>"3";
    public Presentation Describe(Field field)=>new(Drawer.Multiline,"On-screen instructions")
    {
        DisplayWhen=new("2",true)
    };
}

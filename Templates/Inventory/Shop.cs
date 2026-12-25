using Cosmic;
using Cosmic.UI;

[assembly:System.Reflection.AssemblyMetadata("Cosmic.UI.Control.Compass","Compass")]

public static class Compass
{
    public static byte[] Compose()=>new Component(new Element("north",Kind.Panel,new Layout(),new Appearance(),
        new Element("direction",Kind.Label,new Layout{AnchorX=.5f,AnchorY=.5f,Width=340,Height=54,PivotX=.5f},
            new Appearance("NORTH   ⟡   012°",Ink:0x84e7ceff,Size:40){Align=UiAlign.Center}))).Cook("Compass");
}
public sealed partial class Screen_Inventory
{
    partial void ActivateControl(ScriptContext item,GameSurface surface,string element,int action)
    {
        if (action!=1) return;
        if (element=="sun.equip") surface.Bind("sun","Purchased");
        if (element=="moon.equip") surface.Bind("moon","Purchased");
    }
}

using Cosmic;
using static Checks.Program;

namespace Checks;

public enum ToolMode : short { Inactive=0,Auto=7,Manual=9 }
[Flags] public enum ToolFlags : byte { None=0,Mirror=1,Lock=4 }
[Flags] public enum ToolChannels : sbyte { None=0, Primary=1, All=-1 }

public struct GripSettings
{
    [Expose(1,Minimum=0,Maximum=8),FormerField(5)] public float Radius;
    public uint Internal;
}

public struct ToolSettings
{
    [Expose(1)] public ToolMode Mode;
    [Expose(2,Asset=AssetKind.Material)] public AssetReference Paint;
    [Expose(3)] public ToolFlags Flags;
    [Expose(4,Asset=AssetKind.Script)] public AssetReference Controller;
    [ExposeGroup(10)] public GripSettings Grip;
}

[Script(2915)]
public sealed class ConfiguredTool : Behaviour
{
    [ExposeGroup(100)] public ToolSettings Primary=new() { Grip=new() { Internal=17 } };
    [ExposeGroup(200)] public ToolSettings Secondary=new() { Mode=ToolMode.Manual };
    [Expose(300)] public ToolChannels Channels;
    public override void OnStart(ScriptContext item)
    {
        Check(Primary.Mode==ToolMode.Auto && Primary.Paint==new AssetReference(AssetKind.Material,ulong.MaxValue) &&
            Primary.Flags==(ToolFlags.Lock|ToolFlags.Mirror) &&
            Primary.Controller==new AssetReference(AssetKind.Script,2910) && Primary.Grip.Radius==.5f &&
            Primary.Grip.Internal==17 && Secondary.Grip.Radius==4 && Secondary.Mode==ToolMode.Manual,
            "Nested values or typed settings did not bind");
    }
}

internal static partial class GameplayChecks
{
    private static void Settings(string empty,string root)
    {
        using var edit=Open(empty);
        Revision Now()=>edit.State.Revision;
        const ulong script=2915;
        var schema=edit.DescribeScript(script);
        Check(schema.Count==11 && schema[0].Name=="Primary.Mode" && schema[0].Options!.Count==3 &&
            schema[1].Asset==AssetKind.Material && schema[2].Flags && schema[9].Name=="Secondary.Grip.Radius" &&
            edit.DescribeFormerFields(script).Contains(new FormerScriptField(215,ScriptFieldKind.Float,211)),
            "Incomplete script schema");
        edit.CreateBatch(Now(),[new("Configured",Scripts:[script],Fields:[
            ScriptField.Choice(script,101,ToolMode.Auto),ScriptField.Asset(script,102,ulong.MaxValue),
            ScriptField.Choice(script,103,ToolFlags.Lock|ToolFlags.Mirror),ScriptField.Asset(script,104,2910),
            new(script,111,.5f),new(script,211,4f)])]);
        var stamp=Now();
        foreach (var bad in new ScriptField[] { new(script,101,8),new(script,103,2),new(script,102,"-7"),
            ScriptField.Asset(script,104,554433),new(script,211,9f),new(script,300,256) })
        {
            try { edit.SetScriptFields(stamp,1,script,[bad]); throw new Exception("Invalid typed field accepted"); }
            catch (ArgumentException) { Check(stamp==Now(),"Rejected setting changed the scene"); }
        }
        var file=Path.Combine(root,"Typed.json");
        edit.SaveNew(stamp,file);
        using var game=Open(file);
        game.Play(game.State.Revision);
        game.Stop(game.State.Revision);
    }
}

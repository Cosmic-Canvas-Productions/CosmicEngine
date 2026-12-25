using System.Runtime.InteropServices;

namespace Cosmic.Tools;

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct LightProfile(float InnerRadians,float OuterRadians,uint Flags)
{
    internal uint Moving { get=>Flags&1u; init=>Flags=(Flags&~1u)|value; }
    internal bool IsDirectional=>(Flags&2u)!=0;
    internal LightShape Shape=>(LightShape)((Flags>>2)&3u);
    internal int Decay { get=>(int)((Flags>>4)&3u); init=>Flags=(Flags&~48u)|((uint)value<<4); }
    internal bool Shadows { get=>(Flags&64u)==0; init=>Flags=value ? Flags&~64u : Flags|64u; }
    internal bool Enabled { get=>(Flags&128u)==0; init=>Flags=value ? Flags&~128u : Flags|128u; }

    internal LightProfile SelectShape(int index)
    {
        var next=index switch
        {
            1=>Spot, 2=>Directional, 3 or 4 or 5=>new LightProfile(0,0,(uint)(index-2)<<2),
            _=>default
        };
        return next with { Flags=next.Flags|(Flags&~(14u|256u)) };
    }
    internal static LightProfile Directional=>new(0,0,2);
    internal bool IsSpot=>OuterRadians>0 || (Flags&256u)!=0;
    internal static LightProfile Spot=>new(18*(MathF.PI/180),30*(MathF.PI/180),0);
}

// Adding a spotlight and editing its shape use one scene command each.
// Keep the original public LightComponent and existing game assemblies valid.
internal sealed partial class SceneTools
{
    [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]
    [LibraryImport("CosmicNative")]
    private static partial int cosmic_light_profile(RuntimeHandle owner,Revision stamp,ulong id,
        out LightProfile profile);

    [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]
    [LibraryImport("CosmicNative")]
    private static partial int cosmic_set_light_profile(RuntimeHandle owner,Revision stamp,ulong id,
        in LightProfile profile,uint create);

    internal LightProfile LampProfile(string revision,ulong id) => Access(() =>
    {
        var state=Expected(revision);
        return project.WithSceneHandle(handle=>
        {
            Native.Check(cosmic_light_profile(handle,state.Revision,id,out var profile));
            return profile;
        });
    });

    internal Snapshot SetLampProfile(string revision,ulong id,LightProfile profile,bool create=false) =>
        Change(revision,stamp=>project.WithSceneHandle(handle=>
        {
            Native.Check(cosmic_set_light_profile(handle,stamp,id,in profile,create ? 1u : 0u));
            return true;
        }));
}

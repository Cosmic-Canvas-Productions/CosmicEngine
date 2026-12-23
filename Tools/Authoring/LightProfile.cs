using System.Runtime.InteropServices;

namespace Cosmic.Tools;

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct LightProfile(float InnerRadians,float OuterRadians,uint Moving)
{
    internal bool IsSpot=>OuterRadians>0;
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

using System.Numerics;
using System.Runtime.InteropServices;

namespace Cosmic.Tools;

internal enum DisplayCurve : uint { ACES, AgX, Filmic, Neutral }

// Host editing contract only. Keep the scripting assembly independent
// of the renderer and preserve the API fingerprint of existing games.
[StructLayout(LayoutKind.Sequential)]
internal readonly record struct SceneLighting(
    Vector3 SunDirection,Vector3 SunColor,Vector3 SkyTint,
    float SunLux,float SkyLux,float SunRadius,float SkyRotation,float EmissionScale,float Ev100,
    float WhiteBalance,float Tint,float Bloom,float BloomAngle,float Vignette,float Sharpness,DisplayCurve ToneMap);

internal sealed partial class SceneTools
{
    [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]
    [LibraryImport("CosmicNative")]
    private static partial int cosmic_scene_environment(RuntimeHandle owner,Revision stamp,
        out SceneLighting settings,out uint present);

    [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]
    [LibraryImport("CosmicNative")]
    private static unsafe partial int cosmic_set_scene_environment(RuntimeHandle owner,Revision stamp,
        SceneLighting* settings);

    internal unsafe (SceneLighting Settings,bool Saved) Lighting(string revision) => Access(() =>
    {
        if (sizeof(SceneLighting)!=88) throw new InvalidOperationException("Mismatched scene lighting layout");
        var state=Expected(revision);
        return project.WithSceneHandle(handle=>
        {
            Native.Check(cosmic_scene_environment(handle,state.Revision,out var settings,out uint present));
            return (settings,present!=0);
        });
    });

    internal unsafe Snapshot SetLighting(string revision,SceneLighting? value) =>
        Change(revision,stamp=>project.WithSceneHandle(handle=>
        {
            var packed=value.GetValueOrDefault();
            Native.Check(cosmic_set_scene_environment(handle,stamp,value.HasValue ? &packed : null));
            return true;
        }));
}

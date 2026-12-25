using System.Numerics;
using System.Runtime.InteropServices;

namespace Cosmic.Tools;

internal enum DisplayCurve : uint { ACES, AgX, Filmic, Neutral }
internal enum SkyModel : uint { Panorama, Atmosphere, ImageBased }
internal enum MeterMode : uint { Manual, Automatic }

// Host editing contract only. Keep the scripting assembly independent
// of the renderer and preserve the API fingerprint of existing games.
[StructLayout(LayoutKind.Sequential)]
internal readonly record struct SceneLighting(
    Vector3 SunDirection,Vector3 SunColor,Vector3 SkyTint,
    float SunLux,float SkyLux,float SunRadius,float SkyRotation,float EmissionScale,float Ev100,
    float WhiteBalance,float Tint,float Bloom,float BloomAngle,float Vignette,float Sharpness,DisplayCurve ToneMap,
    SkyModel SkyModel,float SourceLux,float Aerosol,float Ozone,float CloudCoverage,float CloudBase,float CloudDepth,
    float CloudDensity,float WindX,float WindZ,float FogDensity,float FogBase,float FogFalloff,float FogRadius,
    float FogAnisotropy,Vector3 FogColor,Vector3 FogCenter,float Wetness,float Pooling,MeterMode Metering,
    float Compensation,float MinEV,float MaxEV,float SpeedUp,float SpeedDown,float LocalExposure,
    float FocusDistance,float ApertureRadius,float Shutter,
    float ShadowDistance=0,ulong Panorama=0,ulong FramePass=0,
    float IndirectDistance=0,float CloudShadowDistance=0,float RayDistance=0,
    uint TextureMiB=0,uint TextureUploadKiB=0,uint ResidentTextureSide=0);

internal sealed partial class SceneTools
{
    [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]
    [LibraryImport("CosmicNative")]
    private static partial int cosmic_scene_environment_v2(RuntimeHandle owner,Revision stamp,
        out SceneLighting settings,out uint present,uint bytes);

    [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]
    [LibraryImport("CosmicNative")]
    private static unsafe partial int cosmic_set_scene_environment_v2(RuntimeHandle owner,Revision stamp,
        SceneLighting* settings,uint bytes);

    internal unsafe (SceneLighting Settings,bool Saved) Lighting(string revision) => Access(() =>
    {
        var state=Expected(revision);
        return project.WithSceneHandle(handle=>
        {
            Native.Check(cosmic_scene_environment_v2(handle,state.Revision,out var settings,out uint present,
                (uint)sizeof(SceneLighting)));
            return (settings,present!=0);
        });
    });

    internal unsafe Snapshot SetLighting(string revision,SceneLighting? value) =>
        Change(revision,stamp=>project.WithSceneHandle(handle=>
        {
            var packed=value.GetValueOrDefault();
            Native.Check(cosmic_set_scene_environment_v2(handle,stamp,value.HasValue ? &packed : null,
                (uint)sizeof(SceneLighting)));
            return true;
        }));
}

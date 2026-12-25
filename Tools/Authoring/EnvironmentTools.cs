using System.ComponentModel;
using System.Numerics;
using System.Text.Json.Serialization;
using ModelContextProtocol;
using ModelContextProtocol.Server;

namespace Cosmic.Tools;

// The environment ABI stores packed vectors and integer enums. Keep its
// representation independent of the JSON tools and allow sparse edits.
[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record EnvironmentEdit(
    float[]? SunDirection=null, float[]? SunColor=null, float[]? SkyTint=null, float? SunLux=null,
    float? SkyLux=null, float? SunRadius=null, float? SkyRotation=null, float? EmissionScale=null,
    float? Ev100=null, float? WhiteBalance=null, float? Tint=null, float? Bloom=null,
    float? BloomAngle=null, float? Vignette=null, float? Sharpness=null, string? ToneMap=null,
    string? SkyModel=null, float? SourceLux=null, float? Aerosol=null, float? Ozone=null,
    float? CloudCoverage=null, float? CloudBase=null, float? CloudDepth=null, float? CloudDensity=null,
    float? WindX=null, float? WindZ=null, float? FogDensity=null, float? FogBase=null,
    float? FogFalloff=null, float? FogRadius=null, float? FogAnisotropy=null, float[]? FogColor=null,
    float[]? FogCenter=null, float? Wetness=null, float? Pooling=null, string? Metering=null,
    float? Compensation=null, float? MinEV=null, float? MaxEV=null, float? SpeedUp=null,
    float? SpeedDown=null, float? LocalExposure=null, float? FocusDistance=null,
    float? ApertureRadius=null, float? Shutter=null, string? Panorama=null, string? FramePass=null,
    float? ShadowDistance=null, float? IndirectDistance=null,float? CloudShadowDistance=null,float? RayDistance=null,
    uint? TextureMiB=null,uint? TextureUploadKiB=null,uint? ResidentTextureSide=null)
{
    private static ulong Asset(string? value,ulong original)=>value==null ? original :
        ulong.TryParse(value,System.Globalization.NumberStyles.None,System.Globalization.CultureInfo.InvariantCulture,
            out var parsed) ? parsed : throw new McpException("Use a decimal asset ID.");
    private static float[] Values(Vector3 v)=>[v.X,v.Y,v.Z];
    private static Vector3 Vector(float[]? value,Vector3 original)=>value switch
    {
        null=>original,
        [var x,var y,var z] when float.IsFinite(x) && float.IsFinite(y) && float.IsFinite(z)=>new(x,y,z),
        _=>throw new McpException("Supply three finite numbers for an environment vector.")
    };
    private static T Option<T>(string? value,T original) where T:struct,Enum=>value==null ? original :
        Enum.TryParse<T>(value,true,out var parsed) && Enum.IsDefined(parsed) ? parsed :
        throw new McpException("Choose one of "+string.Join(", ",Enum.GetNames<T>())+".");

    internal static EnvironmentEdit From(SceneLighting s)=>new(
        SunDirection: Values(s.SunDirection), SunColor: Values(s.SunColor), SkyTint: Values(s.SkyTint),
        SunLux: s.SunLux, SkyLux: s.SkyLux, SunRadius: s.SunRadius, SkyRotation: s.SkyRotation,
        EmissionScale: s.EmissionScale, Ev100: s.Ev100, WhiteBalance: s.WhiteBalance, Tint: s.Tint,
        Bloom: s.Bloom, BloomAngle: s.BloomAngle, Vignette: s.Vignette, Sharpness: s.Sharpness,
        ToneMap: s.ToneMap.ToString(), SkyModel: s.SkyModel.ToString(), SourceLux: s.SourceLux,
        Aerosol: s.Aerosol, Ozone: s.Ozone, CloudCoverage: s.CloudCoverage, CloudBase: s.CloudBase,
        CloudDepth: s.CloudDepth, CloudDensity: s.CloudDensity, WindX: s.WindX, WindZ: s.WindZ,
        FogDensity: s.FogDensity, FogBase: s.FogBase, FogFalloff: s.FogFalloff, FogRadius: s.FogRadius,
        FogAnisotropy: s.FogAnisotropy, FogColor: Values(s.FogColor), FogCenter: Values(s.FogCenter),
        Wetness: s.Wetness, Pooling: s.Pooling, Metering: s.Metering.ToString(), Compensation: s.Compensation,
        MinEV: s.MinEV, MaxEV: s.MaxEV, SpeedUp: s.SpeedUp, SpeedDown: s.SpeedDown,
        LocalExposure: s.LocalExposure, FocusDistance: s.FocusDistance, ApertureRadius: s.ApertureRadius,
        Shutter: s.Shutter, Panorama:s.Panorama.ToString(System.Globalization.CultureInfo.InvariantCulture),
        FramePass:s.FramePass.ToString(System.Globalization.CultureInfo.InvariantCulture),
        ShadowDistance:s.ShadowDistance,IndirectDistance:s.IndirectDistance,CloudShadowDistance:s.CloudShadowDistance,
        RayDistance:s.RayDistance,TextureMiB:s.TextureMiB,TextureUploadKiB:s.TextureUploadKiB,ResidentTextureSide:s.ResidentTextureSide);

    internal SceneLighting Apply(SceneLighting s)
    {
        if (this==new EnvironmentEdit()) throw new McpException("Supply at least one environment value.");
        var sky=Option(SkyModel,s.SkyModel);
        bool crossed=(sky==Cosmic.Tools.SkyModel.ImageBased)!=(s.SkyModel==Cosmic.Tools.SkyModel.ImageBased);
        if (crossed && sky==Cosmic.Tools.SkyModel.ImageBased && Panorama==null)
            throw new McpException("Choose the embedded source light ID in Panorama.");
        return s with
        {
            SunDirection=Vector(SunDirection,s.SunDirection), SunColor=Vector(SunColor,s.SunColor),
            SkyTint=Vector(SkyTint,s.SkyTint), SunLux=SunLux ?? s.SunLux, SkyLux=SkyLux ?? s.SkyLux,
            SunRadius=SunRadius ?? s.SunRadius, SkyRotation=SkyRotation ?? s.SkyRotation,
            EmissionScale=EmissionScale ?? s.EmissionScale, Ev100=Ev100 ?? s.Ev100,
            WhiteBalance=WhiteBalance ?? s.WhiteBalance, Tint=Tint ?? s.Tint, Bloom=Bloom ?? s.Bloom,
            BloomAngle=BloomAngle ?? s.BloomAngle, Vignette=Vignette ?? s.Vignette,
            Sharpness=Sharpness ?? s.Sharpness, ToneMap=Option(ToneMap,s.ToneMap),
            SkyModel=sky, SourceLux=SourceLux ?? s.SourceLux,
            Aerosol=Aerosol ?? s.Aerosol, Ozone=Ozone ?? s.Ozone, CloudCoverage=CloudCoverage ?? s.CloudCoverage,
            CloudBase=CloudBase ?? s.CloudBase, CloudDepth=CloudDepth ?? s.CloudDepth,
            CloudDensity=CloudDensity ?? s.CloudDensity, WindX=WindX ?? s.WindX, WindZ=WindZ ?? s.WindZ,
            FogDensity=FogDensity ?? s.FogDensity, FogBase=FogBase ?? s.FogBase,
            FogFalloff=FogFalloff ?? s.FogFalloff, FogRadius=FogRadius ?? s.FogRadius,
            FogAnisotropy=FogAnisotropy ?? s.FogAnisotropy, FogColor=Vector(FogColor,s.FogColor),
            FogCenter=Vector(FogCenter,s.FogCenter), Wetness=Wetness ?? s.Wetness, Pooling=Pooling ?? s.Pooling,
            Metering=Option(Metering,s.Metering), Compensation=Compensation ?? s.Compensation,
            MinEV=MinEV ?? s.MinEV, MaxEV=MaxEV ?? s.MaxEV, SpeedUp=SpeedUp ?? s.SpeedUp,
            SpeedDown=SpeedDown ?? s.SpeedDown, LocalExposure=LocalExposure ?? s.LocalExposure,
            FocusDistance=FocusDistance ?? s.FocusDistance, ApertureRadius=ApertureRadius ?? s.ApertureRadius,
            Shutter=Shutter ?? s.Shutter,Panorama=Asset(Panorama,crossed ? 0 : s.Panorama),FramePass=Asset(FramePass,s.FramePass),
            ShadowDistance=ShadowDistance ?? s.ShadowDistance,IndirectDistance=IndirectDistance ?? s.IndirectDistance,
            CloudShadowDistance=CloudShadowDistance ?? s.CloudShadowDistance,RayDistance=RayDistance ?? s.RayDistance,
            TextureMiB=TextureMiB ?? s.TextureMiB,TextureUploadKiB=TextureUploadKiB ?? s.TextureUploadKiB,
            ResidentTextureSide=ResidentTextureSide ?? s.ResidentTextureSide
        };
    }
}

internal sealed record EnvironmentState(string Revision,bool Saved,EnvironmentEdit Settings);

internal sealed partial class SceneTools
{
    [McpServerTool(Name="scene_environment",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Inspect authored lighting, sky, fog, exposure and lens settings for the current edit revision. Saved is false when using defaults. Colors and directions contain three numbers.")]
    public EnvironmentState ReadEnvironment(string revision)
    {
        var current=Lighting(revision);
        return new(revision,current.Saved,EnvironmentEdit.From(current.Settings));
    }

    [McpServerTool(Name="scene_set_environment",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Change the supplied scene_environment fields in one undo step. Omitted values remain unchanged. ToneMap accepts ACES, AgX, Filmic or Neutral. SkyModel accepts Panorama, Atmosphere or ImageBased. Use Panorama for the image light ID when selecting ImageBased. IDs reset when switching between external and embedded lighting. Metering accepts Manual or Automatic. Pass reset=true alone to restore defaults.")]
    public Snapshot EditEnvironment(string revision,EnvironmentEdit? values=null,bool reset=false)
    {
        if (reset==(values!=null)) throw new McpException("Supply environment values or reset=true.");
        return SetLighting(revision,values?.Apply(Lighting(revision).Settings));
    }

    [McpServerTool(Name="scene_set_light_profile",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Edit the shape and mobility of one lamp without changing its color, range or radius. Supply half angles in radians and moving. Two zero angles select a point light. Set directional=true with zero angles for a parallel source along local -Z in lux. Use create=true only to add a lamp to an object with no light. Read the resulting profile with scene_get.")]
    public Snapshot EditLightProfile(string revision,string id,float innerRadians,float outerRadians,bool moving,bool create=false,
                                     bool directional=false)=>
        SetLampProfile(revision,Id(id),new(innerRadians,outerRadians,(moving ? 1u : 0u)|(directional ? 2u : 0u)),create);
}

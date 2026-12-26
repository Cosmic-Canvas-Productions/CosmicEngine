using System.Numerics;
using System.Runtime.InteropServices;
using System.Text.Json.Nodes;
using System.Text.Json.Serialization;

namespace Cosmic.Studio;

// The graph operates on unscaled texels. Keep the artist's multipliers
// outside the textures so replacement maps inherit the material settings.
internal readonly record struct SourceFactor(float X,float Y,float Z,float W)
{
    internal Vector4 Vector=>new(X,Y,Z,W);
    internal bool Valid=>X is >=0 and <=1 && Y is >=0 and <=1 && Z is >=0 and <=1 && W is >=0 and <=1;
    internal bool ValidColor=>X is >=0 and <=65504 && Y is >=0 and <=65504 && Z is >=0 and <=65504 &&
        W is >=0 and <=1;
    internal JsonArray Json()=>new(X,Y,Z,W);
}
internal sealed record SourceTexture(string Map,uint Sampler);
internal sealed record ScalarTexture(string Map,uint Sampler,uint Channel,bool Invert,float Scale);
internal sealed record ScalarChannels(ScalarTexture? Roughness,ScalarTexture? Metallic,ScalarTexture? Opacity,
    ScalarTexture? Height,ScalarTexture? Shininess,float? RoughnessFactor=null,float? MetallicFactor=null)
{
    internal ScalarTexture? this[int index]=>index switch
    {
        0=>Roughness,1=>Metallic,2=>Opacity,3=>Height,4=>Shininess,
        _=>throw new ArgumentOutOfRangeException(nameof(index))
    };
}
internal sealed record SourceFilm(float Coat,float Roughness,float NormalScale,float Transmission,float Ior,
    SourceTexture? StrengthMap,SourceTexture? RoughnessMap,SourceTexture? NormalMap,SourceTexture? TransmissionMap)
{
    internal bool HasCoat=>Coat!=0 || Roughness!=0 || StrengthMap!=null || RoughnessMap!=null || NormalMap!=null;
    internal bool Transmits=>Transmission!=0 || TransmissionMap!=null;
}
internal sealed record SourceMaterial(SourceFactor Color,SourceFactor Finish,float NormalScale,float Visibility,
    uint ConstantInputs,string? Emission,string? Occlusion,SourceFilm Film,ScalarChannels Scalars,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] SourceOptics? Optics=null,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] SourceAdjustments? Adjustments=null,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] SourceMappings? Mappings=null,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] SourceExpressions? Expressions=null)
{
    internal static readonly string[] ScalarKeys=["roughnessTexture","metallicTexture","opacityTexture","heightTexture","shininessTexture"];
    // White times a color/finish multiplier, or a flat tangent-space normal,
    // makes an absent image editable. Omit the placeholder on publication.
    internal static readonly GraphMap White=new(GraphMap.Encode([255,255,255,255],1),source:true);
    internal static readonly GraphMap Flat=new(GraphMap.Encode([128,127,255,255],1),source:true);
    internal IEnumerable<string> ExtraMaps()
    {
        if (Emission!=null) yield return Emission;
        if (Occlusion!=null) yield return Occlusion;
        if (Film.StrengthMap!=null) yield return Film.StrengthMap.Map;
        if (Film.RoughnessMap!=null) yield return Film.RoughnessMap.Map;
        if (Film.NormalMap!=null) yield return Film.NormalMap.Map;
        if (Film.TransmissionMap!=null) yield return Film.TransmissionMap.Map;
        for (int i=0;i<ScalarKeys.Length;i++) if (Scalars[i] is {} value) yield return value.Map;
        if (Optics!=null)
            for (int i=0;i<OpticalMaps.Count;i++) if (Optics.Maps[i] is {} texture) yield return texture.Map;
        if (Expressions?.Steps is {} steps)
            foreach (var step in steps) if (step.Image is {} image) yield return image.Map;
    }
    internal void Validate(SurfaceProfile profile,bool paired,SurfaceChannels source)
    {
        static bool Invalid(SourceTexture? input,bool scalar=false,bool complement=false)=>
            input!=null && !SurfaceChannels.Sampler(input.Sampler,14,scalar,complement);
        if (Optics!=null && (paired || profile.IsUnlit))
            throw new InvalidDataException("A physical material requires a lit metallic-roughness surface.");
        Optics?.Validate();
        Adjustments?.Validate(source.Blend!=0);
        Mappings?.Validate();
        if (!Color.ValidColor || !Finish.Valid || !paired && (Finish.Z!=1 || Finish.W!=1) ||
            NormalScale is not (>=-1024 and <=1024) || Visibility is not (>=0 and <=1) || ConstantInputs>=8 ||
            (Emission!=null || Occlusion!=null)!=(source.Lighting!=0) ||
            (Occlusion==null && SurfaceChannels.Channel(source.OcclusionSampler)!=0) ||
            Film==null || Film.Coat is not (>=0 and <=1) || Film.Roughness is not (>=0 and <=1) ||
            Film.NormalScale is not (>=-1024 and <=1024) || Film.Transmission is not (>=0 and <=1) ||
            !(Film.Ior>=0 && float.IsFinite(Film.Ior)) || Film.NormalScale!=1 && Film.NormalMap==null ||
            Invalid(Film.StrengthMap,true) || Invalid(Film.RoughnessMap,true,true) ||
            Invalid(Film.NormalMap) || Invalid(Film.TransmissionMap,true) ||
            Scalars==null || Scalars.Roughness!=null && Scalars.Shininess!=null ||
            Scalars.RoughnessFactor is {} rough && (rough is not (>=0 and <=1) || profile.IsUnlit ||
                Scalars.Roughness!=null || Scalars.Shininess!=null) ||
            Scalars.MetallicFactor is {} metal && (metal is not (>=0 and <=1) || profile.IsUnlit || Scalars.Metallic!=null) ||
            ExtraMaps().Any(key=>key is not {Length:64} || !key.All(char.IsAsciiHexDigitUpper)))
            throw new InvalidDataException("Invalid source material factors, channels or image references.");
        Expressions?.Validate(this,profile.IsUnlit);
        for (int i=0;i<ScalarKeys.Length;i++)
            if (Scalars[i] is {} map && (!SurfaceChannels.Sampler(map.Sampler,
                    allowComplement:!map.Invert && (i==0 || i==2)) || map.Channel>4 ||
                map.Scale is not (>=-65504 and <=65504) || i!=3 && map.Scale<0 || profile.IsUnlit && i!=2))
                throw new InvalidDataException("Invalid scalar channel, scale or sampler.");
        if (profile.IsUnlit && (Film.HasCoat || Film.Transmits || Film.Ior!=1.5f))
            throw new InvalidDataException("An unlit surface cannot retain clearcoat, transmission or refraction.");
    }

    // Only direct, unit-repeat sampling in the original color space may
    // bypass a bake. Unrelated edits and instance overrides are independent.
    internal static (int Color,int Finish,int Normal) Direct(SurfaceGraph graph,int instance)
    {
        var output=graph.Nodes.Single(n=>n.Op==SurfaceOp.Output).Inputs;
        int Image(int id,bool linear)=>id>0 && graph.Current(id,instance) is {Op:SurfaceOp.Texture,Value:1} node &&
            node.Linear==linear ? id : 0;
        int Channel(int id,int channel)=>id>0 && graph.Current(id,instance) is {Op:SurfaceOp.Channel} node &&
            node.Value==channel ? node.Inputs[0] : 0;
        bool paired=graph.SpecularGlossiness;
        int main=paired ? output[2] : Channel(output[2],2);
        int gloss=Channel(output[1],paired ? 3 : 1);
        return (Image(output[0],false),main==gloss ? Image(main,!paired) : 0,Image(output[3],true));
    }

    internal void Author(JsonObject material,JsonObject pbr,bool paired,Func<string,string,uint,JsonObject> image,
        Action<string,bool> declare,uint occlusionSampler=0)
    {
        float peak=Math.Max(1f,Math.Max(Color.X,Math.Max(Color.Y,Color.Z)));
        var color=new JsonArray(Color.X/peak,Color.Y/peak,Color.Z/peak,Color.W);
        if (paired)
        {
            pbr["diffuseFactor"]=color;
            pbr["specularFactor"]=new JsonArray(Finish.X,Finish.Y,Finish.Z);
            pbr["glossinessFactor"]=Finish.W;
        }
        else
        {
            pbr["baseColorFactor"]=color;
            pbr["roughnessFactor"]=Finish.X;
            pbr["metallicFactor"]=Finish.Y;
        }
        if (material["normalTexture"] is {} normal) normal["scale"]=NormalScale;
        if (material["occlusionTexture"] is {} visibility) visibility["strength"]=Visibility;
        void Extension(string name,JsonObject value,bool required=false)
        {
            declare(name,required);
            material["extensions"]??=new JsonObject();
            material["extensions"]![name]=value;
        }
        if (Film.HasCoat)
        {
            var coat=new JsonObject{["clearcoatFactor"]=Film.Coat,["clearcoatRoughnessFactor"]=Film.Roughness};
            if (Film.StrengthMap is {} a) coat["clearcoatTexture"]=image("Coat",a.Map,a.Sampler);
            if (Film.RoughnessMap is {} b) coat["clearcoatRoughnessTexture"]=image("CoatRoughness",b.Map,b.Sampler);
            if (Film.NormalMap is {} c)
            {
                var texture=image("CoatNormal",c.Map,c.Sampler);
                texture["scale"]=Film.NormalScale;
                coat["clearcoatNormalTexture"]=texture;
            }
            Extension("KHR_materials_clearcoat",coat);
        }
        // A volume still needs its transmission model when the artist
        // temporarily sets the factor to zero on a textureless material.
        if (Film.Transmits || Optics?.Has(OpticalLayer.Volume)==true && !Optics.Has(OpticalLayer.DiffuseTransmission))
        {
            var transmission=new JsonObject{["transmissionFactor"]=Film.Transmission};
            if (Film.TransmissionMap is {} d) transmission["transmissionTexture"]=image("Transmission",d.Map,d.Sampler);
            Extension("KHR_materials_transmission",transmission);
        }
        if (Film.Ior!=1.5f) Extension("KHR_materials_ior",new JsonObject{["ior"]=Film.Ior});
        var scalars=new JsonObject();
        if (peak>1) scalars["linearColorFactor"]=new JsonArray(Color.X,Color.Y,Color.Z);
        Adjustments?.Author(scalars);
        Expressions?.Author(scalars,image);
        var channels=new JsonObject();
        void Channel(string key,SourceTexture? texture)
        {
            if (texture==null) return;
            uint channel=SurfaceChannels.Channel(texture.Sampler);
            var input=new JsonObject();
            if (channel!=0) input["channel"]="rgbal"[(int)channel-1].ToString();
            if ((texture.Sampler&SurfaceChannels.Complement)!=0) input["complement"]=true;
            if (input.Count!=0) channels[key]=input;
        }
        if (Occlusion!=null) Channel("occlusionTexture",new(Occlusion,occlusionSampler));
        Channel("clearcoatTexture",Film.StrengthMap);
        Channel("clearcoatRoughnessTexture",Film.RoughnessMap);
        Channel("transmissionTexture",Film.TransmissionMap);
        if (Optics!=null)
        {
            if (Optics.Has(OpticalLayer.AbsoluteSpecular)) scalars["absoluteSpecular"]=true;
            for (int i=0;i<OpticalMaps.Count;i++) Channel(SourceOptics.Inputs[i].Key,Optics.Maps[i]);
        }
        if (channels.Count!=0) scalars["channels"]=channels;
        if (Scalars.RoughnessFactor is {} roughness) scalars["roughnessFactor"]=roughness;
        if (Scalars.MetallicFactor is {} metallic) scalars["metallicFactor"]=metallic;
        for (int i=0;i<ScalarKeys.Length;i++) if (Scalars[i] is {} binding)
        {
            var texture=image(ScalarKeys[i],binding.Map,binding.Sampler);
            texture["channel"]="rgbal"[checked((int)binding.Channel)].ToString();
            texture["invert"]=binding.Invert;
            texture["scale"]=binding.Scale;
            if ((binding.Sampler&SurfaceChannels.Complement)!=0) texture["complement"]=true;
            scalars[ScalarKeys[i]]=texture;
        }
        if (scalars.Count>0) Extension("COSMIC_material_maps",scalars,true);
        Optics?.Author(image,Extension);
    }
}

internal sealed record SourceInputs(SourceMaterial Properties,GraphMap Color,GraphMap Finish,GraphMap Normal,
    Dictionary<string,GraphMap> Maps,SurfaceChannels Channels,SurfaceProfile Profile,float Cutoff,bool Paired,bool FrontOnly)
    : IDisposable
{
    public void Dispose()
    {
        foreach (var map in Maps.Values) map.Dispose();
    }
}

internal static unsafe partial class Host
{
    // Layout shared with CosmicMaterialPrograms. Encoded byte counts are
    // queried under a held view and checked again by the copy operation.
    [StructLayout(LayoutKind.Sequential)]
    private struct MaterialSource
    {
        internal uint Flags;
        internal fixed uint Lengths[14];
        internal SourceFactor Color,Finish;
        internal float NormalScale,Visibility,Coat,CoatRoughness,CoatNormalScale,Transmission,Ior;
        internal uint CoatSampler,CoatRoughnessSampler,CoatNormalSampler,TransmissionSampler;
        internal fixed uint Channel[5],Invert[5],Sampler[5];
        internal fixed float Scale[5];
        internal fixed uint Owners[14];
        internal OpticalLayer Mask;
        // V1 arrays stay at their published lengths. The V2 material
        // appends the new map, factor and affine after the phase field.
        private const int V1Optics=10,V1Maps=14+V1Optics;
        internal fixed uint OpticalLengths[V1Optics],OpticalOwners[V1Optics],OpticalSamplers[V1Optics];
        internal SourceFactor Specular,Absorption,Sheen,Iridescence,Diffuse,Surface;
        internal fixed float Bias[V1Maps],Gain[V1Maps];
        internal float Halo;
        internal uint TransformCount;
        internal fixed uint Coordinates[V1Maps];
        internal fixed float Offsets[2*V1Maps],Scales[2*V1Maps],Rotations[V1Maps];
        internal uint StepCount,RotationChannel;
        internal float RotationBias,RotationGain,RotationScale;
        internal SourceRefraction Refraction;
        internal float ScatterAnisotropy,Retroreflection;
        internal uint RetroLength,RetroOwner,RetroSampler;
        internal float RetroBias,RetroGain;
        internal SourceTransform LastTransform;

        internal uint Length(uint i)=>i<14 ? Lengths[i] : i<V1Maps ? OpticalLengths[i-14] : RetroLength;
        internal uint Owner(uint i)=>i<14 ? Owners[i] : i<V1Maps ? OpticalOwners[i-14] : RetroOwner;
        internal uint OpticalSampler(int i)=>i<V1Optics ? OpticalSamplers[i] : RetroSampler;
        internal SourceAdjustment Adjustment(int i)=>i<V1Maps ?
            new(i,Bias[i],Gain[i]) : new(i,RetroBias,RetroGain);
        internal SourceTransform Transform(int i)=>i<V1Maps ?
            new(Coordinates[i],Offsets[2*i],Offsets[2*i+1],Scales[2*i],Scales[2*i+1],Rotations[i]) : LastTransform;

    }
    [LibraryImport(Library)]
    private static partial int cosmic_studio_material_source(nint view,ulong id,MaterialSource* source,uint size);
    [LibraryImport(Library)]
    private static partial int cosmic_studio_material_image_v2(nint view,ulong id,uint map,byte* encoded,uint bytes);
    [LibraryImport(Library)]
    private static partial int cosmic_studio_material_extent_v4(byte* encoded,uint bytes,out uint width,
        out uint height,out uint format,out uint componentBits,out uint redGreen,out uint floating);
    internal static (int Width,int Height,string Suffix,bool HighPrecision,bool RedGreen,bool Floating)
        NativeExtent(ReadOnlySpan<byte> image)
    {
        fixed (byte* encoded=image)
        {
            Native.Check(cosmic_studio_material_extent_v4(encoded,(uint)image.Length,out var w,out var h,out var codec,
                out var bits,out var redGreen,out var floating));
            return (checked((int)w),checked((int)h),codec switch
            {
                1=>".png",2=>".jpg",3=>".webp",4=>".ktx2",5=>".dds",
                _=>throw new InvalidDataException("Unknown material texture encoding.")
            },bits>=16,redGreen!=0,floating!=0);
        }
    }

    [LibraryImport(Library)]
    private static partial int cosmic_studio_material_input(byte* encoded,uint bytes,uint sampler,uint flags,
        uint side,byte* rgba,uint count);
    [LibraryImport(Library)]
    private static partial int cosmic_studio_material_input16_v2(byte* encoded,uint bytes,uint sampler,uint flags,
        uint side,ushort* rgba,uint components,SourceAffine* affine);
    [LibraryImport(Library)]
    private static partial int cosmic_studio_material_input_float(byte* encoded,uint bytes,uint sampler,uint flags,
        uint side,float* rgba,uint components,SourceAffine* affine);
    internal static float[] MaterialInputFloat(ReadOnlySpan<byte> image,int side,uint sampler,bool linear,bool coverage,
        SourceAffine? affine=null,bool normal=false)
    {
        if (side is <1 or >GraphMap.MaximumSide) throw new ArgumentOutOfRangeException(nameof(side));
        var target=new float[side*side*4];
        uint flags=(linear ? 0u : 1u)|(coverage ? 2u : 0u)|(normal ? 4u : 0u);
        var transform=affine.GetValueOrDefault();
        fixed (byte* encoded=image)
        fixed (float* rgba=target)
            Native.Check(cosmic_studio_material_input_float(encoded,(uint)image.Length,sampler,flags,(uint)side,rgba,
                (uint)target.Length,affine.HasValue ? &transform : null));
        return target;
    }
    internal static ushort[] MaterialInput16(ReadOnlySpan<byte> image,int side,uint sampler,bool linear,bool coverage,
        SourceAffine? affine=null,bool normal=false)
    {
        if (side is <1 or >GraphMap.MaximumSide) throw new ArgumentOutOfRangeException(nameof(side));
        var target=new ushort[side*side*4];
        uint flags=(linear ? 0u : 1u)|(coverage ? 2u : 0u)|(normal ? 4u : 0u);
        var transform=affine.GetValueOrDefault();
        fixed (byte* encoded=image)
        fixed (ushort* rgba=target)
            Native.Check(cosmic_studio_material_input16_v2(encoded,(uint)image.Length,sampler,flags,(uint)side,rgba,
                (uint)target.Length,affine.HasValue ? &transform : null));
        return target;
    }
    internal static byte[] MaterialInput(ReadOnlySpan<byte> image,int side,uint sampler,bool linear,bool coverage,bool normal=false)
    {
        if (side is <0 or >GraphMap.MaximumSide) throw new ArgumentOutOfRangeException(nameof(side));
        var target=new byte[side*side*4];
        uint flags=(linear ? 0u : 1u)|(coverage ? 2u : 0u)|(normal ? 4u : 0u);
        fixed (byte* encoded=image,rgba=target)
            Native.Check(cosmic_studio_material_input(encoded,(uint)image.Length,sampler,flags,(uint)side,rgba,(uint)target.Length));
        return target;
    }
    internal static SourceInputs? ReadSource(Session session,ulong id,CancellationToken cancel)=>
        ReadSource(session,id,cancel,out _);
    internal static SourceInputs? ReadSource(Session session,ulong id,CancellationToken cancel,out bool frontOnly,
        long available=long.MaxValue)=>ReadSource(session.Project,id,cancel,out frontOnly,available,session.Activity.Budget);
    internal static SourceInputs? ReadSource(Project project,ulong id,CancellationToken cancel,out bool frontOnly,
        long available=long.MaxValue,DiskBudget? space=null)
    {
        nint view=Hold(project);
        try
        {
            MaterialSource metadata;
            Native.Check(cosmic_studio_material_source(view,id,&metadata,(uint)sizeof(MaterialSource)));
            frontOnly=(metadata.Flags&8)!=0;
            if ((metadata.Flags&1)==0) return null;
            SurfaceChannels channels;
            Native.Check(cosmic_studio_material_channels(view,id,&channels,(uint)sizeof(SurfaceChannels),null,0));
            float cutoff;
            SurfaceProfile profile;
            Native.Check(cosmic_studio_read_surface_v2(view,id,null,null,0,&cutoff,&profile,(uint)sizeof(SurfaceProfile)));
            uint paired;
            Native.Check(cosmic_studio_material_reflectance(view,id,&paired,null,0));
            var images=new GraphMap?[14+OpticalMaps.Count];
            using var inputs=new GraphInputs(available,space);
            uint constants=0;
            for (int i=0;i<images.Length;i++)
            {
                cancel.ThrowIfCancellationRequested();
                uint bytes=metadata.Length((uint)i);
                uint owner=metadata.Owner((uint)i);
                if (i>=14 && (bytes==0 ? metadata.OpticalSampler(i-14)!=0 :
                    (metadata.Mask&SourceOptics.Input(i-14,metadata.Mask).Layer)==0))
                    throw new InvalidDataException("A physical input is missing its source map or owning layer.");
                if (owner!=(uint)i)
                {
                    if (bytes==0 || owner>=(uint)i || metadata.Owner(owner)!=owner ||
                        metadata.Length(owner)!=bytes || images[owner]==null)
                        throw new InvalidDataException("Invalid shared material image binding.");
                    // Copy an immutable source once, even if each use has
                    // a different UV set, sampler or transfer function.
                    images[i]=images[owner];
                    continue;
                }
                if (bytes==0)
                {
                    if (i>=3) continue;
                    constants|=1u<<i;
                    images[i]=inputs.Add(i==2 ? SourceMaterial.Flat : SourceMaterial.White);
                }
                else
                {
                    uint slot=(uint)i;
                    images[i]=inputs.Capture(bytes,true,target=>
                    {
                        fixed (byte* encoded=target)
                            Native.Check(cosmic_studio_material_image_v2(view,id,slot,encoded,bytes));
                    },cancel);
                }
            }
            SourceTexture? Texture(int i,uint sampler)=>images[i] is {} map ? new(map.Digest,sampler) : null;
            var film=new SourceFilm(metadata.Coat,metadata.CoatRoughness,metadata.CoatNormalScale,
                metadata.Transmission,metadata.Ior,Texture(5,metadata.CoatSampler),Texture(6,metadata.CoatRoughnessSampler),
                Texture(7,metadata.CoatNormalSampler),Texture(8,metadata.TransmissionSampler));
            var scalars=new ScalarTexture?[5];
            for (int i=0;i<scalars.Length;i++) if (images[i+9] is {} map)
                scalars[i]=new(map.Digest,metadata.Sampler[i],metadata.Channel[i],metadata.Invert[i]!=0,metadata.Scale[i]);
            SourceOptics? optics=null;
            if (metadata.Mask!=0)
            {
                var physical=new SourceTexture?[OpticalMaps.Count];
                for (int i=0;i<physical.Length;i++) physical[i]=Texture(i+14,metadata.OpticalSampler(i));
                optics=new(metadata.Mask,metadata.Specular,metadata.Absorption,metadata.Sheen,metadata.Iridescence,
                    metadata.Diffuse,metadata.Surface,new(physical[0],physical[1],physical[2],physical[3],physical[4],
                        physical[5],physical[6],physical[7],physical[8],physical[9],physical[10]),
                    metadata.ScatterAnisotropy,metadata.Retroreflection);
            }
            var changes=new List<SourceAdjustment>();
            for (int i=0;i<SourceAdjustments.Count;i++)
            {
                var adjustment=metadata.Adjustment(i);
                if (adjustment.Bias==0 && adjustment.Gain==1) continue;
                if (metadata.Length((uint)i)==0) throw new InvalidDataException("An adjusted material input has no image.");
                changes.Add(adjustment);
            }
            SourceAdjustments? settings=changes.Count==0 && metadata.Halo==1 ? null : new([..changes],metadata.Halo);
            SourceMappings? mappings=null;
            if (metadata.TransformCount>0)
            {
                if (metadata.TransformCount>SourceMappings.Count)
                    throw new InvalidDataException("Invalid imported material mapping count.");
                var transforms=new SourceTransform[metadata.TransformCount];
                for (int i=0;i<transforms.Length;i++)
                    transforms[i]=metadata.Transform(i);
                mappings=new(transforms);
            }
            var expressions=ReadExpressions(view,id,metadata,inputs,images,cancel);
            var data=new SourceMaterial(metadata.Color,metadata.Finish,metadata.NormalScale,metadata.Visibility,
                constants,images[3]?.Digest,images[4]?.Digest,film,
                new(scalars[0],scalars[1],scalars[2],scalars[3],scalars[4],
                    (metadata.Flags&2)!=0 ? metadata.Scale[0] : null,(metadata.Flags&4)!=0 ? metadata.Scale[1] : null),
                optics,settings,mappings,expressions);
            data.Validate(profile,paired!=0,channels);
            cancel.ThrowIfCancellationRequested();
            return new(data,images[0]!,images[1]!,images[2]!,inputs.Take(),channels,profile,cutoff,paired!=0,frontOnly);
        }
        finally {cosmic_view_release(view);}
    }
}

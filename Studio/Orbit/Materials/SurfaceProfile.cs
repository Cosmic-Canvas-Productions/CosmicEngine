using System.Runtime.InteropServices;
using System.Text.Json.Nodes;
using System.Text.Json.Serialization;

namespace Cosmic.Studio;

[JsonConverter(typeof(JsonStringEnumConverter<SurfaceModel>))]
internal enum SurfaceModel : uint { Solid,Glass,Textile,Foliage,Emitter,Unlit,UnlitFront }

// Exact counterpart of CosmicSurfaceProfile. A null instance profile
// inherits the graph base. A null base uses the original solid surface.
[StructLayout(LayoutKind.Sequential)]
internal readonly record struct SurfaceProfile(SurfaceModel Model,float Weight,float Ior,float OpticalDepth)
{
    internal static readonly SurfaceProfile Default=new(SurfaceModel.Solid,1,1.52f,0);
    internal bool IsUnlit=>Model is SurfaceModel.Unlit or SurfaceModel.UnlitFront;
    internal static SurfaceProfile New(SurfaceModel model)=>Default with
    {
        Model=model,
        Weight=model switch {SurfaceModel.Textile=>.18f,SurfaceModel.Foliage=>.7f,SurfaceModel.Emitter=>1000,_=>1}
    };
    internal void Validate(float cutoff)
    {
        if (Model==SurfaceModel.Glass)
        {
            if (cutoff!=0) throw new InvalidDataException("Set the base alpha cutoff to zero before choosing glass.");
            if (Weight!=1 || Ior is not (>=1 and <=3) || OpticalDepth is not (>=0 and <=10000))
                throw new InvalidDataException("Glass requires an IOR of 1–3 and optical depth of 0–10,000.");
        }
        else if (Model==SurfaceModel.Emitter)
        {
            if (cutoff!=0) throw new InvalidDataException("Set the base alpha cutoff to zero before choosing an emitter.");
            if (Weight is not (>=0 and <=100000) || Ior!=Default.Ior || OpticalDepth!=0)
                throw new InvalidDataException("White luminance must be between 0 and 100,000 cd/m².");
        }
        else if (IsUnlit)
        {
            if (this!=New(Model)) throw new InvalidDataException("Unlit surfaces have no lighting parameters.");
        }
        else if (!Enum.IsDefined(Model) || Weight is not (>=0 and <=1) || Ior!=Default.Ior || OpticalDepth!=0)
            throw new InvalidDataException("Choose a surface model and a value between zero and one.");
    }
    internal string Summary=>Model switch
    {
        SurfaceModel.Unlit=>"Unlit   ·   Both sides",
        SurfaceModel.UnlitFront=>"Unlit   ·   Front faces",
        SurfaceModel.Emitter=>$"Emitter   ·   White {Weight:G6} cd/m²",
        SurfaceModel.Glass=>$"Glass   ·   IOR {Ior:G4}   ·   Optical depth {OpticalDepth:G4}",
        SurfaceModel.Textile=>$"Textile   ·   Transmission {Weight:P0}",
        SurfaceModel.Foliage=>$"Foliage   ·   Thickness map × {Weight:G4}",
        _=>$"Solid   ·   Wettable {Weight:P0}"
    };
    internal JsonObject ToRecipe()=>Model switch
    {
        SurfaceModel.Unlit=>new(){["model"]="unlit"},
        SurfaceModel.UnlitFront=>new(){["model"]="unlit",["doubleSided"]=false},
        SurfaceModel.Emitter=>new(){["model"]="emitter",["nits"]=Weight},
        SurfaceModel.Glass=>new(){["model"]="glass",["ior"]=Ior,["opticalDepth"]=OpticalDepth},
        SurfaceModel.Textile=>new(){["model"]="textile",["transmission"]=Weight},
        SurfaceModel.Foliage=>new(){["model"]="foliage",["thickness"]=Weight},
        SurfaceModel.Solid=>new(){["model"]="solid",["wettable"]=Weight},
        _=>throw new InvalidDataException("Unknown surface model.")
    };
    internal bool Matches(JsonNode? value)
    {
        if (value==null) return this==Default;
        if (value is not JsonObject fields) return false;
        var expected=ToRecipe();
        if (fields.Count!=expected.Count) return false;
        foreach (var pair in expected)
        {
            if (fields[pair.Key] is not {} actual) return false;
            if (pair.Key=="model" ? actual.GetValue<string>()!=pair.Value!.GetValue<string>() :
                pair.Key=="doubleSided" ? actual.GetValue<bool>()!=pair.Value!.GetValue<bool>() :
                actual.GetValue<float>()!=pair.Value!.GetValue<float>()) return false;
        }
        return true;
    }
}

using System.Numerics;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Cosmic;

public enum MeshMotionKind { Wind, Cloth }

/// <summary>Use a world plane (unit normal and offset) or sphere (center and positive radius).</summary>
public sealed record FabricContact
{
    public Vector3? Normal { get; init; }
    public float? Offset { get; init; }
    public Vector3? Center { get; init; }
    public float? Radius { get; init; }
    public float Friction { get; init; }=.38f;
    public static FabricContact Plane(Vector3 normal,float offset) => new() {Normal=normal,Offset=offset};
    public static FabricContact Sphere(Vector3 center,float radius) => new() {Center=center,Radius=radius};
}

/// <summary>Per-instance motion on an imported rigid mesh. World vectors use metres and seconds.</summary>
public sealed record MeshMotion
{
    public required MeshMotionKind Kind { get; init; }
    /// <summary>Signed local direction from attached to free. Use -Y for a hanging sheet.</summary>
    public Vector3 Axis { get; init; }=Vector3.UnitY;
    /// <summary>Fraction of the projected span to pin. Use -1 to rely on Pins alone.</summary>
    public float Anchored { get; init; }
    /// <summary>Additional fixed vertices in ascending order in the imported mesh.</summary>
    public uint[] Pins { get; init; }=[];
    public Vector3 Wind { get; init; }
    public bool SceneWind { get; init; }
    public bool Weld { get; init; }=true;
    public float Gust { get; init; }
    public float Frequency { get; init; }=.4f;
    public float Wavelength { get; init; }=8f;
    public float Flexibility { get; init; }=.03f;
    public float Exponent { get; init; }=2f;
    public Vector3 Gravity { get; init; }=new(0,-9.81f,0);
    public float MassPerArea { get; init; }=.32f;
    public float Stretch { get; init; }=3200f;
    public float Bending { get; init; }=.006f;
    public float Damping { get; init; }=.62f;
    public float Pressure { get; init; }=1.05f;
    public float SkinFriction { get; init; }=.035f;
    public FabricContact[] Contacts { get; init; }=[];

    private sealed class VectorCodec : JsonConverter<Vector3>
    {
        public override Vector3 Read(ref Utf8JsonReader reader,Type type,JsonSerializerOptions options)
        {
            if (reader.TokenType!=JsonTokenType.StartArray || !reader.Read()) throw new JsonException();
            var x=reader.GetSingle();
            if (!reader.Read()) throw new JsonException();
            var y=reader.GetSingle();
            if (!reader.Read()) throw new JsonException();
            var z=reader.GetSingle();
            if (!reader.Read() || reader.TokenType!=JsonTokenType.EndArray) throw new JsonException();
            return new(x,y,z);
        }

        public override void Write(Utf8JsonWriter writer,Vector3 value,JsonSerializerOptions options)
        {
            writer.WriteStartArray();
            writer.WriteNumberValue(value.X);
            writer.WriteNumberValue(value.Y);
            writer.WriteNumberValue(value.Z);
            writer.WriteEndArray();
        }
    }

    internal static readonly JsonSerializerOptions Format=new()
    {
        PropertyNamingPolicy=JsonNamingPolicy.CamelCase,DefaultIgnoreCondition=JsonIgnoreCondition.WhenWritingNull,
        Converters={new VectorCodec(),new JsonStringEnumConverter<MeshMotionKind>(JsonNamingPolicy.CamelCase,false)},
        AllowDuplicateProperties=false,RespectNullableAnnotations=true,UnmappedMemberHandling=JsonUnmappedMemberHandling.Disallow
    };
}

internal static unsafe partial class Native
{
    [LibraryImport(Library)]
    internal static partial int cosmic_read_mesh_motion(RuntimeHandle owner,Revision stamp,ulong id,
                                                        byte* json,uint capacity,out uint bytes);
    [LibraryImport(Library)]
    internal static partial int cosmic_set_mesh_motion(RuntimeHandle owner,Revision stamp,ulong id,
                                                       byte* json,uint bytes);
}

public sealed unsafe partial class Project
{
    public MeshMotion? ReadMeshMotion(Revision expected,ulong id)
    {
        lock (gate)
        {
            Native.Check(Native.cosmic_read_mesh_motion(owner,expected,id,null,0,out uint count));
            if (count==0) return null;
            if (count>1<<20) throw new InvalidDataException("Invalid mesh motion size");
            var buffer=new byte[count];
            fixed (byte* bytes=buffer)
            {
                Native.Check(Native.cosmic_read_mesh_motion(owner,expected,id,bytes,count,out uint actual));
                if (actual!=count) throw new InvalidDataException("Changed mesh motion size");
            }
            return JsonSerializer.Deserialize<MeshMotion>(buffer,MeshMotion.Format) ?? throw new JsonException();
        }
    }

    /// <summary>Set or remove motion on this placement in a single undoable edit.</summary>
    public void SetMeshMotion(Revision expected,ulong id,MeshMotion? motion)
    {
        if (motion!=null && (motion.Pins==null || motion.Contacts==null ||
            motion.Pins.Length>65536 || motion.Contacts.Length>256 || motion.Contacts.Any(c=>c==null)))
            throw new ArgumentException("Invalid mesh pin or contact list",nameof(motion));
        byte[] buffer=motion==null ? [] : JsonSerializer.SerializeToUtf8Bytes(motion,MeshMotion.Format);
        lock (gate)
        fixed (byte* bytes=buffer) Native.Check(Native.cosmic_set_mesh_motion(owner,expected,id,bytes,(uint)buffer.Length));
    }
}

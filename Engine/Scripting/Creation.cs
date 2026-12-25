using System.Buffers;
using System.Numerics;
using System.Text;

namespace Cosmic;

// Parent is a persistent object ID. ParentIndex is a zero-based reference to
// another item in the same group, including an item later in the input.
// ImportedMesh resolves default materials during the native transaction.
// Specify Mesh instead for explicit material overrides.
public sealed record NewObject(string Name, ulong Parent = 0, int? ParentIndex = null,
                               Matrix4x4? Local = null, MeshComponent? Mesh = null,
                               CameraComponent? Camera = null, LightComponent? Light = null,
                               ulong[]? Scripts = null, ulong? ImportedMesh = null, ScriptField[]? Fields = null)
{
    /// <summary>Optional spotlight and mobility data for Light. New lights default to stationary points.</summary>
    public LightSettings? LightProfile { get; init; }
    private readonly StoredParticles? particles;
    internal bool HasParticles => particles!=null;
    /// <summary>Optional local GPU emitter saved in the same creation transaction.</summary>
    public ParticleState? Particles
    {
        get => particles?.State;
        init => particles = value is { } state ? new(state) : null;
    }
    private readonly StoredBody? body;
    internal bool HasBody => body!=null;
    public BodyDefinition? Body
    {
        get => body?.Value;
        init => body = value is { } definition ? new(definition) : null;
    }
}

public sealed unsafe partial class Project
{
    private static readonly UTF8Encoding StrictUtf8 = new(false, true);

    // Synchronous command storage. A stack owner avoids a heap wrapper
    // on every batch and clears borrowed pointers even on a failed call.
    private readonly ref struct CommandBuffer<T> where T : unmanaged
    {
        private readonly T[]? storage;
        public Span<T> Data { get; }
        public CommandBuffer(int length)
        {
            storage = length == 0 ? null : ArrayPool<T>.Shared.Rent(length);
            Data = storage.AsSpan(0, length);
        }
        public void Dispose()
        {
            if (storage == null) return;
            Data.Clear();
            ArrayPool<T>.Shared.Return(storage);
        }
    }

    private static int NameBytes(string name)
    {
        ArgumentNullException.ThrowIfNull(name);
        if (name.Length > 1024 || name.Contains('\0'))
            throw new ArgumentException("Invalid object name", nameof(name));
        int length = StrictUtf8.GetByteCount(name);
        if (length > 1024) throw new ArgumentException("Object name exceeds 1024 UTF-8 bytes", nameof(name));
        return length;
    }

    internal static Native.Components PackComponents(MeshComponent? mesh, ulong* ids, CameraComponent? camera,
                                                     LightComponent? light) => new()
    {
        Mesh = mesh?.Asset ?? 0, Materials = ids, MaterialCount = (uint)(mesh?.Materials?.Length ?? 0),
        Flags = (mesh == null ? 0u : 4u) | (camera == null ? 0u : 1u) | (light == null ? 0u : 2u),
        Fov = camera?.VerticalFovRadians ?? 0,
        Red = light?.Intensity.X ?? 0, Green = light?.Intensity.Y ?? 0, Blue = light?.Intensity.Z ?? 0,
        Range = light?.Range ?? 0, Radius = light?.Radius ?? 0
    };

    // Return the first ID. IDs are consecutive, in input order. The entire
    // batch is one command, with the same revision, undo and catalog checks
    // as individual creation. Callers must keep inputs stable for this call.
    public ulong CreateBatch(Revision expected, ReadOnlySpan<NewObject> objects)
    {
        lock (gate) return CreateBatchLocked(expected,objects);
    }

    internal void RestoreMesh(Revision expected,ulong id,MeshComponent mesh,ReadOnlySpan<byte> placementData)
    {
        if (placementData.IsEmpty || placementData.Length>Prefab.MaxBytes)
            throw new ArgumentException("Expected original mesh placement data");
        lock (gate)
        fixed (ulong* ids=mesh.Materials)
        fixed (byte* extras=placementData)
        {
            var parts=PackComponents(mesh,ids,null,null);
            Native.Check(Native.cosmic_restore_mesh(owner,expected,id,in parts,extras,(uint)placementData.Length));
        }
    }

    internal bool MatchesLightDetails(Revision expected,ulong id,ReadOnlySpan<byte> placementData)
    {
        lock (gate)
        fixed (byte* extras=placementData)
        {
            Native.Check(Native.cosmic_matches_light_details(owner,expected,id,extras,(uint)placementData.Length,out var matches));
            return matches!=0;
        }
    }

    internal void RestoreLight(Revision expected,ulong id,LightComponent light,LightSettings settings,
                               ReadOnlySpan<byte> placementData)
    {
        if (placementData.Length>Prefab.MaxBytes) throw new ArgumentException("Oversized light placement data");
        lock (gate)
        fixed (byte* extras=placementData)
        {
            var parts=PackComponents(null,null,null,light);
            var profile=Native.LampProfile.Pack(settings);
            Native.Check(Native.cosmic_restore_light(owner,expected,id,in parts,in profile,extras,(uint)placementData.Length));
        }
    }

    // Only the editor's document-bound recovery path can supply historical
    // identities. Normal creation always allocates new IDs.
    internal void RestoreObjects(Revision expected, ReadOnlySpan<ulong> ids, ReadOnlySpan<NewObject> objects,
                                 ReadOnlySpan<byte> placementData=default)
    {
        if (ids.IsEmpty || ids.Length != objects.Length) throw new ArgumentException("Expected one ID per object");
        if (placementData.Length>Prefab.MaxBytes) throw new ArgumentException("Oversized placement data");
        lock (gate) CreateBatchLocked(expected,objects,ids,placementData);
    }

    private ulong CreateBatchLocked(Revision expected, ReadOnlySpan<NewObject> objects,
                                    ReadOnlySpan<ulong> restored=default, ReadOnlySpan<byte> placementData=default)
    {
        if (objects.IsEmpty || objects.Length > (restored.IsEmpty ? 1024 : 262144))
            throw new ArgumentOutOfRangeException(nameof(objects));
        int nameBytes = 0, references = 0, fieldCount = 0, bodyCount = 0, particleCount = 0;
        bool profiled=false, cameras=false;
        foreach (var item in objects)
        {
            ArgumentNullException.ThrowIfNull(item);
            if (item.Camera is {} camera)
            {
                Native.Cameras.Require(camera.Settings);
                cameras|=Native.Cameras.Available && camera.Settings!=new CameraSettings();
            }
            if (item.LightProfile.HasValue)
            {
                if (item.Light==null) throw new ArgumentException("A light profile requires a lamp",nameof(objects));
                profiled=true;
            }
            if (item.ParentIndex is int index && (item.Parent != 0 || (uint)index >= (uint)objects.Length))
                throw new ArgumentException("Invalid batch parent", nameof(objects));
            if (item.Mesh != null && item.Mesh.Materials is not { Length: >= 1 and <= 65536 })
                throw new ArgumentException("Invalid material list", nameof(objects));
            if (item.ImportedMesh is ulong asset && (asset == 0 || item.Mesh != null))
                throw new ArgumentException("Supply either an imported mesh ID or explicit mesh components", nameof(objects));
            if (item.Scripts is { Length: > 64 }) throw new ArgumentException("Too many scripts", nameof(objects));
            nameBytes += NameBytes(item.Name);
            if (item.HasBody) ++bodyCount;
            if (item.HasParticles && ++particleCount>ParticleEmitter.MaxEmitters)
                throw new ArgumentException("Too many particle emitters",nameof(objects));
            if (item.Fields is { Length: > 0 } values)
            {
                if (values.Length > 256) throw new ArgumentException("Too many object fields", nameof(objects));
                fieldCount += values.Length;
                nameBytes += FieldBytes(values, restored.IsEmpty);
            }
            references += (item.Mesh?.Materials.Length ?? 0) + (item.Scripts?.Length ?? 0);
            if ((long)references * sizeof(ulong) + nameBytes + fieldCount * sizeof(Native.Field) +
                    bodyCount * sizeof(Native.RigidBody) + particleCount * sizeof(Native.ParticlePacket) > 64 * 1024 * 1024)
                throw new ArgumentException("Creation exceeds undo memory budget", nameof(objects));
        }

        if (particleCount!=0) Native.Particles.Require();
        // Sparse particle storage stays bounded even on a large prefab restore.
        // Bound all writes and pin once for the synchronous native call.
        using var rows = new CommandBuffer<Native.Creation>(objects.Length);
        using var names = new CommandBuffer<byte>(nameBytes);
        using var ids = new CommandBuffer<ulong>(references);
        using var settings = new CommandBuffer<Native.Field>(fieldCount);
        using var bodies = new CommandBuffer<Native.RigidBody>(bodyCount);
        using var particleRows = new CommandBuffer<uint>(particleCount);
        using var particles = new CommandBuffer<Native.ParticlePacket>(particleCount);
        using var bodyPins = new Native.BodyPins();
        using var profiles = new CommandBuffer<Native.LampProfile>(profiled ? objects.Length : 0);
        using var projections = new CommandBuffer<CameraSettings>(cameras ? objects.Length : 0);
        var definitions = bodies.Data;
        var records = settings.Data;
        var data = rows.Data;
        var text = names.Data;
        var assets = ids.Data;
        fixed (Native.Creation* first = data)
        fixed (byte* nameBase = text)
        fixed (ulong* refBase = assets)
        fixed (Native.Field* fieldBase = records)
        fixed (Native.RigidBody* bodyBase = definitions)
        fixed (Native.LampProfile* profileBase = profiles.Data)
        fixed (CameraSettings* lenses = projections.Data)
        fixed (uint* particleIndex = particleRows.Data)
        fixed (Native.ParticlePacket* particleBase = particles.Data)
        {
            int offset = 0, cursor = 0, fieldOffset = 0, bodyOffset = 0, particleOffset = 0;
            for (int i = 0; i < objects.Length; ++i)
            {
                var item = objects[i];
                int length = StrictUtf8.GetBytes(item.Name, text[offset..]);
                var materials = (item.Mesh?.Materials).AsSpan();
                var scripts = item.Scripts.AsSpan();
                var fields = item.Fields.AsSpan();
                materials.CopyTo(assets[cursor..]);
                int start = cursor;
                cursor += materials.Length;
                scripts.CopyTo(assets[cursor..]);
                var parts = PackComponents(item.Mesh, refBase + start, item.Camera, item.Light);
                if (profiled) profileBase[i]=Native.LampProfile.Pack(item.LightProfile.GetValueOrDefault());
                if (cameras) lenses[i]=item.Camera?.Settings ?? default;
                if (item.ImportedMesh is ulong asset)
                {
                    parts.Mesh = asset;
                    parts.Materials = null;
                    parts.Flags |= 8;
                }
                data[i] = new Native.Creation
                {
                    Parent = item.Parent, ParentIndex = item.ParentIndex is int index ? checked((uint)index) : uint.MaxValue,
                    Name = nameBase + offset, NameBytes = (uint)length, Local = item.Local ?? Matrix4x4.Identity,
                    Parts = parts,
                    Scripts = refBase + cursor, ScriptCount = (uint)scripts.Length,
                    Fields = fieldBase + fieldOffset, FieldCount = (uint)fields.Length
                };
                if (item.HasParticles && item.Particles is { } state)
                {
                    if (particleOffset>=particleCount) throw new ArgumentException("Changed particle batch",nameof(objects));
                    particleRows.Data[particleOffset]=(uint)i;
                    particles.Data[particleOffset++]=new(state);
                }
                if (item.HasBody && item.Body is { } definition)
                {
                    definitions[bodyOffset] = Native.RigidBody.Pack(in definition,bodyPins);
                    data[i].Body = bodyBase + bodyOffset++;
                }
                cursor += scripts.Length;
                offset += length;
                if (!fields.IsEmpty)
                {
                    PackFields(fields, records[fieldOffset..], text, nameBase, ref offset);
                    fieldOffset += fields.Length;
                }
            }
            if (particleOffset!=particleCount) throw new ArgumentException("Changed particle batch",nameof(objects));
            if (!placementData.IsEmpty)
            {
                fixed (ulong* historical=restored)
                fixed (byte* extras=placementData)
                    Native.Check(Native.cosmic_write_objects_v3(owner,expected,first,(uint)data.Length,
                        profileBase,lenses,particleIndex,particleBase,(uint)particleCount,(uint)sizeof(Native.ParticlePacket),
                        null,historical,extras,(uint)placementData.Length));
                return restored[0];
            }
            if (particleCount!=0)
            {
                ulong created=0;
                fixed (ulong* historical = restored)
                    Native.Check(Native.Particles.cosmic_write_objects_v2(owner,expected,first,(uint)data.Length,
                        profileBase,lenses,particleIndex,particleBase,(uint)particleCount,(uint)sizeof(Native.ParticlePacket),
                        restored.IsEmpty ? &created : null,historical));
                return restored.IsEmpty ? created : restored[0];
            }
            if (cameras)
            {
                ulong created=0;
                fixed (ulong* historical = restored)
                    Native.Check(Native.Cameras.cosmic_write_objects(owner,expected,first,(uint)data.Length,
                        profileBase,lenses,restored.IsEmpty ? &created : null,historical));
                return restored.IsEmpty ? created : restored[0];
            }
            if (!restored.IsEmpty)
            {
                fixed (ulong* historical = restored)
                    Native.Check(Native.cosmic_restore_objects(owner, expected, first, (uint)data.Length, profileBase, historical));
                return restored[0];
            }
            Native.Check(Native.cosmic_create_batch_profiled(owner, expected, first, (uint)data.Length, profileBase, out ulong firstId));
            return firstId;
        }
    }
}

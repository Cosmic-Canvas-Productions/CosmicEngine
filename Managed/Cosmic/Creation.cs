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

    private static Native.Components PackComponents(MeshComponent? mesh, ulong* ids, CameraComponent? camera,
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

    private ulong CreateBatchLocked(Revision expected, ReadOnlySpan<NewObject> objects)
    {
        if (objects.Length is < 1 or > 1024) throw new ArgumentOutOfRangeException(nameof(objects));
        int nameBytes = 0, references = 0, fieldCount = 0, bodyCount = 0;
        foreach (var item in objects)
        {
            ArgumentNullException.ThrowIfNull(item);
            if (item.ParentIndex is int index && (item.Parent != 0 || (uint)index >= (uint)objects.Length))
                throw new ArgumentException("Invalid batch parent", nameof(objects));
            if (item.Mesh != null && item.Mesh.Materials is not { Length: >= 1 and <= 65536 })
                throw new ArgumentException("Invalid material list", nameof(objects));
            if (item.ImportedMesh is ulong asset && (asset == 0 || item.Mesh != null))
                throw new ArgumentException("Supply either an imported mesh ID or explicit mesh components", nameof(objects));
            if (item.Scripts is { Length: > 64 }) throw new ArgumentException("Too many scripts", nameof(objects));
            nameBytes += NameBytes(item.Name);
            if (item.HasBody) ++bodyCount;
            if (item.Fields is { Length: > 0 } values)
            {
                if (values.Length > 256) throw new ArgumentException("Too many object fields", nameof(objects));
                fieldCount += values.Length;
                nameBytes += FieldBytes(values, true);
            }
            references += (item.Mesh?.Materials.Length ?? 0) + (item.Scripts?.Length ?? 0);
            if ((long)references * sizeof(ulong) + nameBytes + fieldCount * sizeof(Native.Field) +
                    bodyCount * sizeof(Native.RigidBody) > 64 * 1024 * 1024)
                throw new ArgumentException("Creation exceeds undo memory budget", nameof(objects));
        }

        // Rent optional storage only when a row supplies fields or bodies.
        // Bound all writes and pin once for the synchronous native call.
        using var rows = new CommandBuffer<Native.Creation>(objects.Length);
        using var names = new CommandBuffer<byte>(nameBytes);
        using var ids = new CommandBuffer<ulong>(references);
        using var settings = new CommandBuffer<Native.Field>(fieldCount);
        using var bodies = new CommandBuffer<Native.RigidBody>(bodyCount);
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
        {
            int offset = 0, cursor = 0, fieldOffset = 0, bodyOffset = 0;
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
                if (item.HasBody && item.Body is { } definition)
                {
                    definitions[bodyOffset] = Native.RigidBody.Pack(in definition);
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
            Native.Check(Native.cosmic_create_batch(owner, expected, first, (uint)data.Length, out ulong firstId));
            return firstId;
        }
    }
}

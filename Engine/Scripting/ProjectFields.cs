namespace Cosmic;

public readonly record struct ScriptFieldEdit(ulong ObjectId, ulong Script, ScriptField[] Fields);

public readonly record struct ScriptFieldPatch(ulong ObjectId, ulong Script, ScriptField[]? Values = null, uint[]? Reset = null);

public sealed unsafe partial class Project
{
    // Discovering metadata never instantiates a behaviour. Unloaded script
    // assemblies have no schema but their saved values remain inspectable.
    public IReadOnlyList<ScriptFieldInfo> DescribeScript(ulong script)
    {
        lock (gate) return dispatcher.Describe(script);
    }

    public ScriptField[] GetScriptFields(ulong id, ulong script)
    {
        lock (gate)
        {
            Native.Field* data = stackalloc Native.Field[64];
            Native.Check(Native.cosmic_get_fields(owner, id, script, data, 64, out var count));
            var values = new ScriptField[count];
            for (int i = 0; i < values.Length; ++i) values[i] = ScriptField.Read(data[i]);
            GC.KeepAlive(owner);
            return values;
        }
    }

    internal static int TextBytes(string text) =>
        text.Length <= 1024 && !text.Contains('\0') ? StrictUtf8.GetByteCount(text) : -1;

    // Validate a prospective runtime override against the same schema and
    // asset catalog as a saved edit, without mutating the live component.
    internal void ValidateTuning(ScriptField value)
    {
        lock (gate)
        {
            if (value.Kind is ScriptFieldKind.Object or ScriptFieldKind.Draft)
                throw new ArgumentException("Object bindings are resolved during startup.");
            if (!float.IsFinite(value.Vector.X) || !float.IsFinite(value.Vector.Y) || !float.IsFinite(value.Vector.Z))
                throw new ArgumentException("Enter finite field values.");
            _=FieldBytes([value],false);
        }
    }

    private int FieldBytes(ReadOnlySpan<ScriptField> fields, bool draft)
    {
        int bytes = 0;
        foreach (ref readonly var field in fields)
        {
            ValidateSettingAsset(dispatcher.ValidateEdit(field,draft));
            if (field.Text is not { } text) continue;
            int count = TextBytes(text);
            if (count is < 0 or > 1024) throw new ArgumentException("Expected field text up to 1024 UTF-8 bytes without NUL");
            bytes = checked(bytes + count);
        }
        return bytes;
    }

    // Only the pinned UTF-8 storage and plain ABI values cross the boundary.
    private static void PackFields(ReadOnlySpan<ScriptField> fields, Span<Native.Field> destination,
                                   Span<byte> text, byte* address, ref int offset)
    {
        for (int i = 0; i < fields.Length; ++i)
        {
            ref readonly var value = ref fields[i];
            var record = new Native.Field { Script = value.Script, Id = value.Id, Kind = value.Kind };
            switch (value.Kind)
            {
                case ScriptFieldKind.Bool:
                case ScriptFieldKind.Int:
                case ScriptFieldKind.Draft: record.Integer = value.Integer; break;
                case ScriptFieldKind.Float:
                case ScriptFieldKind.Vector3: record.Vector = value.Vector; break;
                case ScriptFieldKind.Object: record.Target = value.Target; break;
                case ScriptFieldKind.Text:
                    int length = StrictUtf8.GetBytes(value.Text!, text[offset..]);
                    record.Text = (nint)(address + offset);
                    record.LengthOrRow = (uint)length;
                    offset += length;
                    break;
                default: throw new ArgumentException("Invalid script value");
            }
            destination[i] = record;
        }
    }

    // Attachments and authored overrides must be restored together. A
    // failure leaves both the previous script list and its values intact.
    internal void ReplaceScripts(Revision expected, ulong id, ReadOnlySpan<ulong> scripts, ReadOnlySpan<ScriptField> fields)
    {
        if (scripts.Length > 64 || fields.Length > 256) throw new ArgumentException("Invalid attachment or field count");
        lock (gate)
        {
            using var buffer = new CommandBuffer<byte>(FieldBytes(fields, false));
            using var values = new CommandBuffer<Native.Field>(fields.Length);
            fixed (byte* address = buffer.Data)
            fixed (Native.Field* data = values.Data)
            fixed (ulong* attachments = scripts)
            {
                int offset = 0;
                PackFields(fields, values.Data, buffer.Data, address, ref offset);
                Native.Check(Native.cosmic_replace_scripts(owner, expected, id, attachments, (uint)scripts.Length,
                                                         data, (uint)fields.Length));
            }
        }
    }

    // The complete override set for one attached script. Empty restores
    // all its initializers. Other scripts are never affected.
    public void SetScriptFields(Revision expected, ulong id, ulong script, ReadOnlySpan<ScriptField> fields)
    {
        lock (gate) SetFieldsLocked(expected,id,script,fields);
    }

    private void SetFieldsLocked(Revision expected, ulong id, ulong script, ReadOnlySpan<ScriptField> fields)
    {
        if (!dispatcher.Registered(script)) throw new ArgumentException("No trusted script with this ID", nameof(script));
        if (fields.Length > 64) throw new ArgumentException("Too many fields");
        int length = FieldBytes(fields, false);
        using var buffer = new CommandBuffer<byte>(length);
        var text = buffer.Data;
        Span<Native.Field> values = stackalloc Native.Field[fields.Length];
        fixed (byte* address = text)
        fixed (Native.Field* data = values)
        {
            int offset = 0;
            PackFields(fields, values, text, address, ref offset);
            Native.Check(Native.cosmic_set_fields(owner, expected, id, script, data, (uint)values.Length));
        }
    }

    // Each named field is assigned or reset to its initializer. Leaving a
    // field out preserves the authored override (including references).
    public void PatchScriptFields(Revision expected, ulong id, ulong script,
                                  ReadOnlySpan<ScriptField> values, ReadOnlySpan<uint> reset = default)
    {
        lock (gate)
        {
            int length = PatchBytes(script, values, reset);
            using var buffer = new CommandBuffer<byte>(length);
            var text = buffer.Data;
            Span<Native.Field> settings = stackalloc Native.Field[values.Length];
            fixed (byte* address = text)
            fixed (Native.Field* data = settings)
            fixed (uint* ids = reset)
            {
                int offset = 0;
                PackFields(values, settings, text, address, ref offset);
                Native.FieldPatch patch = new()
                {
                    ObjectId = id, Script = script, Fields = data, FieldCount = (uint)values.Length,
                    Reset = ids, ResetCount = (uint)reset.Length
                };
                Native.Check(Native.cosmic_patch_fields_batch(owner, expected, &patch, 1));
            }
        }
    }

    private int PatchBytes(ulong script, ReadOnlySpan<ScriptField> values, ReadOnlySpan<uint> reset)
    {
        if (!dispatcher.Registered(script)) throw new ArgumentException("No trusted script with this ID", nameof(script));
        if (values.Length > 64 || reset.Length > 64 - values.Length || (values.IsEmpty && reset.IsEmpty))
            throw new ArgumentException("Expected 1 to 64 field operations");
        foreach (ref readonly var value in values)
            if (value.Script != script) throw new ArgumentException("Field belongs to another script");
        foreach (uint field in reset) dispatcher.ValidateReset(script, field);
        return FieldBytes(values, false);
    }

    // One undo step, at most one patch per (object, script). Supply stable
    // arrays until the call returns. No read/merge round trip is required.
    public void PatchScriptFieldsBatch(Revision expected, ReadOnlySpan<ScriptFieldPatch> patches)
    {
        lock (gate)
        {
            if (patches.Length is < 1 or > MaximumSceneObjects) throw new ArgumentOutOfRangeException(nameof(patches));
            int count = 0, resets = 0, bytes = 0;
            foreach (ref readonly var patch in patches)
            {
                var values = patch.Values.AsSpan();
                var reset = patch.Reset.AsSpan();
                bytes = checked(bytes + PatchBytes(patch.Script, values, reset));
                count += values.Length;
                resets += reset.Length;
            }
            using var rows = new CommandBuffer<Native.FieldPatch>(patches.Length);
            using var settings = new CommandBuffer<Native.Field>(count);
            using var clear = new CommandBuffer<uint>(resets);
            using var strings = new CommandBuffer<byte>(bytes);
            var records = rows.Data;
            var fields = settings.Data;
            var ids = clear.Data;
            var text = strings.Data;
            fixed (Native.FieldPatch* first = records)
            fixed (Native.Field* data = fields)
            fixed (uint* remove = ids)
            fixed (byte* address = text)
            {
                int offset = 0, cursor = 0, next = 0;
                for (int i = 0; i < patches.Length; ++i)
                {
                    ref readonly var patch = ref patches[i];
                    var values = patch.Values.AsSpan();
                    var reset = patch.Reset.AsSpan();
                    PackFields(values, fields[cursor..], text, address, ref offset);
                    reset.CopyTo(ids[next..]);
                    records[i] = new Native.FieldPatch
                    {
                        ObjectId = patch.ObjectId, Script = patch.Script,
                        Fields = data + cursor, FieldCount = (uint)values.Length,
                        Reset = remove + next, ResetCount = (uint)reset.Length
                    };
                    cursor += values.Length;
                    next += reset.Length;
                }
                Native.Check(Native.cosmic_patch_fields_batch(owner, expected, first, (uint)records.Length));
            }
        }
    }

    // Replace up to MaximumSceneObjects (object, script) lists in one undoable command.
    // Like creation batches, inputs must be stable until the call returns.
    public void SetScriptFieldsBatch(Revision expected, ReadOnlySpan<ScriptFieldEdit> edits)
    {
        lock (gate) SetFieldsBatchLocked(expected,edits);
    }

    private void SetFieldsBatchLocked(Revision expected, ReadOnlySpan<ScriptFieldEdit> edits)
    {
        if (edits.Length is < 1 or > MaximumSceneObjects) throw new ArgumentOutOfRangeException(nameof(edits));
        int count = 0, bytes = 0;
        foreach (ref readonly var edit in edits)
        {
            if (!dispatcher.Registered(edit.Script)) throw new ArgumentException("No trusted script with this ID");
            if (edit.Fields == null || edit.Fields.Length > 64) throw new ArgumentException("Invalid field list");
            count += edit.Fields.Length;
            bytes = checked(bytes + FieldBytes(edit.Fields, false));
        }
        using var rows = new CommandBuffer<Native.FieldEdit>(edits.Length);
        using var settings = new CommandBuffer<Native.Field>(count);
        using var strings = new CommandBuffer<byte>(bytes);
        var records = rows.Data;
        var fields = settings.Data;
        var text = strings.Data;
        fixed (Native.FieldEdit* first = records)
        fixed (Native.Field* data = fields)
        fixed (byte* address = text)
        {
            int offset = 0, cursor = 0;
            for (int i = 0; i < edits.Length; ++i)
            {
                ref readonly var edit = ref edits[i];
                var values = edit.Fields.AsSpan();
                records[i] = new Native.FieldEdit
                {
                    ObjectId = edit.ObjectId, Script = edit.Script, Fields = data + cursor, FieldCount = (uint)values.Length
                };
                PackFields(values, fields[cursor..], text, address, ref offset);
                cursor += values.Length;
            }
            Native.Check(Native.cosmic_set_fields_batch(owner, expected, first, (uint)records.Length));
        }
    }
}


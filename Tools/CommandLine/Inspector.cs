using System.Globalization;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Cosmic.Tools;

// A one-shot local client of the same operations exposed over stdio.
// Mutations exist only in this private session until SaveNew succeeds.
internal sealed class InspectorOptions
{
    internal string? Script, ObjectId, Destination;
    internal bool Attach, Detach;
    internal readonly List<(string Key, string? Value)> Changes = [];
    internal bool Editing => Attach || Detach || Changes.Count != 0;
    internal bool Any => Editing || Script != null || ObjectId != null || Destination != null;

    internal void Set(string argument)
    {
        int split = argument.IndexOf('=');
        if (split < 1) throw new ArgumentException("Supply --set Field=Value");
        Changes.Add((argument[..split], argument[(split + 1)..]));
    }

    internal void Check()
    {
        if (Editing && (string.IsNullOrEmpty(Script) || string.IsNullOrEmpty(ObjectId) || string.IsNullOrEmpty(Destination)))
            throw new ArgumentException("Editing needs --object ID --component SCRIPT --save-as NEW_FILE");
        if (!Editing && Destination != null) throw new ArgumentException("Supply a change before --save-as");
        if (Detach && (Attach || Changes.Count != 0)) throw new ArgumentException("Detach must be the only change");
        if (Changes.Count > 64) throw new ArgumentException("Too many field changes");
    }
}

internal sealed partial class SceneTools
{
    private static readonly JsonSerializerOptions Listing = new(JsonSerializerDefaults.Web)
    {
        WriteIndented = true,
        DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull
    };

    private static Setting ParseSetting(Member field, string input)
    {
        const NumberStyles signed = NumberStyles.AllowLeadingSign;
        var culture = CultureInfo.InvariantCulture;
        string[] vector;
        switch (field.Type)
        {
            case "boolean" when bool.TryParse(input, out var enabled): return new(field.Field, Boolean: enabled);
            case "integer" when int.TryParse(input, signed, culture, out var integer): return new(field.Field, Integer: integer);
            case "number": return new(field.Field, Number: Scalar(input));
            case "text": return new(field.Field, Text: input);
            case "target": return new(field.Field, Target: Number(Id(input)));
            case "vector":
                vector = input.Split(',', StringSplitOptions.TrimEntries);
                if (vector.Length == 3) return new(field.Field, Vector: Array.ConvertAll(vector, Scalar));
                break;
        }
        throw new ArgumentException($"Expected {field.Type} for {field.Name}");

        static float Scalar(string text)
        {
            if (!float.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out var value) ||
                !float.IsFinite(value) || (value == 0 && text.Split(['e','E'],2)[0].Any(c => c is >= '1' and <= '9')))
                throw new ArgumentException($"Invalid finite float {text}");
            return value;
        }
    }

    private void ApplySettings(Inspector info, List<(string Key, string? Value)> changes)
    {
        var saved = info.Values.ToDictionary(v => v.Field);
        List<Setting> assignments = [];
        List<uint> reset = [];
        bool repair = false;
        HashSet<uint> touched = [];
        foreach (var (key, value) in changes)
        {
            bool numeric = uint.TryParse(key, NumberStyles.None, CultureInfo.InvariantCulture, out uint id) &&
                           key == Number(id) && id != 0;
            var matches = info.Schema.Where(field => numeric ? field.Field == id : field.Name == key).ToArray();
            if (matches.Length > 1) throw new ArgumentException("Ambiguous name. Use the numeric field ID");
            // Removal by ID can repair a stale override after a field rename or removal.
            if (matches.Length == 0 && !(numeric && value == null && saved.ContainsKey(id)))
                throw new ArgumentException($"Unknown field {key}. Inspect the component first");
            if (matches.Length == 1) id = matches[0].Field;
            if (!touched.Add(id)) throw new ArgumentException($"Duplicate edit to field {id}");
            if (value != null) assignments.Add(ParseSetting(matches[0], value));
            else
            {
                if (!saved.Remove(id)) throw new ArgumentException($"No stored override for {key}");
                repair |= matches.Length == 0;
                reset.Add(id);
            }
        }
        if (repair)
        {
            // A stale key has no current schema. Revalidate every retained
            // field when repairing an old document by explicit numeric ID.
            foreach (var item in assignments) saved[item.Field] = item;
            SetScriptFields(info.State.Revision, info.Id!, info.Script, saved.Values.ToArray());
        }
        else PatchScriptFields(info.State.Revision, [new(info.Id!, info.Script, assignments.ToArray(), reset.ToArray())]);
    }

    internal string InspectLive(string id, string script) =>
        JsonSerializer.Serialize(Observe(Status().Revision,id,script), Listing);

    internal void Inspect(InspectorOptions options, TextWriter outputStream)
    {
        string? id = options.ObjectId, script = options.Script;
        if (script == null)
        {
            var one = id == null ? null : project.Find(Id(id));
            // Stream the object index. Large scenes need no second copy
            // of the hierarchy and no giant JSON string on the managed heap.
            outputStream.WriteLine("{");
            outputStream.WriteLine("  \"actions\": " + JsonSerializer.Serialize(Actions(), Listing) + ",");
            outputStream.WriteLine("  \"scripts\": " + JsonSerializer.Serialize(ScriptTypes().Scripts, Listing) + ",");
            outputStream.WriteLine("  \"objects\": [");
            uint count = id == null ? project.State.Count : 1;
            for (uint i = 0; i < count; ++i)
            {
                var item = one ?? project.At(i);
                outputStream.Write("    ");
                outputStream.Write(JsonSerializer.Serialize(new { id = Number(item.Id), name = item.Name,
                    scripts = item.Scripts.Select(Number) }, JsonSerializerOptions.Web));
                outputStream.WriteLine(i + 1 == count ? "" : ",");
            }
            outputStream.WriteLine("  ]");
            outputStream.WriteLine("}");
            return;
        }

        if (options.Editing)
        {
            // Only the operator's assembly defines editable components.
            var type = ScriptFields(script);
            if (!type.Registered) throw new ArgumentException("Supply the trusted script assembly");
            var item = Get(id!).Objects.Single();
            var attached = item.Scripts.Contains(script);
            if (options.Attach == attached)
                throw new ArgumentException(attached ? "This script is already attached" : "Attach the script first");
            if (options.Attach) Scripts(Status().Revision, id!, [.. item.Scripts, script]);
            if (options.Detach) Scripts(Status().Revision, id!, item.Scripts.Where(s => s != script).ToArray());
            if (options.Changes.Count != 0)
            {
                var info = ScriptFields(script, id);
                ApplySettings(info, options.Changes);
            }
        }

        string? file = options.Destination == null ? null : Path.GetFullPath(options.Destination);
        var current = options.Detach ? null : ScriptFields(script, id);
        var result = JsonSerializer.Serialize(new { id, script, registered = current?.Registered, schema = current?.Schema,
            values = current?.Values, observations = current?.Observations, detached = options.Detach, file }, Listing);
        if (file != null) project.SaveNew(project.State.Revision, file);
        outputStream.WriteLine(result);
    }
}


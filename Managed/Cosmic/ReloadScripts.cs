using System.Reflection;
using System.Runtime.InteropServices;

namespace Cosmic;

// The last successful script replacement or scene load. HistoryValues
// counts stored copies in undo and redo. States counts distinct save
// points rewritten, including the current document if it changed.
[StructLayout(LayoutKind.Sequential)]
public readonly record struct ScriptMigration(ulong Objects, ulong Fields, ulong HistoryValues, ulong States);

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct ScriptRule
    {
        internal ulong Script;
        internal uint Field;
        internal ScriptFieldKind Kind;
        internal double Minimum, Maximum;
        internal uint Target, Reserved;
    }

    [LibraryImport(Library)]
    internal static partial int cosmic_refresh_scripts(RuntimeHandle project, Revision stamp, ScriptRule* rules,
                                                       uint count);

    [LibraryImport(Library)]
    internal static partial int cosmic_script_migration(RuntimeHandle project, out ScriptMigration result);
}

internal sealed unsafe partial class Dispatcher
{
    // One sorted description of the new assembly. Native code checks it
    // against current and historical script IDs and authored values. No
    // per-object calls, UTF-8 conversion or behaviour construction.
    private Native.ScriptRule[]? currentRules;
    internal Native.ScriptRule[] DescribeRules() => currentRules ??= BuildRules();

    private Native.ScriptRule[] BuildRules()
    {
        var result = new Native.ScriptRule[checked(ScriptTypes.Count + exposed.Count + formerCount)];
        int index = 0;
        foreach (var script in ScriptTypes)
        {
            result[index++] = new() { Script=script.Id };
            int start=index;
            foreach (var field in Describe(script.Id))
            {
                Native.ScriptRule rule = new() { Script=script.Id, Field=field.Id, Kind=field.Kind };
                if (field.Kind == ScriptFieldKind.Int)
                {
                    rule.Minimum = field.Minimum ?? int.MinValue;
                    rule.Maximum = field.Maximum ?? int.MaxValue;
                }
                else if (field.Kind == ScriptFieldKind.Float)
                {
                    // Same rounding as Dispatcher.Validate at edit and bind.
                    rule.Minimum = (float)(field.Minimum ?? float.MinValue);
                    rule.Maximum = (float)(field.Maximum ?? float.MaxValue);
                }
                result[index++] = rule;
            }
            if (formerFields==null || !formerFields.TryGetValue(script.Id,out var former)) continue;
            foreach (var old in former)
                result[index++]=new() { Script=script.Id, Field=old.Id, Kind=old.Kind, Target=old.Target };
            result.AsSpan(start,index-start).Sort(static (a,b) =>
            {
                if (a.Field!=b.Field) return a.Field.CompareTo(b.Field);
                uint left=a.Target==0 ? 0u : (uint)a.Kind;
                uint right=b.Target==0 ? 0u : (uint)b.Kind;
                return left.CompareTo(right);
            });
        }
        return result;
    }
}

public sealed unsafe partial class Project
{
    public ScriptMigration LastScriptMigration
    {
        get
        {
            lock (gate)
            {
                Native.Check(Native.cosmic_script_migration(owner,out var result));
                return result;
            }
        }
    }

    public IReadOnlyList<FormerScriptField> DescribeFormerFields(ulong script)
    {
        lock (gate) return dispatcher.Former(script);
    }

    // Replace trusted code between plays. The caller owns the assembly's
    // load context. No instances, script statics or native pointers are
    // migrated. Code compatibility does not guarantee game compatibility.
    public void ReloadScripts(Revision expected, Assembly trustedScripts) =>
        PublishScripts(expected,PrepareScripts(expected,trustedScripts));

    internal sealed class PreparedScripts(Dispatcher next)
    {
        internal readonly Dispatcher Dispatcher = next;
        internal readonly Native.ScriptRule[] Rules = next.DescribeRules();
    }

    internal PreparedScripts PrepareScripts(Revision expected, Assembly trustedScripts)
    {
        ArgumentNullException.ThrowIfNull(trustedScripts);
        lock (ScriptGate)
        {
            var state = State;
            if (state.Revision != expected) throw new InvalidOperationException("Stale scene revision");
            if (state.Playing) throw new InvalidOperationException("Stop play before replacing scripts");
        }
        // Reflection and JIT compilation may involve the game's own
        // dependencies. Neither work nor related callbacks own the scene.
        return new PreparedScripts(new Dispatcher(trustedScripts,measureAllocations));
    }

    internal void PublishScripts(Revision expected, PreparedScripts scripts)
    {
        lock (ScriptGate)
        fixed (Native.ScriptRule* first = scripts.Rules)
        {
            Native.Check(Native.cosmic_refresh_scripts(owner,expected,first,(uint)scripts.Rules.Length));
            scripts.Dispatcher.UseCharacter(Character);
            scripts.Dispatcher.UseSounds(audio);
            owner.Bind(scripts.Dispatcher);
            dispatcher = scripts.Dispatcher;
        }
    }
}

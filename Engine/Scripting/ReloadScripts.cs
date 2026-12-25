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
    public void ReloadScripts(Revision expected, Assembly trustedScripts)
    {
        using var prepared=PrepareScripts(expected,trustedScripts);
        PublishScripts(expected,prepared);
    }

    /// <summary>
    /// One trusted assembly prepared for one edit revision. Disposing an
    /// unused candidate releases its script references. The caller retains
    /// ownership of the assembly load context. No user instance is created.
    /// </summary>
    public sealed class PreparedScripts : IDisposable
    {
        private readonly object identity;
        private Dispatcher? candidate;
        public Revision Origin { get; }
        public IReadOnlyList<ScriptType> ScriptTypes => Pending.ScriptTypes;
        public GameActions Actions => Pending.Actions;

        private Dispatcher Pending => Volatile.Read(ref candidate) ??
            throw new InvalidOperationException("The prepared scripts were already used or discarded");

        internal PreparedScripts(object identity, Revision origin, Dispatcher next)
        {
            this.identity=identity;
            Origin=origin;
            next.DescribeRules();
            candidate=next;
        }

        internal Native.ScriptRule[] ReviewRules(object project, Revision expected)
        {
            if (!ReferenceEquals(identity,project) || expected!=Origin)
                throw new InvalidOperationException("Wrong project or stale prepared script revision");
            return Pending.DescribeRules();
        }

        internal Dispatcher Claim(object project, Revision expected)
        {
            if (!ReferenceEquals(identity,project) || expected!=Origin)
                throw new InvalidOperationException("Wrong project or stale prepared script revision");
            return Interlocked.Exchange(ref candidate,null) ??
                throw new InvalidOperationException("The prepared scripts were already used or discarded");
        }

        public void Dispose() => Interlocked.Exchange(ref candidate,null);
    }

    /// <summary>
    /// Inspect and compile trusted script metadata outside the scene lock.
    /// The caller can run preparation on a worker and inspect its actions
    /// before requesting publication. Native history is checked at publish.
    /// </summary>
    public PreparedScripts PrepareScripts(Revision expected, Assembly trustedScripts,
                                          CancellationToken cancellation=default)
    {
        ArgumentNullException.ThrowIfNull(trustedScripts);
        cancellation.ThrowIfCancellationRequested();
        lock (ScriptGate)
        {
            var state = State;
            if (state.Revision != expected) throw new InvalidOperationException("Stale scene revision");
            if (state.Playing) throw new InvalidOperationException("Stop play before replacing scripts");
        }
        // Reflection and JIT compilation may involve the game's own
        // dependencies. Neither work nor related callbacks own the scene.
        var next=new Dispatcher(trustedScripts,measureAllocations);
        cancellation.ThrowIfCancellationRequested();
        var result=new PreparedScripts(gate,expected,next);
        cancellation.ThrowIfCancellationRequested();
        return result;
    }

    /// <summary>
    /// Consume a candidate once on its owner. An intervening edit or a
    /// rejected migration leaves the existing dispatcher and history intact.
    /// Prepare a fresh candidate after a failed publication attempt.
    /// </summary>
    public void PublishScripts(Revision expected, PreparedScripts scripts)
    {
        ArgumentNullException.ThrowIfNull(scripts);
        lock (ScriptGate)
        {
            var next=scripts.Claim(gate,expected);
            var rules=next.DescribeRules();
            next.UseCharacter(Character);
            next.DataFiles=dispatcher.DataFiles;
            next.UseSounds(audio);
            fixed (Native.ScriptRule* first=rules)
                Native.Check(Native.cosmic_refresh_scripts(owner,expected,first,(uint)rules.Length));
            owner.Bind(next);
            dispatcher=next;
        }
    }
}

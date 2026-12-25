using System.Runtime.InteropServices;

namespace Cosmic;

public enum ScriptIssueReason : uint
{
    MissingScript, MissingField, IncompatibleValue, LossyMigration, ConflictingValues
}

/// <summary>Action zero refers to the current scene. Other actions count from the oldest retained edit, starting at one.</summary>
public readonly record struct ScriptIssue(ulong Object,ulong Script,uint Field,uint Action,ScriptIssueReason Reason)
{
    public override string ToString()
    {
        string where=Action==0 ? "Scene" : $"History action {Action}";
        string key=Field==0 ? "" : $" field {Field}";
        string problem=Reason switch
        {
            ScriptIssueReason.MissingScript=>"missing script",
            ScriptIssueReason.MissingField=>"unknown field",
            ScriptIssueReason.IncompatibleValue=>"incompatible field type or value",
            ScriptIssueReason.LossyMigration=>"conversion would lose data or exceed the field range",
            ScriptIssueReason.ConflictingValues=>"multiple saved values target the same field",
            _=>throw new InvalidDataException("Unexpected script issue")
        };
        return $"{where} · object {Object} · script {Script}{key} · {problem}";
    }
}

/// <summary>
/// A bounded page of saved script schema conflicts. Current issues affect playback.
/// Retained undo and redo entries are also considered when replacing an assembly.
/// Runtime-only checks, such as a script's own validation, still run at launch.
/// </summary>
public sealed record ScriptReview(Revision Revision,ulong Current,ulong Historical,ulong FormerValues,ulong Offset,ScriptIssue[] Issues)
{
    public ulong Total=>Current+Historical;
    public bool HasMore=>Offset+(ulong)Issues.Length<Total;
    public void RequireCurrent()
    {
        if (Current==0) return;
        var examples=Issues.Where(i=>i.Action==0).Take(4).Select(i=>i.ToString());
        throw new InvalidOperationException($"{Current:N0} script binding issues in this scene. "+string.Join(" · ",examples));
    }
}

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct ScriptProblem
    {
        public ulong Object, Script;
        public uint Field, Action;
        public ScriptIssueReason Reason;
        public uint Reserved;
    }
    [LibraryImport(Library)]
    internal static partial int cosmic_review_scripts(RuntimeHandle owner,Revision stamp,
        ScriptRule* rules,uint count,uint history,ulong offset,ScriptProblem* issues,uint capacity,uint stride,
        out ulong current,out ulong historical,out ulong formerValues,out uint written);
}

public sealed unsafe partial class Project
{
    /// <summary>
    /// Review the active schema or a prepared replacement without consuming the candidate.
    /// No behaviour is created. Pass the same revision and increasing offsets to page a
    /// stable report. Capacity zero requests counts only. Stop Play before reviewing.
    /// </summary>
    public ScriptReview ReviewScripts(Revision expected,PreparedScripts? candidate=null,bool includeHistory=true,
                                      ulong offset=0,int capacity=128)
    {
        if (capacity is <0 or >MaximumSceneObjects) throw new ArgumentOutOfRangeException(nameof(capacity));
        lock (gate)
        {
            var rules=candidate?.ReviewRules(gate,expected) ?? dispatcher.DescribeRules();
            Span<Native.ScriptProblem> page=capacity<=128 ? stackalloc Native.ScriptProblem[capacity] :
                new Native.ScriptProblem[capacity];
            fixed (Native.ScriptRule* first=rules)
            fixed (Native.ScriptProblem* data=page)
            {
                Native.Check(Native.cosmic_review_scripts(owner,expected,first,(uint)rules.Length,
                    includeHistory ? 1u : 0u,offset,data,(uint)capacity,(uint)sizeof(Native.ScriptProblem),
                    out ulong current,out ulong history,out ulong formerValues,out uint written));
                var rows=new ScriptIssue[written];
                for (int i=0;i<rows.Length;++i)
                {
                    var value=page[i];
                    rows[i]=new(value.Object,value.Script,value.Field,value.Action,value.Reason);
                }
                return new(expected,current,history,formerValues,offset,rows);
            }
        }
    }
}

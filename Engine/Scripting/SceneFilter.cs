namespace Cosmic;

/// <summary>
/// Match committed scene parts and script IDs. Every All bit and required script
/// must be present. Each nonempty Any set must contain a match. Exclusions win.
/// The supplied spans are borrowed for this callback only.
/// </summary>
public readonly ref struct SceneFilter
{
    private readonly SceneParts all,any,exclude;
    private readonly ReadOnlySpan<ulong> scripts,anyScripts,excludeScripts;

    // A part mask is the all-of form of a filter. This conversion also keeps
    // Query(default) bound to the original, more specific SceneParts overload.
    public static implicit operator SceneFilter(SceneParts required)=>new(required);

    public SceneFilter(SceneParts all=SceneParts.None,SceneParts any=SceneParts.None,SceneParts exclude=SceneParts.None,
        ReadOnlySpan<ulong> scripts=default,ReadOnlySpan<ulong> anyScripts=default,ReadOnlySpan<ulong> excludeScripts=default)
    {
        const SceneParts known=SceneParts.Camera|SceneParts.Light|SceneParts.Mesh|SceneParts.Body|
            SceneParts.Scripts|SceneParts.Visible|SceneParts.Pooled|SceneParts.Particles;
        if (((all|any|exclude)&~known)!=0) throw new ArgumentException("Unknown scene part");
        if (scripts.Contains(0UL) || anyScripts.Contains(0UL) || excludeScripts.Contains(0UL))
            throw new ArgumentException("Script IDs must be positive");
        this.all=all;
        this.any=any;
        this.exclude=exclude;
        this.scripts=scripts;
        this.anyScripts=anyScripts;
        this.excludeScripts=excludeScripts;
    }

    internal bool Matches(SceneItem item)
    {
        if ((all|any|exclude)!=0)
        {
            var present=item.Parts;
            if ((present&all)!=all || (present&exclude)!=0 || any!=0 && (present&any)==0) return false;
        }
        var actual=item.Scripts;
        foreach (ulong required in scripts)
            if (!actual.Contains(required)) return false;
        foreach (ulong rejected in excludeScripts)
            if (actual.Contains(rejected)) return false;
        if (anyScripts.IsEmpty) return true;
        foreach (ulong alternative in anyScripts)
            if (actual.Contains(alternative)) return true;
        return false;
    }
}

/// <summary>One matching attachment in its owner's declared script order.</summary>
public readonly ref struct SceneComponent<T> where T:class
{
    internal SceneComponent(SceneItem owner,int index,T value)
    {
        Owner=owner;
        Index=index;
        Value=value;
    }
    public SceneItem Owner {get;}
    public int Index {get;}
    public T Value {get;}
    public ulong Script=>Owner.Scripts[Index];
}

/// <summary>Visit all attachments of a class or interface in query order.
/// No coalescing or reordering of lifecycle callbacks occurs.</summary>
public ref struct ComponentQuery<T> where T:class
{
    private SceneQuery selection;
    private int index;
    internal ComponentQuery(SceneQuery query)
    {
        selection=query;
        index=-1;
    }
    public SceneComponent<T> Current {get; private set;}
    public readonly ComponentQuery<T> GetEnumerator()=>this;
    public bool MoveNext()
    {
        while (index>=0 || selection.MoveNext())
        {
            if (index<0) index=0;
            var item=selection.Current;
            while (index<item.Scripts.Length)
            {
                int at=index++;
                if (item.ComponentAt(at) is not T value) continue;
                Current=new(item,at,value);
                return true;
            }
            index=-1;
        }
        Current=default;
        return false;
    }
}

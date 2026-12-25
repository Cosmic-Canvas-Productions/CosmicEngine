using Cosmic.Editor.UI;
using Cosmic.Tools;

namespace Cosmic.Studio;

internal sealed partial class EditorContext
{
    public ISceneEditor Scene=>this;

    // The host and the transport share the command gate. The transport's
    // exception type is not part of an editor extension's reference set.
    private static T Command<T>(Func<T> operation)
    {
        try {return operation();}
        catch (ModelContextProtocol.McpException e) {throw new InvalidOperationException(e.Message,e);}
    }

    private T ReadScene<T>(Selection expected,Func<Project,T> read)
    {
        lock (session.Tools.Commands)
        {
            VerifySnapshot(expected);
            return read(session.Project);
        }
    }

    private void Mutate(Selection expected,Action<Revision> apply)
    {
        lock (session.Tools.Commands)
        {
            Check(expected);
            Command(()=>session.Tools.Change(expected.Revision,apply));
        }
        session.Refresh();
    }

    private static T[] Copy<T>(IReadOnlyList<T> items,int maximum=1024)
    {
        ArgumentNullException.ThrowIfNull(items);
        int count=items.Count;
        if ((uint)count>(uint)maximum) throw new ArgumentOutOfRangeException(nameof(items));
        var result=new T[count];
        for (int i=0;i<count;++i) result[i]=items[i];
        return result;
    }

    public ObjectPage Read(Selection expected,int offset=0,int limit=256)=>ReadScene(expected,project=>
    {
        int count=checked((int)project.State.Count);
        if (offset<0 || offset>count || limit is <1 or >1024) throw new ArgumentOutOfRangeException(nameof(offset));
        int end=Math.Min(count,offset+limit);
        var objects=new SceneObject[end-offset];
        for (int i=offset;i<end;++i) objects[i-offset]=project.At((uint)i);
        return new ObjectPage(count,end==count ? null : end,Array.AsReadOnly(objects));
    });
    public SceneObject Find(Selection expected,ulong id)=>ReadScene(expected,p=>p.Find(id));
    public IReadOnlyList<AssetInfo> Assets(Selection expected,AssetKind kind)=>
        ReadScene(expected,_=>session.Assets.Where(asset=>asset.Kind==kind).ToArray());
    public IReadOnlyList<ScriptType> ScriptTypes(Selection expected)=>ReadScene(expected,p=>p.ScriptTypes.ToArray());
    public IReadOnlyList<ScriptFieldInfo> DescribeScript(Selection expected,ulong script)=>
        ReadScene(expected,p=>p.DescribeScript(script).ToArray());
    public IReadOnlyList<ScriptField> Fields(Selection expected,ulong id,ulong script)=>
        ReadScene(expected,p=>p.GetScriptFields(id,script));

    public IReadOnlyList<ulong> Create(Selection expected,IReadOnlyList<NewObject> objects)
    {
        var rows=Copy(objects);
        ulong first=0;
        Mutate(expected,stamp=>first=session.Project.CreateBatch(stamp,rows));
        return Enumerable.Range(0,rows.Length).Select(i=>first+(ulong)i).ToArray();
    }
    private ulong[] Branches(Selection expected,IReadOnlyList<ulong> branches)
    {
        var ids=Copy(branches,Project.MaximumSceneObjects);
        lock (session.Tools.Commands) Check(expected);
        if (ids.Distinct().Count()!=ids.Length) throw new ArgumentException("Repeated branch.");
        return ids;
    }
    public void Delete(Selection expected,IReadOnlyList<ulong> branches)=>
        Command(()=>session.Branches(expected.Revision,Branches(expected,branches),false));
    public IReadOnlyList<ulong> Duplicate(Selection expected,IReadOnlyList<ulong> branches)=>
        Command(()=>session.Branches(expected.Revision,Branches(expected,branches),true));
    public void Reparent(Selection expected,IReadOnlyList<ulong> branches,ulong parent,bool keepWorld=true)
    {
        try {session.Parent(expected.Revision,Branches(expected,branches),parent,keepWorld);}
        catch (ModelContextProtocol.McpException e) {throw new InvalidOperationException(e.Message,e);}
    }

    public void Apply(Selection expected,IReadOnlyList<TransformChange> poses,IReadOnlyList<RenderComponents> components)
    {
        var transforms=Copy(poses);
        var parts=Copy(components).Select(c=>new VisualParts(c.Id,c.Mesh,c.Camera,c.Light,c.Profile)).ToArray();
        lock (session.Tools.Commands)
        {
            Check(expected);
            Command(()=>session.Tools.ApplyVisuals(expected.Revision,transforms,parts));
        }
        session.Refresh();
    }
    public void SetBodies(Selection expected,IReadOnlyList<BodyEdit> changes)
    {
        var copy=Copy(changes);
        Mutate(expected,stamp=>session.Project.SetBodies(stamp,copy));
    }
    public void SetScripts(Selection expected,ulong id,IReadOnlyList<ulong> scripts)
    {
        var copy=Copy(scripts,64);
        Mutate(expected,stamp=>session.Project.SetScripts(stamp,id,copy));
    }
    public void PatchFields(Selection expected,IReadOnlyList<ScriptFieldPatch> patches)
    {
        var copy=Copy(patches);
        Mutate(expected,stamp=>session.Project.PatchScriptFieldsBatch(stamp,copy));
    }

    private GameWorkspace PrefabGame(Selection expected)
    {
        lock (session.Tools.Commands)
        {
            VerifySnapshot(expected);
            return session.Game ?? throw new InvalidOperationException("Open a project to use prefabs.");
        }
    }
    public async Task<IReadOnlyList<string>> ListPrefabs(Selection expected)
    {
        var result=await PrefabGame(expected).ListPrefabs(lifetime);
        VerifySnapshot(expected);
        return Array.AsReadOnly(result.Names);
    }
    public async Task<PrefabSource> ReadPrefab(Selection expected,string name)
    {
        var result=await PrefabGame(expected).InspectPrefab(name,cancel:lifetime);
        VerifySnapshot(expected);
        return new(result.Id,result.Name,result.Digest,result.RootName,result.Local,result.Objects,result.Meshes,
            result.Lights,result.Cameras,result.HasBody,Array.AsReadOnly(result.Inputs.ToArray()));
    }
    public async Task<PrefabInstances> Place(Selection expected,PrefabSource prefab,IReadOnlyList<PrefabPlacement> placements)
    {
        ArgumentNullException.ThrowIfNull(prefab);
        var rows=Copy(placements);
        if ((long)rows.Length*prefab.Inputs.Count>1048576) throw new ArgumentException("Too many prefab bindings.");
        for (int i=0;i<rows.Length;i++)
        {
            if ((rows[i].Inputs?.Length ?? 0)!=prefab.Inputs.Count) throw new ArgumentException("Bind each prefab input.");
            rows[i]=rows[i] with {Inputs=rows[i].Inputs?.ToArray()};
        }
        var game=PrefabGame(expected);
        Check(expected);
        try
        {
            var result=await game.PlacePrefab(session.Tools,expected.Revision,prefab.Name,prefab.Digest,rows,lifetime);
            session.Refresh();
            return result.Instances;
        }
        catch (ModelContextProtocol.McpException e) {throw new InvalidOperationException(e.Message,e);}
    }
}

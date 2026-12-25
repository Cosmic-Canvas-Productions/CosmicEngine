using Cosmic.Editor.UI;
using System.Numerics;

namespace Cosmic.OrbitChecks;

// These routines reference only public editor and engine contracts.
internal static class SceneEditorChecks
{
    internal static async Task<PrefabInstances> Scatter(IEditorContext context,string name,ulong input)
    {
        var editor=context.Scene;
        var state=context.Capture();
        var surfaces=new List<SceneObject>();
        int? offset=0;
        do
        {
            var page=editor.Read(state,offset.Value,2);
            surfaces.AddRange(page.Objects.Where(o=>o.Mesh!=null));
            offset=page.Next;
        } while (offset.HasValue);
        if (surfaces.Count<2 || !editor.Assets(state,AssetKind.Material).Any())
            throw new Exception("Missing mesh surfaces or material assets.");
        if (!(await editor.ListPrefabs(state)).Contains(name)) throw new Exception("Prefab missing from the library.");
        var source=await editor.ReadPrefab(state,name);
        if (source.Inputs.Count!=1 || source.Inputs.Single().Uses!=1)
            throw new Exception("Unexpected external reference.");
        var placements=surfaces.Take(2).Select((surface,index)=>new PrefabPlacement(surface.Id,
            Matrix4x4.CreateTranslation(0,index+.1f,0),"Beacon "+index,[input])).ToArray();
        var copies=await editor.Place(state,source,placements);
        var after=context.Capture();
        for (uint i=0;i<copies.Count;i++)
        {
            var obj=editor.Find(after,copies.RootAt(i));
            if (obj.Parent!=placements[i].Parent || obj.Local!=placements[i].Local || obj.Name!=placements[i].Name ||
                editor.Fields(after,obj.Id,9142).Single(f=>f.Id==2).Target!=input)
                throw new Exception("Configured placement lost the parent, pose, name or input.");
        }
        return copies;
    }

    internal static void Edit(IEditorContext context)
    {
        var editor=context.Scene;
        var start=context.Capture();
        int count=editor.Read(start).Count;
        var objects=editor.Create(start,[new("Controller"),new("Light",ParentIndex:0)]);
        ulong controller=objects[0],light=objects[1];
        try { editor.Delete(start,[controller]); throw new Exception("Stale extension snapshot changed the document."); }
        catch (InvalidOperationException) {}
        var snapshot=context.Capture();
        if (!editor.ScriptTypes(snapshot).Any(s=>s.Id==9142) ||
            !editor.DescribeScript(snapshot,9142).Any(f=>f.Id==3))
            throw new Exception("Missing script schema.");
        editor.SetScripts(snapshot,controller,[9142]);
        editor.PatchFields(context.Capture(),[new(controller,9142,[new(9142,3,1.5f),ScriptField.Reference(9142,1,light)])]);
        if (editor.Fields(context.Capture(),controller,9142).Single(f=>f.Id==3).Number!=1.5f)
            throw new Exception("Field edit failed.");
        var valid=context.Capture();
        var transform=new TransformChange(light,controller,Matrix4x4.CreateTranslation(1,2,3));
        var lamp=new LightComponent(new(1,2,3),4,.1f);
        var spot=new LightSettings(.15f,.45f,true);
        try
        {
            editor.Apply(valid,[transform],[new(light,null,null,lamp,new(.5f,.2f,false))]);
            throw new Exception("Invalid profile accepted.");
        }
        catch (InvalidOperationException) {}
        if (editor.Find(valid,light).Local!=Matrix4x4.Identity) throw new Exception("Bad light changed a transform.");
        try
        {
            editor.Apply(valid,[new(controller,light,Matrix4x4.Identity)],[new(light,null,null,lamp,spot)]);
            throw new Exception("Cycle accepted.");
        }
        catch (InvalidOperationException) {}
        if (editor.Find(valid,light).Light!=null) throw new Exception("Bad transform installed a light.");
        editor.Apply(valid,[transform],[new(light,null,null,lamp,spot)]);
        var created=editor.Find(context.Capture(),light);
        if (created.LightProfile!=spot || created.Local!=transform.Local) throw new Exception("Mixed visual edit failed.");
        editor.Reparent(context.Capture(),[light],0);
        var copy=editor.Duplicate(context.Capture(),[controller,light]);
        if (copy.Count!=2 || !copy.Contains(editor.Fields(context.Capture(),copy[0],9142).Single(f=>f.Id==1).Target))
            throw new Exception("Duplicate kept source references.");
        editor.Delete(context.Capture(),[controller,light,..copy]);
        if (editor.Read(context.Capture()).Count!=count) throw new Exception("Branch edits did not remove the group.");
    }
}

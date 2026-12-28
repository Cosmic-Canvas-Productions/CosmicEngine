using System.Numerics;
using System.Runtime.InteropServices;
using Cosmic.Tools;

namespace Cosmic.Studio;
internal static unsafe partial class Host
{
    [LibraryImport(Library)]
    private static partial int cosmic_studio_branches(RuntimeHandle owner,Revision stamp,ulong* ids,
        uint count,uint copy,ulong* added);
    internal static ulong[] Branches(RuntimeHandle owner,Revision stamp,ulong[] ids,bool copy)
    {
        ulong[] result=copy ? new ulong[ids.Length] : [];
        fixed (ulong* ptr=ids)
        fixed (ulong* output=result)
            Native.Check(cosmic_studio_branches(owner,stamp,ptr,(uint)ids.Length,copy ? 1u : 0u,output));
        return result;
    }
}

internal sealed partial class Session
{
    internal ulong[] BranchRoots(IReadOnlyCollection<ulong> ids)
    {
        if (ids.Count==0 || !Ready || Project.State.Playing || State.Revision!=Project.State.Revision)
            throw new InvalidOperationException("Choose branches in the current edit scene.");
        if (ids.Count>Tree.Objects.Count || ids.Any(id=>!Tree.Objects.ContainsKey(id))) throw new InvalidOperationException("Invalid branch selection.");
        if (ids.Count==1) return [ids.First()];
        // Each branch occupies a single range in Hierarchy, even when it
        // is filtered, collapsed, or stored in non-parent-first file order.
        var roots=new HashSet<ulong>();
        int end=0;
        foreach (var rank in ids.Select(id=>Tree.Rank(Tree.Objects[id].Slot)).Order())
        {
            if (rank<end) continue;
            var at=Tree.Order(rank);
            roots.Add(Tree.At(at.Slot).Id);
            end=rank+1;
            while (end<Tree.Objects.Count && Tree.Order(end).Depth>at.Depth) ++end;
        }
        return ids.Where(roots.Remove).ToArray();
    }
    internal ulong[] Branches(string revision,ulong[] ids,bool copy)
    {
        ulong[] result=[];
        lock (Tools.Commands)
        {
            var roots=BranchRoots(ids);
            Tools.Change(revision,stamp=>result=Project.WithSceneHandle(owner=>Host.Branches(owner,stamp,roots,copy)));
            if (copy)
            {
                Selection.Clear();
                // Native history selects the first new root as the active item.
                Selection.AddRange(result.Reverse());
            }
        }
        Refresh();
        return result;
    }
    internal void Group(string revision,ulong[] ids,string name)
    {
        Edit((t,_)=>t.Group(revision,name,BranchRoots(ids).Select(n=>n.ToString()).ToArray()));
    }
    internal void Parent(string revision,ulong[] ids,ulong parent,bool keepWorld=true)
    {
        Edit((t,_)=>
        {
            var roots=BranchRoots(ids);
            if (t.Status().Revision!=revision) throw new InvalidOperationException("Choose a parent in the current scene.");
            var basis=parent==0 ? Matrix4x4.Identity : Project.Find(parent).World;
            if (!Matrix4x4.Invert(basis,out var inverse)) throw new InvalidOperationException("Parent transform is singular.");
            var changes=roots.Select(id=>
            {
                var item=Project.Find(id);
                var matrix=keepWorld ? item.World*inverse : item.Local;
                return new Placement(id.ToString(),parent.ToString(),EditService.Matrix(matrix));
            }).ToArray();
            return t.TransformBatch(revision,changes);
        });
    }
    internal void PlaceFromView(WorldView view,string kind)
    {
        Edit((t,revision)=>
        {
            if (view.Game || view.ActiveCamera is not { } camera || view.Settings.Parallel || camera.OrthographicHeight>0)
                throw new InvalidOperationException("Choose a perspective Scene camera.");
            var frame=Matrix4x4.CreateWorld(camera.Eye,camera.Target-camera.Eye,camera.Up);
            if (kind=="align")
            {
                if (Selection.Count!=1 || Project.Find(Selection[0]) is not {Camera:not null} item)
                    throw new InvalidOperationException("Select one camera to align.");
                var parent=item.Parent==0 ? Matrix4x4.Identity : Project.Find(item.Parent).World;
                if (!Matrix4x4.Invert(parent,out var inverse)) throw new InvalidOperationException("Parent transform is singular.");
                return t.TransformBatch(revision,[new(item.Id.ToString(),item.Parent.ToString(),EditService.Matrix(frame*inverse))]);
            }
            Draft data=kind switch
            {
                // Framing can extend both clip planes to include the selected
                // geometry. A fresh default lens can clip the entire shot.
                "camera"=>new("Camera",Local:EditService.Matrix(frame),Components:new(null,new(camera.Fov)
                {
                    Settings=new() {NearClip=camera.NearClip,FarClip=camera.FarClip,AspectRatio=camera.AspectRatio}
                },null)),
                "light"=>new("Point light",Local:EditService.Matrix(Matrix4x4.CreateTranslation(camera.Target+Vector3.UnitY*2)),
                    Components:new(null,null,new([48,42,36],9,.12f))),
                "target"=>new("Object",Local:EditService.Matrix(Matrix4x4.CreateTranslation(camera.Target))),
                _=>throw new ArgumentException("Choose a valid placement operation.")
            };
            return t.CreateBatch(revision,[data]).State;
        });
    }
}

internal sealed partial class StudioWindow
{
    internal Picker<Reference> ChooseObject(string title,Action<ulong> apply)
    {
        var s=Session;
        string revision=s.Tools.Status().Revision;
        var picker=new Picker<Reference>(title,()=>[],item=>s.Try(()=>
        {
            if (s.Tools.Status().Revision!=revision) throw new InvalidOperationException("The scene changed. Choose again.");
            apply(item.Id);
        }),Inspector.Objects);
        void Check()
        {
            if (s.Tools.Status().Revision!=revision) picker.Stale("The scene changed. Open the picker again.");
        }
        picker.Opened+=(_,_)=>{s.Changed+=Check;Check();};
        picker.Closed+=(_,_)=>s.Changed-=Check;
        picker.Show(ActiveWindow());
        return picker;
    }
    private void BranchCommands()
    {
        var s=Session;
        bool Editable()=>s.Ready && !s.State.Playing;
        bool Selected()=>Editable() && s.Selection.Count!=0;
        void Placement(string id,string title,string operation,string? key=null)
            =>Commands.Add(id,new(id,"Create",title,()=>s.PlaceFromView(SceneFor(invokingPanel),operation),
                key==null ? null : KeyGesture.Parse(key),()=>Editable() && (operation!="align" ||
                s.Selection.Count==1 && s.Tree.Objects.TryGetValue(s.Selection[0],out var n) && n.Camera),
                Scope:"Scene",Help:"Choose a perspective Scene view and a compatible selection."));
        Placement("scene.camera","Camera from Scene view","camera","Ctrl+Alt+C");
        Placement("scene.align","Align selected camera to view","align","Ctrl+Shift+C");
        Placement("scene.light","Point light above pivot","light");
        Placement("scene.target","Object at Scene pivot","target");
        Commands.Add("group",new("group","Edit","Group branches",()=>s.Group(s.Tools.Status().Revision,
            s.Selection.ToArray(),"Group"),KeyGesture.Parse("Ctrl+G"),Selected));
        Commands.Add("parent",new("parent","Edit","Choose parent…",()=>
        {
            string revision=s.Tools.Status().Revision;
            var targets=s.Selection.ToArray();
            ChooseObject("Choose parent · None for scene root",id=>s.Parent(revision,targets,id));
        },Available:Selected));
        Commands.Add("unparent",new("unparent","Edit","Move to scene root",()=>s.Parent(s.Tools.Status().Revision,
            s.Selection.ToArray(),0),KeyGesture.Parse("Ctrl+Shift+G"),Selected));
    }
}

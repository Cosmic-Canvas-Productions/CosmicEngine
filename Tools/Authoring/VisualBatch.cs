using System.Runtime.InteropServices;

namespace Cosmic.Tools;

internal sealed record VisualParts(ulong Id,MeshComponent? Mesh,CameraComponent? Camera,LightComponent? Light,
    LightSettings? Profile);

internal sealed partial class SceneTools
{
    [StructLayout(LayoutKind.Sequential)]
    private readonly record struct VisualRow(ulong Id,Native.Components Components,Native.LampProfile Profile,uint Reserved);

    [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]
    [LibraryImport("CosmicNative")]
    private static unsafe partial int cosmic_visual_batch(RuntimeHandle owner,Revision stamp,
        TransformChange* poses,uint poseCount,VisualRow* parts,uint partCount,
        SceneLighting* settings,uint bytes,uint changeEnvironment);

    [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]
    [LibraryImport("CosmicNative")]
    private static unsafe partial int cosmic_visual_batch_v2(RuntimeHandle owner,Revision stamp,
        TransformChange* poses,uint poseCount,VisualRow* parts,uint partCount,
        SceneLighting* settings,uint bytes,uint changeEnvironment,CameraSettings* lenses);

    // Both trusted editor tools and locally approved proposals use this
    // native transaction. A rejected edit never needs compensating Undo.
    internal unsafe Snapshot ApplyVisuals(string revision,TransformChange[] poses,VisualParts[] parts,
        bool changeEnvironment=false,SceneLighting? environment=null)=>Change(revision,stamp=>
    {
        if (poses.Length>1024 || parts.Length>1024 || poses.Length+parts.Length==0 && !changeEnvironment)
            throw new ArgumentException("Supply an environment or up to 1,024 poses and component sets.");
        WriteVisuals(stamp,poses,parts,changeEnvironment,environment);
    });

    internal Snapshot ApplyMaterialVariant(string revision,ulong group,uint? index,ulong[] objects) =>
        Change(revision,stamp=>
        {
            if (group==0 || objects.Length==0 || objects.Length>project.State.Count)
                throw new InvalidOperationException("The selected model changed.");
            Dictionary<ulong,MaterialVariantSet> sets=[];
            var changes=new List<VisualParts>();
            bool found=index==null;
            foreach (var id in objects)
            {
                var item=project.Find(id);
                var mesh=item.Mesh ?? throw new InvalidOperationException("The mesh was removed.");
                if (!sets.TryGetValue(mesh.Asset,out var set))
                    sets.Add(mesh.Asset,set=project.MaterialVariants(mesh.Asset));
                if (set.Group!=group) throw new InvalidOperationException("The material variant belongs to another model.");
                found|=set.Variants.Any(v=>v.Index==index);
                var next=set.Resolve(mesh.Materials,index);
                if (mesh.Materials.AsSpan().SequenceEqual(next)) continue;
                changes.Add(new(id,mesh with {Materials=next},item.Camera,item.Light,item.LightProfile));
            }
            if (!found) throw new InvalidOperationException("The named variant no longer exists.");
            // The target list comes from live placements. A large model can
            // exceed the proposal batch limit. Keep the same byte budget
            // and use one native transaction for every affected placement.
            if (changes.Count!=0) WriteVisuals(stamp,[],changes.ToArray(),false,null);
        });

    private unsafe void WriteVisuals(Revision stamp,TransformChange[] poses,VisualParts[] parts,
                                     bool changeEnvironment,SceneLighting? environment)
    {
        int count=0;
        foreach (var part in parts)
        {
            ArgumentNullException.ThrowIfNull(part);
            if (part.Light==null && part.Profile.HasValue) throw new ArgumentException("A profile requires a lamp.");
            if (part.Mesh is { } mesh)
            {
                if (mesh.Materials is not {Length:>=1 and <=65536}) throw new ArgumentException("Invalid material list.");
                count+=mesh.Materials.Length;
                if (count>(64<<20)/sizeof(ulong)) throw new ArgumentException("Visual changes exceed the undo budget.");
            }
        }
        var ids=new ulong[count];
        var rows=new VisualRow[parts.Length];
        var projections=new CameraSettings[parts.Length];
        project.WithSceneHandle(handle=>
        {
            fixed (TransformChange* transforms=poses)
            fixed (VisualRow* components=rows)
            fixed (CameraSettings* lenses=projections)
            fixed (ulong* materials=ids)
            {
                int start=0;
                for (int i=0;i<parts.Length;++i)
                {
                    var part=parts[i];
                    if (part.Camera is {} camera)
                    {
                        Native.Cameras.Require(camera.Settings);
                        projections[i]=camera.Settings;
                    }
                    var profile=part.Profile;
                    if (part.Light!=null && profile==null) profile=project.Find(part.Id).LightProfile;
                    var list=(part.Mesh?.Materials).AsSpan();
                    list.CopyTo(ids.AsSpan(start));
                    var packed=Project.PackComponents(part.Mesh,materials+start,part.Camera,part.Light);
                    rows[i]=new(part.Id,packed,Native.LampProfile.Pack(profile.GetValueOrDefault()),0);
                    start+=list.Length;
                }
                var settings=environment.GetValueOrDefault();
                if (Native.Cameras.Available)
                    Native.Check(cosmic_visual_batch_v2(handle,stamp,transforms,(uint)poses.Length,components,(uint)rows.Length,
                        environment.HasValue ? &settings : null,(uint)sizeof(SceneLighting),changeEnvironment ? 1u : 0u,lenses));
                else Native.Check(cosmic_visual_batch(handle,stamp,transforms,(uint)poses.Length,components,(uint)rows.Length,
                    environment.HasValue ? &settings : null,(uint)sizeof(SceneLighting),changeEnvironment ? 1u : 0u));
            }
            return true;
        });
    }
}

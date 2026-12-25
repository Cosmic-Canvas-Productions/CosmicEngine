using System.Numerics;
using Avalonia.VisualTree;
using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed partial class Session
{
    internal void AddMesh(AssetInfo asset,Matrix4x4 local,string expected)=>
        PlaceMeshes(asset,[new(Local:local)],expected);

    internal ulong PlaceMeshes(AssetInfo asset,PrefabPlacement[] copies,string expected)
    {
        if (asset.Kind!=AssetKind.Mesh || !Assets.Contains(asset))
            throw new InvalidOperationException("The selected mesh changed.");
        string mesh=asset.Id.ToString();
        bool imported=Project.HasLibrary;
        var defaults=imported ? null : new Model(mesh,Enumerable.Repeat(
            Assets.First(a=>a.Kind==AssetKind.Material).Id.ToString(),(int)asset.Slots).ToArray());
        var data=copies.Select(copy=>
        {
            string name=copy.Name ?? asset.Name;
            var local=EditService.Matrix(copy.Local ?? Matrix4x4.Identity);
            return imported ? new Draft(name,ImportedMesh:mesh,Local:local) :
                new Draft(name,Components:new(defaults,null,null),Local:local);
        }).ToArray();
        ulong first=0;
        Edit((t,_)=>
        {
            var result=t.CreateBatch(expected,data);
            first=ulong.Parse(result.Ids[0],System.Globalization.CultureInfo.InvariantCulture);
            return result.State;
        });
        return first;
    }

    internal Task<ulong> AddModel(uint index,Guid model,Matrix4x4 local,string expected)=>
        PlaceModels(index,model,[new(Local:local)],expected);

    internal Task<ulong> DropModel(uint index,Guid model,Vector3 point,string expected)=>
        PlaceModels(index,model,[],expected,point);

    internal async Task<ulong> PlaceModels(uint index,Guid model,PrefabPlacement[] copies,string expected,Vector3? placeOn=null)
    {
        var game=Game ?? throw new InvalidOperationException("Open a model project first.");
        var result=await Tools.PlaceModel(game,expected,index,model,copies,Token,placeOn);
        Refresh();
        return result.Instances.FirstId;
    }
}

internal sealed partial class WorldView
{
    private void AssetTarget(ProjectPane? browser)
    {
        DragDrop.SetAllowDrop(Area,true);
        void Hide() {if (!surfaceSnap) actionBox.IsVisible=false;}
        void Preview(DragEventArgs e,bool drop)
        {
            var item=References.Read(e,session);
            var uv=UV(e.GetPosition(Area));
            bool target=!session.State.Playing && session.Ready && uv is {X:>=0 and <1,Y:>=0 and <1};
            if (target && !Failed && !disposed && gesture==null && !placingFiles && item==null &&
                browser!=null && browser.DroppedModels(e) is {Length:>0} paths)
            {
                e.DragEffects=DragDropEffects.Copy;
                e.Handled=true;
                if (!drop)
                {
                    actionBox.IsVisible=true;
                    action.Text="Import and place "+(paths.Length==1 ? Path.GetFileName(paths[0]) : $"{paths.Length} models")+
                        "    ·    Hold Ctrl to snap";
                    return;
                }
                Hide();
                var snap=e.KeyModifiers.HasFlag(KeyModifiers.Control);
                _=session.TryAsync(()=>PlaceFiles(browser,paths,uv,snap));
                return;
            }
            bool valid=target && Displayed==CameraVersion && Shown.Stamp==session.Project.State.Revision &&
                item is {Kind:RefKind.Material or RefKind.Mesh or RefKind.Model or RefKind.Script};
            e.DragEffects=valid ? DragDropEffects.Link : DragDropEffects.None;
            e.Handled=true;
            if (!valid) {Hide();return;}
            var payload=item!.Value;
            if (!drop)
            {
                actionBox.IsVisible=true;
                action.Text=payload.Kind switch
                {
                    RefKind.Material=>"Apply "+payload.Label+" to the surface under the pointer",
                    RefKind.Script=>"Attach "+payload.Label+" to the object under the pointer",
                    _=>"Place "+payload.Label+"    ·    Hold Ctrl to snap"
                };
                return;
            }
            Hide();
            _=session.TryAsync(()=>Place(payload,uv,e.KeyModifiers.HasFlag(KeyModifiers.Control)));
        }
        DragDrop.AddDragOverHandler(Area,(_,e)=>session.Try(()=>Preview(e,false)));
        DragDrop.AddDragLeaveHandler(Area,(_,_)=>Hide());
        DragDrop.AddDropHandler(Area,(_,e)=>session.Try(()=>Preview(e,true)));
    }
    private void CheckDrop(SurfaceHit hit,string stamp)
    {
        if (disposed || hit.Stamp!=session.Project.State.Revision || hit.Camera!=CameraVersion ||
            stamp!=session.Tools.Status().Revision) throw new InvalidOperationException("Drop target changed. Try again.");
    }

    private Vector3 PlacementPoint(SurfaceHit hit,Vector2 uv,bool snap)
    {
        Vector3 at;
        if (hit.Object!=0 && hit.Point.Depth>0) at=hit.Point.World;
        else
        {
            var size=new Vector2(renderWidth,renderHeight);
            var camera=Shown.Camera;
            var plane=new CameraPlane(camera,size*.5f,renderHeight,Settings.Parallel,renderWidth);
            if (!plane.Intersect(uv*size,Vector3.Zero,Vector3.UnitY,out at) &&
                !plane.Intersect(uv*size,camera.Target,plane.Forward,out at))
                throw new InvalidOperationException("Move the camera to place this asset.");
        }
        if (snap || Snap)
        {
            float Round(float v)=>MathF.Round(v/Settings.Metres)*Settings.Metres;
            at=new(Round(at.X),Round(at.Y),Round(at.Z));
        }
        return at;
    }

    // File data is owned by the platform drag. Consume the paths at once,
    // but do the surface query against the new frame if an edit is still
    // rendering. Keep the revision check for changes made after release.
    private bool placingFiles;
    private async Task PlaceFiles(ProjectPane browser,string[] paths,Vector2 uv,bool snap)
    {
        placingFiles=true;
        try
        {
            string stamp=session.Tools.Status().Revision;
            var expected=session.Project.State.Revision;
            if (!Loaded || Displayed!=CameraVersion || Shown.Stamp!=expected)
            {
                var ready=new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
                void OnFrame(WorldView view)
                {
                    if (expected!=session.Project.State.Revision)
                        ready.TrySetException(new InvalidOperationException("The scene changed during the drop."));
                    else if (view.Loaded && view.Displayed==view.CameraVersion && view.Shown.Stamp==expected)
                        ready.TrySetResult();
                }
                void OnFailure(Exception error)=>ready.TrySetException(error);
                void OnDetach(object? sender,VisualTreeAttachmentEventArgs args)=>ready.TrySetCanceled();
                Presented+=OnFrame;
                RenderFailed+=OnFailure;
                Area.DetachedFromVisualTree+=OnDetach;
                try
                {
                    Schedule();
                    await ready.Task.WaitAsync(session.Token);
                }
                finally
                {
                    Presented-=OnFrame;
                    RenderFailed-=OnFailure;
                    Area.DetachedFromVisualTree-=OnDetach;
                }
            }
            var hit=await Probe(uv);
            Vector3 at;
            lock (session.Tools.Commands)
            {
                CheckDrop(hit,stamp);
                at=PlacementPoint(hit,uv,snap);
            }
            await browser.ImportFiles(paths,at);
        }
        finally {placingFiles=false;}
    }

    internal async Task Place(Reference asset,Vector2 uv,bool snap)
    {
        string stamp=session.Tools.Status().Revision;
        var hit=await Probe(uv);
        Vector3 at;
        lock (session.Tools.Commands)
        {
            CheckDrop(hit,stamp);
            if (asset.Kind is RefKind.Material or RefKind.Script)
            {
                if (hit.Object==0 || hit.Point.Depth<=0) throw new InvalidOperationException("Drop on a visible surface.");
                if (asset.Kind==RefKind.Script) session.Edits.Component(stamp,hit.Object,asset.Id.ToString());
                else
                {
                    var item=session.Project.Find(hit.Object);
                    if (item.Mesh==null || hit.Point.MaterialSlot>=item.Mesh.Materials.Length)
                        throw new InvalidOperationException("No matching material slot.");
                    session.Edits.Assign(new(hit.Object,stamp,asset.Kind,(int)hit.Point.MaterialSlot),asset);
                }
                return;
            }
            at=PlacementPoint(hit,uv,snap);
            if (asset.Kind==RefKind.Mesh)
            {
                var mesh=session.Assets.Single(a=>a.Kind==AssetKind.Mesh && a.Id==asset.Id);
                if (session.Project.HasLibrary) at-=session.Project.MeshBounds(hit.Stamp,mesh.Id).BaseCenter;
                session.AddMesh(mesh,Matrix4x4.CreateTranslation(at),stamp);
                return;
            }
        }
        if (asset.Kind!=RefKind.Model) throw new InvalidOperationException("Expected a model or a mesh.");
        await session.DropModel(checked((uint)asset.Id),asset.Identity,at,stamp);
    }
}

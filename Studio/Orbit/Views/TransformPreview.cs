using System.Numerics;

namespace Cosmic.Studio;

internal sealed partial class Session
{
    // Only the captured Scene owns the draft. Game views take a value
    // snapshot when submitting a frame. The project still has one edit on Up.
    internal WorldView? TransformSource {get;private set;}
    internal event Action? TransformChanged;

    internal void PreviewTransform(WorldView source,bool active)
    {
        if (!active && TransformSource!=source) return;
        TransformSource=active ? source : null;
        TransformChanged?.Invoke();
    }
}

internal sealed partial class WorldView
{
    private CameraDrag? dragCamera;

    private void GameTransformChanged()
    {
        ++CameraVersion;
        dirty=true;
        if (session.TransformSource!=null) Schedule();
        else
        {
            // A cancelled drag can have exactly the same scene revision as
            // its preview. Reject any in-flight preview, even in that case.
            epoch=CameraVersion;
            Dispatch.UIThread.Post(Schedule,DispatcherPriority.Render);
        }
    }

    private void EndTransform()
    {
        gesture=null;
        gestureRevision=null;
        preview=default;
        dragCamera=null;
        epoch=++CameraVersion;
        dirty=true;
        session.PreviewTransform(this,false);
    }

    // The native publication already previews meshes and lights. If the
    // drag also moves the game camera, resolve its relation to the dragged
    // ancestor once, before the first pointer sample.
    private readonly record struct CameraDrag(Matrix4x4 Relative,Matrix4x4 Parent,float Fov)
    {
        internal Pose At(Matrix4x4 local)=>CameraPose(Relative*local*Parent,Fov);
    }

    private CameraDrag? MovingCamera(SceneObject item,Matrix4x4 parent)
    {
        var tree=session.Tree;
        if (item.Camera==null && !tree.HasChildren(item.Id)) return null;
        for (int i=0;i<tree.Objects.Count;i++)
        {
            var camera=tree.At(i);
            if (!camera.Camera) continue;
            // Game uses the first camera in document order.
            for (var node=camera;;node=tree.At(tree.Objects.Slot(node.Parent)))
            {
                if (node.Id==item.Id)
                {
                    if (!Matrix4x4.Invert(item.World,out var inverse)) return null;
                    var lens=session.Project.Find(camera.Id);
                    return new(camera.Id==item.Id ? Matrix4x4.Identity : lens.World*inverse,
                        parent,lens.Camera!.VerticalFovRadians);
                }
                if (node.Parent==0) return null;
            }
        }
        return null;
    }
}

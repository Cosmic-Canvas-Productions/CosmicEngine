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
        gestureTargets=null;
        previewRoots=null;
        preview=default;
        epoch=++CameraVersion;
        dirty=true;
        session.PreviewTransform(this,false);
    }
}

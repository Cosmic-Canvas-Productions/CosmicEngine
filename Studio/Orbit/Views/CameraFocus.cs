using System.Numerics;
using Avalonia.VisualTree;

namespace Cosmic.Studio;

internal sealed partial class LightingPane
{
    private readonly StudioWindow host;
    internal Button PickFocus {get;private set;}=null!;

    // A visible Game camera takes precedence in a split layout. Each
    // individual viewport also has its own menu action.
    private WorldView? CameraView(bool preferGame=true)=>host.Dock.Panels.Select(p=>p.Owner).OfType<WorldView>()
        .Where(v=>v.Area.IsAttachedToVisualTree() && v.Area.IsEffectivelyVisible && v.Settings.Shading==Shading.Lit)
        .OrderByDescending(v=>v.Game==preferGame).ThenByDescending(v=>v.LastPresented).FirstOrDefault();

    private Button FocusButton()
    {
        PickFocus=ActionButton("Pick focus in view",()=>s.Try(()=>
        {
            var view=CameraView() ?? throw new InvalidOperationException("Open a lit Scene or Game view first.");
            view.AimFocus();
        }),"Click a visible surface to set focus distance. In a split layout the Game view takes priority. Increase Radius mm to see depth of field.");
        PickFocus.HorizontalAlignment=HorizontalAlignment.Stretch;
        return PickFocus;
    }
}

internal sealed partial class WorldView
{
    private bool awaitingSurface;
    private ViewProbe? surfaceProbe;
    private ulong aimingLamp;
    private bool PickingSurface=>awaitingSurface || surfaceProbe!=null;
    internal bool PickingFocus=>PickingSurface && aimingLamp==0;
    internal bool PickingLight=>PickingSurface && aimingLamp!=0;
    private bool CanAim=>!disposed && !Failed && Loaded && session.Ready && !session.State.Playing &&
        Settings.Shading==Shading.Lit && session.LightPreview==null && session.EmitterPreview==null && Area.IsAttachedToVisualTree() &&
        Area.IsEffectivelyVisible && Displayed==CameraVersion && Shown.Stamp==session.Project.State.Revision;

    internal void AimFocus()=>BeginAim(0);

    internal void AimLight(ulong id,string expected)
    {
        if (id==0 || !session.Tools.LampProfile(expected,id).IsSpot)
            throw new InvalidOperationException("Choose a spotlight first.");
        BeginAim(id);
    }

    private void BeginAim(ulong lamp)
    {
        if (!CanAim) throw new InvalidOperationException("Wait for a current lit frame in Edit mode.");
        CancelGesture();
        ResetPicks();
        Area.Focus();
        aimingLamp=lamp;
        awaitingSurface=true;
        action.Text=(lamp==0 ? "Focus distance" : "Aim spotlight")+"     Click a surface     Esc to cancel";
        actionBox.IsVisible=true;
    }

    private void CancelAim()
    {
        if (!PickingSurface) return;
        awaitingSurface=false;
        if (surfaceProbe!=null)
        {
            surfaceProbe.Done.TrySetCanceled();
            surfaceProbe=null;
            ResetPicks();
        }
        actionBox.IsVisible=false;
    }

    private async Task AimAt(Vector2 uv)
    {
        awaitingSurface=false;
        actionBox.IsVisible=false;
        if (!CanAim) return;
        var probe=new ViewProbe(false);
        var lamp=aimingLamp;
        var task=Pick(uv,probe,allowGame:true);
        surfaceProbe=probe;
        SurfaceHit hit;
        try {hit=await task;}
        catch (InvalidOperationException) when (!CanAim || surfaceProbe!=probe) {return;}
        finally {if (surfaceProbe==probe) surfaceProbe=null;}
        lock (session.Tools.Commands)
        {
            if (!CanAim || hit.Camera!=CameraVersion || hit.Stamp!=session.Project.State.Revision ||
                hit!=LastPick) return;
            if (lamp!=0)
            {
                AimSpotlight(lamp,hit);
                return;
            }
            // The lens uses distance along the optical axis. Euclidean
            // distance to an off-center hit would focus behind the subject.
            float depth=hit.Point.Depth;
            if (hit.Object==0 || depth is not (>=.05f and <=10000))
            {
                session.Report("No surface in focus range. Pick a visible mesh.");
                return;
            }
            var tools=session.Tools;
            var expected=tools.Status().Revision;
            var value=tools.Lighting(expected).Settings;
            if (value.FocusDistance!=depth)
                session.Edit((editor,_)=>editor.SetLighting(expected,value with {FocusDistance=depth}));
            string note=value.ApertureRadius==0 ? "   ·   Increase Radius mm for depth of field" : "";
            session.Report($"Focus distance {depth:0.###} m"+note);
        }
    }
}

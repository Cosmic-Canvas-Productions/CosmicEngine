using System.Numerics;
using System.Windows;

namespace Cosmic.Studio;

public partial class Shell
{
    private Window? probeWindow;
    private ProbeForm? probe;
    internal ProbeLines? ProbeLayer { get; private set; }

    private void OpenProbe()=>Act(()=>
    {
        if (probeWindow!=null)
        {
            if (probeWindow.WindowState==WindowState.Minimized) probeWindow.WindowState=WindowState.Normal;
            probeWindow.Activate();
            return;
        }
        var form=AttachProbe();
        try
        {
            var window=Popup(form,"Physics probe   |   "+title,546,778,true);
            window.MinWidth=Math.Min(487,window.Width);
            window.MinHeight=Math.Min(495,window.Height);
            probeWindow=window;
            window.Closed+=(_,_)=>DetachProbe();
            window.StateChanged+=(_,_)=>DrawProbe();
            window.Show();
        }
        catch { DetachProbe(); throw; }
    });

    internal ProbeForm AttachProbe()
    {
        if (probe!=null) throw new InvalidOperationException("The physics probe is already open.");
        probe=new ProbeForm(UseProbe,DrawProbe);
        ProbeLayer=new ProbeLines();
        Overlay.Children.Add(ProbeLayer);
        SyncProbe();
        return probe;
    }

    internal void DetachProbe()
    {
        if (ProbeLayer!=null) Overlay.Children.Remove(ProbeLayer);
        ProbeLayer=null;
        probe=null;
        probeWindow=null;
    }

    private bool ProbeFrame=>bitmap!=null && shown.Stamp==state.Revision && displayedVersion==cameraVersion;

    private void SyncProbe()
    {
        if (probe==null) return;
        probe.Update(state,player.Stream.Running,selected!=0 && objects.ContainsKey(selected),ProbeFrame);
        DrawProbe();
    }

    private void DrawProbe()
    {
        if (ProbeLayer is not { } layer) return;
        if (probe?.Mark is not { } mark || probeWindow?.WindowState==WindowState.Minimized ||
            !state.Playing || player.Stream.Running || !ProbeFrame || state.Revision!=probe.Revision)
        {
            layer.Clear();
            return;
        }
        if (layer.Width!=Viewport.ActualWidth) layer.Width=Viewport.ActualWidth;
        if (layer.Height!=Viewport.ActualHeight) layer.Height=Viewport.ActualHeight;
        layer.Update(Region(),shown.Camera,mark);
    }

    private void UseProbe(ProbeAction action)
    {
        if (probe is not { } form || closed) return;
        int total=0,count=0;
        Span<ProbeHit> contacts=stackalloc ProbeHit[64];
        ProbeRequest request=default;
        FrozenPath? flight=null;
        if (action is ProbeAction.Run or ProbeAction.Step) request=form.ReadRequest();
        lock (tools.Commands)
        {
            if (!state.Playing || player.Stream.Running || project.State!=state || state.Revision!=form.Revision)
            {
                RefreshScene(false);
                throw new InvalidOperationException("The simulation changed. Pause, check the tick and try again.");
            }
            var stamp=state.Revision;
            if (action==ProbeAction.Above)
            {
                if (selected==0) throw new InvalidOperationException("Select an object first.");
                var subject=project.Find(selected);
                if (form.FollowingPath) form.UseOrigin(selected,subject.World.Translation,subject.Body);
                else form.Place(subject.World.Translation+1.5f*Vector3.UnitY,-3*Vector3.UnitY);
                return;
            }
            if (action==ProbeAction.Velocity)
            {
                if (selected==0 || !project.TryReadBody(stamp,selected,out var pose) || pose.Suspended)
                    throw new InvalidOperationException("Select a body in the simulation to copy its velocity.");
                form.UseVelocity(pose.LinearVelocity);
                return;
            }
            if (action==ProbeAction.Center)
            {
                if (!ProbeFrame) throw new InvalidOperationException("Wait for the camera to settle.");
                var pose=shown.Camera;
                form.Place(pose.Eye,(pose.Target-pose.Eye)*2);
                return;
            }
            if (action==ProbeAction.Inspect)
            {
                if (form.Highlight is { } marked) SelectObject(marked.Id);
                return;
            }
            if (action==ProbeAction.Step)
            {
                // Step only an already successful, unchanged query at this exact
                // revision. An intervening command never advances a second tick.
                if (form.Mark is not { } mark || request!=mark.Request)
                    throw new InvalidOperationException("Run the query before stepping.");
                try { tools.Step(tools.Status().Revision); }
                finally { RefreshScene(false); }
                ReadLive();
                stamp=state.Revision;
            }
            if (request.Path!=null) flight=FrozenPath.Predict(project,stamp,request);
            else if (request.Shape is { } collider)
            {
                var query=new ShapeQuery(collider,request.Origin,request.Travel,request.Rotation,
                    request.Ignore,request.Mask,request.Sensors);
                Span<ShapeHit> hits=stackalloc ShapeHit[contacts.Length];
                var results=project.QueryAll(stamp,query,hits);
                total=results.Total;
                foreach (ref readonly var hit in hits[..results.Count])
                    contacts[count++]=new(hit.ObjectId,hit.Point,hit.Normal,hit.Fraction,hit.Depth,hit.Sensor);
            }
            else
            {
                var ray=new PhysicsRay(request.Origin,request.Travel,request.Ignore,request.Mask,request.Sensors);
                Span<PhysicsHit> hits=stackalloc PhysicsHit[1];
                project.Raycast(stamp,[ray],hits);
                if (hits[0] is { Hit:true } hit)
                {
                    contacts[0]=new(hit.ObjectId,hit.Point,hit.Normal,hit.Fraction,0,hit.Sensor);
                    total=count=1;
                }
            }
        }
        if (flight!=null) form.ShowPath(request,flight,objects);
        else form.ShowResult(request,contacts[..count],total,objects);
    }
}

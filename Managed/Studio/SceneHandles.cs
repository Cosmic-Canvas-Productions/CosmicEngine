using System.Numerics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;

namespace Cosmic.Studio;

public partial class Shell
{
    private readonly Handles handles=new() { IsHitTestVisible=false };
    private readonly ColliderLines colliderLines=new() { IsHitTestVisible=false };
    private bool showCollider=true;
    private Tool tool;
    private Manipulator? gesture;
    private DragPose preview;
    private int activeAxis=-2;
    private Matrix4x4 parentMatrix;
    private string? gestureRevision;

    private void BindHandles()
    {
        Overlay.Children.Add(colliderLines);
        Overlay.Children.Add(handles);
        ColliderTool.Click+=(_,_)=>
        {
            showCollider=!showCollider;
            Tint(ColliderTool,showCollider);
            PreviewBody();
        };
        Tint(ColliderTool,showCollider);
        PointerTool.Click+=(_,_)=>Choose(Tool.Select);
        MoveTool.Click+=(_,_)=>Choose(Tool.Move);
        TurnTool.Click+=(_,_)=>Choose(Tool.Rotate);
        ScaleTool.Click+=(_,_)=>Choose(Tool.Scale);
        Choose(Tool.Select);
    }

    private void Choose(Tool mode)
    {
        if (mode==Tool.Scale && inspected?.Body!=null) return;
        CancelGesture();
        tool=mode;
        if (game && !state.Playing) SetMode(false);
        Tint(PointerTool,mode==Tool.Select);
        Tint(MoveTool,mode==Tool.Move);
        Tint(TurnTool,mode==Tool.Rotate);
        Tint(ScaleTool,mode==Tool.Scale);
        SelectionRing();
    }

    private void SelectionRing()
    {
        var region=Region();
        if (handles.Width!=Viewport.ActualWidth) handles.Width=Viewport.ActualWidth;
        if (handles.Height!=Viewport.ActualHeight) handles.Height=Viewport.ActualHeight;
        Matrix4x4? world=null;
        if (!game && !state.Playing && bitmap!=null && inspected is { } item)
            world=gesture==null ? item.World : preview.Local*parentMatrix;
        handles.Update(region,shown.Camera,tool,world,activeAxis);
        PreviewBody();
        SyncProbe();
    }

    private void PreviewBody()
    {
        if (!showCollider || game || state.Playing || bitmap==null || inspected is not { } item ||
            shown.Stamp!=state.Revision || displayedVersion!=cameraVersion)
        {
            colliderLines.Clear();
            return;
        }
        var world=gesture==null ? item.World : preview.Local*parentMatrix;
        Collider shape;
        bool sensor;
        bool pending=bodyEditor?.Id==item.Id && bodyEditor.Pending;
        if (pending)
        {
            if (!bodyEditor!.Preview(ref world,out shape,out sensor)) { colliderLines.Clear(); return; }
        }
        else if (item.Body is { } body)
        {
            shape=body.Shape;
            sensor=(body.Flags&BodyFlags.Sensor)!=0;
        }
        else { colliderLines.Clear(); return; }
        if (colliderLines.Width!=Viewport.ActualWidth) colliderLines.Width=Viewport.ActualWidth;
        if (colliderLines.Height!=Viewport.ActualHeight) colliderLines.Height=Viewport.ActualHeight;
        colliderLines.Update(Region(),shown.Camera,world,shape,sensor,pending);
    }

    internal bool BeginGesture(Vector2 cursor)
    {
        if (game || state.Playing || gesture!=null || inspected is not { } item || drag!=null ||
            shown.Stamp!=state.Revision || displayedVersion!=cameraVersion) return false;
        if (item.Body!=null && tool==Tool.Scale) return false;
        int axis=handles.Hit(cursor);
        if (axis< -1) return false;
        Act(()=>
        {
            lock (tools.Commands)
            {
                if (project.State.Revision!=state.Revision) throw new InvalidOperationException("The selected object changed");
                parentMatrix=item.Parent==0 ? Matrix4x4.Identity : project.Find(item.Parent).World;
            }
            gesture=new Manipulator(handles.Camera,item,parentMatrix,tool,axis,cursor);
            activeAxis=axis;
            gestureRevision=stamp.Revision;
            preview=new(state.Revision,item.Id,item.Local);
            InvalidateCamera(false);
            handles.Hover(axis);
        });
        return true;
    }

    internal void UpdateGesture(Vector2 cursor,bool snap)
    {
        if (gesture==null)
        {
            handles.Hover(handles.Hit(cursor));
            return;
        }
        var local=gesture.Evaluate(cursor,snap,out var label);
        if (local==preview.Local) return;
        preview=preview with { Local=local };
        Feedback.Text=label+"     ·     Ctrl to snap     ·     Esc to cancel";
        Feedback.ToolTip=Feedback.Text;
        dirty=true;
        RequestView();
        SelectionRing();
    }

    internal void CommitGesture()
    {
        if (gesture==null || inspected is not { } item) return;
        var local=preview.Local;
        string revision=gestureRevision!;
        CancelGesture();
        if (item.Local==local) return;
        Change(()=>CommitPose(revision,item.Id,item.Parent,local),tool+"   ·   "+objects[item.Id].Label);
    }

    internal void CancelGesture()
    {
        if (gesture==null) return;
        gesture=null;
        gestureRevision=null;
        activeAxis=-2;
        preview=default;
        if (Viewport.IsMouseCaptured) Viewport.ReleaseMouseCapture();
        InvalidateCamera(false);
        SelectionRing();
        Feedback.Text="Transform preview ended";
        Feedback.ToolTip=Feedback.Text;
    }
}

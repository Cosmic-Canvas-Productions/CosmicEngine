using System.Numerics;

namespace Cosmic.Studio;
internal sealed partial class WorldView
{
    private sealed partial class Gizmo
    {
        private static readonly Pen GridLine=new(Brush("#508b939d"),.75),Major=new(Brush("#888b939d"),1.15);
        private static readonly Pen CameraPen=new(Brush("#aad7fd"),1.45),LightPen=new(Brush("#ffcf72"),1.3);
        private static readonly Pen[] axes=AxisColors.Select(c=>new Pen(c,2)).ToArray();
        private static readonly Pen[] mutedAxes=[new(Brush("#aad4746e"),1),new(Brush("#aa7cd48f"),1),new(Brush("#aa67b4fa"),1)];
        private Vector2? center;
        private ulong handleObject;
        private ulong drawnCamera;
        private void DrawAxes(DrawingContext dc,Rect region)
        {
            var corner=new Vector2((float)region.Right-42,(float)region.Top+42);
            for (int i=0;i<3;i++)
            {
                var axis=Manipulator.Axis(i);
                var edge=corner+new Vector2(Vector3.Dot(axis,Camera.Right),-Vector3.Dot(axis,Camera.Up))*26;
                dc.DrawLine(axes[i],P(corner),P(edge));
                dc.DrawEllipse(AxisColors[i],null,P(edge),3,3);
            }
        }
        // Clip along the optical axis before projection. Otherwise a line
        // through the near plane folds back across the scene.
        private bool ClipLine(Vector3 a,Vector3 b,out Vector2 start,out Vector2 end)
        {
            float da=Camera.Depth(a),db=Camera.Depth(b);
            start=end=default;
            if (Math.Max(da,db)<.05f || Math.Min(da,db)>150) return false;
            start=Camera.Project(da is <.05f or >150 ? Vector3.Lerp(a,b,(Math.Clamp(da,.05f,150)-da)/(db-da)) : a);
            end=Camera.Project(db is <.05f or >150 ? Vector3.Lerp(a,b,(Math.Clamp(db,.05f,150)-da)/(da-db)) : b);
            return float.IsFinite(start.X+start.Y+end.X+end.Y);
        }
        private void Line(DrawingContext dc,Pen color,Vector3 a,Vector3 b)
        {
            if (ClipLine(a,b,out var start,out var end)) dc.DrawLine(color,P(start),P(end));
        }
        private void DrawGrid(DrawingContext dc)
        {
            var pivot=view.Shown.Camera.Target;
            int horizontal=0,vertical=2;
            if (view.Settings.Parallel && Math.Abs(Camera.Forward.Y)<.65f)
            {
                vertical=1;
                if (Math.Abs(Camera.Forward.X)>.7f) horizontal=2;
            }
            var h=Manipulator.Axis(horizontal);
            var v=Manipulator.Axis(vertical);
            float step=view.Settings.Metres;
            while (step<Camera.WorldUnits(pivot,10)) step*=2;
            int hx=(int)MathF.Round(Vector3.Dot(h,pivot)/step),vy=(int)MathF.Round(Vector3.Dot(v,pivot)/step);
            const int extent=48;
            for (int i=-extent;i<=extent;i++)
            {
                var a=h*((hx+i)*step)+v*(vy*step);
                var b=v*((vy+i)*step)+h*(hx*step);
                var top=v*(step*extent);
                var right=h*(step*extent);
                Line(dc,hx+i==0 ? mutedAxes[vertical] : (hx+i)%5==0 ? Major : GridLine,a-top,a+top);
                Line(dc,vy+i==0 ? mutedAxes[horizontal] : (vy+i)%5==0 ? Major : GridLine,b-right,b+right);
            }
        }
        private void DrawGuides(DrawingContext dc,SceneObject item,Matrix4x4 world,Tools.LightProfile profile)
        {
            if (item.Camera!=null && item.Id!=view.PreviewId)
            {
                var camera=FromObject(item with {World=world});
                var basis=new CameraPlane(camera,Vector2.Zero,1);
                var middle=camera.Eye+basis.Forward*1.35f;
                var half=basis.Up*(1.35f*MathF.Tan(camera.Fov*.5f));
                var side=basis.Right*(half.Length()*view.renderWidth/view.renderHeight);
                Span<Vector3> corners=[middle-half-side,middle+half-side,middle+half+side,middle-half+side];
                for (int i=0;i<4;i++)
                {
                    Line(dc,CameraPen,corners[i],corners[(i+1)%4]);
                    Line(dc,CameraPen,camera.Eye,corners[i]);
                }
                Line(dc,CameraPen,middle+half-side*.22f,middle+half*1.25f);
                Line(dc,CameraPen,middle+half+side*.22f,middle+half*1.25f);
            }
            if (item.Light!=null)
            {
                if (profile.IsSpot)
                {
                    var forward=Vector3.Normalize(-new Vector3(world.M31,world.M32,world.M33));
                    Beam(dc,world.Translation,forward,item.Light.Range,profile);
                }
                for (int axis=0;axis<3;axis++)
                {
                    if (!profile.IsSpot) Ring(dc,world.Translation,Manipulator.Axis(axis),item.Light.Range,LightPen);
                    if (item.Light.Radius>0) Ring(dc,world.Translation,Manipulator.Axis(axis),item.Light.Radius,LightPen);
                }
            }
        }
        private static readonly Pen CorePen=new(Brush("#baffdea0"),1);
        private void Beam(DrawingContext dc,Vector3 p,Vector3 axis,float range,Tools.LightProfile profile)
        {
            // Light range is radial. Draw the spherical cap even for a
            // 90-degree outer angle, where a flat cone base is undefined.
            Vector3 Ray(Vector3 across,float angle)=>p+range*(axis*MathF.Cos(angle)+across*MathF.Sin(angle));
            var u=Vector3.Normalize(Vector3.Cross(axis,Math.Abs(axis.Y)<.9f ? Vector3.UnitY : Vector3.UnitX));
            var v=Vector3.Cross(axis,u);
            float outer=profile.OuterRadians,inner=profile.InnerRadians;
            Ring(dc,p+axis*(range*MathF.Cos(outer)),axis,range*MathF.Sin(outer),LightPen);
            if (inner>0) Ring(dc,p+axis*(range*MathF.Cos(inner)),axis,range*MathF.Sin(inner),CorePen);
            Line(dc,CorePen,p,p+range*axis);
            foreach (var side in (ReadOnlySpan<Vector3>)[u,v,-u,-v])
            {
                var last=p+range*axis;
                for (int i=1;i<=16;i++)
                {
                    var edge=Ray(side,outer*i/16);
                    Line(dc,CorePen,last,edge);
                    last=edge;
                }
                Line(dc,LightPen,p,last);
            }
        }

        private void Ring(DrawingContext dc,Vector3 pivot,Vector3 normal,float radius,Pen pen,int handle=-1)
        {
            var u=Vector3.Normalize(Vector3.Cross(normal,Math.Abs(normal.Y)<.9f ? Vector3.UnitY : Vector3.UnitX));
            var v=Vector3.Cross(normal,u);
            var a=pivot+u*radius;
            const int resolution=64;
            for (int i=1;i<=resolution;i++)
            {
                var angle=MathF.Tau*i/resolution;
                var b=pivot+(MathF.Cos(angle)*u+MathF.Sin(angle)*v)*radius;
                if (ClipLine(a,b,out var first,out var last))
                {
                    dc.DrawLine(pen,P(first),P(last));
                    if (handle>=0) parts[count++]=new(handle,first,last);
                }
                a=b;
            }
        }
    }
}

using System.Numerics;

namespace Cosmic.Studio;

internal enum Tool { Select, Move, Rotate, Scale }

internal readonly struct CameraPlane
{
    internal readonly Vector3 Eye, Forward, Right, Up;
    private readonly Vector2 center;
    private readonly float focal,orthographicDistance;
    internal readonly float NearClip,FarClip;
    internal bool Parallel=>orthographicDistance>0;
    internal CameraPlane(Pose camera,Vector2 center,float height,bool orthographic=false,float width=0)
    {
        Eye=camera.Eye;
        Forward=Vector3.Normalize(camera.Target-camera.Eye);
        Right=Vector3.Normalize(Vector3.Cross(Forward,camera.Up));
        Up=Vector3.Cross(Right,Forward);
        this.center=center;
        NearClip=camera.NearClip;
        FarClip=camera.FarClip;
        float aspect=width>0 ? width/height : 1;
        float tangent=MathF.Tan(camera.Fov*.5f);
        focal=height*.5f/(tangent*camera.Fit(aspect));
        orthographicDistance=camera.OrthographicHeight>0 ? camera.OrthographicHeight/(2*tangent) :
            orthographic ? Vector3.Distance(camera.Target,camera.Eye) : 0;
    }

    internal bool InRange(Vector3 point)
    {
        float z=Depth(point);
        return z>=NearClip && z<=FarClip;
    }
    internal float Depth(Vector3 p) => Vector3.Dot(p-Eye,Forward);
    private float ProjectionDepth(Vector3 p)=>orthographicDistance>0 ? orthographicDistance : Depth(p);
    internal float WorldUnits(Vector3 p,float pixels) => pixels*ProjectionDepth(p)/focal;
    internal Vector2 Project(Vector3 p)
    {
        var relative=p-Eye;
        return center+new Vector2(Vector3.Dot(relative,Right),-Vector3.Dot(relative,Up))*(focal/ProjectionDepth(p));
    }
    internal Vector3 RayOrigin(Vector2 cursor)
    {
        if (orthographicDistance==0) return Eye;
        var offset=(cursor-center)*(orthographicDistance/focal);
        return Eye+Right*offset.X-Up*offset.Y;
    }
    internal Vector3 Ray(Vector2 cursor)
    {
        if (orthographicDistance!=0) return Forward;
        var uv=(cursor-center)/focal;
        return Vector3.Normalize(Forward+Right*uv.X-Up*uv.Y);
    }
    internal bool Intersect(Vector2 cursor,Vector3 origin,Vector3 normal,out Vector3 point)
    {
        var ray=Ray(cursor);
        float denom=Vector3.Dot(ray,normal);
        if (MathF.Abs(denom)<.0001f) { point=default; return false; }
        var start=RayOrigin(cursor);
        float t=Vector3.Dot(origin-start,normal)/denom;
        point=start+t*ray;
        return float.IsFinite(t) && InRange(point);
    }

    internal bool AxisParameter(Vector2 cursor,Vector3 origin,Vector3 axis,out float value)
    {
        var ray=Ray(cursor);
        float dot=Vector3.Dot(axis,ray);
        float denom=1-dot*dot;
        if (denom<.0001f) { value=0; return false; }
        var relative=origin-RayOrigin(cursor);
        value=(dot*Vector3.Dot(ray,relative)-Vector3.Dot(axis,relative))/denom;
        return float.IsFinite(value);
    }
}

internal readonly record struct AxisPart(int Axis,Vector2 Start,Vector2 End)
{
    internal float Distance(Vector2 p)
    {
        var line=End-Start;
        var length=line.LengthSquared();
        if (length<.001f) return Vector2.Distance(p,Start);
        float t=Math.Clamp(Vector2.Dot(p-Start,line)/length,0,1);
        return Vector2.Distance(p,Start+line*t);
    }
}

internal sealed class Manipulator
{
    private readonly CameraPlane camera;
    private readonly SceneObject item;
    private readonly Matrix4x4 parentInverse;
    private readonly int axis;
    private readonly Tool mode;
    private readonly Vector2 start;
    private readonly Vector3 pivot;
    private readonly Vector3 direction;
    private readonly Vector3 scale;
    private readonly Quaternion rotation;
    private readonly Vector3 grab;
    private readonly float firstDistance;
    private readonly Vector2 tangent;
    private readonly bool group;
    internal Matrix4x4 WorldDelta {get;private set;}=Matrix4x4.Identity;

    internal static Vector3 Axis(int index) => index switch { 0=>Vector3.UnitX, 1=>Vector3.UnitY, 2=>Vector3.UnitZ,
        _=>throw new ArgumentOutOfRangeException(nameof(index)) };
    // Translation uses world axes. Size and rotation use the object's axes.
    internal static Vector3 Direction(Matrix4x4 world,Tool tool,int index,bool localMove=false) => tool==Tool.Move && !localMove ?
        Axis(index) : Vector3.Normalize(Vector3.TransformNormal(Axis(index),world));

    internal Manipulator(CameraPlane camera,SceneObject item,Matrix4x4 parent,Tool mode,int axis,Vector2 pointer,
                         bool localMove=false,bool group=false)
    {
        this.group=group;
        this.camera=camera;
        this.item=item;
        this.axis=axis;
        this.mode=mode;
        start=pointer;
        pivot=item.World.Translation;
        if (!Matrix4x4.Invert(parent,out parentInverse)) throw new InvalidOperationException("Singular parent transform");
        direction=axis<0 ? camera.Forward : Direction(item.World,mode,axis,localMove);
        if (mode==Tool.Move && axis>=0 && !camera.AxisParameter(pointer,pivot,direction,out firstDistance))
            throw new InvalidOperationException("Orbit to see this axis from the side");
        if (mode==Tool.Rotate || (mode==Tool.Move && axis<0))
        {
            if (!camera.Intersect(pointer,pivot,direction,out grab))
                throw new InvalidOperationException("Orbit to view the handle from another angle");
        }
        if (mode==Tool.Rotate && (axis<0 || Vector3.DistanceSquared(pivot,grab)<1e-10f ||
            !group && !Matrix4x4.Decompose(item.Local,out scale,out rotation,out _)))
            throw new InvalidOperationException("Select a rotation arc on an object without shear");
        if (mode==Tool.Scale)
        {
            tangent=axis<0 ? Vector2.Normalize(new Vector2(1,-1)) :
                Vector2.Normalize(camera.Project(pivot+direction*camera.WorldUnits(pivot,64))-camera.Project(pivot));
            if (!float.IsFinite(tangent.X)) throw new InvalidOperationException("Scale axis points into the camera");
        }
    }

    internal Matrix4x4 Evaluate(Vector2 cursor,bool snap,out string label,float moveStep=.25f,
                                float angleStep=15,float scaleStep=.1f)
    {
        static float Grid(float n,float step) => MathF.Round(n/step)*step;
        var local=item.Local;
        WorldDelta=Matrix4x4.Identity;
        label="";
        if (Vector2.DistanceSquared(cursor,start)<1) return local;
        if (mode==Tool.Move)
        {
            Vector3 delta;
            if (axis<0)
            {
                if (!camera.Intersect(cursor,pivot,direction,out var at)) return local;
                delta=at-grab;
                if (snap) delta=new(Grid(delta.X,moveStep),Grid(delta.Y,moveStep),Grid(delta.Z,moveStep));
            }
            else
            {
                if (!camera.AxisParameter(cursor,pivot,direction,out var at)) return local;
                float offset=at-firstDistance;
                delta=direction*(snap ? Grid(offset,moveStep) : offset);
            }
            if (delta.LengthSquared()<1e-12f) return local;
            local.Translation+=Vector3.TransformNormal(delta,parentInverse);
            WorldDelta=Matrix4x4.CreateTranslation(delta);
            var position=pivot+delta;
            label=FormattableString.Invariant($"World   {position.X:0.###}     {position.Y:0.###}     {position.Z:0.###}  m");
        }
        else if (mode==Tool.Rotate)
        {
            if (!camera.Intersect(cursor,pivot,direction,out var at) || Vector3.DistanceSquared(pivot,at)<1e-10f) return local;
            var first=Vector3.Normalize(grab-pivot);
            var second=Vector3.Normalize(at-pivot);
            float angle=MathF.Atan2(Vector3.Dot(direction,Vector3.Cross(first,second)),Vector3.Dot(first,second));
            if (snap) angle=Grid(angle,MathF.PI*(angleStep/180));
            if (MathF.Abs(angle)<1e-6f) return local;
            if (group)
            {
                WorldDelta=Matrix4x4.CreateTranslation(-pivot)*Matrix4x4.CreateFromAxisAngle(direction,angle)*
                    Matrix4x4.CreateTranslation(pivot);
                local=item.World*WorldDelta*parentInverse;
            }
            else
            {
                local=Matrix4x4.CreateScale(scale)*Matrix4x4.CreateFromAxisAngle(Axis(axis),angle)*
                    Matrix4x4.CreateFromQuaternion(rotation);
                local.Translation=item.Local.Translation;
            }
            label=FormattableString.Invariant($"Rotate   {angle*180/MathF.PI:0.##}°");
        }
        else if (mode==Tool.Scale)
        {
            float factor=1+Vector2.Dot(cursor-start,tangent)/82;
            factor=Math.Clamp(snap ? Grid(factor,scaleStep) : factor,.01f,100);
            if (MathF.Abs(factor-1)<1e-6f) return local;
            var change=axis<0 ? new Vector3(factor) : Vector3.One+Axis(axis)*(factor-1);
            if (group)
            {
                var along=direction*(factor-1);
                // A rank-one update stretches along the displayed world
                // axis without scaling perpendicular offsets.
                var stretch=axis<0 ? Matrix4x4.CreateScale(factor) : new Matrix4x4(
                    1+along.X*direction.X,along.X*direction.Y,along.X*direction.Z,0,
                    along.Y*direction.X,1+along.Y*direction.Y,along.Y*direction.Z,0,
                    along.Z*direction.X,along.Z*direction.Y,1+along.Z*direction.Z,0,
                    0,0,0,1);
                WorldDelta=Matrix4x4.CreateTranslation(-pivot)*stretch*Matrix4x4.CreateTranslation(pivot);
                local=item.World*WorldDelta*parentInverse;
            }
            else local=Matrix4x4.CreateScale(change)*item.Local;
            label=FormattableString.Invariant($"Scale   {factor:0.###} ×");
        }
        return local;
    }
}

using Cosmic.Studio;
using System.Numerics;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void HandlesTest()
    {
        var random=new Random(7312);
        float Sample() => (float)random.NextDouble();
        Vector3 Position() => new(Sample()*2-1,Sample()*2-1,Sample()*2-1);
        Matrix4x4 Spin() => Matrix4x4.CreateFromYawPitchRoll(Sample()*6,Sample()*6,Sample()*6);
        Matrix4x4 Pose() => Matrix4x4.CreateScale(Vector3.One+Position()*.45f)*Spin()*Matrix4x4.CreateTranslation(Position());
        int motions=0,turns=0,scales=0;
        float maxError=0;
        for (int i=0;i<4096;i++)
        {
            var local=Pose();
            var parent=Pose();
            var world=local*parent;
            var pivot=world.Translation;
            var item=new SceneObject(3,1,"Child",local,world,null,null,null,[]);
            int axis=i%3;
            var camera=new CameraPlane(new(new(4,4,6),pivot,Vector3.UnitY,.82f),new(700,412),720);
            var center=camera.Project(pivot);
            Require(Vector2.Distance(center,new(700,412))<.001f,"Wrong center for the letterboxed view");
            var direction=Manipulator.Axis(axis);
            var grab=pivot+direction*.22f;
            var press=camera.Project(grab);
            var move=new Manipulator(camera,item,parent,Tool.Move,axis,press);
            float amount=Sample()*2-1;
            var result=move.Evaluate(camera.Project(grab+direction*amount),false,out _);
            var target=pivot+direction*amount;
            var distance=Vector3.Distance((result*parent).Translation,target);
            if (Vector2.Distance(press,camera.Project(grab+direction*amount))>=1)
            {
                maxError=Math.Max(maxError,distance);
                Require(distance<.0005f,"Translation under non-uniform parent drifted");
                motions++;
            }
            Require(move.Evaluate(press,true,out _)==local,"Click without motion changed the pose");
            var snapped=move.Evaluate(camera.Project(grab+direction*.36f),true,out _)*parent;
            Require(Vector3.Distance(snapped.Translation,pivot+direction*.25f)<.0002f,"Translation snap changed axes");
            var plane=new Manipulator(camera,item,parent,Tool.Move,-1,center);
            var point=pivot+camera.Right*.4f+camera.Up*.3f;
            var shifted=plane.Evaluate(camera.Project(point),false,out _)*parent;
            Require(Vector3.Distance(shifted.Translation,point)<.0003f,"Free move left the camera plane");
            var scale=new Manipulator(camera,item,parent,Tool.Scale,-1,center);
            var resized=scale.Evaluate(center+Vector2.Normalize(new Vector2(1,-1))*82,true,out _);
            Require(resized.Translation==local.Translation &&
                Vector3.Distance(Vector3.TransformNormal(direction,resized),2*Vector3.TransformNormal(direction,local))<1e-4f,
                "Scale moved the origin or lost the local basis");
            scales++;
            var normal=Manipulator.Direction(world,Tool.Rotate,axis);
            if (Math.Abs(Vector3.Dot(camera.Forward,normal))<.1f) continue;
            var radial=Vector3.Normalize(Vector3.Cross(normal,Math.Abs(normal.Y)<.8f?Vector3.UnitY:Vector3.UnitX));
            var arc=new Manipulator(camera,item,parent,Tool.Rotate,axis,camera.Project(pivot+radial));
            var end=Vector3.TransformNormal(radial,Matrix4x4.CreateFromAxisAngle(normal,.28f));
            var rotated=arc.Evaluate(camera.Project(pivot+end),true,out _);
            var initial=Vector3.Normalize(Vector3.TransformNormal(Manipulator.Axis((axis+1)%3),local));
            var after=Vector3.Normalize(Vector3.TransformNormal(Manipulator.Axis((axis+1)%3),rotated));
            Require(rotated.Translation==local.Translation &&
                MathF.Abs(Vector3.Dot(initial,after)-MathF.Cos(MathF.PI/12))<.0001f,"Rotation or angular snap drifted");
            turns++;
        }
        Console.WriteLine($"Projected handles motions={motions} turns={turns} scales={scales} maxDisplacementError={maxError}");
    }
}

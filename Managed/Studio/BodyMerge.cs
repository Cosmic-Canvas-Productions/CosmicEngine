using System.Numerics;

namespace Cosmic.Studio;

public partial class Shell
{
    // Review coupled quantities together. Independent changes, including
    // different mask bits and vector axes, can be accepted without asking
    // either writer to retype a value.
    private static BodyDefinition MergeBody(BodyDefinition basis,BodyDefinition live,BodyDefinition draft,
                                            ReviewFields review)
    {
        float NumberField(string label,float a,float b,float c) => a==c ? b : review.Changed(label,a,b,c);
        Vector3 Vector(string label,Vector3 a,Vector3 b,Vector3 c)
        {
            for (int i=0; i<3; ++i)
                if (a[i]!=c[i]) b[i]=review.Changed(label+" "+"XYZ"[i],a[i],b[i],c[i]);
            return b;
        }

        Collider Shape()
        {
            var a=basis.Shape;
            var b=live.Shape;
            var c=draft.Shape;
            if (a==c) return b;
            if (a.Type!=b.Type || a.Type!=c.Type)
            {
                if (b!=a && b!=c) review.Add("Collider",Dimensions(b),Dimensions(c));
                return c;
            }
            return a.Type switch
            {
                ColliderKind.Box=>Collider.Box(Vector("Half size",a.Size,b.Size,c.Size)),
                ColliderKind.Sphere=>Collider.Sphere(NumberField("Radius",a.Size.X,b.Size.X,c.Size.X)),
                ColliderKind.Capsule=>Collider.Capsule(NumberField("Radius",a.Size.X,b.Size.X,c.Size.X),
                    NumberField("Half length",a.Size.Y,b.Size.Y,c.Size.Y)),
                _=>throw new InvalidOperationException("Unknown collider")
            };
        }

        // A change of motion can invalidate mass, velocity and flags.
        // Never reinterpret a draft mass or angular speed as static data.
        var shape=Shape();
        static bool SameMotion(BodyDefinition a,BodyDefinition b) =>
            a.Motion==b.Motion && a.Mass==b.Mass && a.Flags==b.Flags &&
            a.LinearVelocity==b.LinearVelocity && a.AngularVelocity==b.AngularVelocity;
        BodyDefinition Rebuild(BodyMotion motion,float mass) => motion switch
        {
            BodyMotion.Static=>BodyDefinition.Static(shape),
            BodyMotion.Kinematic=>BodyDefinition.Kinematic(shape),
            BodyMotion.Dynamic=>BodyDefinition.Dynamic(shape,mass),
            _=>throw new InvalidOperationException("Unknown body motion")
        };
        BodyDefinition result;
        if (basis.Motion!=draft.Motion || basis.Motion!=live.Motion)
        {
            bool writing=!SameMotion(basis,draft);
            if (writing && !SameMotion(basis,live) && !SameMotion(live,draft))
                review.Add("Motion and velocity",MotionDetails(live),MotionDetails(draft));
            var source=writing ? draft : live;
            result=Rebuild(source.Motion,source.Mass) with
            {
                Flags=source.Flags, LinearVelocity=source.LinearVelocity, AngularVelocity=source.AngularVelocity
            };
        }
        else
        {
            const BodyFlags contact=BodyFlags.Sensor|BodyFlags.Continuous;
            var flags=live.Flags;
            if ((basis.Flags&contact)!=(draft.Flags&contact))
            {
                if ((live.Flags&contact)!=(basis.Flags&contact) && (live.Flags&contact)!=(draft.Flags&contact))
                    review.Add("Collision",ContactMode(live.Flags),ContactMode(draft.Flags));
                flags=(flags&~contact)|(draft.Flags&contact);
            }
            if (((draft.Flags^basis.Flags)&BodyFlags.NeverSleep)!=0)
                flags=(flags&~BodyFlags.NeverSleep)|(draft.Flags&BodyFlags.NeverSleep);
            Vector3 linear, angular;
            if (((basis.Flags^draft.Flags)&BodyFlags.StartSuspended)!=0)
                flags=(flags&~BodyFlags.StartSuspended)|(draft.Flags&BodyFlags.StartSuspended);
            if ((flags&BodyFlags.StartSuspended)!=0)
            {
                // Starting outside the solver requires both velocities
                // to be zero. Review a concurrent launch before clearing
                // it. Keep independent changes to the collider and mass.
                bool LaunchChanged(BodyDefinition other) =>
                    (other.LinearVelocity!=basis.LinearVelocity && other.LinearVelocity!=Vector3.Zero) ||
                    (other.AngularVelocity!=basis.AngularVelocity && other.AngularVelocity!=Vector3.Zero);
                if (LaunchChanged(live) || LaunchChanged(draft))
                {
                    review.Add("Initial motion",LaunchDetails(live),LaunchDetails(draft));
                    const BodyFlags launch=BodyFlags.StartSuspended|BodyFlags.LockRotation;
                    flags=(flags&~launch)|(draft.Flags&launch);
                    linear=draft.LinearVelocity;
                    angular=draft.AngularVelocity;
                }
                else
                {
                    if (((basis.Flags^draft.Flags)&BodyFlags.LockRotation)!=0)
                        flags=(flags&~BodyFlags.LockRotation)|(draft.Flags&BodyFlags.LockRotation);
                    linear=angular=Vector3.Zero;
                }
            }
            else
            {
                linear=Vector("Velocity",basis.LinearVelocity,live.LinearVelocity,draft.LinearVelocity);
                if (((basis.Flags^live.Flags | basis.Flags^draft.Flags)&BodyFlags.LockRotation)!=0)
                {
                    static bool SameSpin(BodyDefinition a,BodyDefinition b)=>
                        ((a.Flags^b.Flags)&BodyFlags.LockRotation)==0 && a.AngularVelocity==b.AngularVelocity;
                    bool writing=!SameSpin(basis,draft);
                    if (writing && !SameSpin(basis,live) && !SameSpin(live,draft))
                        review.Add("Rotation",SpinDetails(live),SpinDetails(draft));
                    var source=writing ? draft : live;
                    angular=source.AngularVelocity;
                    flags=(flags&~BodyFlags.LockRotation)|(source.Flags&BodyFlags.LockRotation);
                }
                else angular=Vector("Spin",basis.AngularVelocity,live.AngularVelocity,draft.AngularVelocity);
            }
            result=Rebuild(live.Motion,NumberField("Mass",basis.Mass,live.Mass,draft.Mass)) with
            {
                Flags=flags, LinearVelocity=linear, AngularVelocity=angular
            };
        }
        uint changed=basis.Mask^draft.Mask;
        return result with
        {
            Mask=(live.Mask&~changed)|(draft.Mask&changed),
            Layer=basis.Layer==draft.Layer ? live.Layer : review.Changed("Layer",basis.Layer,live.Layer,draft.Layer),
            Friction=NumberField("Friction",basis.Friction,live.Friction,draft.Friction),
            Restitution=NumberField("Bounce",basis.Restitution,live.Restitution,draft.Restitution),
            LinearDamping=NumberField("Linear damping",basis.LinearDamping,live.LinearDamping,draft.LinearDamping),
            AngularDamping=NumberField("Angular damping",basis.AngularDamping,live.AngularDamping,draft.AngularDamping),
            GravityFactor=NumberField("Gravity",basis.GravityFactor,live.GravityFactor,draft.GravityFactor)
        };
    }

    private static string Dimensions(Collider shape) => shape.Type switch
    {
        ColliderKind.Box=>"Box   "+Triplet(shape.Size*2)+" m",
        ColliderKind.Sphere=>"Sphere   r "+Num(shape.Size.X)+" m",
        ColliderKind.Capsule=>"Capsule   r "+Num(shape.Size.X)+"   h "+Num(2*(shape.Size.X+shape.Size.Y))+" m",
        _=>"Unknown collider"
    };
    private static string ContactMode(BodyFlags flags) => (flags&BodyFlags.Sensor)!=0 ? "Sensor" :
        (flags&BodyFlags.Continuous)!=0 ? "Continuous" : "Solid";
    private static string SpinDetails(BodyDefinition value) =>
        (value.Flags&BodyFlags.LockRotation)!=0 ? "Locked" : Triplet(value.AngularVelocity)+" rad/s";
    private static string LaunchDetails(BodyDefinition value) =>
        (value.Flags&BodyFlags.StartSuspended)!=0 ? "Start suspended" : Triplet(value.LinearVelocity)+" m/s   "+SpinDetails(value);
    private static string MotionDetails(BodyDefinition value) =>
        value.Motion+"   "+ContactMode(value.Flags)+"   "+Num(value.Mass)+" kg   "+
        LaunchDetails(value)+
        ((value.Flags&BodyFlags.NeverSleep)!=0 ? "   Always awake" : "");
}

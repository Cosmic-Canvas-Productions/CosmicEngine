using System.Numerics;

namespace Cosmic;

/// <summary>Portable rigid body state. Shape, mass and collision policy come from the destination.</summary>
public readonly record struct BodyContinuation(BodyMotion Motion,Vector3 Position,Quaternion Rotation,
    Vector3 LinearVelocity,Vector3 AngularVelocity,bool Suspended)
{
    /// <summary>A dynamic body under scripted kinematic control at the save boundary.</summary>
    public bool Driven { get; init; }
    public Matrix4x4 Transform
    {
        get
        {
            var pose=Matrix4x4.CreateFromQuaternion(Quaternion.Normalize(Rotation));
            pose.Translation=Position;
            return pose;
        }
    }

    internal static void RequirePose(Vector3 position,Quaternion rotation)
    {
        if (!(MathF.Abs(position.X)<=100000 && MathF.Abs(position.Y)<=100000 && MathF.Abs(position.Z)<=100000) ||
            rotation.LengthSquared() is not (>=0.999f and <=1.001f))
            throw new InvalidDataException("A saved pose requires a finite position within 100 km and a unit rotation");
    }

    internal void Validate()
    {
        RequirePose(Position,Rotation);
        if ((uint)Motion>(uint)BodyMotion.Dynamic || (Driven && (Motion!=BodyMotion.Dynamic || Suspended)) ||
            ((Motion!=BodyMotion.Dynamic || Suspended) && (LinearVelocity!=default || AngularVelocity!=default)) ||
            !PhysicsWorld.WithinSpeed(LinearVelocity,1000) || !PhysicsWorld.WithinSpeed(AngularVelocity,200))
            throw new InvalidDataException("Invalid body motion or saved velocity");
    }

    internal void RequireCompatible(BodyMotion motion,BodyFlags flags)
    {
        Validate();
        if (motion!=Motion || ((flags&BodyFlags.LockRotation)!=0 && AngularVelocity!=default))
            throw new InvalidDataException("The saved motion conflicts with the destination body");
    }

    public void Write(StateWriter writer)
    {
        Validate();
        // Keep the original payload (and exact size) for ordinary bodies.
        writer.Write(Driven ? (byte)2 : (byte)1);
        writer.Write((byte)Motion);
        writer.Write(Position);
        writer.Write(Rotation);
        writer.Write(LinearVelocity);
        writer.Write(AngularVelocity);
        writer.Write(Suspended);
    }

    public static BodyContinuation Read(ref StateReader reader)
    {
        var source=reader;
        byte version=source.ReadByte();
        if (version is not (1 or 2)) throw new InvalidDataException("Unknown body continuation version");
        var state=new BodyContinuation((BodyMotion)source.ReadByte(),source.ReadVector3(),source.ReadQuaternion(),
            source.ReadVector3(),source.ReadVector3(),source.ReadBoolean()) { Driven=version==2 };
        state.Validate();
        reader=source;
        return state;
    }
}

internal sealed unsafe partial class PhysicsWorld
{
    private Dictionary<ulong,(BodyContinuation State,Matrix4x4 Reference)>? restored;

    internal void RestoreBody(ulong id,in BodyContinuation state,Matrix4x4 reference)
    {
        if (pending==null || !byId.TryGetValue(id,out int index))
            throw new InvalidOperationException("Register the body before restoring its state in OnStart");
        var definition=pending[index].Definition;
        state.RequireCompatible(definition.Motion,definition.Flags);
        if (!(restored??=[]).TryAdd(id,(state,reference)))
            throw new InvalidOperationException("Only one script can restore a body's state");
    }

    internal BodyContinuation CaptureBody(BodyHandle body)=>CaptureBody(Resolve(body));
    internal BodyContinuation CaptureBody(int index)
    {
        var motion=slots[index].Motion;
        ref readonly var pose=ref poses[index];
        bool velocity=motion==BodyMotion.Dynamic && !pose.Suspended;
        var state=new BodyContinuation(motion,pose.Position,pose.Rotation,velocity ? pose.LinearVelocity : default,
            velocity ? pose.AngularVelocity : default,pose.Suspended) { Driven=slots[index].Driven };
        state.Validate();
        return state;
    }

    internal void CheckSpawn(int body,in BodyContinuation state)
    {
        ref readonly var slot=ref slots[body];
        state.RequireCompatible(slot.Motion,slot.Flags);
    }
}

/// <summary>
/// Value-only continuation for a queued or active pool root. The next lifetime receives
/// a fresh handle and retains its original start pose, tag, age and current rigid motion.
/// A newly queued actor has NextAgeTicks zero and receives its ordinary first OnSpawn.
/// </summary>
public readonly record struct SpawnContinuation(ulong TemplateId,uint Tag,ulong NextAgeTicks,
    Vector3 StartPosition,Quaternion StartRotation,Vector3 Position,Quaternion Rotation,
    BodyMotion? Motion=null,Vector3 LinearVelocity=default,Vector3 AngularVelocity=default)
{
    public bool Driven { get; init; }
    internal BodyContinuation Body=>new(Motion ?? BodyMotion.Static,Position,Rotation,LinearVelocity,AngularVelocity,false)
        { Driven=Driven };
    internal void Validate()
    {
        if (TemplateId==0 || NextAgeTicks==ulong.MaxValue ||
            (NextAgeTicks==0 && (Driven || Position!=StartPosition || Rotation!=StartRotation ||
                LinearVelocity!=default || AngularVelocity!=default)))
            throw new InvalidDataException("Invalid saved spawn identity, age or queued pose");
        BodyContinuation.RequirePose(StartPosition,StartRotation);
        Body.Validate();
    }

    public void Write(StateWriter writer)
    {
        Validate();
        writer.Write(Driven ? (byte)2 : (byte)1);
        writer.Write(TemplateId);
        writer.Write(Tag);
        writer.Write(NextAgeTicks);
        writer.Write(StartPosition);
        writer.Write(StartRotation);
        writer.Write(Position);
        writer.Write(Rotation);
        writer.Write(Motion.HasValue);
        if (Motion is { } motion)
        {
            writer.Write((byte)motion);
            writer.Write(LinearVelocity);
            writer.Write(AngularVelocity);
        }
    }

    public static SpawnContinuation Read(ref StateReader reader)
    {
        var source=reader;
        byte version=source.ReadByte();
        if (version is not (1 or 2)) throw new InvalidDataException("Unknown spawn continuation version");
        var state=new SpawnContinuation(source.ReadUInt64(),source.ReadUInt32(),source.ReadUInt64(),
            source.ReadVector3(),source.ReadQuaternion(),source.ReadVector3(),source.ReadQuaternion()) { Driven=version==2 };
        if (source.ReadBoolean()) state=state with { Motion=(BodyMotion)source.ReadByte(),
            LinearVelocity=source.ReadVector3(),AngularVelocity=source.ReadVector3() };
        state.Validate();
        reader=source;
        return state;
    }
}

internal sealed unsafe partial class SpawnBook
{
    // Allocated only for a project that explicitly resumes live actors.
    // OnReady fills the map before fixed callbacks. Entries retire on activation.
    private Dictionary<int,SpawnContinuation>? resumptions;

    internal bool Resuming(int row)
    {
        int index=LiveSlot(row);
        return index>=0 && slots[index].AgeAtSpawn!=0;
    }

    internal bool TryResume(ObjectReference template,in SpawnContinuation state,PhysicsWorld? physics,
        out SpawnHandle handle)
    {
        handle=default;
        int pool=Find(template);
        if (pool<0 || pools[pool].Id!=state.TemplateId || pools[pool].Head<0) return false;
        state.Validate();
        int body=slots[pools[pool].Head].Body;
        if ((body>=0)!=state.Motion.HasValue)
            throw new InvalidDataException("The saved actor and its current template disagree about physics");
        if (body>=0) physics!.CheckSpawn(body,state.Body);
        if (!TrySpawn(template,state.StartPosition,state.StartRotation,state.Tag,out handle)) return false;
        if (state.NextAgeTicks!=0)
        {
            (resumptions??=[]).Add(handle.Index,state);
            slots[handle.Index].AgeAtSpawn=state.NextAgeTicks;
        }
        return true;
    }

    internal bool TryCapture(SpawnHandle handle,ulong tick,LogPhase phase,PhysicsWorld? physics,
        ReadOnlySpan<Native.Row> rows,out SpawnContinuation state)
    {
        state=default;
        var status=Status(handle);
        if (status is not (SpawnStatus.Queued or SpawnStatus.Active)) return false;
        ref readonly var slot=ref slots[handle.Index];
        if (status==SpawnStatus.Queued)
        {
            if (resumptions!=null && resumptions.TryGetValue(handle.Index,out state)) return true;
            BodyMotion? motion=slot.Body<0 ? null : physics!.CaptureBody(slot.Body).Motion;
            state=new(pools[slot.Pool].Id,slot.Tag,0,slot.Position,slot.Rotation,slot.Position,slot.Rotation,motion);
            return true;
        }
        if (Committing || (slot.Body>=0 && phase!=LogPhase.AfterPhysics))
            throw new InvalidOperationException("Sample a current physical spawn in AfterPhysics");
        ulong age=checked(slot.Age(tick)+1);
        if (slot.Body>=0)
        {
            var pose=physics!.CaptureBody(slot.Body);
            if (pose.Suspended) throw new InvalidOperationException("Active spawn body is suspended");
            state=new(pools[slot.Pool].Id,slot.Tag,age,slot.Position,slot.Rotation,
                pose.Position,pose.Rotation,pose.Motion,pose.LinearVelocity,pose.AngularVelocity) { Driven=pose.Driven };
        }
        else
        {
            var current=rows[slot.Row].Local;
            state=new(pools[slot.Pool].Id,slot.Tag,age,slot.Position,slot.Rotation,
                current.Translation,PhysicsWorld.Orientation(current));
        }
        state.Validate();
        return true;
    }
}

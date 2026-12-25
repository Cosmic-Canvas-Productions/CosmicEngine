using System.Numerics;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

namespace Cosmic;

internal enum PhysicsOp : uint
{
    Force=1, Impulse=2, Torque=3, AngularImpulse=4, LinearVelocity=5, AngularVelocity=6, KinematicTarget=7,
    Suspend=8, Resume=9, DriveKinematic=10, ReleaseDynamic=11, RestoreDrive=12, RestoreMotion=13,
    ForceAt=14, ImpulseAt=15
}

internal sealed class PhysicsHandle() : SafeHandleZeroOrMinusOneIsInvalid(true)
{
    internal void Adopt(nint value) => SetHandle(value);
    protected override bool ReleaseHandle()
    {
        PhysicsNative.cosmic_physics_close(handle);
        return true;
    }
}

internal static unsafe partial class PhysicsNative
{
    private const string Library = "CosmicPhysics";
    internal const uint Version = 5;

    [StructLayout(LayoutKind.Sequential)]
    internal struct Settings
    {
        public uint Version, Workers, Steps, Pairs, Constraints, Events, Scratch;
        public float Delta;
        public Vector3 Gravity;
        public uint Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Body
    {
        public ulong ObjectId;
        public BodyMotion Motion;
        public uint Shape;
        public BodyFlags Flags;
        public uint Layer, Mask;
        public Vector3 Size, Position;
        public Quaternion Rotation;
        public Vector3 Linear, Angular;
        public float Mass, Friction, Restitution, LinearDamping, AngularDamping, GravityFactor;
        public uint Reserved;
        public nint Geometry;
        public Vector3 ReferencePosition;
        public Quaternion ReferenceRotation;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Stamp
    {
        public ulong World, Tick;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Frame
    {
        public Stamp Stamp;
        public uint Bodies, Active, Events, ScratchPeak;
        public ulong ScratchFallbacks, BufferFallbacks;
        public uint Suspended, MembershipChanges;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Command
    {
        public uint Index;
        public PhysicsOp Op;
        public Vector3 Vector;
        public Quaternion Rotation;
    }

    internal static void Prepare()
    {
        if (IntPtr.Size!=8 || sizeof(Settings)!=48 || sizeof(Body)!=160 || sizeof(Frame)!=56 ||
            sizeof(Command)!=36 || sizeof(Contact)!=48 || sizeof(BodyPose)!=64 ||
            sizeof(PhysicsRay)!=40 || sizeof(PhysicsHit)!=40 || sizeof(ShapeQuery)!=72 || sizeof(ShapeHit)!=48 ||
            sizeof(CapsuleMove)!=80 || sizeof(CapsuleResult)!=112 || sizeof(PhysicsBudgetInfo)!=40 ||
            cosmic_physics_version()!=Version)
            throw new NotSupportedException("Incompatible Cosmic physics module");
        NativeBindings.Prepare(typeof(PhysicsNative));
    }

    internal static void Check(int code)
    {
        if (code==0) return;
        string message=Marshal.PtrToStringUTF8(cosmic_physics_error()) ?? "Physics module failed";
        ulong owner=cosmic_physics_error_object();
        uint command=cosmic_physics_error_command();
        cosmic_physics_error_budget(out var budget);
        if (budget.Exhausted!=PhysicsBudget.None)
            throw new PhysicsCapacityException(message,budget,owner,command);
        throw new PhysicsException(message,owner,command);
    }

    [LibraryImport(Library)] private static partial void cosmic_physics_error_budget(out PhysicsBudgetInfo result);
    [LibraryImport(Library)] private static partial uint cosmic_physics_version();
    [LibraryImport(Library)] private static partial nint cosmic_physics_error();
    [LibraryImport(Library)] private static partial ulong cosmic_physics_error_object();
    [LibraryImport(Library)] private static partial uint cosmic_physics_error_command();
    [LibraryImport(Library)] internal static partial int cosmic_physics_open(
        Settings* settings, Body* bodies, uint count, out nint world, out Frame initial);
    [LibraryImport(Library)] internal static partial void cosmic_physics_close(nint world);
    [LibraryImport(Library)] internal static partial int cosmic_physics_step_delta(
        PhysicsHandle world, Stamp expected, Command* input, uint count, BodyPose* poses, uint* updated, uint capacity,
        out uint updateCount, out Frame result);
    [LibraryImport(Library)] internal static partial int cosmic_physics_poses(
        PhysicsHandle world, Stamp expected, BodyPose* poses, uint capacity);
    [LibraryImport(Library)] internal static partial int cosmic_physics_contacts(
        PhysicsHandle world, Stamp expected, Contact* output, uint capacity);
    [LibraryImport(Library)] internal static partial int cosmic_physics_rays(
        PhysicsHandle world, Stamp expected, PhysicsRay* rays, uint count, PhysicsHit* output, uint capacity);
    [LibraryImport(Library)] internal static partial int cosmic_physics_query_shapes(
        PhysicsHandle world, Stamp expected, ShapeQuery* queries, uint count, ShapeHit* output, uint capacity);
    [LibraryImport(Library)] internal static partial int cosmic_physics_test_move(
        PhysicsHandle world, Stamp expected, CapsuleMove* input, CapsuleResult* result);
    [LibraryImport(Library)] internal static partial int cosmic_physics_query_all(
        PhysicsHandle world, Stamp expected, ShapeQuery* query, ShapeHit* output, uint capacity, out uint total);
}

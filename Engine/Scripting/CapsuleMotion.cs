using System.Numerics;
using System.Runtime.InteropServices;

namespace Cosmic;

// Predict one fixed tick of a capsule aligned to Up. Position is the
// midpoint between the cap centres. Supply this tick's world velocity,
// including gravity and any jump or platform velocity. Units are m and s.
[StructLayout(LayoutKind.Sequential)]
public readonly struct CapsuleMove
{
    public readonly ulong Ignore;
    public readonly Vector3 Position;
    public readonly uint Mask;
    public readonly Vector3 Velocity;
    public readonly float Radius, HalfCylinderLength, SlopeDegrees, StepUp, SnapDown;
    public readonly Vector3 Up;
    private readonly uint includeDynamic;
    public readonly uint MaxHits;
    private readonly uint reserved;

    /// <summary>Allow solid dynamic bodies to support and block this move. Queries never push them.</summary>
    public bool IncludeDynamic=>includeDynamic!=0;

    /// <summary>Align Up with any unit direction. MaxHits is a per-pass contact budget,
    /// zero selects the default 256. Up to 4096 contacts per pass are supported.</summary>

    public CapsuleMove(Vector3 position,Vector3 velocity,float radius,float halfCylinderLength,
                       ulong ignore=0,uint mask=255,float slopeDegrees=46,float stepUp=.30f,float snapDown=.26f,
                       Vector3? up=null,bool includeDynamic=false,uint maxHits=0)
    {
        Ignore=ignore;
        Position=position;
        Mask=mask;
        Velocity=velocity;
        Radius=radius;
        HalfCylinderLength=halfCylinderLength;
        SlopeDegrees=slopeDegrees;
        StepUp=stepUp;
        SnapDown=snapDown;
        Up=up ?? Vector3.UnitY;
        this.includeDynamic=includeDynamic ? 1u : 0;
        MaxHits=maxHits;
    }

    public CapsuleMove WithMotion(Vector3 position,Vector3 velocity)=>
        new(position,velocity,Radius,HalfCylinderLength,Ignore,Mask,SlopeDegrees,StepUp,SnapDown,
            Up,IncludeDynamic,MaxHits);
}

public enum SurfaceSupport : uint { None, Floor, Steep, Touching }

[StructLayout(LayoutKind.Sequential)]
public readonly struct CapsuleResult
{
    public readonly ulong SurfaceId;
    public readonly Vector3 Position;
    public readonly SurfaceSupport Support;
    public readonly Vector3 Point;
    private readonly uint ceiling;
    public readonly Vector3 Normal;
    private readonly uint reserved;
    public readonly Vector3 SurfaceVelocity;
    private readonly uint reserved2;

    /// <summary>Strongest closing dynamic contact, or zero. Queue any game-specific
    /// response in FixedUpdate, using AddImpulseAt or AddForceAt with DynamicPoint.</summary>
    public readonly ulong DynamicBodyId;
    public readonly Vector3 DynamicPoint;
    public readonly float ClosingSpeed;
    /// <summary>Outward from the contacted body towards the capsule.</summary>
    public readonly Vector3 DynamicNormal;
    private readonly uint dynamicSupport;
    public bool DynamicSupport=>dynamicSupport!=0;

    public bool Ceiling => ceiling!=0;
    public bool Grounded => Support==SurfaceSupport.Floor;
}

// A preview keeps the geometry at one completed physics tick. Step numbers
// are one-based. PeakStep is zero unless the centre rises by more than
// one micrometre. LandingStep is zero without a transition to support
// after at least one step in the air.
public readonly record struct CapsuleTrace(int Steps,int PeakStep,int LandingStep)
{
    public const int Limit=240;
}

public sealed unsafe partial class Project
{
    // Test a move against the same completed step as a ray or shape query.
    // The host chooses whether to use the result. Nothing moves implicitly.
    public CapsuleResult TestMove(Revision expected, in CapsuleMove move)
    {
        lock (ScriptGate) return QueryWorld(expected).TestMove(in move);
    }
    // One result per destination element, 1..240. First velocity includes
    // gravity for the first step, exactly as with TestMove. Later steps
    // integrate world acceleration in m/s². Support and peak use first.Up.
    // Moving platforms are frozen. No scripts, impulses or contacts advance.
    public CapsuleTrace TraceCapsule(Revision expected, in CapsuleMove first, float gravityY,
                                     Span<CapsuleResult> path)
    {
        return TraceCapsule(expected,in first,new Vector3(0,gravityY,0),path);
    }

    public CapsuleTrace TraceCapsule(Revision expected, in CapsuleMove first, Vector3 gravity,
                                     Span<CapsuleResult> path)
    {
        lock (ScriptGate) return QueryWorld(expected).TraceCapsule(in first,gravity,path);
    }
}

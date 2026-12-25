using System.Runtime.InteropServices;

namespace Cosmic;

/// <summary>Limits for a single world in the current physics ABI.
/// Suspended and pooled bodies occupy slots even while outside the broad phase.</summary>
public static class PhysicsLimits
{
    public const int Bodies=65536;
    public const int Commands=524288;
    public const int Pairs=1048576;
    public const int ContactConstraints=262144;
    public const int ContactEvents=1048576;
    public const int CharacterHits=4096;
    public const int Joints=262144;
    public const int JointsPerBody=256;
    public const int PartsPerBody=1024;
    public const int Layers=32;
    public const int LayerProfiles=65535;
    public const float Position=100000;
    // Keep legacy masks intact. Opt into the higher bits explicitly.
    public const uint DefaultMask=255;
    public const uint AllLayers=uint.MaxValue;
}

[Flags]
public enum PhysicsBudget : uint
{
    None=0, Bodies=1, Commands=2, BodyPairs=4, Manifolds=8, ContactConstraints=16,
    RawContactEvents=32, PublishedContactEvents=64, RestingPairs=128, CompoundPairs=256,
    SensorPairs=512, CharacterHits=1024, Joints=2048, LayerProfiles=4096
}

[StructLayout(LayoutKind.Sequential)]
public readonly struct PhysicsBudgetInfo
{
    public readonly ulong Tick;
    public readonly PhysicsBudget Exhausted;
    public readonly uint Capacity;
    /// <summary>Lower bound on the required capacity. Zero if the solver only reported overflow.</summary>
    public readonly ulong Required;
    public readonly uint PairLimit,ConstraintLimit;
    private readonly uint terminal,reserved;
    /// <summary>True when the failed solver has to be closed. Query overflows are recoverable.</summary>
    public bool Terminal=>terminal!=0;

    internal PhysicsBudgetInfo(PhysicsBudget exhausted,ulong tick,uint capacity,ulong required)
    {
        Exhausted=exhausted;
        Tick=tick;
        Capacity=capacity;
        Required=required;
    }
}

public class PhysicsException : InvalidOperationException
{
    public ulong ObjectId { get; }
    public uint Command { get; }
    internal PhysicsException(string message,ulong objectId,uint command):base(message)
    {
        ObjectId=objectId;
        Command=command;
    }
}

/// <summary>Reports the exhausted budgets for a failed query, registration or simulation step.</summary>
public sealed class PhysicsCapacityException : PhysicsException
{
    public PhysicsBudgetInfo Budget { get; }
    internal PhysicsCapacityException(string message,PhysicsBudgetInfo budget,ulong objectId=0,
                                      uint command=uint.MaxValue):base(message,objectId,command)=>Budget=budget;
}

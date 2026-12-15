using System.Runtime.CompilerServices;

namespace Cosmic;

// Equality always uses all 64 bits. Keep the compact scene ID range
// direct so freshly assigned IDs disperse across the slots without
// a mixing step. Higher IDs can have identical low and high halves.
// Hash each half as a separate input instead of folding with XOR.
// Hashes affect local lookups only, never order, IDs or serialization.
internal sealed class ObjectIdComparer : IEqualityComparer<ulong>
{
    internal static readonly ObjectIdComparer Instance=new();
    private ObjectIdComparer() { }
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public bool Equals(ulong x,ulong y)=>x==y;
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public int GetHashCode(ulong id)=>id<=262144 ? (int)id :
        HashCode.Combine(unchecked((uint)id),(uint)(id>>32));
}

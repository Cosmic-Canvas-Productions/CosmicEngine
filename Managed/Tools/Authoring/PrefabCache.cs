namespace Cosmic.Tools;

internal sealed partial class GameWorkspace
{
    // At most one immutable decoded asset per open editor. The owner
    // always reopens the file and checks the content before using it.
    private PrefabCache? prefabCache;

    internal PrefabCache ReusePrefabs(long budget=24L*1024*1024)
    {
        ArgumentOutOfRangeException.ThrowIfNegativeOrZero(budget);
        var scope=new PrefabCache(this,budget);
        if (Interlocked.CompareExchange(ref prefabCache,scope,null)!=null)
            throw new InvalidOperationException("The prefab library is already open");
        return scope;
    }

    internal sealed class PrefabCache(GameWorkspace owner,long budget) : IDisposable
    {
        internal readonly record struct Entry(Prefab Asset,string Digest,int Bytes);

        private readonly Lock gate=new();
        private Entry? idle;
        private bool closed;
        private int hits;

        internal long RetainedBytes { get { lock (gate) return idle?.Asset.StorageBytes ?? 0; } }
        internal int Hits=>Volatile.Read(ref hits);

        // A borrower takes ownership until Return. The editor can close
        // during a read or a scene command without waiting on either.
        internal Entry? Borrow(string label,long length)
        {
            lock (gate)
            {
                if (idle is not {} item || item.Asset.Name!=label || item.Bytes!=length) return null;
                idle=null;
                return item;
            }
        }

        internal void Hit()=>Interlocked.Increment(ref hits);

        internal void Return(Entry entry)
        {
            Prefab? release=entry.Asset;
            lock (gate)
            {
                if (!closed && entry.Asset.StorageBytes<=budget)
                {
                    release=idle?.Asset;
                    idle=entry;
                }
            }
            release?.Dispose();
        }

        public void Dispose()
        {
            Prefab? release;
            lock (gate)
            {
                if (closed) return;
                closed=true;
                release=idle?.Asset;
                idle=null;
            }
            Interlocked.CompareExchange(ref owner.prefabCache,null,this);
            release?.Dispose();
        }
    }
}

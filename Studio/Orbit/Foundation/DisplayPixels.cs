using System.Buffers;

namespace Cosmic.Studio;

// A frame borrows the display's completed readback. The queue delivers all
// sharing views before reusing a display. Guard that contract across disposal,
// target changes and stale callbacks, including a queued Play/Stop transfer.
internal readonly struct DisplayPixels
{
    internal sealed class Storage
    {
        private readonly Lock gate=new();
        private long generation;
        private nint pointer;
        private int length;

        // Only the graphics worker publishes and invalidates. It never waits
        // on the UI with a project lock held. A live Game view can protect
        // the copy while the worker attempts to reserve the other buffer.
        internal Lock.Scope Hold()=>gate.EnterScope();

        internal DisplayPixels Publish(nint data,int count)
        {
            if (data==0 || count<=0) throw new InvalidOperationException("Missing display pixels.");
            lock (gate)
            {
                pointer=data;
                length=count;
                return new(this,++generation,count);
            }
        }

        internal void Invalidate()
        {
            lock (gate) pointer=0;
        }

        internal unsafe void Read<T>(long version,T state,ReadOnlySpanAction<uint,T> consume)
        {
            lock (gate)
            {
                if (pointer==0 || version!=generation)
                    throw new InvalidOperationException("The display has released this frame.");
                consume(new((void*)pointer,length),state);
            }
        }
    }

    private readonly Storage storage;
    private readonly long generation;
    private readonly int length;

    private DisplayPixels(Storage storage,long generation,int length)
        =>(this.storage,this.generation,this.length)=(storage,generation,length);

    internal Lock.Scope Hold()=>storage.Hold();
    internal int Length=>length;
    internal void Read<T>(T state,ReadOnlySpanAction<uint,T> consume)
        =>storage.Read(generation,state,consume);

    // Independent snapshots for readers such as the workspace capture service.
    internal uint[] ToArray()
    {
        var result=GC.AllocateUninitializedArray<uint>(length);
        Read(result,static (pixels,copy)=>pixels.CopyTo(copy));
        return result;
    }
}

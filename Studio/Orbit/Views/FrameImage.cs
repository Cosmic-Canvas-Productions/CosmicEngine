using System.Diagnostics;
using Avalonia.Media.Imaging;
using Avalonia.Platform;

namespace Cosmic.Studio;

// The UI thread owns both the bitmap and the visual that displays it.
// Scene, Game and the native UI preview all publish through this control.
internal sealed class FrameImage : Image
{
    internal bool HasFrame=>Source!=null;
    internal bool HasSpare=>Current?.Spare!=null;
    private long ready;

    // Each displayed image has one owner per view plus a temporary
    // owner during shared delivery. A saved comparison can hold the
    // old frame indefinitely. Only the last owner can recycle it.
    internal sealed class Backing(WriteableBitmap bitmap)
    {
        private int owners=1;
        internal WriteableBitmap Bitmap=bitmap;
        internal WriteableBitmap? Spare;
        internal bool Exclusive=>owners==1;

        internal Backing Retain()
        {
            ++owners;
            return this;
        }

        internal void Release(Backing? next=null)
        {
            if (--owners!=0) return;
            Spare?.Dispose();
            if (next!=null && next.Spare==null && next.Bitmap.PixelSize==Bitmap.PixelSize)
                next.Spare=Bitmap;
            else Bitmap.Dispose();
        }
    }

    // One instance for one coalesced request on the UI thread. The
    // first accepted view makes the copy, even if a sibling is stale.
    internal sealed class Delivery : IDisposable
    {
        internal Backing? Published {get; private set;}
        internal void Publish(Backing frame)=>Published=frame.Retain();
        public void Dispose()
        {
            Published?.Release();
            Published=null;
        }
    }

    internal long Copies {get; private set;}
    internal long Paints {get; private set;}
    internal long Replaced {get; private set;}
    internal double LastPaintMs {get; private set;}
    internal BitmapTransfer Transfer {get; private set;}
    internal bool Reused {get;private set;}
    // Zero denotes a bitmap replaced before its first draw.
    internal event Action<long>? Recorded;

    // A bitmap can be replaced before Avalonia records a draw. Repaints
    // of an unchanged bitmap are not new frames. This stops at UI drawing,
    // before compositor scheduling or physical output.
    private sealed class TrackedImage(FrameImage owner,Backing frame) : IImage
    {
        internal Backing Frame {get; set;}=frame;
        public Size Size=>Frame.Bitmap.Size;
        public void Draw(DrawingContext context,Rect sourceRect,Rect destRect)
        {
            ((IImage)Frame.Bitmap).Draw(context,sourceRect,destRect);
            if (owner.Source==this) owner.Painted();
        }
    }

    private Backing? Current=>(Source as TrackedImage)?.Frame;
    private static WriteableBitmap Create(PixelSize size)=>new(size,new(96,96),PixelFormat.Bgra8888,AlphaFormat.Opaque);

    private void Painted()
    {
        if (ready==0 || !HasFrame) return;
        long now=Stopwatch.GetTimestamp();
        LastPaintMs=Stopwatch.GetElapsedTime(ready,now).TotalMilliseconds;
        ++Paints;
        ready=0;
        Recorded?.Invoke(now);
    }

    internal void Present(PixelSize size,DisplayPixels pixels,bool rotate=false,Delivery? delivery=null)
    {
        VerifyAccess();
        var image=Source as TrackedImage;
        var current=image?.Frame;
        bool same=current!=null && current.Bitmap.PixelSize==size;
        Backing next;
        Reused=delivery?.Published!=null;
        if (delivery?.Published is {} shared)
        {
            if (shared.Bitmap.PixelSize!=size) throw new InvalidOperationException("Shared display size changed.");
            next=shared==current ? shared : shared.Retain();
            Transfer=default;
        }
        else
        {
            // Reuse a spare across the entire group, regardless of which
            // view accepts the next frame first. Never write into a frame
            // still displayed by another view.
            if (same && current is {Exclusive:true})
            {
                next=current;
                if (rotate)
                {
                    var spare=next.Spare??=Create(size);
                    Transfer=RenderQueue.Copy(spare,pixels);
                    next.Spare=next.Bitmap;
                    next.Bitmap=spare;
                }
                else
                {
                    ReleaseSpare();
                    Transfer=RenderQueue.Copy(next.Bitmap,pixels);
                }
            }
            else
            {
                var bitmap=same && current?.Spare is {} spare ? spare : Create(size);
                if (same) current!.Spare=null;
                try {Transfer=RenderQueue.Copy(bitmap,pixels);}
                catch {bitmap.Dispose();throw;}
                next=new(bitmap);
            }
            ++Copies;
            delivery?.Publish(next);
        }
        if (same) image!.Frame=next;
        else Source=new TrackedImage(this,next);
        // The last reader leaving a shared image returns its bitmap
        // to the successor as the spare for the next presentation.
        if (current!=next)
            current?.Release(rotate || delivery!=null ? next : null);
        // The copied image is ready. Reusing the same Source does not
        // invalidate the Image, and an overlay can cover only a few pixels.
        if (ready!=0)
        {
            ++Replaced;
            Recorded?.Invoke(0);
        }
        ready=Stopwatch.GetTimestamp();
        InvalidateVisual();
    }

    // Transfer bitmap ownership on the UI thread, without copying or
    // retaining a frame from the native worker's reusable upload buffer.
    internal void MoveFrameTo(FrameImage target)
    {
        VerifyAccess();
        if (target.HasFrame) throw new InvalidOperationException("The destination already owns a frame.");
        ready=0;
        ReleaseSpare();
        if (Current is {} frame) target.Source=new TrackedImage(target,frame);
        Source=null;
    }

    internal void ReleaseSpare()
    {
        VerifyAccess();
        if (Current is not {} frame) return;
        frame.Spare?.Dispose();
        frame.Spare=null;
    }

    internal void Save(Stream output)
    {
        if (Current is not {} frame) throw new InvalidOperationException("The view has not rendered.");
        frame.Bitmap.Save(output,PngBitmapEncoderOptions.Default);
    }

    internal void Release()
    {
        ready=0;
        var current=Current;
        Source=null;
        current?.Release();
    }
}

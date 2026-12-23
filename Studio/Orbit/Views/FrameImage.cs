using System.Diagnostics;
using Avalonia.Media.Imaging;
using Avalonia.Platform;

namespace Cosmic.Studio;

// The UI thread owns both the bitmap and the visual that displays it.
// Scene, Game and the native UI preview all publish through this control.
internal sealed class FrameImage : Image
{
    internal bool HasFrame=>Source!=null;
    private long ready;
    internal long Paints {get; private set;}
    internal long Replaced {get; private set;}
    internal double LastPaintMs {get; private set;}

    // A bitmap can be replaced before Avalonia records a draw. Repaints
    // of an unchanged bitmap are not new frames. This stops at UI drawing,
    // before compositor scheduling or physical output.
    private sealed class TrackedImage(FrameImage owner,WriteableBitmap bitmap) : IImage
    {
        internal WriteableBitmap Bitmap=>bitmap;
        public Size Size=>bitmap.Size;
        public void Draw(DrawingContext context,Rect sourceRect,Rect destRect)
        {
            ((IImage)bitmap).Draw(context,sourceRect,destRect);
            if (owner.Source==this) owner.Painted();
        }
    }

    private WriteableBitmap? Current=>(Source as TrackedImage)?.Bitmap;
    private void Painted()
    {
        if (ready==0 || !HasFrame) return;
        LastPaintMs=Stopwatch.GetElapsedTime(ready).TotalMilliseconds;
        ++Paints;
        ready=0;
    }

    internal void Present(PixelSize size,DisplayPixels pixels)
    {
        VerifyAccess();
        var current=Current;
        if (current!=null && current.PixelSize==size)
        {
            RenderQueue.Copy(current,pixels);
        }
        else
        {
            var next=new WriteableBitmap(size,new(96,96),PixelFormat.Bgra8888,AlphaFormat.Opaque);
            try {RenderQueue.Copy(next,pixels);}
            catch {next.Dispose();throw;}
            Source=new TrackedImage(this,next);
            current?.Dispose();
        }
        // Copy has unlocked the bitmap. Reusing the same Source does not
        // invalidate the Image, and an overlay can cover only a few pixels.
        if (ready!=0) ++Replaced;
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
        if (Current is {} bitmap) target.Source=new TrackedImage(target,bitmap);
        Source=null;
    }

    internal void Save(Stream output)
    {
        if (Current is not {} frame) throw new InvalidOperationException("The view has not rendered.");
        frame.Save(output,PngBitmapEncoderOptions.Default);
    }

    internal void Release()
    {
        ready=0;
        var current=Current;
        Source=null;
        current?.Dispose();
    }
}

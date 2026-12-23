using Avalonia.Media.Imaging;
using Avalonia.Platform;

namespace Cosmic.Studio;

// The UI thread owns both the bitmap and the visual that displays it.
// Scene, Game and the native UI preview all publish through this control.
internal sealed class FrameImage : Image
{
    internal bool HasFrame=>Source!=null;

    internal void Present(PixelSize size,DisplayPixels pixels)
    {
        VerifyAccess();
        var current=Source as WriteableBitmap;
        if (current!=null && current.PixelSize==size)
        {
            RenderQueue.Copy(current,pixels);
        }
        else
        {
            var next=new WriteableBitmap(size,new(96,96),PixelFormat.Bgra8888,AlphaFormat.Opaque);
            try {RenderQueue.Copy(next,pixels);}
            catch {next.Dispose();throw;}
            Source=next;
            current?.Dispose();
        }
        // Copy has unlocked the bitmap. Reusing the same Source does not
        // invalidate the Image, and an overlay can cover only a few pixels.
        InvalidateVisual();
    }

    // Transfer bitmap ownership on the UI thread, without copying or
    // retaining a frame from the native worker's reusable upload buffer.
    internal void MoveFrameTo(FrameImage target)
    {
        VerifyAccess();
        if (target.HasFrame) throw new InvalidOperationException("The destination already owns a frame.");
        target.Source=Source;
        Source=null;
    }

    internal void Save(Stream output)
    {
        if (Source is not WriteableBitmap frame) throw new InvalidOperationException("The view has not rendered.");
        frame.Save(output,PngBitmapEncoderOptions.Default);
    }

    internal void Release()
    {
        var current=Source as WriteableBitmap;
        Source=null;
        current?.Dispose();
    }
}

using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text.Json;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Media.Imaging;
using Avalonia.Platform;
using Avalonia.Rendering.Composition;
using Cosmic.Studio;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private sealed class ChildSurface : NativeControlHost
    {
        internal nint Window;
        protected override IPlatformHandle CreateNativeControlCore(IPlatformHandle parent)
        {
            var handle=base.CreateNativeControlCore(parent);
            Window=handle.Handle;
            return handle;
        }
    }
    [LibraryImport("CosmicTransportProbe")]
    private static partial nint startProbe(nint window,uint width,uint height,nint pixels,out nint probe);
    [LibraryImport("CosmicTransportProbe")]
    private static partial nint transfer(nint probe,int route,nint pixels,out nint handle);
    [LibraryImport("CosmicTransportProbe")]
    private static partial void closeProbe(nint probe);
    private static void Checked(nint result)
    {
        if (result!=0) throw new InvalidOperationException(Marshal.PtrToStringUTF8(result));
    }
    private static unsafe nint CreateProbe(nint window,Bitmap bitmap,uint[] source)
    {
        fixed (uint* p=source)
        {
            bitmap.CopyPixels(new(0,0,1280,720),(nint)p,source.Length*4,1280*4);
            Checked(startProbe(window,1280,720,(nint)p,out var probe));
            return probe;
        }
    }
    private static unsafe void ReadProbe(nint probe,uint[] data)
    {
        fixed (uint* dest=data) Checked(transfer(probe,0,(nint)dest,out _));
    }
    private static async Task Transport(StudioWindow w)
    {
        string output=w.Session.Options.Check!;
        var child=new ChildSurface();
        var surface=new Border();
        var test=new Window
        {
            Title="Cosmic · transport study",Width=1280/w.RenderScaling,Height=720/w.RenderScaling,
            WindowStartupLocation=WindowStartupLocation.CenterOwner,ShowActivated=false,
            Content=new Grid {Children={surface,child}}
        };
        var results=new Dictionary<string,object>();
        test.Show(w);
        await Until(()=>child.Window!=0,"Missing native HWND");
        await Flush();
        using var buffer=new MemoryStream();
        w.Scene.SaveImage(buffer);
        buffer.Position=0;
        using var bitmap=new Bitmap(buffer);
        var source=new uint[1280*720];
        var pixels=new uint[source.Length];
        nint probe=CreateProbe(child.Window,bitmap,source);
        try
        {
            using var target=new WriteableBitmap(new(1280,720),new(96,96),PixelFormat.Bgra8888,AlphaFormat.Opaque);
            async Task Measure(string name,Func<Task> draw)
            {
                var samples=new double[120];
                for (int i=-15;i<samples.Length;i++)
                {
                    long start=Stopwatch.GetTimestamp();
                    await draw();
                    if (i>=0) samples[i]=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
                    if ((i+1)%12==0) await Task.Delay(1);
                }
                var ordered=samples.Order().ToArray();
                var result=new {median=ordered[60],p99=ordered[118],worst=ordered[^1]};
                results[name]=result;
                Console.Error.WriteLine(name+" "+JsonSerializer.Serialize(result));
                File.WriteAllText(Path.Combine(output,name+".json"),JsonSerializer.Serialize(samples));
            }
            await Measure("readback",()=>
            {
                ReadProbe(probe,pixels);
                RenderQueue.Copy(target,pixels);
                return Task.CompletedTask;
            });
            Require(source.AsSpan().SequenceEqual(pixels),"Readback changed frame bytes");
            results["pixelCount"]=source.Length;
            await Measure("child",()=>{Checked(transfer(probe,1,0,out _));return Task.CompletedTask;});
            test.Width*=.8;
            test.Height*=.8;
            await Task.Delay(200);
            long resize=Stopwatch.GetTimestamp();
            Checked(transfer(probe,4,0,out _));
            Checked(transfer(probe,1,0,out _));
            results["childResizeMs"]=Stopwatch.GetElapsedTime(resize).TotalMilliseconds;
            child.IsVisible=false;
            await Flush();
            var compositor=ElementComposition.GetElementVisual(surface)!.Compositor;
            var interop=await compositor.TryGetCompositionGpuInterop();
            if (interop==null) throw new InvalidOperationException("GPU composition is unavailable.");
            results["handles"]=interop.SupportedImageHandleTypes.Select(t=>t+" "+interop.GetSynchronizationCapabilities(t)).ToArray();
            const string type=KnownPlatformGraphicsExternalImageHandleTypes.D3D11TextureNtHandle;
            Require(interop.SupportedImageHandleTypes.Contains(type) &&
                interop.GetSynchronizationCapabilities(type).HasFlag(CompositionGpuImportedImageSynchronizationCapabilities.KeyedMutex),
                "No keyed NT handle support.");
            Checked(transfer(probe,2,0,out nint handle));
            using var drawing=compositor.CreateDrawingSurface();
            var visual=compositor.CreateSurfaceVisual();
            visual.Size=new Avalonia.Vector(surface.Bounds.Width,surface.Bounds.Height);
            visual.Surface=drawing;
            ElementComposition.SetElementChildVisual(surface,visual);
            await using var shared=interop.ImportImage(new PlatformHandle(handle,type),new()
            {
                Width=1280,Height=720,Format=PlatformGraphicsExternalImageFormat.B8G8R8A8UNorm,TopLeftOrigin=true
            });
            await shared.ImportCompleted.WaitAsync(TimeSpan.FromSeconds(5));
            await Measure("shared",async ()=>
            {
                Checked(transfer(probe,3,0,out _));
                await drawing.UpdateWithKeyedMutexAsync(shared,1,0).WaitAsync(TimeSpan.FromSeconds(5));
            });
            await Flush();
            using var capture=await compositor.CreateCompositionVisualSnapshot(visual,1);
            capture.Save(Path.Combine(output,"Shared.png"),PngBitmapEncoderOptions.Default);
            ElementComposition.SetElementChildVisual(surface,null);
            Require(!interop.IsLost,"Avalonia lost its graphics context.");
        }
        catch (Exception e)
        {
            results["failure"]=e.Message;
            throw;
        }
        finally
        {
            closeProbe(probe);
            test.Close();
            File.WriteAllText(Path.Combine(output,"Transport.json"),JsonSerializer.Serialize(results,Json));
        }
    }
}

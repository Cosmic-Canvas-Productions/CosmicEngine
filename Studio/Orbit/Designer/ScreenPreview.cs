using Avalonia.Media.Imaging;
using Avalonia.Platform;
using Avalonia.VisualTree;
using Cosmic.UI;
using Component=Cosmic.UI.Component;
using Region=Cosmic.UI.Region;

namespace Cosmic.Studio;

// The desktop preview owns a normal Avalonia measure/arrange tree. Game
// preview uses the same native display submission and overlay as Play. Only
// a finished frame goes to the render thread, never the editable document.
internal sealed class ScreenPreview : IDisposable
{
    internal readonly Grid Stage=new(){ClipToBounds=true,Background=Inset,UseLayoutRounding=false};
    internal readonly ScreenCanvas Handles;
    internal readonly Viewbox View;
    internal ComponentPanel? Desktop {get;private set;}
    internal GameSurface? Surface {get;private set;}
    internal Component? Source {get;private set;}
    internal (int Width,int Height) Pixels {get;private set;}=(1280,720);
    internal bool Native {get;private set;}
    internal ulong Published {get;private set;}
    internal ulong Serial {get;private set;}
    internal ulong Time {get;private set;}
    internal double LastDrawMs {get;private set;}
    internal string Locale {get;private set;}="";
    internal bool Ready=>!Native || Published!=0 && Published==Serial;
    internal string? Error {get;private set;}
    private readonly DesignerPane pane;
    private readonly StudioWindow host;
    private readonly Session s;
    private RenderQueue.Channel? channel;
    private ScreenDrawing? drawing;
    internal bool Profile {get;set;}
    internal CanvasStatistics LastStats {get;private set;}
    internal event Action? Presented;
    private WriteableBitmap? bitmap;
    private readonly Image image=new(){Stretch=Stretch.Fill,IsHitTestVisible=false};
    private readonly Border slot=new(){UseLayoutRounding=false};
    private readonly TextBlock problem=Label("",18,Warn);
    private bool closed;
    internal ScreenPreview(StudioWindow host,DesignerPane pane)
    {
        this.pane=pane;
        this.host=host;
        s=host.Session;
        Handles=new(this,pane);
        Stage.Width=1280;
        Stage.Height=720;
        problem.HorizontalAlignment=HorizontalAlignment.Center;
        problem.TextWrapping=TextWrapping.Wrap;
        problem.MaxWidth=960;
        problem.IsHitTestVisible=false;
        Stage.Children.AddRange([slot,image,problem,Handles]);
        View=new(){Child=Stage,Stretch=Stretch.Uniform,Margin=new(12)};
        View.DetachedFromVisualTree+=(_,_)=>Release();
        View.AttachedToVisualTree+=(_,_)=>Dispatch.UIThread.Post(Schedule,DispatcherPriority.Loaded);
    }

    internal void Update(Component? component,bool native,(int Width,int Height) pixels,string locale,ulong tick)
    {
        bool newLayout=Source!=component || pixels!=Pixels || Native!=native;
        Native=native;
        Source=component;
        Pixels=pixels;
        Locale=locale;
        Time=tick;
        ++Serial;
        Error=null;
        if (newLayout)
        {
            Handles.Cancel();
            double scale=Math.Min(pixels.Width/1280d,pixels.Height/720d);
            Stage.Width=pixels.Width/scale;
            Stage.Height=pixels.Height/scale;
            slot.Child=Desktop=null;
            Surface=null;
            if (component!=null)
            {
                if (native)
                {
                    try
                    {
                        Surface=new(component);
                        Surface.Resize((float)Stage.Width,(float)Stage.Height,22);
                    }
                    catch (Exception e) {Error=e.Message;}
                }
                else
                {
                    Desktop=new(component,22);
                    Desktop.Activate+=pane.Activate;
                    slot.Child=Desktop;
                }
            }
        }
        if (!native || component==null) Release();
        if (component==null) {image.IsVisible=false;problem.IsVisible=false;return;}
        if (Desktop!=null)
        {
            for (int i=0;i<component.Count;++i)
            {
                var value=component.Style(i) with {Text=component.TranslatedText(i,locale)};
                Desktop.Set(component.Id(i),component.Sample(i,value,tick));
            }
            slot.IsVisible=true;
            image.IsVisible=false;
            problem.IsVisible=false;
            Handles.InvalidateVisual();
            return;
        }
        slot.IsVisible=false;
        if (newLayout) image.IsVisible=false;
        if (Surface==null) {Fail(new InvalidDataException(Error ?? "Select the desktop preview for editor controls."));return;}
        Surface.Localize(locale);
        Schedule();
        Handles.InvalidateVisual();
    }

    private void Schedule()
    {
        if (closed || !Native || !View.IsAttachedToVisualTree() || !View.IsEffectivelyVisible ||
            channel?.Busy==true || Source==null || Surface==null || Published==Serial) return;
        try
        {
            var current=s.Project.Actions;
            ScreenLibrary.Validate(Source,pane.Path,current);
            if (drawing?.Actions!=current) drawing=new(current);
            drawing.Update(Surface,Time);
            problem.IsVisible=false;
            channel??=new(Present,Fail);
            var (width,height)=Pixels;
            var draw=new DisplayRequest((uint)width,(uint)height,DisplayRequest.Snapshot,pane.Running || Profile ? 1u : 8u,default,default);
            host.Queue.Submit(channel,new(draw,s.Project.State.Revision,Serial,true,default,Profile ? 65536u : 0u,Design:drawing.Frame));
        }
        catch (Exception e) {Fail(e);}
    }
    private void Present(RenderQueue.Presentation result)
    {
        if (closed) return;
        // Allow advancing animation frames through without starving display.
        int width=(int)result.Request.Draw.Width,height=(int)result.Request.Draw.Height;
        if (Native && (Published==0 || result.Request.Camera>=Published) &&
            (result.Request.Camera==Serial || pane.Running) && Pixels==(width,height))
        {
            if (bitmap==null || bitmap.PixelSize!=new PixelSize(width,height))
            {
                var old=bitmap;
                bitmap=new(new(width,height),new(96,96),PixelFormat.Bgra8888,AlphaFormat.Opaque);
                image.Source=bitmap;
                old?.Dispose();
            }
            RenderQueue.Copy(bitmap,result.Pixels);
            image.IsVisible=true;
            Published=result.Request.Camera;
            LastDrawMs=result.DrawMs;
            LastStats=result.Canvas;
            Error=null;
        }
        if (Published!=Serial) Schedule();
        Presented?.Invoke();
    }
    internal void SaveImage(Stream output)
    {
        if (bitmap==null || !Native || !Ready) throw new InvalidOperationException("Wait for a complete native frame.");
        bitmap.Save(output,PngBitmapEncoderOptions.Default);
    }
    private void Fail(Exception error)
    {
        Error=problem.Text=error.Message;
        image.IsVisible=false;
        problem.IsVisible=true;
    }
    private void Release()
    {
        if (channel!=null)
        {
            host.Queue.Release(channel);
            channel=null;
        }
        image.Source=null;
        bitmap?.Dispose();
        bitmap=null;
        Published=0;
        drawing=null;
    }
    internal Region Region(int index)=>Surface!=null ? Surface[index] : Desktop?[index] ?? default;
    internal int FocusNext(int index,bool reverse)=>Surface?.Next(index,reverse) ?? Desktop?.Next(index,reverse) ?? -1;
    internal int Target(float x,float y)=>Surface?.Hit(x,y) ?? Desktop?.Hit(x,y) ?? -1;
    public void Dispose() {closed=true;Release();}
}

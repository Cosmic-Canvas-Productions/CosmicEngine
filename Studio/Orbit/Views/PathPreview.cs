namespace Cosmic.Studio;

internal sealed partial class WorldView
{
    // A reference is a local inspection tool. Reopening the workspace or
    // entering Play must never opt a game into tracing thousands of paths.
    internal uint PathGoal {get;private set;}
    internal uint PathSamples {get;private set;}
    internal bool CanPathTrace=>deviceCanTrace && Loaded && !Failed && !session.State.Playing &&
        SupportsReference;
    private bool SupportsReference=>Settings.Shading==Shading.Lit &&
        !session.Options.Raster && !Settings.Raster;
    private bool deviceCanTrace;
    private uint previousBatch;
    // A hidden tab can lend its native display and keep its last bitmap.
    // The bitmap cannot supply the linear image or continue a sequence.
    private bool MissingReference=>PathSamples!=0 && !channel.OwnsDisplay;
    private bool MorePaths=>PathGoal>PathSamples && PathSamples!=0;
    private readonly TextBlock pathCount=Label("",12,Fore,true);
    private readonly ProgressBar pathProgress=new(){Height=3,Minimum=0,ShowProgressText=false,Foreground=Warn,Background=Rule};
    private Border pathPanel=null!;
    private Button saveStill=null!;

    private void PathControls()
    {
        ComparisonControls();
        pathCount.Hint("Samples per pixel in the displayed frame");
        saveStill=ActionButton(Row(Label("Save"),Icon("down",12)),()=>
        {
            var menu=new ContextMenu();
            ExportMenu(menu);
            menu.Open(saveStill);
        },"Save the image without editor overlays");
        var done=ActionButton("Real time",()=>TraceStill(0),"Stop tracing and return to real-time lighting",true);
        var status=Column(pathCount,pathProgress);
        status.Width=155;
        status.Spacing=4;
        status.VerticalAlignment=VerticalAlignment.Center;
        status.Margin=new(0,0,8,2);
        var actions=new WrapPanel{Children={status,CompareStill,saveStill,done}};
        CompareStill.Margin=new(0,1,5,1);
        saveStill.Margin=new(0,1,5,1);
        pathPanel=Surface(actions,Brush("#ed161619"),8,6);
        pathPanel.HorizontalAlignment=HorizontalAlignment.Left;
        pathPanel.VerticalAlignment=VerticalAlignment.Bottom;
        pathPanel.Margin=new(12);
        pathPanel.IsVisible=false;
        pathPanel.PointerPressed+=(_,e)=>e.Handled=true;
        Area.Children.Add(pathPanel);
    }

    private void PathMenu(ItemsControl menu)
    {
        var entry=Option(menu,"Path traced still",active:PathGoal!=0,enabled:CanPathTrace || PathGoal!=0);
        if (!CanPathTrace)
            ToolTip.SetTip(entry,"Requires a lit perspective view with ray tracing in Edit mode.");
        Option(entry,"Real time",()=>TraceStill(0),PathGoal==0);
        foreach (uint samples in new uint[]{8,32,128,512,2048})
            Option(entry,$"{samples} samples per pixel",()=>TraceStill(samples),PathGoal==samples,CanPathTrace);
        ExportMenu(menu);
    }

    private bool CanSaveReference=>PathSamples>0 && PathSamples==PathGoal && Settled && !Failed && channel.OwnsDisplay;
    private void ExportMenu(ItemsControl menu)
    {
        Option(menu,"Save frame as PNG…",()=>_=session.TryAsync(SaveStill),enabled:Loaded && !Failed);
        if (PathGoal==0) return;
        var linear=Option(menu,"Save linear EXR…",()=>_=session.TryAsync(ChooseReference),enabled:CanSaveReference);
        ToolTip.SetTip(linear,CanSaveReference ? "32-bit linear RGB before display optics and tone mapping." :
            "Wait for the selected sample count to finish.");
    }

    private void ClearPaths()
    {
        ForgetComparison();
        PathGoal=PathSamples=previousBatch=0;
        pathPanel.IsVisible=false;
    }

    internal void TraceStill(uint samples)
    {
        if (samples!=0 && (!CanPathTrace || samples is not (8 or 32 or 128 or 512 or 2048)))
            throw new InvalidOperationException("Choose a supported sample count in a lit, ray-capable Edit view.");
        if (samples==PathGoal && !Failed) return;
        // A higher target continues the same sequence. Any restart must
        // discard an in-flight batch before displaying the next image.
        bool extend=PathGoal>0 && samples>PathGoal;
        if (samples==0) ForgetComparison();
        else if (!extend)
        {
            // A pending edit, lighting drag or late frame from another
            // camera cannot serve as the real-time side of this shot.
            bool matched=Settled && !Failed && session.LightPreview==null && session.EmitterPreview==null &&
                shownPreview.Object==0 && (PathGoal==0 || HasComparison);
            if (matched) compareVersion=CameraVersion+1;
            else ForgetComparison();
        }
        PathGoal=samples;
        if (!extend)
        {
            PathSamples=previousBatch=0;
            epoch=++CameraVersion;
            ResetPicks();
            cut=dirty=true;
            ClearFailure();
        }
        ShowPaths();
        Schedule();
    }

    private void ShowPaths(bool editing=false)
    {
        pathPanel.IsVisible=PathGoal>0;
        if (PathGoal==0) return;
        pathCount.Text=editing ? "Real time · editing" : PathSamples>=PathGoal ? $"Path traced · {PathSamples} spp" :
            $"Tracing · {PathSamples} / {PathGoal} spp";
        pathProgress.Maximum=PathGoal;
        pathProgress.Value=PathSamples;
        saveStill.IsEnabled=PathSamples!=0;
    }

    private void CountPaths(RenderQueue.Presentation frame)
    {
        deviceCanTrace=frame.Readings.CanPathTrace!=0;
        if (PathGoal==0) return;
        if ((frame.Request.Draw.Flags&DisplayRequest.Reference)==0)
        {
            PathSamples=previousBatch=0;
            if (frame.Request.RefreshComparison && frame.Request.Camera==CameraVersion && restoreSplit)
            {
                // The next sample can take ownership of this exact image.
                compareVersion=CameraVersion;
                cut=dirty=true;
            }
            ShowPaths(!frame.Request.RefreshComparison);
            return;
        }
        PathSamples=frame.Readings.PathSamples;
        previousBatch=frame.Request.Draw.Samples;
        if (PathSamples==0)
        {
            ClearPaths();
            session.Report("Path tracing is unavailable in this view. Showing real-time lighting.");
            return;
        }
        ShowPaths();
    }

    private uint PathBatch()
    {
        // Aim for short graphics-worker turns. Even the fastest scenes
        // yield to other views and let the user stop every four samples.
        var budget=(uint)Math.Clamp(24*previousBatch/Math.Max(1,LastDrawMs),1,4);
        return Math.Min(budget,PathGoal-PathSamples);
    }

    private async Task ChooseReference()
    {
        if (!CanSaveReference || TopLevel.GetTopLevel(Area) is not Window parent) return;
        int displayed=Presentations;
        string view=Game ? "Game" : "Scene";
        var name=$"{view}-{DateTime.Now:yyyyMMdd-HHmmss}-{PathSamples}spp.exr";
        if (await Ui.Pick(parent,"Save linear EXR","*.exr",true,name) is not {} path) return;
        if (displayed!=Presentations) throw new InvalidOperationException("The view changed while choosing a filename.");
        await SaveReference(path);
        session.Report("Saved "+path);
    }

    internal Task SaveReference(string path)
    {
        if (!CanSaveReference) throw new InvalidOperationException("Wait for the path-traced still to finish.");
        if (!Path.GetExtension(path).Equals(".exr",StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("Choose a file ending in .exr.");
        return SaveFrame(path,temp=>queue.SaveReference(channel,temp,PathSamples));
    }

    private static async Task SaveFrame(string path,Func<string,Task> write)
    {
        string temporary=Path.Combine(Path.GetDirectoryName(path)!,Guid.NewGuid().ToString("N")+".tmp");
        try
        {
            await write(temporary);
            File.Move(temporary,path,true);
        }
        finally { if (File.Exists(temporary)) File.Delete(temporary); }
    }

    private async Task SaveStill()
    {
        if (TopLevel.GetTopLevel(Area) is not Window parent) return;
        // Capture at click time. The progressive view may keep sampling
        // while the file dialog is open.
        using var buffer=new MemoryStream();
        SaveImage(buffer);
        string view=Game ? "Game" : "Scene";
        string suffix=PathSamples==0 ? "" : $"-{PathSamples}spp";
        var name=$"{view}-{DateTime.Now:yyyyMMdd-HHmmss}{suffix}.png";
        if (await Ui.Pick(parent,"Save frame as PNG","*.png",true,name) is not {} path) return;
        if (!Path.GetExtension(path).Equals(".png",StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("Choose a file ending in .png.");
        await SaveFrame(path,temp=>File.WriteAllBytesAsync(temp,buffer.ToArray()));
        session.Report("Saved "+path);
    }
}

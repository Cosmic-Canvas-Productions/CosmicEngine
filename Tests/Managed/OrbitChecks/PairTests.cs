using Cosmic.Studio;
using Cosmic.TestAssets;
using Avalonia.Rendering.Composition;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static async Task Pair(StudioWindow w)
    {
        var s=w.Session;
        var stream=s.Player.Stream;
        void Position(float value)=>s.Position(13,value,0,0);
        ulong selected=0;
        int overlays=0;
        void Select(int index)
        {
            w.Tree.List.SelectedIndex=index;
            selected=s.Selection.Single();
        }
        var pair=new StudioPair("Avalonia",s.Options.Check!,Select,
            Position,w.Shell.UpdateLayout,()=>w.Invoke("play"),()=>w.Invoke("play"),stream.Key,stream.Cancel,()=>stream.Dropped);
        void Arrived(WorldView view)
        {
            // A Scene render can still be in flight when Play selects Game.
            // Only a bitmap for the requested view ends that timing interval.
            if (selected==0 && view.Game==s.State.Playing && (view.Game || view.Shown.Stamp==s.State.Revision))
                pair.Arrived(view.LastDrawMs,view.LastTransferMs);
        }
        void Recorded(ulong id)
        {
            if (selected==0 || selected!=id || w.Scene.Shown.Stamp!=s.State.Revision) return;
            selected=0;
            ++overlays;
            pair.Arrived(0);
        }
        w.Scene.SelectionRecorded+=Recorded;
        w.Scene.Presented+=Arrived;
        w.Game.Presented+=Arrived;
        var compositor=ElementComposition.GetElementVisual(w.Shell)!.Compositor;
        var interop=await compositor.TryGetCompositionGpuInterop();
        if (interop!=null)
        {
            var handles=interop.SupportedImageHandleTypes.Select(t=>t+" "+interop.GetSynchronizationCapabilities(t));
            File.WriteAllLines(Path.Combine(s.Options.Check!,"Gpu.txt"),handles);
        }
        try { await pair.Run(w.RenderScaling); }
        finally
        {
            w.Scene.SelectionRecorded-=Recorded;
            w.Scene.Presented-=Arrived;
            w.Game.Presented-=Arrived;
        }
        File.WriteAllText(Path.Combine(s.Options.Check!,"Views.json"),System.Text.Json.JsonSerializer.Serialize(new
        {
            w.Queue.Allocations,w.Queue.Transfers,scene=w.Scene.Presentations,game=w.Game.Presentations,overlays
        },Json));
        Require(w.Game.Presentations>=270,"Expected Game arrivals for the Play samples.");
    }
}

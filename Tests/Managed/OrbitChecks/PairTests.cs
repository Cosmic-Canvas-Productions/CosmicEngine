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
        var pair=new StudioPair("Avalonia",s.Options.Check!,i=>w.Tree.List.SelectedIndex=i,
            Position,w.Shell.UpdateLayout,()=>w.Invoke("play"),()=>w.Invoke("play"),stream.Key,stream.Cancel,()=>stream.Dropped);
        void Arrived(WorldView view)
        {
            // A Scene render can still be in flight when Play selects Game.
            // Only a bitmap for the requested view ends that timing interval.
            if (view.Game==s.State.Playing)
                pair.Arrived(view.LastDrawMs,view.LastTransferMs);
        }
        w.Scene.Presented+=Arrived;
        w.Game.Presented+=Arrived;
        var compositor=ElementComposition.GetElementVisual(w.Shell)!.Compositor;
        var interop=await compositor.TryGetCompositionGpuInterop();
        if (interop!=null)
        {
            var handles=interop.SupportedImageHandleTypes.Select(t=>t+" "+interop.GetSynchronizationCapabilities(t));
            File.WriteAllLines(Path.Combine(s.Options.Check!,"Gpu.txt"),handles);
        }
        await pair.Run(w.RenderScaling);
        File.WriteAllText(Path.Combine(s.Options.Check!,"Views.json"),System.Text.Json.JsonSerializer.Serialize(new
        {
            w.Queue.Allocations,w.Queue.Transfers,scene=w.Scene.Presentations,game=w.Game.Presentations
        },Json));
        Require(w.Game.Presentations>=270,"Expected Game arrivals for the Play samples.");
    }
}

using System.Runtime.InteropServices;
using Cosmic.Tools;

namespace Cosmic.Studio;

// Immutable slider state lives on the UI thread until a render request
// takes a copy. The native viewport checks the stamp again after sync.
internal sealed record LightingPreview(Revision Stamp,SceneLighting Settings);

internal sealed partial class Session
{
    internal Action? ShowLighting {get;set;}
    internal LightingPreview? LightPreview {get;private set;}
    internal event Action? LightingChanged;

    internal void PreviewLighting(LightingPreview? value)
    {
        if (value==LightPreview) return;
        LightPreview=value;
        LightingChanged?.Invoke();
    }
}

internal static unsafe partial class Host
{
    [LibraryImport(Library)]
    internal static partial int cosmic_view_preview_lighting(nint view,Revision stamp,in SceneLighting settings);
}

internal sealed unsafe partial class Display
{
    internal void PreviewLighting(LightingPreview preview) =>
        Native.Check(Host.cosmic_view_preview_lighting(view,preview.Stamp,preview.Settings));
}

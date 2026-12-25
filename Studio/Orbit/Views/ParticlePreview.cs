using System.Runtime.InteropServices;

namespace Cosmic.Studio;

// A draft belongs to this editor selection and exact publication. Later
// edits and Play always request a fresh publication without the draft.
internal sealed record ParticlePreview(Revision Stamp,ulong Owner,ParticleState State);

internal sealed partial class Session
{
    internal ParticlePreview? EmitterPreview {get;private set;}
    internal event Action? ParticlesChanged;

    internal void PreviewParticles(ParticlePreview? value)
    {
        if (value==EmitterPreview) return;
        EmitterPreview=value;
        ParticlesChanged?.Invoke();
    }
}

internal static unsafe partial class Host
{
    [LibraryImport(Library)]
    internal static partial int cosmic_view_preview_particles(nint view,Revision stamp,ulong id,
        in Native.ParticlePacket state,uint bytes);
}

internal sealed unsafe partial class Display
{
    internal void PreviewParticles(ParticlePreview preview)
    {
        Native.ParticlePacket packet=new(preview.State);
        Native.Check(Host.cosmic_view_preview_particles(view,preview.Stamp,preview.Owner,in packet,
            (uint)sizeof(Native.ParticlePacket)));
    }
}

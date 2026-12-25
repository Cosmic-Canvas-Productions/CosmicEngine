namespace Cosmic;

/// <summary>Initial display and input policy for an exported game.</summary>
internal sealed record GameWindow(uint Width=1280,uint Height=720,uint Display=0,
    bool Fullscreen=false,bool DeveloperKeys=true,bool EscapeExits=true,uint MaxCatchUp=12)
{
    internal static readonly GameWindow Default=new();
    internal void Validate()
    {
        if (Width is <64 or >8192 || Height is <64 or >8192)
            throw new InvalidDataException("Choose a window width and height from 64 through 8192.");
        if (Display>256)
            throw new InvalidDataException("Display must be zero for automatic placement or a monitor number from 1 through 256.");
        if (MaxCatchUp is <1 or >120)
            throw new InvalidDataException("Choose a catch-up limit from 1 through 120 ticks per frame.");
    }
}

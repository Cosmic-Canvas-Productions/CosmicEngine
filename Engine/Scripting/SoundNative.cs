using Microsoft.Win32.SafeHandles;
using System.Runtime.InteropServices;

namespace Cosmic;

[StructLayout(LayoutKind.Sequential)]
internal struct SoundCommand
{
    internal ulong Id, Voice;
    internal uint Op, Flags;
    internal float Gain, Pan;
    internal uint Fade, First;
    internal ulong Script, Channel;
}

[StructLayout(LayoutKind.Sequential)]
public readonly record struct SoundPosition(ulong Sound,uint Frame,uint Flags)
{
    public bool Paused => (Flags&1)!=0;
    public bool Loop => (Flags&2)!=0;
}

[StructLayout(LayoutKind.Sequential)]
public readonly record struct SoundMeter(
    ulong Started, ulong Restarted, ulong Stolen, ulong Refused, ulong BlockHash,
    uint Active, uint Releasing, uint Ignored, uint Clipped, float Peak, uint Submitted);

[StructLayout(LayoutKind.Sequential)]
public readonly record struct SoundDelivery(
    ulong Accepted, ulong Rejected, ulong Played, ulong Skipped, ulong Missing,
    ulong Underruns, ulong Callbacks, ulong Failures, uint Queued, uint Reserved);

/// <summary>Device format at open. The game mix stays at 48 kHz stereo.</summary>
public readonly record struct SoundDevice(string Driver,uint Rate,uint Channels,uint BufferFrames);

internal sealed class SoundBankHandle() : SafeHandleZeroOrMinusOneIsInvalid(true)
{
    internal void Adopt(nint value) => SetHandle(value);
    protected override bool ReleaseHandle()
    {
        SoundNative.cosmic_sound_release(handle);
        return true;
    }
}

internal sealed class SoundWaveHandle() : SafeHandleZeroOrMinusOneIsInvalid(true)
{
    internal void Adopt(nint value) => SetHandle(value);
    protected override bool ReleaseHandle()
    {
        SoundNative.cosmic_sound_wave_close(handle);
        return true;
    }
}

internal sealed class SoundMixHandle() : SafeHandleZeroOrMinusOneIsInvalid(true)
{
    internal void Adopt(nint value) => SetHandle(value);
    protected override bool ReleaseHandle()
    {
        SoundNative.cosmic_sound_close(handle);
        return true;
    }
}

internal sealed class SoundOutputHandle() : SafeHandleZeroOrMinusOneIsInvalid(true)
{
    internal void Adopt(nint value) => SetHandle(value);
    protected override bool ReleaseHandle()
    {
        SoundNative.cosmic_sound_shutdown(handle);
        return true;
    }
}

internal static unsafe partial class SoundNative
{
    private const string Library = "CosmicNative";

    [StructLayout(LayoutKind.Sequential)]
    internal struct Info
    {
        internal ulong Id;
        internal float* Samples;
        internal uint Frames, Channels;
    }

    internal static void Prepare()
    {
        if (!BitConverter.IsLittleEndian || sizeof(Info)!=24 || sizeof(SoundCommand)!=56 || sizeof(SoundPosition)!=16 ||
            sizeof(SoundMeter)!=64 || sizeof(SoundDelivery)!=72 || cosmic_sound_version()!=1)
            throw new PlatformNotSupportedException("Incompatible Cosmic audio runtime");
        NativeBindings.Prepare(typeof(SoundNative));
    }

    internal static void Check(int status)
    {
        if (status==0) return;
        string reason=Marshal.PtrToStringUTF8(cosmic_sound_error()) ?? "Unknown Cosmic audio failure";
        throw status switch
        {
            1 or 2 => new InvalidDataException(reason),
            3 => new OutOfMemoryException(reason),
            4 => new IOException(reason),
            _ => new InvalidOperationException(reason)
        };
    }

    [LibraryImport(Library)]
    internal static partial uint cosmic_sound_version();
    [LibraryImport(Library)]
    internal static partial nint cosmic_sound_error();
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_create(ulong limit,out nint bank);
    [LibraryImport(Library)]
    internal static partial ulong cosmic_sound_digest();
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_wave_open(ulong id,byte* file,ulong bytes,
        out nint reader,out uint frames,out uint channels);
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_wave_read(SoundWaveHandle reader,float* samples,uint frames,ref ulong digest);
    [LibraryImport(Library)]
    internal static partial void cosmic_sound_wave_close(nint reader);
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_map(SoundBankHandle bank,SafeFileHandle file,ulong bytes,out byte* verification);
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_mapped(SoundBankHandle bank,ulong id,ulong offset,uint frames,uint channels);
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_buffer(SoundBankHandle bank,ulong id,uint frames,uint channels,out float* samples);
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_commit(SoundBankHandle bank);
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_finish(SoundBankHandle bank,out ulong identity);
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_info(SoundBankHandle bank,uint index,out Info info);
    [LibraryImport(Library)]
    internal static partial void cosmic_sound_release(nint bank);
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_open(SoundBankHandle bank,uint voices,out nint mix);
    [LibraryImport(Library)]
    internal static partial void cosmic_sound_close(nint mix);
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_enter(SoundMixHandle destination,SoundMixHandle previous);
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_step_v2(SoundMixHandle mix,SoundCommand* commands,
        uint count,uint frames,nint device,out SoundMeter meter,ulong* retired,uint retiredCount);
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_position(SoundMixHandle mix,ulong owner,ulong script,ulong channel,
        out SoundPosition position);
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_read(SoundMixHandle mix,float* samples,uint frames);
    [LibraryImport(Library)]
    internal static partial uint cosmic_sound_size(SoundMixHandle mix);
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_capture(SoundMixHandle mix,byte* destination,uint bytes);
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_restore_v2(SoundMixHandle mix,byte* source,uint bytes);
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_device(out nint output);
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_format(SoundOutputHandle output,out nint driver,
        out uint rate,out uint channels,out uint frames);
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_running(SoundOutputHandle output,uint run);
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_reset(SoundOutputHandle output);
    [LibraryImport(Library)]
    internal static partial int cosmic_sound_delivery(SoundOutputHandle output,out SoundDelivery report);
    [LibraryImport(Library)]
    internal static partial void cosmic_sound_shutdown(nint output);
}

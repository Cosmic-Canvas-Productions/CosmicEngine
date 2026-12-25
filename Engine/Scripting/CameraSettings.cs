using System.Runtime.InteropServices;

namespace Cosmic;

/// <summary>Automatic keeps document-order selection in scenes without a primary camera.
/// The highest-priority visible Primary wins, with the smaller object ID breaking ties.
/// Overlay cameras composite in ascending priority and ID order. Disabled cameras stay editable.</summary>
public enum CameraOutput : uint { Automatic, Primary, Overlay, Disabled }

/// <summary>Axial clipping in world units. Positive OrthographicHeight selects parallel rays.
/// A nonzero AspectRatio preserves an authored frame on differently shaped displays.
/// The normalized viewport starts at the top left. It may cover any portion of the display.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly record struct CameraSettings
{
    public float NearClip { get; init; } = .05f;
    public float FarClip { get; init; } = 150;
    public float OrthographicHeight { get; init; }
    public float AspectRatio { get; init; }
    public float X { get; init; }
    public float Y { get; init; }
    public float Width { get; init; } = 1;
    public float Height { get; init; } = 1;
    public CameraOutput Output { get; init; }
    public uint Priority { get; init; }
    public CameraSettings() {}
}

internal static unsafe partial class Native
{
    // Do not prelink additive imports on an older host. Legacy cameras
    // retain their projection defaults and unsupported edits fail explicitly.
    internal static partial class Cameras
    {
        internal static readonly bool Available=Probe();
        private static bool Probe()
        {
            try
            {
                if (cosmic_camera_profile_version()!=1 || sizeof(CameraSettings)!=40)
                    throw new InvalidOperationException("Incompatible camera settings layout");
                NativeBindings.Prepare(typeof(Cameras));
                return true;
            }
            catch (EntryPointNotFoundException) { return false; }
        }

        internal static void Require(CameraSettings settings)
        {
            if (!Available && settings!=new CameraSettings())
                throw new NotSupportedException("This host does not support authored camera projections and outputs");
        }

        [LibraryImport(Library)] private static partial uint cosmic_camera_profile_version();
        [LibraryImport(Library)] internal static partial int cosmic_object_v2(RuntimeHandle owner,ulong id,
            uint slot,out Item item,out LampProfile profile,out CameraSettings lens);
        [LibraryImport(Library)] internal static partial int cosmic_components_v2(RuntimeHandle owner,Revision stamp,
            ulong id,in Components parts,LampProfile* profile,CameraSettings* lens);
        [LibraryImport(Library)] internal static partial int cosmic_write_objects(RuntimeHandle owner,Revision stamp,
            Creation* items,uint count,LampProfile* profiles,CameraSettings* cameras,ulong* firstId,ulong* restored);
        [LibraryImport(Library)] internal static partial int cosmic_gameplay_camera(ulong generation,ulong id,
            uint slot,out CameraSettings lens);
        [LibraryImport(Library)] internal static partial int cosmic_gameplay_set_camera(ulong generation,ulong id,
            uint slot,float fov,in CameraSettings lens);
    }
}

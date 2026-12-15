using System.Numerics;
using System.Runtime.InteropServices;

namespace Cosmic;

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct ScenePhysics
    {
        public Vector3 Gravity;
        public uint Workers, Substeps, MaxPairs, MaxConstraints, MaxContactEvents, ScratchBytes, MaxCommands;

        internal static ScenePhysics Pack(in PhysicsSettings cfg) => new()
        {
            Gravity=cfg.Gravity, Workers=cfg.Workers, Substeps=cfg.Substeps, MaxPairs=cfg.MaxPairs,
            MaxConstraints=cfg.MaxConstraints, MaxContactEvents=cfg.MaxContactEvents,
            ScratchBytes=cfg.ScratchBytes, MaxCommands=unchecked((uint)cfg.MaxCommands)
        };

        internal readonly PhysicsSettings Read() => new()
        {
            Gravity=Gravity, Workers=Workers, Substeps=Substeps, MaxPairs=MaxPairs,
            MaxConstraints=MaxConstraints, MaxContactEvents=MaxContactEvents,
            ScratchBytes=ScratchBytes, MaxCommands=checked((int)MaxCommands)
        };
    }

    [LibraryImport(Library)]
    internal static partial int cosmic_scene_physics(RuntimeHandle owner, Revision stamp,
        out ScenePhysics settings, out uint present);
    [LibraryImport(Library)]
    internal static partial int cosmic_set_scene_physics(RuntimeHandle owner, Revision stamp, ScenePhysics* settings);
}

public sealed unsafe partial class Project
{
    // Null leaves configuration to the game. Explicit defaults still own
    // the settings. This reads the scene in either edit or play mode.
    public PhysicsSettings? GetScenePhysics(Revision expected)
    {
        lock (gate)
        {
            Native.Check(Native.cosmic_scene_physics(owner,expected,out var settings,out var present));
            return present!=0 ? settings.Read() : null;
        }
    }

    // One undoable document edit. It creates no body, solver or script.
    public void SetScenePhysics(Revision expected, PhysicsSettings? settings)
    {
        var packed = settings is { } value ? Native.ScenePhysics.Pack(in value) : default;
        lock (gate)
            Native.Check(Native.cosmic_set_scene_physics(owner,expected,settings.HasValue ? &packed : null));
    }

    // Only an open solver reports active settings. A scene can carry
    // settings and still have no bodies in a particular play.
    public PhysicsSettings? ActivePhysicsSettings(Revision expected)
    {
        lock (ScriptGate) return LivePhysics(expected)?.Settings;
    }
}

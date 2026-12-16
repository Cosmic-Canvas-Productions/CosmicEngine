using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;
using System.Numerics;
using System.Text.Json.Serialization;

namespace Cosmic.Tools;

internal sealed record PhysicsValues(float[] Gravity, uint Workers, uint Substeps, uint MaxPairs,
    uint MaxConstraints, uint MaxContactEvents, uint ScratchBytes, int MaxCommands);

internal sealed record ScenePhysicsReading(Snapshot State, bool Saved, PhysicsValues Settings, PhysicsValues? Active);

[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record PhysicsPatch(float[]? Gravity=null, uint? Workers=null, uint? Substeps=null,
    uint? MaxPairs=null, uint? MaxConstraints=null, uint? MaxContactEvents=null, uint? ScratchBytes=null,
    int? MaxCommands=null)
{
    internal PhysicsSettings Apply(PhysicsSettings current)
    {
        if (Gravity is { Length: not 3 }) throw new McpException("Gravity takes three numbers in metres per second squared");
        return current with
        {
            Gravity=Gravity==null ? current.Gravity : new Vector3(Gravity[0],Gravity[1],Gravity[2]),
            Workers=Workers ?? current.Workers,
            Substeps=Substeps ?? current.Substeps,
            MaxPairs=MaxPairs ?? current.MaxPairs,
            MaxConstraints=MaxConstraints ?? current.MaxConstraints,
            MaxContactEvents=MaxContactEvents ?? current.MaxContactEvents,
            ScratchBytes=ScratchBytes ?? current.ScratchBytes,
            MaxCommands=MaxCommands ?? current.MaxCommands
        };
    }
}

internal sealed partial class SceneTools
{
    private static PhysicsValues Values(PhysicsSettings cfg) =>
        new(Coordinates(cfg.Gravity),cfg.Workers,cfg.Substeps,cfg.MaxPairs,cfg.MaxConstraints,
            cfg.MaxContactEvents,cfg.ScratchBytes,cfg.MaxCommands);

    [McpServerTool(Name="scene_physics_settings", ReadOnly=true, OpenWorld=false, UseStructuredContent=true)]
    [Description("Inspect solver settings at a scene revision. Settings shows the saved values or engine defaults. Saved is true when the scene owns configuration. Active appears only for a running solver and can differ when a script configures play.")]
    public ScenePhysicsReading PhysicsOptions(string revision) => Access(() =>
    {
        var state=Expected(revision);
        var saved=project.GetScenePhysics(state.Revision);
        var active=state.Playing ? project.ActivePhysicsSettings(state.Revision) : null;
        return new ScenePhysicsReading(Describe(state),saved.HasValue,Values(saved ?? new PhysicsSettings()),
            active is { } live ? Values(live) : null);
    });

    internal Snapshot SetSettings(string revision, PhysicsSettings? value) =>
        Change(revision,stamp=>project.SetScenePhysics(stamp,value));

    [McpServerTool(Name="scene_set_physics_settings", Destructive=true, OpenWorld=false, UseStructuredContent=true)]
    [Description("Edit saved solver settings in one undo action. Supply settings with just the fields to change. Missing or null fields keep saved values or engine defaults. An empty object gives the scene ownership. Gravity has three components in metres per second squared. Workers include the caller (1 to 16). Substeps (1 to 8) divide one engine tick. Omit settings and set clear=true to give configuration back to scripts. A scene with saved settings rejects a second configuration in OnStart.")]
    public Snapshot SetPhysicsOptions(string revision, PhysicsPatch? settings=null, bool clear=false) =>
        Change(revision,stamp=>
        {
            if (clear == (settings!=null)) throw new McpException("Supply settings or choose clear=true");
            PhysicsSettings? next=settings?.Apply(project.GetScenePhysics(stamp) ?? new PhysicsSettings());
            project.SetScenePhysics(stamp,next);
        });
}

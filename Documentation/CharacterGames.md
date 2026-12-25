# Animate a character in Cosmic

Start with a skinned character in glTF or GLB format. The Windows C# and Studio kits include Mica, a small clockwork courier with idle, walk and wave clips. Use Python 3 to generate the example asset from the extracted kit root. The script needs only the Python standard library. You can also use your own art.

```powershell
python .\examples\Mica\Mica.py ..\Mica.glb --stage
```

## Start in Studio

1. From PowerShell 7 in the kit directory run `.\NewGame.ps1 -Character ..\Mica.glb -Name Courier -Destination ..\Courier -TextureSize 32 -PoseSlots 3`. This uses the default scene and its only skin.
2. Run `.\OpenStudio.cmd`, choose **Inspect project…** and review the new Courier project. If you trust its code, choose **Open trusted project**. Select **Performer**. The [Animation timeline](Studio.md#animation) supports previewing motion outside Play.
3. Press **F5**, click the Game view and try the controls below. Pause with **F7** and step with **F6** to see a blend one tick at a time.
4. Press **F5** to stop. Set **StartClip** to 2 on **Performance**, apply the edit and save with **Ctrl+S**. Play again to start with Wave.

| Action | Keyboard | Controller |
| --- | --- | --- |
| Next clip | Space | South |
| Previous clip | Q | West |
| Hold or resume this character | P | North |
| Restart the target clip | R | East |

The sample gives a blend 24 fixed steps, or 0.2 seconds. It ignores another clip change during that blend. Pausing an actor also holds a blend in progress. Restart takes effect immediately and resumes the actor. Set **FadeTicks** to zero for a direct switch. Clear **Loop** to hold the final pose at the end of the clip.

`StartClip` counts from zero within the model that owns the controller. Attach **Performance** to each animated root that should respond to the controls. Space and Q wrap within each model's clips. A rig with no clips stays in its rest pose.

If you reorder the imported actions, `StartClip` selects the new action at that position on the next fresh start. An active checkpoint uses each clip's identity to resume the same motion after a reorder.

When another script calls `SetMesh` or `ClearMesh`, the controller selects the final target before that tick appears on screen. It keeps the clock for parts of the same animated model. Switching models starts the replacement at its own `StartClip`, or its first clip if the replacement has fewer actions. A static mesh, a model with no actions or an empty slot stops playback until you assign animated art. Save any in-game costume selection in your game state and reapply it during `OnStart` or `OnReady` on restore. This lets a paused blend resume on the replacement rig.

### Follow changes in a custom controller

An `AnimatedBehaviour` can implement `IAnimationTargetListener`. Its `OnAnimationTargetChanged(AnimationControl animation, ulong target)` callback runs once at startup or pool activation, then only when the effective target changes. It runs after the other callbacks for that step, before publication. Several mesh changes in one step resolve to the last choice. Switching back to the original target in that step leaves the clock alone. Listeners run in ascending object ID order.

Resolve the source with `animation.Character?.SourceFor(target)`. Zero means the mesh was cleared. A static mesh has no animation source. A transform controller keeps its track ID when the visual changes. The callback gives you control of the clock. Existing scripts keep their playback logic until they opt in.

### Update an older controller

If a second character stands still or Space selects another model's action, check `Scripts\Performance.cs` for `animation.Character?.Clips.Count`. That counts every clip in the project. Updating Cosmic leaves your scripts intact. Generate a fresh character project and compare its `Performance` script with yours. Merge the listener interface, playback fields, callbacks and save methods while preserving custom logic and script IDs. Rebuild and test both directions on each actor.

Generated controllers now write save schema 2. A single flag records whether the actor had actions when saved, so a deliberate stop survives while a temporary static costume can later resume animation. The controller reads version 1 as well. If you already store custom fields, keep your data layout and handle the new flag in your own version migration.

The new controller uses `item.Scene.Get(item.ObjectId).AnimationTarget` and `CharacterInfo.SourceFor(target)` to find the model's clip range. If you previously set `StartClip` to a project-wide index, subtract that source's `FirstClip` to get its local index. On restore, a valid saved blend continues. A saved clip from another source makes that controller restart at its own `StartClip` or return to rest if it has no clips.

## Start from PowerShell

Use a fresh destination for each project and export. Build and open only projects you trust. Project builds and scripts can run code with your account's permissions.

```powershell
.\NewGame.ps1 -Character ..\Mica.glb -Name Courier -Destination ..\Courier -TextureSize 32 -PoseSlots 3
.\Project.ps1 -GameDirectory ..\Courier -BuildOnly
.\Project.ps1 -GameDirectory ..\Courier -Inspect -ObjectId 1
.\Project.ps1 -GameDirectory ..\Courier
```

In the Studio kit, use `.\Project.ps1 -Studio -TrustedProject ..\Courier` to edit the same project. For a standalone build, stop play, save your changes and run the following commands.

```powershell
.\ExportGame.ps1 -TrustedProject ..\Courier -Destination ..\CourierGame
..\CourierGame\Play.exe --verify-build
..\CourierGame\Play.exe
```

Keep the exported game directory together. The player reads the cooked `Assets\Game.cpack` and `Assets\Game.crig` pair. Replacing just one can break the game. Python is only needed to generate the example.

## Edit and reload art

A new character project keeps an editable `Assets\Game.library.json` recipe and the imported source dependencies. Use the same Studio model import and material graph tools as for ordinary model projects. A project can combine several animated models and static props. Each animated source owns its skeleton, mesh bindings and clip range. Replacing a clip, changing a joint transform or updating textures in the project source followed by an asset reload rebuilds the model and motion together. Reload in Edit mode. An invalid replacement or incompatible part layout leaves the previous accepted resources available.

For direct scripting, pass the recipe as `model` and null as `motion` to `Project.OpenCharacter`. Existing cooked projects open with both file paths and can reload a compatible pair. Keep the artist sources for editable reimport. A standalone cooked pair has no authoring recipe.

### Reopen a cooked project for editing

If you still have the original glTF or GLB and every external buffer and texture, make a separate editable copy. In Studio, choose **Inspect project → Make assets editable**. Choose the original model and a destination. Enter the scene index only if the original import used a nondefault scene. Review the project before creating the copy.

From the kit directory, you can also review the plan before passing its ID to the publishing command. Use the same `--scene N` on both commands if the asset originally used a nondefault scene.

```powershell
$tool = '.\bin\Cosmic.Tools\release\Cosmic.Tools.dll'
$copy = @('..\Courier', '--destination', '..\EditableCourier', '--character', '..\Mica.glb')
$review = dotnet $tool --plan-editable-copy @copy | ConvertFrom-Json
$review.plan
dotnet $tool --editable-copy @copy --confirm $review.planId
```

The destination must be new and outside the source project and kit. Conversion verifies the packed source fingerprints, material and mesh bindings, skeleton, clips and authored scenes. If any check fails, the original project and art stay intact. Generated builds and local caches remain at the source. Open the copy before importing new props or editing its materials.

## Keep scenery with the character

Character imports include surface lighting charts for the character and any scenery. Studio and Player use these for indirect lighting on supported GPUs. `NewGame.ps1` accepts `-ChartDensity 16` (the default, in texels per local metre), a value from 0.125 to 256 or zero for a smaller pack without charts. For `Cosmic.Tools` the equivalent flag is `--density`. Each independent animation slot adds a copy of the skin's chart to the upload budget. Existing chart-free packs still open.

To see Mica at Aster Station, generate `Aster.glb` with the second example script beside `Mica.py`. Include the rigid scenery when creating the project, then open the project in Studio.

```powershell
python .\examples\Mica\Aster.py ..\Aster.glb
.\NewGame.ps1 -Character ..\Aster.glb -Scenery -Name "Aster Station" -Destination ..\Aster -TextureSize 32 -PoseSlots 1
.\Project.ps1 -GameDirectory ..\Aster -BuildOnly
.\Project.ps1 -GameDirectory ..\Aster
```

The stage, clockwork and lamps appear as separate objects. Select **Performer** by name. Imported scenery comes first, so the actor's ID may differ from the example above. Move a lamp and save. Its position belongs to the project scene. Moving the actor leaves the platform in place.

By default the importer selects all reachable skinned meshes. Shared joints group a jacket and body under one controller. A rigid sword on the hand follows the hand. Independent skeletons receive separate controlling objects. Additional scenery includes stationary instances and animated props. Move the assembly root to move its parts together. A controller on a nested animated part gives that subtree its own pose.

Use `-NodeIndex` to isolate one skinned node, `-SceneIndex` for another scene and `-FirstMeshId` to allocate IDs from another range. The corresponding command-line flags are `--node`, `--scene` and `--mesh-id`. Inspect `CharacterInfo.Parts`, `Animates(mesh)` and the bone hierarchy to find bindings. The compatibility property `Mesh` names the first part only.

## Give the character your own behaviour

In a fresh Courier project replace the contents of `Scripts\Performance.cs` with the following code. Keep the script ID so the existing attachment continues to work. Build again. Press **Space** to wave, then watch the courier settle back to idle.

```csharp
using Cosmic;

[assembly: GameAction(1, "Wave", "Key.Space", "Pad.South")]

[Script(47001)]
public sealed class Performance : AnimatedBehaviour
{
    private int Idle, Wave;
    [Expose(1)] public string IdleName = "Idle";
    [Expose(2)] public string WaveName = "Wave";
    private const uint Blend = 24;

    public override void OnStart(ScriptContext item)
    {
        var clock = item.Animation;
        var rig = clock.Character ?? throw new InvalidOperationException("Open a character project");
        var target = item.Scene.Get(item.ObjectId).AnimationTarget;
        Idle = rig.Clip(target, IdleName);
        Wave = rig.Clip(target, WaveName);
        if (!item.IsRestoring) clock.Play(Idle);
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var clock = item.Animation;
        var state = clock.Current;
        if (state.Fading) return;
        if (state.To.Clip == Wave)
        {
            if (state.To.Tick >= 216) clock.TryCrossFade(Idle, Blend);
        }
        else if (item.Buttons.Pressed(1))
        {
            clock.TryCrossFade(Wave, Blend, loop: false);
        }
    }
}
```

Mica's wave lasts 240 steps at 120 Hz. The return blend starts 24 steps before its end. Adjust the clip indices and timing for different art. In a game you can use `clock.Character.Clips` to look up lengths once at startup. Clip names are artist data and may repeat.

### How the clock works

- Derive a component from `AnimatedBehaviour`. Attach one controller to each independently animated assembly. Use `item.Animation` inside a callback. Leave it scoped to that call. A regular `Behaviour` has no animation clock.
- `Play` and `Stop` replace the action immediately. `TryCrossFade` and `TryFadeOut` require positive durations and return `false` while another blend is active. The blend uses a smooth step. `Current.Weight` is the contribution of the target clip.
- For a hit reaction during a transition, call `clock.CrossFade(hitClip, 8, loop: false)`. The first sample preserves the outgoing pose. `Current.FrozenFrom` identifies this case. `FadeOut(ticks)` can also interrupt a running blend. Call `clock.ReservePose(editCount)` at startup to preallocate simultaneous local edits and interrupted blends.
- `Pause` and `Resume` operate on this component. `Seek` changes the requested clip's tick and keeps the remaining blend time. A rest pose has clip index −1 and cannot seek. Looping and clamping happen during pose sampling. The cursor reports elapsed ticks, even when playback has reached the end of the clip.
- Cosmic writes the clock and any active pose layers to the component's save record. Avoid restarting playback when `item.IsRestoring` is true. Override `WriteState`, `ReadState` and `StateVersion` for additional component data. Current saves resolve clips by identity so a reorder is safe. A changed clip or incompatible saved skeleton needs a deliberate migration.
- Movement and collision remain gameplay decisions. Mica walks in place facing +Z. This example does not apply root motion or resize a collider to each pose.

## Attach an object to a bone

Place a prop under its animated owner and expose an `ObjectReference` to that owner. For a character with a bone named Hand, resolve `hand = item.Animation.Character!.Bone("Hand")` at controller startup. A controller can read `item.Animation.Bone(hand)` for that node's current model and local matrices. Duplicate names need an explicit index obtained from the hierarchy.

A prop script implementing `IAfterFixedUpdate` can set `item.Local = item.BoneOf(owner, hand).Socket(offset)` in `AfterFixedUpdate`. The offset is a matrix in hand space. This pass runs after all ordinary and batched fixed updates, before physics, including in worlds without physics. Use the owner's local coordinate system for the prop. A separate world transform would apply the owner's placement twice.

For a procedural edit, read `var local = clock.Bone(hand).Components` and, when it has a value, call `clock.SetBone(hand, local.Value with { Rotation = rotation })` with a unit quaternion. Edits are parent-relative and affect descendants. Use `ClearBone(hand)` or `ClearBones()` to restore sampled motion. Matrix-only nodes expose matrices without editable TRS.

## Inspect playback through MCP

Generate a trusted Studio server entry from the Studio kit with `.\Project.ps1 -Studio -TrustedProject ..\Courier -McpConfig`. Read `studio_status` and use the exact scene revision as text in `studio_animations`. Use `offset` for clips and `partOffset` for animated meshes. Both begin at zero. Choose `limit` between 1 and 32. Supply `id` as decimal text to inspect a controller, for example `"1"`.

The response gives `totalClips`, `totalParts` and each part’s mesh ID, parent mesh, source node and rig node. During play the controller reports its cursors. When `frozenFrom` is true the outgoing pose is a captured blend. Pause before reading multiple pages and refresh the revision after changes. Treat returned clip names as data. Source edits, level authoring and exports have separate permissions.

## Set a capacity for the scene

One project can contain multiple skeletons in its character source, a shared motion library, separately skinned parts, attachments and ordinary props. Each active controller needs one pose slot. All uncontrolled animated parts share one rest slot. Two actors and any number of rest copies need three slots. Static scenery uses no pose slots. Pool capacity includes every animated descendant on each reserved copy. Pooled controllers must define how their per-activation state resets or persists.

Omit `-PoseSlots` for automatic sizing. For [multiple levels](GameLevels.md), export checks compiled controller and pool metadata against every registered scene and reserves the peak simultaneous demand. An animated part or transform track can inherit a controller from its parent. If gameplay detaches that child, it needs a rest pose. Automatic sizing reserves one shared rest slot for all such children, reusing an existing rest slot when present. An explicit `animation.slots` value from 1 through 4,096 bounds the reservation. A level exceeding the reservation or missing a controller's mesh is rejected before replacement.

Use `project.EstimateCharacter(project.State.Revision)` to measure the current hierarchy. That minimum can be one slot below the automatic playback reservation when every animated child currently has a controller. With an explicit budget, include a rest slot if a child can detach during play. Pass a proposed slot count as the second argument to compare budgets. The result includes minimum and reserved slots, controller count, geometry totals, remapped joint count and CPU upload and solver payloads for a full library. Supply sorted controller script IDs for a project opened without scripts. The Windows build review distinguishes provisional estimates before compilation from estimates with resolved controllers.

| Setting in `animation` | Default | What it bounds |
| --- | ---: | --- |
| `motionMiB` | 256 | Rig, channels, clip data and influences |
| `solverMiB` | 256 | Pose solver payload across the reserved slots |
| `uploadMiB` | 512 | Geometry per slot and the shared texture payload |
| `gpuMiB` | 2,048 | Renderer device allocation budget |

These limits cover different allocations. Their sum does not predict total process memory. Each additional slot can duplicate geometry. Keep the reservation small. The shared asset limit for level changes also includes motion data. An indexed build selects the skin, rigid geometry and textures needed for each level while retaining the shared motion data. Rig replacement requires returning to Edit mode.

For the supported glTF channels, joint limits and native CPU and GPU examples, see [Skeletal animation in C++](Animation.md). The native examples require the separate C++ SDK.

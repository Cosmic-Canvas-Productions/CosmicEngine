# Cosmic Studio on Windows

[Phase 3 results](Phase3Report.md) · [Package Manager](StudioPackages.md)

## Start in a source checkout

Install the [Windows build prerequisites](BuildingFromGit.md#toolchain). Open PowerShell 7.4 or newer at the repository root. The first build uses the network to restore dependencies. Build the editor, Player and authoring tools together, then open the project chooser.

```powershell
.\Cosmic.ps1 Build -Target StudioKit -Configuration Release
.\OpenStudio.ps1
```

After that build, `OpenStudio.cmd` also opens the chooser. To edit a bundled sample, build it first with the same configuration, for example `.\Cosmic.ps1 Build -Target Relay -Configuration Release`. Use the matching sample name for Meridian or Orbit.

For the full editor checks, follow the [test and fixture instructions](OrbitVerification.md#build-and-fixtures). Use `-Offline` only with a [prepared local cache](Phase1CBuild.md). Review `.\Cosmic.ps1 Storage -Json` before a large build. If you have enough disk space and intend to keep existing output above the configured limit, add `-AllowLarge` to the build command.

### Launch options

```powershell
.\OpenStudio.ps1
.\OpenStudio.ps1 -Sample Meridian -Raster
.\OpenStudio.ps1 -Sample Relay -Raster
.\OpenStudio.ps1 -InspectProject 'D:\MyGames\KnownGame'
.\OpenStudio.ps1 -TrustedProject 'D:\MyGames\KnownGame' -Raster
```

Launch one at a time. Sample mode uses a separate save directory under out/Phase3/Interactive. Keep the original data as a reference. Use `-SafeMode` to suppress optional code and `-NoUserPackages` to check without personal tools. In the source examples below replace `.\bin` with `.\out\Managed\bin` when running from a checkout.

## Start in an extracted Studio kit

Extract to a writable Windows x64 folder. Keep the kit together and store games in separate directories. Use a Vulkan 1.3 driver and the .NET 10 SDK for authoring. Double-click **OpenStudio.cmd** to create or inspect a project. From PowerShell in the kit directory, launch one of these commands.

```powershell
$studio = Resolve-Path .\bin\Cosmic.Studio\release\Cosmic.Studio.exe
& $studio --start
& $studio --inspect 'D:\MyGames\KnownGame'
& $studio --project 'D:\MyGames\KnownGame' --trust-project --raster
```

**New project** creates an empty scene and an editable library of shapes and materials. Choose a parent directory and a new folder name. **Inspect project…** reads the project report without loading its C# or running an importer. A project path without a trust flag also opens this report. Confirm the kit, shared files, local files and problems before proceeding. **Open trusted project** and `--trust-project` allow game code to execute. Review editor code separately. **Safe mode** or `--safe-mode` lets you diagnose package issues. Use `--no-user-packages` to test project independence and `--profile PATH` to isolate settings and local grants. Ctrl+Shift+O opens a separate project window with its own trust decision.

Keep a pinned game with its original kit. For a supported upgrade choose **Plan upgrade copy…**, select an unused path and **Review plan**. Only use **Trust and validate copy** after reviewing the sources. The operation runs code in the new copy. Cancel before publication to keep the original and abandon the staging operation. If files change during review, inspect again. Keep the original until the upgraded game has passed your own checks.

## Navigate

| Action | Default |
| --- | --- |
| Search the offline Studio guide | F1. Search for a tool, feature or shortcut and choose a topic. |
| Find a command | Ctrl+K. Search by label, provider or ID. Arrow keys select a result. Enter invokes it and Esc cancels. |
| Play or Stop | F5 or the fixed triangle or square in the main window |
| Pause or resume | F7 |
| Advance one tick | F6 |
| Release Game input | Shift+Esc. While captured ordinary keys go to the game. |
| Open, save, save a new copy | Ctrl+O, Ctrl+S, Ctrl+Shift+S |
| Undo and redo | Ctrl+Z and Ctrl+Y outside a text editor |
| Scene tools | Q selects. W moves. E rotates. R scales. G toggles snap. Release the right mouse button to use these shortcuts. |
| Scene camera | Right-drag to look around. Press F to frame a selection, then Alt+left-drag to orbit it. Home resets the view. |
| Switch settings | Edit → Preferences or Ctrl+, |
| Review jobs and requests | Window → Activity or click the status message |

Select an object, edit its name or a component field and press Enter. Esc discards that field's draft. An incomplete draft stays on the original object. A conflicting edit keeps your draft available for review. Save and Play use committed values. Lock a selection with the padlock in any Inspector. Use the magnifier to reveal property search. Drag a compatible reference from Hierarchy or Project, or choose from the circular picker. Use Add Component to attach new behavior.

## Arrange the workspace

Drag a tab to the center of another group to join it, onto the header to reorder it, or to an edge to split. Drop outside a workspace to float. Hold Ctrl when dragging to move a whole tab group. Esc cancels a preview. Double-click a tab to maximize or restore its group. Floating windows accept their own splits. Closing a floating window returns its panels. Close a single tab from the panel menu. Window also offers keyboard commands for moving, splitting and returning panels.

Use the layout selector to switch between working arrangements, lock movement, save a named personal preset or undo a revert. Studio remembers a working copy per preset, project ID and checkout location. Changing a tab, flying the camera or moving a window does not change the preset. **Update preset** writes a named personal preset. Built-in and package templates support **Save As**. Exported layouts carry relative splits, groups and provider choices. Import previews their contents. Windows that no longer fit an available display return to a visible screen. Use **Restore displays** after reconnecting.

Open the Inspector's panel menu for the implementation on this tab, another Inspector alongside, checkout defaults and per-script preferences. Missing providers fall back to built-in controls. A game can optionally name reviewed project or kit providers in Settings/Inspectors.json with a panel ID and a components map keyed by script ID. For an example of a layout provider see [InspectorLayout.cs](../Templates/Editor/InspectorLayout.cs).

Under Preferences choose a command and assign shortcuts, pin it to the left or right, or create a personal menu. Select a target tab for Scene pins. Duplicate and export shortcut profiles separately. Use the **Appearance & input** tab for contrast, label size, sensitivity and notification settings. Presentation data and security decisions are separate. By default the local profile lives in `%LOCALAPPDATA%\Cosmic\Studio`. A separate `--profile <directory>` must be outside the game.

## Review work

Activity groups each background job by actor and stage. Select an entry to inspect its latest details. Cancel is available during supported preparation steps. Publishing a verified export ends that cancellation window. Progress shows units or stages, independent of how much time each step needs. Console retains detailed session messages. **Since review** shows the local history since the last explicit marker. Reviewing does not approve any tool or resolve an outstanding request.

## Navigate and preview

Studio opens the visible viewports in your saved layout. **Game** uses the default view if the scene has no active camera and indicates that in its toolbar. To use your framing in a scene without a camera, choose **Camera from Scene view** (`Ctrl+Alt+C`) in a perspective Scene view. The camera keeps the field of view, clipping distances and any fixed aspect ratio. Moving the Scene camera later leaves the game camera in place. **Depth** displays distance in grayscale. Choose **Lit** in the Scene toolbar to see materials.

Double-click a model in the Project browser to place and frame it. Framing includes distant parts of a hierarchy. Select an individual part and use **Frame** to look closer. If Scene is hidden, the first available camera can finish framing when the tab opens. Changing the camera or selection cancels a pending framing request.

In an isolated Scene, a new model sits outside the isolated branches and the view stays on the current subject. Choose **Leave isolation** to see the model and its transform handles. Isolation ends when you remove its last root, open another scene or enter Play.

During longer updates, Studio keeps the last image visible and shows elapsed time while it waits for the renderer, prepares resources or renders a new frame. If Vulkan reports an error, review the details in Activity, then use **Retry viewport** in the affected view.

**Look around.** In Perspective, hold the right mouse button and move the mouse to turn in place. Drag right to look right and up to look up. Keep holding the button and use WASD to fly, Q to descend and E to rise. Let go of the movement keys to keep looking from your new position. Release the button or press Esc to stop. A plain right-click opens the Scene menu.

**Adjust travel speed.** While holding the right button, scroll to change the speed shown in the corner. Four wheel steps double or halve it. Each Scene view remembers its own speed. Hold Shift for a temporary fourfold boost. With the Scene focused, the arrow keys also move the perspective camera. To change how far the mouse turns the camera, open **Edit → Preferences → Appearance & input** and adjust **Scene navigation sensitivity**.

**Inspect an object.** Select it and press F to frame it. Hold Alt and left-drag to orbit the new pivot. Middle-drag or Ctrl+Alt+left-drag to pan. Scroll to move closer or farther away, or Alt+right-drag up or right to zoom in. In Orthographic, right-drag also orbits.

Choose **Window → New Scene view** to work on a second camera. Store one viewpoint per Scene with Ctrl+Alt+B and return with Alt+B. Use O to switch projection, or choose an axis under **Perspective → Align orthographic view**. Both projections support lit and traced views. Use camera components for [gameplay cameras and split screens](GameRendering.md#cameras). Select a camera and press Shift+C to inspect its field of view. The preview follows edits and undo, including after changing render quality, output size, statistics or object visibility. Home leaves the preview.

For exact framing choose **Perspective → Set Scene view…**. Enter the eye, target and up direction. Vertical FOV takes degrees or a value such as `0.91 rad`. A valid entry updates just this viewpoint. Use **Create → Camera from Scene view** to add it to the game.

Use Q to pick or draw a box over mesh bounds centers. Ctrl or Shift extends the selection. I isolates the current branches in that view. It leaves the authored scene, other views and Play alone. Drag the move arrows, rotation arcs or scale handles to transform the selection around the last selected pivot. The center grip moves in the image plane or scales uniformly. A child follows its selected parent once. Esc cancels the preview. Releasing commits one undoable edit for the whole selection. Rigid roots require unit scale.

Hold Ctrl for temporary snapping. The magnet or G toggles snapping. The Snap menu displays the current step. Use it or **Perspective → Navigation and snapping** to change the steps, choose local translation or arm a snap, then click a mesh outside the moving branches. Surface snap places the active pivot at the depth-tested sample. Vertex snap uses the nearest indexed vertex in the picked section, including the displayed pose of a deformed mesh. Both move the selection together.

**Preview** sets a Game view's independent lighting quality, render size, frame limit and diagnostic overlay. When Scene and Game share a tab group, the same output size and the same rendering path allow Studio to transfer the renderer even if the lighting preset and internal resolution differ. Visible split views keep their own cameras and histories. **Full screen** chooses the display. Shift+Esc releases input and returns a full-screen window to its tab. Main-window Play remains available.

Choose **Lighting quality** in Scene's **Perspective** menu or Game's **Preview** menu. Each lit view keeps its own preference in the layout. Quality changes leave the scene, camera settings and other views untouched. **Use raster lighting** previews the path available without hardware ray queries, including [voxel lighting](Transport.md#indirect-lighting-without-surface-charts) on supported devices. Turn it off to return to automatic selection. Older libraries with chart density zero can also use voxel lighting with ray-traced direct shadows. Check the active path in rendering statistics. Launching Studio with `--raster` forces raster lighting in every view.

Under **Render size**, QHD gives 2560 × 1440 and UltraHD gives 3840 × 2160. The output size sets the saved frame dimensions even in a small dock. Performance reconstructs a 4K frame from 2560 × 1440. Path-traced stills use the full output size. Larger views need more GPU memory and take longer to read back.

Use **Render scale** to lower the real-time input resolution while keeping a lighting preset. For example, choose **High**, **QHD**, then **67%**. The renderer shades 1707 × 960 pixels and reconstructs 2560 × 1440 with temporal antialiasing. The menu shows the exact input size for each choice. Lower scales lose fine detail in motion. Game UI and the path-traced reference stay at output resolution. **Follow preset** restores the recommended scale. Choosing a lighting preset does the same.

Player accepts `--render-scale` between 0.5 and 1 for real-time rendering, including `--authored` captures. To reproduce that QHD setting, use `--size 2560x1440 --quality high --render-scale 0.6666667`. Omit the scale when using `--path-trace`.

Enable **Prefer voxel lighting** to preview a large or animated scene at lower cost. The renderer uses a shared 3D grid for bounced light, retaining ray-traced direct shadows on suitable hardware. Occlusion, reflected detail and light leaking around thin surfaces are coarser than with surface GI. Disable the preference to return to automatic lighting. Follow **Rendering statistics** to see the actual path. Changing the lighting path recreates that viewport's renderer and can pause briefly while shaders load. The [path-traced still](#render-a-still) remains available on ray-capable views.

**Rendering statistics** shows the active lighting path, internal and output resolutions, GPU time and allocated memory. **GI passes** adds the time spent on surface capture or voxelization, indirect transport and ray gathering. A static view can reuse the lighting data for free on that frame. **Shading** includes the cost of applying lighting at visible surfaces. The **Tools → Profiler** timeline shows the distribution of GPU time below the selected frame. Move the pointer across the timeline or use the arrow keys to inspect a spike. Hover over the colored labels for details. The saved JSON includes each group in `renderer.passes`. The top-level `renderer.captureMs` includes completion and readback. Its `renderer.displayCopyMs` component measures only readback. The GPU capture time is `renderer.passes.captureMs`.

When Play feels slow, compare **Worker** with the GPU time. **Prepare** covers the CPU work in the renderer through submission and bookkeeping. **Fence** waits for a reusable frame slot. **Completion** waits for the image and collects the results. **Readback** makes the finished pixels available to Studio. This is usually near zero when Studio can read BGRA rows directly. The worker also publishes the scene and processes editor queries. **Bitmap** measures the separate UI operation that updates the visible image. GPU work overlaps the worker, so adding GPU time to these intervals would count it twice.

In the Profiler, select a frame to compare its simulation tick with **Latest tick** at UI delivery. **Queue** is the delay from request to graphics worker. **Publish** includes syncing the world and UI on that worker. **UI dispatch** measures the delay from a ready image to its callback. The JSON `delivery` object records these timings, the tick at request and the active preview limit. Its paint count advances once per new image drawn by Avalonia. The replacement count advances when another image arrives first. These counters cover earlier frames in the same view. The window compositor can introduce additional delays.

Use **Record** during Play to trace input in the primary Game and Scene views. **Input → draw** begins when Studio routes input, includes the wait for a fixed tick, and ends when Avalonia records the first image containing that tick. **Input → render** follows that draw through completion of the compositor batch. Both measurements use the earliest event in a group processed together. The capture stores timing and tick numbers without recording keystrokes, positions or text. An input may have no visible effect on a particular game. The desktop compositor and monitor can add delay after this measurement.

In saved JSON, `delivery.cadence` separates ticks intentionally omitted by the view target from missed opportunities to render a sample. **Clock drops** count simulation ticks dropped since Play resumed. **Replaced before draw** counts delivered bitmaps superseded before the UI drew them. A null `delivery.ui.drawn` means the outcome was unknown when recording ended. Inspect both views when moving a window between displays. Measure an exported Player separately.

| Choice | Internal resolution | Lighting | Player argument |
| --- | --- | --- | --- |
| Performance | Two thirds per axis, temporal reconstruction | Balanced | `--quality performance` |
| Balanced | Native | One broad indirect sample per pixel after a cut | `--quality balanced` |
| High (default) | Native | Adaptive indirect samples | `--quality high` |
| Ultra | Native | Four broad samples and all local lamps on moving charts | `--quality ultra` |

Lighting budgets apply to surface GI. Raster previews use the same output sizes. Performance requires deferred lighting and temporal AA. Diagnostic views run at native size. The Player and its `--authored` capture mode use the same presets. Use `--gi volume` in Player to match **Prefer voxel lighting**, or `--gi auto` for the default. Match the render size, quality, ray mode and frame count when comparing a Player screenshot to Game.

Open **Edit → Project settings → Game input** to see effective controls and their sources. Built-in movement and gameplay C# supply defaults. Studio and Player accept the same `--bindings FILE`. A launch file can override an action even when its keys match a default. Studio keeps the launch snapshot across script builds. **Load controls** replaces the session map. **Restore launch settings** restores the original file snapshot. **Use project defaults** clears file and session changes.

While stopped, choose **Rebind** to type a list, add a physical control or listen for a key. An empty list unbinds that action. **Remove session override** reveals the underlying setting. **Gamepad settings** changes the dead zone, left-stick movement and player slot order. Use **Save controls** to write the effective map to a new file for Studio or Player. Session changes leave gameplay source untouched. During Play, an action remapped by gameplay reads **Running game**. That change lasts until Stop or a new world takes over. Replays use recorded actions.

To try a gamepad, turn on **Game → Preview → Controller input**, start Play and click inside Game. The overlay shows whether SDL found a controller. Project settings lists sampled connections and player slots, marking the last sample when polling is inactive. The left stick, D-pad, buttons and triggers use the game's effective bindings. Only the focused Game view samples input. Moving focus, detaching the pane or pressing Shift+Esc releases capture. The setting lasts for this Studio session. Game movement and Scene fly controls follow physical key positions across keyboard layouts.

**Follow display** uses the Windows display mode under each view. If the query fails, Studio labels its 60 Hz fallback. The menu also offers common frame limits and **Custom…** for any positive whole-number target. All panels share one 120 Hz simulation. A 144 Hz display still has 120 distinct game states per second. Lower the target on a second view to save GPU time. Studio renders visible views and can present identical Game requests from one readback. The FPS readout counts frames handed to Avalonia. The display and desktop compositor can show fewer frames. GPU and memory numbers refer to the view's Vulkan renderer and exclude desktop composition and other renderers.

### Isolate lighting

In Edit mode open **Isolate lighting** in Scene's shading or Perspective menu, or in **Game → Preview**. Select **Sun**, **Sky**, or **Lamps and emitters**. The Solo strip in the corner switches between these groups. **All lights** restores the original lighting. The selected sources illuminate surfaces, reflections and fog in that view. With automatic exposure the camera may adapt to the isolated image. Manual EV makes brightness comparisons easier.

Changing the group restarts an active path-traced still. PNG and linear EXR save the isolated result. The selection is temporary, leaves the authored lights and other views untouched, and clears on Play or when leaving the lit view.

### Render a still

In Edit mode use **Scene → Perspective → Path traced still** or **Game → Preview → Path traced still**. Choose 8 samples per pixel for a quick look. A higher target such as 128 or 512 gives indirect light, glossy reflections, glass and soft focus more time to converge. Some bright reflections still need many samples. The option requires a lit perspective view with an available ray-tracing pipeline. Turn off **Use raster lighting** first.

The viewport shows the current sample count and updates progressively at the selected output size. Increase the target to continue from those samples. While you move the Scene camera with a drag or the keyboard, drag a transform handle or scrub a lighting slider, the viewport temporarily shows real-time lighting. Release the control to restart the still at the selected sample count. **Real time** returns to the view's lighting preset. Starting Play also ends the preview. The sample target is temporary and leaves the saved scene and layout alone.

Click **Compare** to put the last real-time frame on the left and the progressive still on the right. Drag the divider or focus it and use the arrow keys. Double-click to center it. **Hide split** returns to the whole still. The comparison needs a finished real-time frame from the same camera and scene. During a drag, an open split hides and both sides refresh on release. Other changes, including switching light groups, discard the comparison. Return to **Real time**, let the new frame finish and start another still to compare again.

Open **Save** on the progress panel or use the view menu. **Save frame as PNG…** captures the displayed image at the moment you click, including the display lens and tone mapping. **Save linear EXR…** becomes available when the selected sample count finishes. It saves 32-bit floating-point RGB before display optics and tone mapping, including values above white, camera gain and sample metadata. You can continue sampling after export. Once the still finishes, inspecting a surface, changing the selection in the hierarchy or box-selecting in the viewport keeps the image, sample count and comparison split. Wait for a preview gesture or Timeline audition to finish first. Changing the camera or editing the world starts a new image.

Switching tabs can lend the renderer to another view to limit GPU memory use. If that happens, the tab keeps its last displayed image and restarts tracing when you return. Wait for the selected sample count to finish again before saving a linear EXR. Save a long render before leaving the tab to avoid waiting for a second pass.

Both formats exclude editor overlays. During a comparison the meter and both exports use the entire path-traced frame. To reproduce a saved Game camera or capture real-time lighting as EXR, use the [central Player](Renderer.md#compare-a-saved-scene).

## Light a scene

See [Rendering a game](GameRendering.md) for HDR imports, lighting distances, mip residency, live tracing and custom C# camera effects.

Open **Tools → Scene lighting and exposure** or choose the same command in the Scene shading or Game preview menu. The Lighting tab docks beside the Inspector. Work in **Lit** mode to see the result. Changes affect the whole scene, including the Game camera.

1. In **Sun & sky**, try **Daylight**, **Golden** or **Dusk** for a manual setup. In **Weather**, try **Clear**, **Overcast** or **After rain** for an atmospheric sky and automatic exposure. Each preset is one undoable edit.
2. Drag the sun marker to aim it. The center line is the horizon. Azimuth rotates from +X toward +Z and elevation rises toward +Y. Use the sliders or type angles in degrees for precision.
3. For **Panorama**, control sun and sky intensity in lux. For **Atmosphere**, set source lux, sun direction, haze and ozone. The renderer calculates the light reaching the ground. A larger sun radius broadens ray-traced penumbras. Use the swatches beside **Sun color** and **Sky tint**, type a six-digit sRGB color, or enter a temperature such as `5600 K`.
4. Drag a slider to preview. Release to commit one edit, or press **Esc** to cancel. A number commits on **Enter** or when it loses focus. **Ctrl+Z** and **Ctrl+Y** include lighting changes.
5. Save with **Ctrl+S**. Studio and Player read the same [scene environment](Scenes.md#scene-lighting). It requires a version 5 reader. **Reset** removes the block and restores the original defaults. Lighting edits are disabled in Play.

### Point lights and spotlights

Select a scene object. In **Inspector → Add Component** choose **Point light** or **Spotlight**. Use **Shape** to switch between the two. You can also start with **Point light above pivot** in the Create menu. [Imported glTF lamps](Content.md) use the same controls.

- **Peak cd** sets luminous intensity in candela while keeping the current tint. For a spotlight this is the intensity inside its inner cone.
- **Color** accepts a six-digit sRGB tint, for example `#FFBB84`, or a temperature from `1667 K` to `25000 K`. Click the swatch for presets. Temperature uses the renderer's blackbody color. A change to this field preserves peak candela. The displayed hex code scales the brightest channel to full strength.
- **Linear RGB** shows the actual saved channels. Editing them directly changes both color and intensity. A zero-intensity lamp stores three zeros. Raising Peak cd from zero restores neutral white.
- **Range** limits the reach of the light in meters. **Radius** controls the size of its emitting sphere. Larger sources make softer traced shadows and broader glossy reflections.
- For a spotlight set **Inner (°)** and **Outer (°)** as half angles. **Aim at surface** uses the next pick in the lit Scene view, or Game if Scene is hidden. Press **Esc** to cancel. Enable **Track motion** for an animated light so small changes can reuse indirect lighting history. See [local lighting](LocalLights.md#moving-a-light) for its limits.

### Weather

Clouds use the atmospheric sky. Adjust coverage, base altitude, depth and extinction, then enter wind speeds in world X and Z. Wind follows simulation time in Play. A paused or static authoring view holds the sky still. The fog controls work with either sky. Fog occupies a sphere in world meters, so check the center and radius if a distant part of the level looks clear. The color controls how much light the fog scatters. Black absorbs the light. Lower the falloff for a deeper layer.

**Wetness** adds a water film to nearly horizontal, upward-facing opaque surfaces. **Pooling** breaks up a partial film in world space so it can continue across texture seams. Cutouts, decals and steep surfaces stay dry. The effect changes reflection and absorption. It does not simulate falling rain or track shelter under a roof.

### Camera

In manual mode, raise **EV100** to darken a shot. Automatic metering follows the image brightness within **Min EV** and **Max EV**. Speeds are in stops per second. Positive **Bias EV** brightens either mode. **Local** compresses the brightest and darkest regions while retaining edges. Choose a tone map and white balance before adjusting bloom.

The camera graph samples the displayed image, including a Game HUD when present. Colored curves show red, green and blue. The white curve shows luma. Height follows the square root of the sample count to keep faint peaks visible. **Black** and **White** estimate the fractions of samples at luma 4 or below and 251 or above on the 0–255 display scale. The EV100 and automatic target above the graph come from the same frame before bias. This is an output check. Use a linear EXR capture for scene radiance.

In **Camera → Focus & motion**, select **Pick focus in view** and click a surface. Press **Esc** to cancel. Picking measures depth along the camera axis and changes only **Focus m**, in meters. It leaves object selection alone. In a split layout the Game view takes priority. To use a specific view, choose **Pick focus distance** from Scene's **Perspective** or Game's **Preview** menu. Focus distance belongs to the scene and applies to the saved Game camera as well as the Scene preview.

Increase **Radius mm** for shallower depth of field. This is the pupil radius. **Shutter °** controls how much of a moving frame contributes to motion blur. At 180° it spans half a frame. Set either radius or shutter to zero to disable the corresponding pass.

Enabling or disabling an effect may briefly pause the preview as Studio allocates GPU resources. Switching quality with fog or lens effects also changes render targets. Existing meshes and textures stay loaded.

## Select and edit groups

Click the **Mesh Renderer** heading, then **Materials** to expand the list of slots. A material swatch uses the same preview as the Project browser. Drop a material onto an element or use its circular picker. Drag a bounded script value on its slider or enter a precise value in the text field. Escape cancels a drag. A dimmed slider and an empty field indicate a script default or mixed selection.

Type a name or an exact ID such as `#18` in Hierarchy. Narrow a result with `t:camera`, `t:mesh`, `t:body`, `t:light`, `t:script` or `t:empty` followed by an optional name. Use Left and Right on an unfiltered branch. Shift-click or Shift+Up/Down extends a range. Ctrl-click toggles a member. Select and transform any number of objects in the scene. The Inspector displays fields for up to 1,024 together. H toggles branch visibility in Scene and Shift+H reveals all. Game, saves and scripts keep their authored visibility.

The lock keeps the entire selection in that Inspector. A mixed field shows a blank value with a hint. Change one axis and press Enter to keep all other axes intact. Esc cancels a draft or slider gesture. For a multiline field, use Ctrl+Enter. A warning records a conflict if another editor or MCP command changed the value in the meantime. Return to the object and resolve it before switching documents.

Saved locks match the document and its saved revision. A different scene can reuse the same object IDs safely. Portable layouts omit object locks. If a target was removed or a tool is no longer available, open **Edit → Review pending input…**. Select a draft, copy its text if needed, then choose **Discard selected**. The review also covers pending text in extension panels.

Drag an object onto a compatible script target or use the circular picker and search by name or #ID. Selecting a component in **Add Component** attaches it. Typing in the search box is safe. For typed presentation in a trusted tool, see [PropDrawers.cs](../Templates/Editor/PropDrawers.cs) and the [editor API](../Studio/Api/Editor.cs).

## Import, place and repair art

In a trusted project with an editable library, drop one or more local glTF, GLB, FBX or OBJ files from your file manager into **Project**. **Assets → Import model** also lets you select multiple files. Studio names each assembly after its file, takes the default scene and copies its dependencies. Keep referenced buffers, materials and textures beside the source in their original folders. You only need to select the model files. Each import is independent. A failed file leaves previously imported models available and reports the cause in Activity.

Drop files directly into **Scene** to import and place each assembly at the pointer. Hold Ctrl to snap. Ctrl+Z removes one placement at a time. Imported assets stay in Project. Use **Assets → Import model with options** for a different name, indexed scene, exact mesh selection, decoder settings or a preview of the import cost. Studio checks new models for unsupported features even in an older project created with approximations enabled.

FBX and OBJ imports keep an editable glTF copy and the original source with its referenced files under `ProjectSettings/Importers`. Open the model with Space to see the source. Right-click it and choose **Reimport original** to read the latest working copy. Only your local Studio profile records the external path. If that path is missing or you open the project on another computer, Studio uses the verified project snapshot. **Relink or replace** selects a different working copy. The external files stay untouched.

For archived FBX and OBJ models, the asset details and input verification show advice when the editable conversion is older, unrecognized or newer than this kit. The converter version lives in the generated glTF header. The source archive still identifies the original bytes and dependencies. Opening a project never replaces edited content automatically.

If an older FBX has an invisible surface despite an opaque source, save a project copy, use **Reimport original** there and compare the materials, placements, animation and any edits before adopting it. The importer reads explicit static opacity on legacy Phong and Lambert materials. A black transparency color with a weight of one can coexist with full opacity.

To try STL, add `com.cosmic.stl` from **Kit** in Packages, review the release and grant Worker access. Dropping an STL uses the approved decoder defaults. Set the meters per source unit, up axis and triangle winding in **Import model with options**. Right-click a converted model or source in Project to **Reimport with decoder** using the retained original, or **Replace decoder input** to select another export. See [model decoder packages](StudioPackages.md#isolated-model-importers).

Use the folder button, category menu or search with `t:mesh`, `t:material`, `t:model`, `t:script` or `t:file`. Enter in Search selects a result. Use arrows to move and Space to preview the asset and follow links between sources, materials, geometry and scene users. Drag on a preview to rotate it. Right-click for favorites and actions. Drag a mesh or model into Scene, holding Ctrl for snapping. Drag a material onto the target surface to paint its slot or a script onto an object to attach it. Undo applies to scene edits.

Project tiles and the revolving preview use fixed CPU lighting. Hover over a tile for its sample resolution and cache status. Dense geometry can reduce the sample grid to keep the preview responsive. If even a 32 px preview exceeds its budget, **No preview** leaves the imported asset intact. Source warnings appear separately. Try an individual mesh, or open a placed mesh or material with Space and choose **Frame in Scene**. Select a particular scene use first to frame it. Check glass and emitters in Game under the actual project lighting, reflections and exposure.

To place exactly, right-click a mesh or model and choose **Place at coordinates…**. Enter a name, position, XYZ angles in degrees and scale. The matrix applies scale and then rolls around Z, pitches around X and turns around Y. For a row, increase **Copies** and set a world-space **Step** between origins. Three copies at X = −2 with a step of (2, 0, 0) land at −2, 0 and 2. Studio numbers their names, selects the first and records one Undo. The command checks for scene or asset changes before adding the batch.

**Check source files** finds missing inputs and length changes. **Reimport assets** reads and validates the content. In a scene without a character rig, changes confined to existing texture layers can keep the live viewport and upload just the changed color or surface maps. Changes to geometry, texture layout, material type or emitter color still rebuild the model. Use **Move source** on a model to move its dependencies or **Relink or replace** to publish an external replacement into a fresh folder. Keep the existing named mesh and material selections. The library stores a recipe backup. Unshared original inputs go to `SourceHistory` after a successful move. Check Activity for incomplete transfers. Inspect the active recipe and retained files first if a transfer was interrupted. Importing, moving and relinking sources are separate from scene Undo.

While playing, right-click the model in Project and choose **Preview artwork until Stop**. This reads the project copy on disk. Keep the existing mesh IDs, slots, rig and animation clips. A rejected candidate leaves the previous preview on screen. Stop restores the accepted library. Reimport while stopped to keep the new art. This action does not undo changes made to files on disk.

**Assets → Manage storage** shows verified local thumbnails. Scan first, review the entries and pin any you want to keep. Automatic trimming requires explicit consent for each location. A cache entry needs verified ownership and known replacement inputs. Active, pinned or unverifiable data is protected. A CLI report using `Cosmic.Studio.exe storage --profile <existing Studio profile>` has no open project and treats inactive inputs as unavailable. Project sources, pinned dependencies, recovery folders and historical builds are outside this cleanup.

**Shared packages** counts the file lengths in the profile’s content-addressed package directories once per digest. The project figure is a subset identified by the current lock, including the base of an embedded override. Unrelated projects can depend on the other downloads. Neither cleanup mode removes them. Partial scans flag inaccessible, linked or oversized trees. Missing entries refer to absent directories. Package restore performs the separate integrity check. These are logical file sizes and exclude filesystem overhead. Use `Cosmic.Tools.exe package storage --project <game> --profile <profile>` or the read-only `studio_storage` MCP tool to inspect the totals.

## Build a world

Use **Create → Camera from Scene view** (Ctrl+Alt+C) in a perspective view. Ctrl+Shift+C aligns the selected camera to the view, preserving the camera's field of view. **Point light above pivot** places a light two metres above the Scene target. Press Shift+C with a camera selected to preview it.

Drag a Hierarchy branch onto another object to change its parent. Hold Shift to retain the local transform. The default retains the world transform. **Edit → Choose parent** includes a searchable object picker. Ctrl+G creates a group at the first branch pivot and Ctrl+Shift+G moves selected branches back to the root. Duplicate and Delete include descendants in one undo action. Overlapping selections count the shared branch once. Copied references between the selected branches point to the matching copies.

1. Select the root and use Ctrl+P to open **Prefabs**. Choose **Capture selection**. A prefab stores a branch and its exposed values, including the input slots for objects outside the branch.
2. Select a library asset, review the name, parent, position, spacing, scale and copies, and choose a target for every external slot. Use **Refresh** if the scene changed. **Place** creates independent, undoable copies. The stacked icon marks the root in Hierarchy.
3. Edit a copy in Inspector. Select its root or a member, open Prefabs and choose **Overrides** to compare against the initial placement. Revert individual properties, including light beam and mobility, or restore script attachments. Restore missing members together to retain their IDs and references. You can detach a newly attached branch and keep its descendants and world transform. **Replace** updates the library for future placements after review and retains a backup. [Prefab semantics](Prefabs.md) apply to both Studio and MCP.
4. Save the scene. The optional `Settings/Placement` index is versioned by project-relative scene path and scene digest. Keep it with the project for comparisons in another checkout. Studio also records the active level for detached copies and recovery. If no matching record exists in a multi-level game, choose the intended level when opening the copy. A detached scene remains separate from the registered level. The game reads authored values directly from the scene.

Use Ctrl+L for **Levels**. Enter a name, then **New level** creates a camera scene or **Copy current** registers a separate level with the committed scene contents. Open a row to edit it. Rename preserves the level ID. Save writes the active document under the registry guard. Save As on a registered scene creates a detached copy and leaves the original open with its current dirty state. Play uses the open level. Player export uses Start as the entry point. See [the level guide](GameLevels.md) for runtime transitions.

## Play and debug

F5 starts or stops the game. F7 pauses or resumes. F6 pauses and advances one tick. Ctrl+F7 opens the dockable **Play debugger**. Select an object in Hierarchy to inspect its runtime transform and declared `[Observe]` values. Inspection samples at most ten times per second while running. Pause to read a stable tick. Stop restores the edit selection and history.

- **Record Play** starts a fresh game. Use **Finish** to pause at the current tick. Stop also finishes a valid recording. Save to a fresh `.replay` or `.creplay` path. The recorder stores 4,096-tick pages at 120 Hz with a 512 MiB input budget and a 24-hour duration limit. New recordings identify the game, script module and seed. **Replay** checks the starting conditions and reports incompatible builds before Play. The recording remains available for use with its original build. At a verification mismatch, the debugger pauses at the differing tick and reports expected and actual world checksums, gameplay checksums and contributor counts. Scripts can provide `IReplayState.ReplayChecksum` for state that the world check does not capture.
- **Local checkpoint** uses the project's UserData directory. Enter a slot and **Inspect**. Pause an ordinary run before **Save slot**. Stop before **Restore**. Another writer invalidates the slot review. Restore starts a paused session with the saved game clock and the state written by participating scripts. Session ticks restart at zero. Transient physics may differ. MCP only receives the numbered slot designated at launch, with a separate write option.
- **Selected changes** captures local positions, whole local transforms or tuned fields from a paused selection in the starting document. Stop, review the changes page by page, then choose **Apply to scene** for one undo step. Concurrent changes, conflicting drafts or another gameplay assembly invalidate the review. Discard drops the proposed changes. Runtime levels can be inspected and tuned independently. Travel clears their overrides and disables copy-back to the original document, even for matching object IDs.
- In a trusted project, saving C# during Play schedules a background build. Pause, Step and Resume retain the active implementation. The latest candidate is checked after Stop. A failed build stays visible with diagnostics. **Build C#** requests a fresh build. **Restart Play** (Shift+F5) is explicit. MCP `studio_debug` reports the active and queued versions and the next action. See **Console** for the complete compiler output.

To tune a field, add the bundled `com.cosmic.tuning` package and approve its runtime source. For script ID 9465 and `[Expose(1, Minimum=.125, Maximum=8)] public float Gain=1;`, read `PlayTuning.Sample(ctx, 9465, 1, Gain)` in FixedUpdate. Use the result for this tick and keep the original value separate. Version 1.1 also supports integers, booleans, vectors, text, enums, flags and typed asset references. Initialize a blank asset with its kind, for example `new AssetReference(AssetKind.Material, 0)`. Object links are resolved when the world starts. They remain inspectable as saved overrides. Older float-only tuning packages still work.

Pause after sampling and enter a temporary value in the live Inspector. **Set** changes the inspected object. **Set all** requires every inspected object to sample the same field. Vectors use comma-separated coordinates. Enum and flag values use the numbers in the field hint. The next fixed update sees the override. Studio checks the exposed schema and retains entries for the current generation. Stop clears temporary values. Recording, replay, reference runs and the exported player use the game's own values. For automation, `studio_tuning` returns the typed source and replacement. `studio_tune_value` uses those values for stale checks. `studio_tune` remains available for floats.

Open **Tools → Audio monitor** for a project with an installed sound bank. Select a clip to copy its C# playback expression. The trace shows the latest 48 kHz stereo block. Check voice usage, clipping and output underruns while playing or paused. Muting the local device preserves the mix. MCP and verification runs mix offline. Choose **Assets → Manage game audio…** to add, replace or retire clips, inspect revisions and memory use, and check references and local saves before a live update. See [Sound in a Cosmic game](AudioGames.md).

## Material graphs

Open **Assets → Material graph** (Ctrl+Shift+M). **New** starts a shared pattern. **Fork** copies a project material and its inputs. **Open** loads a published graph. Select a node and press Enter in a field to apply, or Escape to cancel. Choose sRGB for color and linear for normal or PBR inputs. A Channel node selects one scalar from a texture. Alpha cutoff on Surface enables masking.

Forking a glTF specular-glossiness material gives you **Diffuse**, **Glossiness**, **Specular RGB** and **Normal** inputs. Keep the **Specular + gloss** texture in sRGB. Its RGB channels provide the reflection color and its linear alpha supplies glossiness through Channel 3. Diffuse alpha controls opacity. You can replace the texture on one instance or connect separate color and glossiness nodes. Publishing writes `KHR_materials_pbrSpecularGlossiness` with the original samplers and UV sets. The graph keeps emission and occlusion separate and supports lit surface models.

When the library retains original images or material factors, **Fork** creates a version 4 graph. Select a texture to check its dimensions or replace it. On the base **Surface** node, edit the shared **Source factors** without changing the image bytes. Enter linear values separated by spaces. **Source IOR** accepts nonnegative values, with zero representing an infinite index of refraction. Solid materials keep their original face culling. Turn **Double-sided** on to show both sides of each face across solid instances. The graph preserves independent emission, occlusion, clearcoat, transmission and scalar maps. Select a project mesh for a fixed-lighting preview of its main channels, vertex tint, UV sets, tangent frame and face culling. Use Game view to judge lighting, opacity and additional maps.

Publishing a direct texture connection with repeat 1 and the original channel layout preserves the PNG or JPEG at its original dimensions, including rectangular images and single pixels. A procedural edit bakes only the affected output at the project texture size from 4 to 4,096 pixels per side. The bake uses the input's filtering and wrap settings. Outputs that use a 16-bit PNG keep 16-bit precision. Older materials without source data use the cooked inputs. Source files can be up to 544 MiB compressed, 64 megapixels and 16,384 pixels per axis. The retained input budget depends on available memory. A graph supports up to 256 nodes and 64 texture reads.

To change the slot count on a static model or retire an assigned instance, use **Migrate model in a copy** in Project or **Retire in a copy** on the saved graph instance. See [reviewing changes and preserving overrides](AssetRevisions.md).

Drag an output circle onto an input, or choose the source from the destination's list. Right-click a port to unlink. Drag nodes to move them, drag the background to pan, scroll to zoom, F to frame. Ctrl+Z and Ctrl+Y operate on the graph while it has focus. Rotate the preview by dragging. Click the shape button to choose a project mesh. A disconnected required input keeps the last good preview visible and blocks publishing.

Select **Surface** on the canvas or click the current model next to **Sphere**. The selector and numeric fields work on individual instances. **Inherit base surface** returns an instance to the base model and parameters. All instances share the graph connections and alpha cutoff.

- **Solid** uses the metallic input normally. Adjust **Wettable fraction**, then use **Lighting → Weather** in the scene to see water on upward opaque faces.
- **Glass** is a smooth sheet. Try an index of refraction of 1.52 and an optical depth of 0.12. Set the base cutoff to zero and use a single layer of triangles for a window. The maps stay connected for other instances. A fixed patterned background in the swatch helps you see changes in absorption.
- **Textile** adds sheen and controls how much light reaches the back of the fabric. Lower the **Metal thread** input to see more of the woven layer.
- **Foliage** uses the metallic input as a thickness map. Higher map values let more light through the sheet. Use base alpha and the cutoff to shape the silhouette.
- **Unlit** displays the base color with vertex tint and opacity on both sides. **UnlitFront** shows the front faces only. Imported unlit glTF materials use the authored sidedness, with front faces as the default. Scene lights leave the color unchanged, and these surfaces consume no local light slots. A graph with emission or occlusion inputs needs those inputs removed before switching to unlit shading.
- **Emitter** makes a one-sided area light. Try 1,000 cd/m² indoors, with a white base color and zero cutoff. The light follows the mesh, including scale and visibility. A texture and vertex colors can vary its radiance across each triangle. Each distinct emitting material on each object uses one of the 64 local light slots shared with points and spots. Hidden instances and reserved copies count too.

When a level exceeds the local light budget, Studio displays the counts and disables local lighting for editing. Reduce the number of lights, emitting materials or reserved copies. Lighting resumes when the level fits. Build review and export still enforce the budget.

The swatch and asset thumbnails approximate lit models under two fixed lights. Check the result under the actual project lighting in Scene and Game. See [surface models](Content.md#surface-models) for units, pack versions and limits.

**Instance** adds a named material sharing the graph. Change a color or number on the instance to override it, or use **Inherit base value**. **Check GPU** runs the installed Vulkan SDK Slang compiler and a Vulkan compute comparison with CPU evaluation. **Publish** bakes all instances, keeps the graph, inputs and generated Slang under Assets/Materials, backs up the old library recipe and publishes stable material IDs. Assign them through Project as usual. Keep source revisions with the project. Exports include cooked surfaces.

## GPU particles

In Edit mode choose **Add Component → GPU particles** on any object. Open **Configure…** to preview a stream or burst on a lit Scene or Game camera. Seeking the preview leaves the initial age alone. Choose **Apply** to commit all fields together. The [GPU particles guide](Particles.md) covers presets, playback commands, saved settings and rendering costs.

## Animation

Open a trusted character project such as the Courier timeline exercise and select **Performer**. **Tools → Animation timeline** (Ctrl+Shift+T) opens below Scene. Choose **Open**, select **Platform wave** and click **Use selection** to retarget. The preview stays on that actor while you select or inspect other objects. Use the same button to switch actors. New takes on rigid objects provide root and event tracks. Wheel zooms around the pointer and F fits the take. Scrub or use left and right arrows. Shift moves 12 ticks. Space auditions without starting Play. **Skeleton** can isolate a joint readout or hide the skeleton. The eye clears the preview.

Double-click a track or use Enter to add or edit a key. Start root and clip tracks at tick 0. Fade lengths and source offsets are ticks at 120 Hz. Root keys are additive parent-space metres, local degrees and scale multipliers. Drag to move a key and Escape to cancel. Ctrl+Z and Ctrl+Y edit the take while it has focus. Click its name to set duration and repeat. Repeating takes wrap before the end tick. Use a matching final root key for a seamless loop.

**Save + build** writes a versioned document under `Assets/Timelines` and builds a regular C# script. Use **Attach** to review any controller replacement and save the scene. The script clock, markers and root motion run on game ticks. To act on a marker, put `partial void OnMarker(ScriptContext item,string marker)` in a separate partial class with the generated namespace and class name. Editing the generated file itself will make Studio refuse to overwrite it. Script publication and attachment are separate operations. Scene undo restores the prior attachment and its saved fields.

Enter one event per line to fire several markers on the same tick. Attach a cue sheet to multiple selected actors in turn. Each actor has its own clock, and a pooled actor starts on activation. Attaching a second take only replaces controllers with overlapping ownership of the root or animated pose. Keep marker-only takes free of root and clip keys if they should run alongside another controller.

On a character take, select a bone with **Skeleton**. The joint track edits translation, rotation and scale relative to the parent joint. Adding the first key partway through a take also inserts a starting key from the sampled pose at tick zero. The curve replaces that joint's local pose while the rest of the clip plays. Joint tracks require the same skeleton.

For physics, first add root keys with all scale factors set to one. Click the take name and choose **Kinematic body** for a moving platform or **Dynamic body with release** for a throw. The actor needs an active body of the same kind. **Drive through** is the last tick controlled by the curve. At the next tick the body inherits the target velocity and responds to gravity and collisions. Keep root keys within the driven interval and turn off Repeat for a throw. For example, animate 0.2 metres over four ticks at 120 Hz, choose 4, then use Play to see the object leave at 6 m/s on tick 5. Scrubbing only shows the authored motion. A looping kinematic track continues to follow the curve.

## Physics

Choose **Tools → Physics and contacts** (Ctrl+Shift+P) or **Edit physics** in a Rigid Body card. The orange preview shows pending changes on the main Scene. Choose Static, Kinematic or Dynamic motion. Start with a box, sphere or capsule, enter a compound's parts and local poses or bake a hull or static triangle surface. **Fit pose** samples a character clip. A box can enclose an interval of poses. **Add joint** connects a dynamic body to the world or another body by ID. See [bodies, collision baking and joints](ScenePhysics.md#compound-bodies-hulls-and-static-surfaces).

Applying a scaled or parented visual creates a separate rigid root. Multi-selection replaces the displayed settings on all selected roots after review. The operation has one undo entry. Both masks must admit the other object's layer. The default 255 covers layers 0 through 7. The maximum 4294967295 covers all 32. Enable **Continuous** on a sensor to detect fast crossings. Lock rotation clears initial spin. A suspended body starts with zero velocity.

**Solver** saves scene-wide settings. Leave settings cleared if a script configures the solver. In Play, the tab becomes read-only. Double-click a body to see its pose, linear velocity and angular velocity. Open **History** to inspect contact points, normals and pair IDs. The pink line shows 0.15 seconds of current linear velocity. Yellow lines mark recent contact normals.

**Trace ticks** captures transitions between presentations and follows recorded inputs. Turn it off for snapshot-only inspection. Hiding the panel stops collection. The coverage display distinguishes observed ticks, skipped ticks, records omitted from an oversized burst and records evicted by newer entries. A captured tick with zero transitions counts as observed. The body list shows one page at a time. Changing pages on the same tick refreshes the poses without duplicating events.

Use **Trace limits** to change the session's recording capacity. The defaults are 32 bodies per page, 96 pose snapshots and 512 contact transitions. Choose 1 to 1,024 bodies, 1 to 4,096 snapshots and 1 to 65,536 transitions. Page size times snapshot count must be at most 262,144 body poses. Reducing a limit preserves the newest records. Changing a trace limit leaves gameplay and the solver's event capacity unchanged.

## UI Designer

Open a trusted project, choose **UI Design** in the layout menu or **Tools → UI Designer** (Ctrl+Shift+U). **New** creates a blank screen or an inventory. **Open** lists `Assets/UI/*.cui`. A document name starts with an uppercase ASCII letter, uses letters, digits and underscores and fits 56 characters. The same stem identifies optional `.cstyle` and `.ctheme` companions in this directory.

- **Visual**. Select a panel and click or drag a control from the palette. Drop coordinates are relative to the parent content box. A drop into a flow panel uses an overlay. A click adds to flow. Drag or use arrows to move, Shift for coarse moves, Alt+arrows or the bottom right handle to resize, Escape to cancel. The tree has order, reparent and remove commands. Use stable IDs to identify controls and edit display text independently.
- **Properties**. Enter applies one field. An empty field removes its explicit value. Escape restores it. Ctrl+Z and Ctrl+Y on the canvas use UI document history. **Template** copies a panel into a reusable definition and **Use** adds a named instance. Choose **Editing instance** for overrides or **Editing template** to edit the shared original. A remaining override wins on that instance. Explicit layout, style and theme files save separately with Ctrl+S.
- **Source**. The Layout selector chooses the screen, stylesheet or theme. XML and canvas share one buffer. Unrelated XML tokens and comments survive visual edits. An invalid edit keeps the most recent good preview and the draft. A saved external edit reloads while the buffer is clean. With pending input, **Review conflict** shows the competing versions. **Use disk** discards your draft. **Keep draft** keeps the current source for editing against the reviewed files. No overwrite occurs until Save.
- **Preview**. Desktop uses Avalonia. Game uses the native presentation path with a 22-unit safe inset. The size selector includes portrait, ultrawide and UHD. **Default** selects a translation. **Animate** adds smooth ping-pong motion. The transport controls animate or step the preview independently of gameplay. In **Test**, Tab, Shift+Tab or arrows move focus and Enter tests an activation. The preview reports the action without sending game input. Use Play to exercise the actual game. Enable Game statistics to inspect the UI batch, text cache and GPU timing when supported.
- **Publication**. Buttons bind to game action IDs 1–64. Use **Action** to create a declaration like `1 Equip Key.Space Pad.South` or define one in C#. Save the XML and choose **Publish**. This installs the kit's optional portable API if absent and writes `Scripts/Screen_Name.cs` with baked data and a stable script ID. Only the game component enters the player build. **Attach** adds the compiled behavior to one selected object. Save the scene separately. When changing a saved component or a companion, publish again before export. An editor-only AssetPicker in a game layout causes publication to fail with the dependency path.
- **Behavior**. For the Inventory sample, put your own `public sealed partial class Screen_Inventory` in a different script. The generated class declares hooks for Start, Update, Activate and Overlay. For example, in Activate, call `surface.Bind("sun","Purchased")`. Localize first, then apply per-object bindings. **C# controls** lists trusted game assembly metadata named `Cosmic.UI.Control.Name`. Its value identifies a type with `public static byte[] Compose()` that returns a cooked component. Invocation requires an explicit action. Inspection is read only and never writes generated children into XML.

See [Inventory](../Templates/Inventory.cui), [mixed behavior and a C# factory](../Templates/Inventory/Shop.cs) and [the matching editor extension](../Templates/Editor/InventoryTool.cs). The standard editor API calls `context.ReadScreen("Inventory")` and `view.Component(...)`. The host supplies the asset picker. This example needs a project containing Inventory and an explicit local editor code grant.

**Building outside Studio.** The first screen publication installs `API/Cosmic.UI.dll`. The project compiler adds that reference to each build and export without rewriting `Game.csproj`. Games without the library retain their original inputs. To use a plain MSBuild invocation or enable completion in a standalone C# IDE, add the following item inside an `ItemGroup` in your own project. Custom build inputs require a trusted project and disable reuse of the standard build receipt.

```xml
<Reference Include="Cosmic.UI">
  <HintPath>API/Cosmic.UI.dll</HintPath>
  <Private>true</Private>
</Reference>
```

### UI document reference

The root is `<UI version="1">` with one root control. Include Style, Template, String or Animate declarations alongside it. Each control or Use has a stable id. Local identifiers may contain ASCII letters, digits, hyphens and underscores. Expanded paths join instances and local IDs with dots. Use `<Set target="name" text="Garnet" />` inside a Use. Precedence is instance override, control property, selected style, default. XML accepts no external references, executable markup or element text. Use a text attribute.

| Setting | Meaning |
| --- | --- |
| Panel, Label, Button, Progress, AssetPicker | Portable subset. AssetPicker is desktop-only. |
| flow, columns, gap, padding, margin, grow, overlay | Anchor, Row, Column or Grid. Growth shares remaining main-axis space by weight. An overlay uses the parent's content box. |
| width, height, minWidth, maxWidth, minHeight, maxHeight, aspect | Design units, auto or percentage of slot. Auto fills its slot. Clamp to limits, then fit aspect, if specified. No intrinsic text sizing. |
| x, y, anchorX, anchorY, pivotX, pivotY | Offset plus fractional slot anchor minus fractional item pivot. Clip is inherited from the nearest clipping ancestor, intersected with previous clips. |
| fill, ink, radius, value | Straight #RRGGBB or #RRGGBBAA, or $name from Theme/Color. Progress ranges from 0 to 1. |
| text, font, align, size, wrap, rtl, action, bind | Regular, Medium, Bold or Mono. Left, Center, Right and explicit wrap and RTL apply to labels. Button captions are centered. Binding names are supplied to GameSurface.Bind. |
| String, Animate | String uses target, locale and text. Animate uses target, property, from, to and ticks, plus optional repeat and reverse. Properties include Value, InkOpacity, FillOpacity and Radius. |

A Theme contains Color entries with id and value. A Styles file contains Style elements with id and presentation or layout attributes. See the [theme](../Templates/Inventory/Inventory.ctheme) and [style](../Templates/Inventory/Inventory.cstyle) examples. Layout depth is bounded to 32, with 2,048 expanded entries per document. Game command and text budgets apply to the entire frame. The binary loader accepts the original v1 and current v2 formats.

## Scripts, project health and recovery

**Tools → Edit C# scripts** (Ctrl+Alt+S) opens a source editor. Use **New behavior** for gameplay or **New tool** for separately trusted editor code. **Save and build** records the source before compiling. Follow compiler locations to fix errors. The last working assembly stays available after an unsuccessful build. During Play, a successful replacement waits for Stop. Generated files are read-only here. Keep handwritten partial classes in separate files.

If a source changes elsewhere, **Compare** reviews the disk copy and local draft side by side. **Keep draft for editing** accepts the displayed disk version as your new base. A subsequent Save replaces that version. **Use disk** discards your draft. After interruption, **Recover…** in the source editor brings a private draft back for review. **File → Restore interrupted scene** opens recovered scene data separately so you can review it and save a new copy. **Later** hides the reminder. Keep the same checkout and profile to find local work.

If several sessions were interrupted, choose a scene recovery by its label and time. A draft whose original source was renamed, removed or became read-only can be opened separately and saved to a new text file. Studio preserves the original recovery. Screens and timelines own their generated controllers. Compare changes before regenerating them from the corresponding authoring tool. Export checks the generated text against the saved source.

**File → Inspect project health** checks shared and private files. Put assets, source, settings, project metadata, dependencies, lockfiles and embedded packages in version control. Check generated files, caches, personal grants, local layouts, recovery and exports before staging. The optional Kit package **com.cosmic.git** supplies a local [repository provider](../Studio/Api/VersionControl.cs). Review and approve it in Package Manager, then inspect the repository from the health pane. Commit and push with your own Git client. A fresh checkout needs its own review of executable tools.

The Git provider lists what is staged against the last commit and separately shows working tree changes against the index, including untracked files. A file can appear in both lists. An empty branch can be inspected before the first commit. Ignored files and submodules are excluded. The provider disables external clean filters during inspection, so filtered files can differ from your Git client's view. Studio looks for a system or per-user Git installation and checks absolute PATH entries outside the project. Set the `COSMIC_GIT_EXECUTABLE` environment variable to a trusted absolute executable path outside the project to select a different installation.

## Profile, build and play outside Studio

1. Open **Tools → Profiler**, choose **Record**, start Play and exercise the game. Stop recording before **Save JSON…**. Recording again replaces the previous capture. Frame timings concern the primary views and completed ticks. A full history evicts older samples. The worker, GPU and copy intervals can overlap. They do not measure display scanout.
2. Save the level, then open **Build → Windows build profiles** or **Edit → Project settings**. Select a profile or duplicate one. Set the saved-scene policy, sound requirement, additional level and size limits. Use streaming budgets for supported library levels. **Save profile** updates the shared `ProjectSettings/Windows.json`. Commit this file with the project.
3. **Review build** checks the current project against the profile. Resolve problems and review again after changes. **Export** builds and verifies a fresh Windows game. Keep its folder intact. With Studio closed, run `Play.exe` in the published folder. The player needs the .NET 10 runtime and a compatible Vulkan driver. For a worked example with the same C# and XML in both creation paths, see [Bellwater](../Templates/Bellwater/README.md).

For automation on a reviewed game use the matching kit CLI. The export directory must be new. For a trusted project, `./Project.ps1 -GameDirectory PATH -BuildOnly` builds `bin/Release/net10.0/Game.dll` with the locked runtime sources and published UI library. Use `-StudioProfile FOLDER` on this command and on `ExportGame.ps1` when you have chosen a separate local package cache and trust profile. The corresponding CLI option is `--profile FOLDER`. A build includes trusted game code. Inspection with `--project-health` does not compile it.

A project build must emit a fresh assembly named `Game.dll`. If the SDK reports success but you see a missing output error, check `AssemblyName` and the build targets in `Game.csproj`. Close tools holding an old file open before retrying. Studio checks the new dependencies before accepting the build.

```powershell
$tools = Resolve-Path .\bin\Cosmic.Tools\release\Cosmic.Tools.dll
dotnet $tools --project-health 'D:\MyGames\KnownGame'
dotnet $tools --export-project 'D:\MyGames\KnownGame' --destination 'D:\MyBuilds\KnownGame01' --build-profile Release
```

## Working with an MCP client

The Windows Studio kit can generate a configuration for a trusted game. Run `./Project.ps1 -Studio -TrustedProject 'D:\MyGames\KnownGame' -McpConfig -McpReadOnly`. This prints JSON without launching the game. Starting the configured server executes trusted project code. Read-only restricts the client's tools. For a separate local profile and viewport cache use `-StudioProfile FOLDER` and `-StudioCache FOLDER`.

`studio_status.view` follows the primary Scene camera while editing and Game during Play. At a paused tick, `studio_frame` captures the game camera with its HUD even when the Game tab is hidden. `displayed` means a frame matching the revision and camera is ready. `visible` reports whether the tab is showing. Capture preserves the user's tab and focus. Use `studio_panels` for the other visible camera tokens. `studio_pick` accepts either x,y or u,v on a visible editor camera. `studio_animations` reads the active rig, clip list and playback state at an exact revision.

Use Studio as a stdio server with **one client per editor**. Start in the kit directory or use absolute paths. The executable also opens the working window. Only the protocol goes to standard output. Review the project before granting `--trust-project` as it can compile and execute gameplay code.

```powershell
$studio = Resolve-Path .\bin\Cosmic.Studio\release\Cosmic.Studio.exe
& $studio --project D:\Games\Harbour --trust-project --stdio --mcp-read-only --allow-agent-workspaces --allow-agent-proposals
```

Set your client’s command to that executable and pass each argument separately. In this example the client can inspect the loaded project, use a temporary view and submit a group of positions for local review. Omit `--mcp-read-only` for direct scene authoring, Play controls and diagnostics. Writes to registered files and other privileged actions need explicit launch grants. `studio_session` reports the connection identity and current grants. Check discovery again after a local change. Studio checks permission on calls even if a client cached an old name.

| Additional launch flag | Scope |
| --- | --- |
| `--allow-agent-proposals` | `studio_propose` submits local positions. `studio_propose_scene` combines transforms, materials, light profiles and environment settings. Both need local approval. |
| `--allow-agent-workspaces` | `studio_workspace` creates an independent camera for frame capture and picking. Viewing a trusted C# tool also needs editor source permission. |
| `--allow-project-save` | Save an exact revision of the registered document when no other author has unsaved changes. |
| `--allow-project-copies`, `--allow-level-writes`, `--allow-prefab-writes` | Distinct grants for copies, level registration and prefab files. |
| `--allow-model-imports`, `--allow-audio-imports`, `--allow-material-writes` | Review and install models from Incoming, edit audio from Incoming or a verified package, or cook graphs into an editable library. |
| `--allow-source-read` | Read saved gameplay, layout, material and timeline sources. Local drafts stay private. |
| `--allow-project-build` | Build and activate game code, or stage it during Play. This executes project code. |
| `--allow-project-authoring` | Read, write and build gameplay C#, XML screens and timeline controllers. Includes both grants above. |
| `--allow-editor-authoring` with `--trust-editor-code` | Read, edit and reload project editor C#. This grants in-process execution. Use only with a trusted client. |
| `--allow-package-changes` with `--package-registry DIR` | Preview and apply a project package change. Approval to run editor code stays local. |
| `--checkpoint-slot N` with `--allow-checkpoint-writes` | Write to a specifically selected checkpoint slot. |
| `--allow-repository-read` with source read access | Inspect a trusted provider's local repository report. |
| `--allow-project-settings` with source read access | Update shared Windows profiles in a writable session. |
| `--allow-project-export` | Review export inputs and publish to a fresh folder under Builds. This builds project code. |

Use `studio_health` and `studio_build_profiles` with source read access. `studio_repository` additionally requires the repository grant. Review the current digest before `studio_write_profiles`. Include the same profile when calling `studio_export_info` and `studio_export_game`. The profiler exposes bounded read-only samples through `studio_profile_summary` and `studio_profile_frames` after the operator starts recording.

**Review and control.** Open Agent activity, then Session controls to pause new calls, cancel preparation, revoke a grant or disconnect. Revocation does not reverse committed work. A proposed change stays pending until locally applied, declined or interrupted. Inspect the affected object and revision before Undo. Resolve outstanding problems individually. Opening the panel does not move the review marker. `studio_activity` reports this connection’s entries and counts. Repeated reads share an entry. Activity keeps bounded local history, not the contents of source arguments.

For a mixed proposal, submit the current stopped `revision` and up to 1,024 distinct object IDs in `changes`. Each object accepts an optional `parent` and a row-major `local` matrix or individual XYZ triples for `position`, `rotationDegrees` and `scale`. Use `materials` with zero-based slots and decimal asset ID strings, and `lightProfile` for existing lamps. Include a sparse `environment` object from `scene_environment` or `resetEnvironment` to remove authored settings. Review displays every pending change. The persisted receipt summarizes large submissions and shows the number omitted. Approval commits one undoable transaction at the reviewed revision. A newer revision, a different document or a revoked proposal grant prevents approval.

**Authoring sequence.** Inspect the current revision with `scene_status` before writing. Inspect the exact target again after any conflict. Create a group with `scene_create_batch` and undo it with `scene_undo` while it remains this session’s last edit. Offer art under Incoming, review via `model_review`, then use its exact id and digest with `model_import`. Place one or more copies with `model_instantiate`. Use `studio_material_template` to create or fork a graph, edit the returned JSON, publish with `studio_publish_material` and pass a published material ID to `studio_assign`. Inspect the saved graph before updating. For [game audio](AudioGames.md#inspect-and-export), inspect `studio_audio_sources`, then call `studio_review_audio` and `studio_import_audio` with the same parameters and the review fingerprint. Set `update=true` for a previously installed bank.

Create a UI layout with `studio_write_screen`, generate a controller with `studio_publish_screen` and use `studio_timeline_template` and `studio_publish_timeline` for animation. Inspect the fresh source digest, call `studio_build_scripts`, check success and then attach via `studio_attach_screen` and `studio_review_timeline` / `studio_attach_timeline`. Use exact prior digests for existing files and `absent` only for first publication. A stale digest requires rereading the file. Recording uses `studio_replay` with action `record`, one or more `play_step` calls, then `finish` and `play_end`. Start action `replay` and compare the final world with `play_replay`. Review the stopped project with `studio_export_info` before `studio_export_game`. The [collaboration test](../Tests/Managed/OrbitChecks/CollaborationTests.cs) and [load test](../Tests/Managed/OrbitChecks/AgentLoad.cs) show the actual protocol calls and response fields.

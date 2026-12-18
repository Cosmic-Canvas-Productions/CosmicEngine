# Cosmic Studio · Component Inspector and assignments

**17 December 2026 · Round 2 · Inspector direction retained**

**[Orbit Dark is the selected workspace](../Round4/README.md).** The owner liked the component Inspector and assignment workflow. The shell felt too close to Unity. Use the images below for interaction guidance and [refined 14](../../Inspector/14-Component-Stack-Refined.png) for the selected Inspector layout.

[Phase 3 notes](../../../Phase3.md#visual-identity-and-concept-preparation) · [Earlier studies](../README.md) · [Relay input](../../../Relay.png) · [Sponza input](../../../Sponza-Evening.png)

The owner asked for a workspace closer to Unity, particularly the way developers assign references. The first pair explores two full-window layouts. The second pair illustrates actions within the Relay layout. The [Unity manual on managing references](https://docs.unity3d.com/6000.0/Documentation/Manual/InspectorReferences.html) informed the drop targets and type-filtered picker.

## Main workspace

| [04 · Relay](04-Relay-Components.png) | [05 · Sponza](05-Sponza-Material.png) |
| --- | --- |
| [![Relay’s Marble object selected with a full-height Inspector and an empty Target slot](04-Relay-Components.png)](04-Relay-Components.png) | [![Terracotta material being dragged onto the Clay Pot renderer in Sponza](05-Sponza-Material.png)](05-Sponza-Material.png) |
| **Wide Project dock.** The asset browser extends under Hierarchy and Scene. Marble has a compact component stack and editable script fields. | **Tall Hierarchy.** The asset browser occupies the lower center. The outline on Element 0 shows that Terracotta can be dropped there. |

## Two different actions

| [06 · Assign an existing reference](06-Select-Transform.png) | [07 · Add a component](07-Add-Component.png) |
| --- | --- |
| [![Select Transform search window with Goal highlighted beside the Target field](06-Select-Transform.png)](06-Select-Transform.png) | [![Target now points to Goal and an Add Component search for audio highlights Audio Source](07-Add-Component.png)](07-Add-Component.png) |
| Select the small circle in the Target field. Search compatible transforms and choose Goal. The picker leaves the inspected Marble visible. | Target now reads *Goal (Transform)*. Search for *audio* using Add Component. Audio Source is highlighted and has yet to be added. |

### Proposed interaction for review

- Edit numbers, sliders and checkboxes directly. Group a continuous drag into one undo step. Preserve unfinished edits and allow cancellation.
- Drop a compatible scene object from Hierarchy or an asset from Project into a typed slot. Show the candidate while hovering. Validate the target before committing. An incompatible drop leaves the previous value intact.
- Use the round button for a keyboard-searchable alternative. Offer only valid sources for each field. Choosing *None* clears a reference. Cancelling leaves it untouched. Distinguish an intentionally empty slot from an unresolved reference.
- Add a component or compiled script through the searchable menu. Dragging a compatible script onto the object's component stack is a second proposed route. Ordinary field assignment needs no separate Apply or Attach step.

### Review status

**Workspace choice.** [Orbit Dark](../Round4/12-Orbit-Dark.png) keeps Project below Scene and gives Hierarchy the full height of the workspace. The enlarged views in 06 and 07 focus on the interaction and do not prescribe default panel widths.

**Image limitations.** All four PNGs are 1672 × 941 as generated. These are visual studies. The scene and field names, component inventory, performance numbers and status messages are examples. The generated images duplicate some tool icons, place an audio example in the Materials browser and omit some Activity indicators. Retain the approved toolbar, Activity and agent behavior from Phase 3. No implementation or changes to the samples are part of this review.

## Generation record

The built-in image generator used the individual scene renders for 04 and 05. It used the saved 04 image for 06 and 07. The previous editor screenshot and first-round designs were excluded. For each image the original prompt consists of its shared block, one newline and its individual direction.

<details>
<summary>Full prompts for 04 and 05</summary>

### Shared workspace prompt

```text
Use case: ui-mockup, compositing a real game viewport image into an original maximized desktop editor named Cosmic Studio.
Create one ultra-crisp, production-quality 16:9 wide screenshot, straight on, filling the image to all edges. Insert the supplied image as the 3D Scene view ONLY. Give the render an editor selection and axis gizmo. Build an entirely new interface around it.
The owner wants the immediate familiarity and working density of the Unity 6 dark editor. Reproduce the interaction language of a real docked editor for technical artists. Thin flat tab strips, crisp square pane joins, compact 12–13 px UI type at 1080p, small well-spaced full-width rows, near-zero corner radius, integrated native controls, slightly lighter header strips, dark recessed value fields. Neutral medium graphite #383838 panels with cooler charcoal #262626 inputs, off-white text, restrained medium BLUE selected row. Small original turquoise orbit icon belongs to Cosmic. No Unity logo, no Unity branding, no big branding, no web-style cards, no gradients, no giant buttons or broad rounded outlines. No hardware frame, labels outside the UI or pitch deck. A working Edit session, not a marketing graphic.
Top: extremely slim application strip with tiny orbit and "Cosmic Studio", "File  Edit  Assets  Create  Tools  Build  Window  Help". Thin second toolbar with small controls, EXACTLY one small centered group of 3 integrated gray icon buttons (Play triangle, Pause bars, Step), small "Layers" and "Layout" menus at right. Scene and Game tabs, compact overlay tools and a small orientation gizmo. Hierarchy at left with search, disclosure arrows, small object icons and many genuinely nested items. Project and Console tabs at bottom. Narrow status line at very bottom. The right 26% is a continuous full-height Inspector, aligned top to bottom and easy to read. Every UI label must be short, correctly spelled, legible. Entire right edge must be visible.
The INSPECTOR is the design priority. Match Unity's normal GameObject Inspector conventions. Tiny lock in tab. Object header with cube icon, active tick, editable name, Static, second line Tag and Layer. One stack of flat, edge-to-edge collapsible components with small disclosure triangles, type icons and vertical three-dot menu at right. NO cards or margins between components. Compact Transform with Position, Rotation, Scale, each an X Y Z row of three tight inline numeric cells. Editable scalar fields are real values or sliders. Object references look like shallow dark rectangular single-line Unity-style drop targets with a small type icon, object name and type in parentheses, then a tiny hollow circular picker button at the far right. Never render references as dropdowns. Show ONE understated gray "Add Component" button centered below the stack. No Apply, Detach, Assign or Attach buttons, no variable overrides, no per-field activation checkboxes, no generic Default labels.
```

### Relay · Component Inspector

[Output](04-Relay-Components.png) · [Input](../../../Relay.png)

```text
Direction: Traditional compact production layout. Hierarchy occupies the upper left 15%, Scene occupies the center 59%. The Project browser spans BOTH the Hierarchy and Scene widths along the bottom left, with folder navigation and one row of small beautiful 3D material and audio asset previews. The full-height Inspector stays to the right of that lower dock. Put a discreet vertical strip of small transform tools in the upper left of Scene. Compose a broad uninterrupted image of the supplied wooden Relay board with ivory ball selected, bright hairline orange outline around that ball and a transform gizmo on it. Use "Relay" scene root, with Main Camera, Lights, Board, Tiles, Marble (blue selection), Goal, Start Point, and Audio in the Hierarchy.
Inspector object name "Marble". Under Transform, show collapsed "Mesh Renderer" and "Sphere Collider", then expanded "Rigidbody" with Mass 1 and Use Gravity checkbox. The main expanded section is "Marble Controller (Script)" with meticulously aligned labels in one column and editable values to their right. Exact pairs: Script / MarbleController, Speed / 8, Bounce / horizontal slider and 0.6, Target / None (Transform), Impact Sound / Ceramic (AudioClip), Surface / Ivory (Material). Include a small circle picker INSIDE the right edge of each reference field. Fit all of this above the Add Component button. Show the peaceful normal editing state with no popup or cursor.
```

### Sponza · Material assignment

[Output](05-Sponza-Material.png) · [Input](../../../Sponza-Evening.png)

```text
Direction: An environment artist's workspace. Medium cool charcoal editor. Project dock runs beneath both Hierarchy and Scene. Material thumbnail grid with "Assets > Materials" breadcrumb, tree on the left and a neat row of detailed realistic material preview spheres named "Limestone", "Plaster", "Terracotta", "Brass", "Leaf" and "Marble". Broad central scene with the supplied evening Sponza courtyard. Select just the round orange plant pot on the right, with a precise thin orange selection contour and a small transform gizmo. In Hierarchy show "Sponza", Architecture, Arches, Columns, Lighting, Courtyard, Plants, "Clay Pot" selected blue, Orange Tree, Planters and Camera.
Right Inspector shows "Clay Pot". Under Transform show one compact "Mesh Filter" with Mesh / Planter (Mesh), expanded "Mesh Renderer" section with nested "Materials" foldout, "Element 0" material slot reading "None (Material)" in a shallow long object reference field with a small circular picker at right. Below it, Cast Shadows, Receive Shadows and a collapsed "Mesh Collider". Emphasize the Unity-style drag and drop interaction: one small white OS mouse pointer carrying a tiny translucent brick-red material sphere with compact ghost label "Terracotta" hovering immediately beside the Element 0 field, which has a fine electric-blue drop highlight. A subtle selection on the Terracotta thumbnail in Project suggests its origin. Keep the text of the SLOT legible. This is a true in-progress drag screenshot, NO explanatory text or arrows or large cursor or dotted line. Add no other popup.
```

</details>

<details>
<summary>Full prompts for 06 and 07</summary>

### Shared interaction prompt

```text
Use case: ui-mockup, precise UI state edit of the supplied Cosmic Studio screenshot.
Frame this as a very sharp zoomed-in detail of the right side of the same workspace, with the Inspector now occupying the right 45 percent of the image and a portion of the Relay wooden game board and the Project dock to its left. Preserve the existing component rows, labels, selected Marble object, typography, compact neutral charcoal Unity-style controls, blue selection color, scene art and layout. The purpose is to make the chosen interaction easy to see. One wide landscape image. Capture the working editor from straight ahead, no callouts, page title, outside labels, marketing, black scrim or arrows. Keep letters razor sharp, evenly spaced, with crisp control silhouettes. Preserve the normal small circular object selector inside the right edge of reference fields. Show one and only one open popup.
```

### Relay · Choosing a scene reference

[Output](06-Select-Transform.png) · [Input](04-Relay-Components.png)

```text
The user has just clicked the small circle in the Marble Controller script's "Target" property. Keep that field visible, outlined in thin blue, still reading "None (Transform)". Over the game viewport to the LEFT of the Inspector show a contained rectangular desktop object picker named "Select Transform" with a tiny close X. Keep both it and the source field visible. Give this search window one focused empty search box with magnifier, and a thin tab row "Scene" selected and "Assets" inactive. Under this, a short compact results list with small XYZ transform icons: "None", "Board", "Goal", "Main Camera", "Marble", "Start Point", "Tile_A". Highlight the "Goal" result in blue, the pointer resting on this item. At the bottom of the picker show the muted breadcrumb "Relay / Goal". No Apply or Assign button, no extra prompts, no Add Component menu open. Reference slot selection in progress, precise editor realism.
```

### Relay · Searching Add Component

[Output](07-Add-Component.png) · [Input](04-Relay-Components.png)

```text
Give the "Target" field the now assigned value "Goal (Transform)" next to a tiny transform icon and a hollow picker circle. The user has now clicked "Add Component". Show the Add Component button in a pressed state beneath the stack. A small rectangular charcoal search menu opens from this button extending LEFT over the board, immediately beside the button, so the existing Inspector stays readable. The popup features a compact title "Add Component", a focused search bar with magnifier and exactly the query "audio". Below it show a short component result list, each with a small matching icon. The first, "Audio Source", is highlighted blue under the pointer. The following lines read "Audio Listener", "Audio Reverb Zone", "Audio Low Pass Filter", "Audio High Pass Filter", "Audio Echo Filter", then after a fine divider "New Script". The first item represents a component that can be added in a single click. No new Audio Source component is attached yet. No additional confirmation buttons. No object picker open. Flat, professional desktop tool, no instructional annotations.
```

</details>

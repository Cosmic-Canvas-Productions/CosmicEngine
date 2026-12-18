# Cosmic Studio · Main workspace, round 3

**17 December 2026 · Orbit selected for revision**

**[Orbit Dark is the current workspace reference](../Round4/README.md).** The owner retained Orbit's layout, replaced the palette with charcoal and white and removed the Activity area. [14 · Component Stack](../../Inspector/README.md) is the selected Inspector.

[Phase 3 design notes](../../../Phase3.md#visual-identity-and-concept-preparation) · [Round 2 Inspector interactions](../Round2/README.md) · [Sponza source image](../../../Sponza-Evening.png)

The owner wants to keep the second round's component Inspector and assignment workflow while giving Studio its own identity. The three alternatives show the same editing task. The Clay Pot is selected in Sponza, Terracotta is assigned, and the Impact Sound slot is empty.

## Compare the workspaces

| [08 · Focus](08-Focus.png) | [09 · Stage](09-Stage.png) | [10 · Orbit](10-Orbit.png) |
| --- | --- | --- |
| [![Focus with a lavender selection, narrow left icon rail and wide Project browser](08-Focus.png)](08-Focus.png) | [![Stage with an amber selection, tall viewport and closed Project drawer](09-Stage.png)](09-Stage.png) | [![Orbit with a sea-glass accent, Activity below Hierarchy and a material shelf below Scene](10-Orbit.png)](10-Orbit.png) |
| **Browsing assets.** The navigation rail and wide Project dock keep folders and materials visible together. | **Building levels.** A compact tool row and closed Project drawer give the scene the most height. | **Working with agents.** The sidebar shows what is running and what needs review. The scene and Inspector remain visible. |

Open the linked images at full size to compare the viewport height, left sidebar and component grouping. All three keep the Play group centered on the window.

## One interaction in Orbit

[![A searchable audio picker beside the selected object's Impact Sound field](11-Orbit-Audio-Picker.png)](11-Orbit-Audio-Picker.png)

[11 · Choose an impact sound](11-Orbit-Audio-Picker.png) shows a possible extension of the small reference picker. Search for *ceramic*, highlight *Ceramic Shatter* and use the speaker to hear a preview before deciding. The field still reads *None (AudioClip)*. Previewing a clip should leave the property and undo history untouched. Confirming should make one validated edit. The waveform and preview controls are proposals.

## Review outcome

- **Carry forward.** Retain Round 2's component stack, direct value editing, typed drop targets, circular picker buttons and searchable Add Component. Keep the distinction between changing a reference and attaching a component.
- **Explore.** The [Grok Build desktop introduction](https://grok.com/news/cursor-is-now-grok-build) inspired the compact activity list. The [Unreal viewport toolbar](https://dev.epicgames.com/documentation/en-us/unreal-engine/viewport-toolbar) and [editor layout](https://dev.epicgames.com/documentation/unreal-engine/unreal-editor-interface) informed the tool groups and drawer study. Cosmic's orbit mark, color treatments and layout combinations are exploratory.
- **Selected direction.** Begin with Orbit's frame and carry forward the revised [Orbit Dark appearance](../Round4/12-Orbit-Dark.png). The integrated task list, permanent agent counters and teal accent are superseded.
- **Scope.** These generated PNGs are each 1672 × 941. The camera crop, transform values, activity counts, icons, shortcuts and object properties are illustrative. The proposed Breakable component and audio clips are examples. No code, scene data, real agents or live metrics are represented by these mockups.

## Generation record

The built-in image generator used the [evening Sponza image](../../../Sponza-Evening.png) as the sole input for 08, 09 and 10. Each prompt combined the shared block, one newline and the individual direction below. A second pass on 08 and 10 centered the Play group. Only the revised versions are included here. Image 11 uses the final 10 as its input.

<details>
<summary>Shared workspace prompt and three art directions</summary>

### Shared prompt

```text
Use case: ui-mockup. Make one gorgeous, credible high-resolution Windows desktop screenshot of Cosmic Studio, an original professional 3D game editor. Composite the supplied evening Sponza image as the 3D scene ONLY. Wide landscape 16:9 canvas, straight-on edge-to-edge app, uninterrupted top and bottom, crisp legible small English text. No outside wallpaper, perspective, device, moodboard or overlay captions. It should look like a real working editor by a world-class tools team.
Design a striking NEW visual identity, mixing the quiet modern sidebar, considered typography and low-contrast surface divisions of the new Grok Build desktop app (formerly Cursor) with Unreal Editor's viewport-led level authoring and contextually grouped tools. Translate those qualities into a uniquely Cosmic design. Tiny orbital C symbol with a single satellite dot, a precise geometric sans wordmark "Cosmic Studio", and a matching family of delicate outline icons. Restraint, rhythm, flat matte materials and excellent contrast. Avoid old grey editor chrome, beveled toolbar buttons, bright blue Windows selection bars, exaggerated card grids, sci-fi dashboards, gradients, glowing trim, games HUDs, assistant chat boxes and decorative illustrations. No third-party logos, other product names or concept names visible.
Keep a compact permanent menu "File   Edit   Assets   Create   Tools   Build   Window   Help". One and only one centered transport (play triangle, pause, step). One "Scene" and "Game" dock tab pair with Scene active. Group the Move, Rotate, Scale, snapping and Perspective/Lit controls with the viewport, never duplicate them. Small original three-axis widget at top right of scene. The supplied 3D courtyard must be the luminous focal point. Select just the round orange pot on the right, with a precise thin amber outline and a small RGB transform gizmo on the pot. Hierarchy at left shows the Sponza scene tree, search, indented Architecture, Arches, Columns, Lighting, Courtyard, Plants, Orange Tree, "Clay Pot" selected, Camera. Bottom status shows small task and agent counts.
The right 24–26% of the window is a very readable, full-height "Inspector" with a lock, object name "Clay Pot", and a continuous vertical stack of compact collapsible components. Preserve the useful interactions exactly while styling them to match this new application. Aligned labels, small disclosure chevrons, three-dot component menus. Transform has Position, Rotation, Scale with inline X Y Z numeric cells. Mesh Filter contains "Planter (Mesh)". Mesh Renderer > Materials > Element 0 has "Terracotta (Material)" with a miniature terracotta sphere. Mesh Collider collapsed. A small "Breakable (Script)" section includes Strength with numeric value 5 and Impact Sound with "None (AudioClip)". Each reference field is a single recessed drag target with a tiny icon on the left and a small round bullseye picker on the right. One understated "Add Component" button below. No separate Apply, Attach, Assign or Detach. No floating dialog. All selected states calm and precise.
```

### 08 · Focus · Quiet workspace

```text
Make this the quiet editor for long sessions. The interface feels like an elegant black desktop IDE with one pale lilac accent, thoughtfully composed and polished, almost monochrome. Graphite-black canvas, subtle flat warm-dark sidebar, premium off-white typography, tons of attention to text alignment. Typography establishes hierarchy instead of horizontal bars and boxes. A single very thin column of six highly legible outline navigation icons sits on the far left with a lilac tick beside the active icon. Adjacent borderless Hierarchy with quiet search, small open chevrons, varied tiny monoline object icons, and a muted lavender tinted rounded selection. No heavy row dividers. App controls and project breadcrumb "Sponza / Courtyard" blend seamlessly into the top. Play group is small and unboxed with a pale lavender triangular play icon. A slim top-right search affordance "Find commands" with a shortcut hint. The center Scene view is framed by a tiny dark margin with subtly rounded 7px corners. Put the contextual tools in a thin row immediately above the image. Below Hierarchy and Scene keep the wide Project dock OPEN with Console and Activity as inactive tabs. A shallow folder tree and tidy library filmstrip with separated large thumbnails of six realistic material spheres labeled Limestone, Plaster, Terracotta, Brass, Leaf, Marble. Continuous Inspector with minimal hairlines, softly recessed input fields, little lavender focus slivers and clean, light semibold section headings. Absolutely no loud filled toolbars or shaded header stripes. Refined simplicity.
```

### 09 · Stage · Viewport and drawer

```text
Make this a premium, viewport-first level design workspace, strongly inspired by the attention to craft in contemporary Unreal Engine's level tools, interpreted through Cosmic's own warm brass and cool black visual identity. Use near-black gutters, distinct dark blue-slate panel surfaces with a small 5px radius on dock corners, slightly lighter tabs, off-white type, and tiny amber highlights. A really beautiful custom orbit C at top left in amber. A slim project tab beneath the menu labeled "Sponza" with a little outlined level icon. Wide tightly grouped icon toolbars with subtle 1 px separators. Pale amber triangle on near-black for Play. All tools for the scene are in ONE tight segmented strip directly above the 3D image with discrete groups for transforms, snapping, Perspective and Lit. The left Hierarchy and right Inspector run full height. Small type-specific pictograms and fine tree guides in Hierarchy, rare subtle amber details. Inspector with precisely aligned dark inset values and thin colored X Y Z axis ticks in a slightly technical style. Give the 3D courtyard maximum vertical area from top tools to bottom status, crop to fill. Hard layout requirement: keep the entire Project browser CLOSED, no thumbnails or asset grid or horizontal preview panel. It is tucked away in a slender bottom drawer bar spanning the width with a folder icon, "Project" with a tiny "Ctrl+Space" keycap, "Console" and "Activity" next to it, then small agent and save indicators on the far right. The viewer should immediately notice a significantly taller and more immersive scene.
```

### 10 · Orbit · Integrated agent activity

```text
A distinct Cosmic signature, a confident blend of a modern agent-enabled IDE and serious 3D creative software. Warm ink and carbon panels with very subtle cool sage highlights. Accent color is elegant luminous sea-glass turquoise used sparingly for the orbital brand, small Play control and active tools. Near-black seamless background with tightly nested matte panels, 6px corners, softly differentiated levels and careful typography. Create a subtle but memorable visual motif: a tiny partially filled orbit status ring repeated exactly at the brand mark and next to active work. A restrained, compact top toolbar with a short command search, small centered Play group and a right workspace switcher "General". No extra desktop chrome. Full-height left navigation sidebar about 18% split vertically: top two-thirds Hierarchy with a muted teal selected row, and bottom third a quiet, flat, compact "Activity" section inspired by an agent session list, showing two rows "Inspect lighting" with small subtext "Running" and "Check materials" with small subtext "Ready for review". Tiny status rings, clear typographic hierarchy. Absolutely no chat or prompt composer. In the center the scene extends down to an open shallow Project shelf ONLY underneath the viewport. An extremely slim contextual tool palette sits inside the upper left of the scene image and two small Perspective and Lit controls to the right. Project shelf has a clean horizontal "Assets / Materials" breadcrumb and six individual realistic PBR material previews on a near-black background, tiny short captions, no redundant folder tree. Inspector is an elegantly typeset continuous list with tiny custom component icons, discreet group separators and high-contrast typed slots. Keep actions small, precise, and usable. Emphasize how everything is part of one cohesive workspace.
```

</details>

<details>
<summary>Header adjustments for 08 and 10</summary>

The correction prompt used the shared instruction, one newline and the relevant adjustment below. The input was the first pass of the corresponding study.

```text
Use case: precise-object-edit. Correct the location of one group of icons in this editor mockup. Edit the topmost narrow header row ONLY. Everything below that single menu bar, including the 3D image, hierarchy, full-height Inspector, Project dock, controls, text, alignment, colors and size, must remain unchanged. Preserve the 16:9 edge-to-edge canvas and the original sharpness. No annotation or coordinates are to be rendered.
CRITICAL: Center the Play / Pause / Step group on the physical midpoint of the entire image. The middle Pause icon must be placed at 50% of the full image width, exactly x=836 on a 1672px wide image. Play triangle should be at x=790, Pause bars at x=836, step at x=882. Move the icons as one intact group. Remove their old positions. Keep the menu items to their left and leave a generous breathing space on both sides of the group. Exactly one group.
```

### 08 · Focus · Quiet workspace

```text
Remove the text "Sponza / Courtyard" from the menu row so the controls can occupy that space. Shift the lavender Play / Pause / Step controls LEFT about 160 pixels to take its place, taking care that the Pause icon is aligned above the middle of the far end of the courtyard. Keep the "Find commands" box on the far right. Everything else stays the same.
```

### 10 · Orbit · Integrated agent activity

```text
Move the mint transport controls 130 pixels LEFT. Tighten the width of the brand and menu region to its left by reducing the font sizes a little, so "Help" ends before x=690 and leaves empty margin before Play. Keep Search commands and General on the right, with a large flexible space between the transport and search. Maintain the distinctive C orbit symbol and all 8 menu labels. Do not lose the activity area.
```

</details>

<details>
<summary>Audio picker edit for 11</summary>

[Input · Orbit](10-Orbit.png)

```text
Use case: precise-object-edit. Add exactly one small smart asset picker to this Cosmic Studio desktop editor screenshot, preserving its full 16:9 canvas edge to edge, every existing dock and menu, original style, title, scene, selected pot, gizmo, all field labels, positions, proportions and typography. Keep the top Play group exactly centered on the window. No crop. No second workspace. The rest of the UI remains sharp and fully lit.
Interaction: the user clicked the tiny circle on the "Impact Sound" reference in the bottom-right "Breakable (Script)" section. Add a hairline mint outline to that one source slot still showing "None (AudioClip)". The assignment is pending.
Add one elegantly designed dense rectangular popover about one quarter the application's width. It opens to the LEFT of the Inspector, over the right edge of the scene just to the LEFT of the "Impact Sound" row. Keep both that field and the Inspector unobscured. Style it in the same Cosmic warm-black matte surface, tight margins, softly rounded 8px edges, subtle soft shadow and small sea-glass accent. Give it a compact title "Select Audio Clip" with a tiny audio waveform icon. A top search field with a magnifying glass and typed query "ceramic". Beneath it three very crisp results each with a small waveform glyph, name, and right-aligned duration: "Ceramic Crack" 0.4s, "Ceramic Shatter" 1.2s, "Ceramic Tap" 0.3s. Highlight "Ceramic Shatter" with a muted teal selection row. A narrow, precise pale mint audio waveform preview on matte charcoal below the results for the highlighted asset with a small speaker audition icon. Show only a short muted path "Assets / Audio / Impacts" along the bottom of the popover. Keep it natural and utilitarian, intentional high-end professional creative software UI. No explanatory graphics, no Apply or Assign buttons, no words outside the mockup, no tutorial, no decorative glow.
```

</details>

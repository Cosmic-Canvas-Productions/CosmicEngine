# Cosmic Studio · Inspector concepts

**17 December 2026 · Orbit Dark · 14 Component Stack selected**

[Phase 3 notes](../../Phase3.md#inspector-concepts) · [Approved workspace](../MainWorkspace/Round4/12-Orbit-Dark.png) · [Audio picker](../MainWorkspace/Round4/13-Orbit-Dark-Audio-Picker.png) · [Reference assignment](../MainWorkspace/Round2/README.md) · [Agent handoff](../../Phase3Handoff.md)

**[Open the selected Inspector at full size](14-Component-Stack-Refined.png).** Use [Orbit Dark 12](../MainWorkspace/Round4/12-Orbit-Dark.png) for the surrounding workspace and refined 14 for the right panel. The closer view takes precedence over the simplified Inspector in 12. The other studies use the same Clay Pot to compare layouts and interactions.

## Compare the three layouts

| [14 · Component Stack · Selected](14-Component-Stack-Refined.png) | [15 · Property grid](15-Property-Grid.png) | [16 · Pinned properties](16-Pinned-Properties.png) |
| --- | --- | --- |
| [![Ordered component sections with a Strength slider and an empty audio reference](14-Component-Stack-Refined.png)](14-Component-Stack-Refined.png) | [![Filter box and compact grid with field-level reset arrows](15-Property-Grid.png)](15-Property-Grid.png) | [![Pinned Material, Strength and Impact Sound above the regular components](16-Pinned-Properties.png)](16-Pinned-Properties.png) |
| **Everyday editing.** Clear section breaks and search on demand. A long component list takes more scrolling. | **Finding individual values.** A visible filter and aligned rows fit more controls at once. The additional grid lines make the panel busier. | **Repeated tuning.** Material, Strength and Impact Sound stay within reach while their components are collapsed. Pins use some of the space above Transform. |

**Selected behavior.** Use the compact stack in 14. Keep search in the header, reveal it on demand and leave the selection lock independent of search. Use direct fields, typed drop targets, circular pickers and one searchable Add Component button. The always-visible filter and reset arrows in 15 and the pinned section in 16 have no approval for the default panel.

## Two interaction studies

| [17 · Multi-object editing](17-Multi-Edit.png) | [18 · Add Component](18-Add-Component.png) |
| --- | --- |
| [![Three objects with mixed X and Z positions and shared Y position](17-Multi-Edit.png)](17-Multi-Edit.png) | [![Searching for impact reveals project and package scripts in the Add Component menu](18-Add-Component.png)](18-Add-Component.png) |
| Three pots share Y but differ in X, Z, material and shadow settings. Dashes and mixed controls distinguish differences from zero or an empty reference. | Searching for *impact* brings together compatible project and package components. The source and file path help identify the highlighted result before attaching it. |

**Proposed interaction checks**

- With three pots selected, edit only Y. Verify each X and Z survives. Undo once to restore all three previous Y values. Cancel a pending edit without losing any draft.
- Type a property name from a collapsed component. Show matching properties in context and restore the old expansion state when the filter clears.
- Keep a clipped or missing reference distinguishable from *None* and from *Mixed*. Reuse the [Orbit Dark audio picker](../MainWorkspace/Round4/13-Orbit-Dark-Audio-Picker.png) for compatible assets.
- Opening Add Component leaves the object unchanged. Explicit selection attaches one component. Keep existing component data and any unfinished values intact. Distinguish providers with identical display names and revalidate the target after a package reload.

## Review boundary

The approved references cover the workspace and the default Inspector. Studies 17 and 18 illustrate interactions for later review. Names, script paths, ranges and example components are illustrative. No new scene schema or game data is implied. These 887 × 1774 images enlarge the panel for review. Test actual density in the docked workspace before fixing measurements.

## Generation record

The built-in image generator used [Orbit Dark 12](../MainWorkspace/Round4/12-Orbit-Dark.png) for the first three studies. The [first pass of 14](14-Component-Stack.png) was the input to the corrected script label and both interaction studies. Use the refined 14 in comparisons. Each prompt consists of its shared block, one newline and the individual direction.

<details>
<summary>Prompts for 14, 15 and 16</summary>

### Shared panel brief

```text
Use case: ui-mockup. Make a precise vertical detail study of the INSPECTOR on the far right of the supplied Cosmic Studio Orbit Dark screenshot. Extract that Inspector as the only subject, recompose its contents as specified below, show the full panel edge to edge, straight on. Portrait format, roughly 1:2 width to height. ONE narrow desktop game editor panel viewed at 2x scale, filling the image perfectly. A clean screenshot crop with no outer space, annotations, promotional text, title above the panel, scene, viewport, surrounding editor, window decorations, phone, device frame, posters or alternative panels.
Preserve the professional Orbit Dark look from the reference. Matte neutral charcoal backgrounds, subtly lighter graphite group headers, near-black inset value fields, thin low-contrast 1 px separators, small white monoline icons, white primary text, silver secondary text, fine 3–4 px corner radius. Crisp precise sans serif type, tabular numerical values, clean baseline alignment. Compact dense desktop property controls, no oversized spacing, glows, gradients or colorful branding. Use color ONLY for the tiny red X, green Y and blue Z letters in Transform and the terracotta material thumbnail. All selection indicators, check marks and icons are white or gray. No Activity panel or task counts.
Keep the top dock title exactly "Inspector" with sliders icon, lock and ellipsis. Below it a checked object enable box, a small cube icon, editable name "Clay Pot", and one small Tag / Layer row with Untagged / Default. Property assignments are shallow dark single-line drop slots containing a type icon at left, name and type, and tiny circular picker dot on the right. One "+ Add Component" button at the bottom. Never show Apply, Attach, Detach or Assign buttons. Collapsible component headings must have small chevrons, an outline icon and a three-dot menu. Keep the primary text perfectly readable and spelling precise.
```

### 14 · Component stack

[Output](14-Component-Stack.png)

```text
Create the most faithful refinement of the supplied Inspector. A single column of compact, well-separated component sections, slightly raised dark-gray header bands and comfortable aligned fields. A magnifying glass in the title strip provides search on demand. No persistent search bar. No tabs. No popover.
Show these sections in order:
1. "Transform" expanded. Position X 2.840 Y 0.000 Z -1.720, Rotation X 0 Y 0 Z 0, Scale X 1 Y 1 Z 1. Three equal-width inset cells on each row.
2. "Mesh Filter" expanded with Mesh set to "Planter (Mesh)".
3. "Mesh Renderer" expanded. A nested Materials foldout with an indented "Element 0" field showing a miniature orange-brown material sphere and "Terracotta (Material)". Include "Cast Shadows" On and "Receive Shadows" checked beneath the material.
4. "Mesh Collider" collapsed into one header.
5. "Breakable (Script)" expanded, Script / Breakable in a read-only reference, Strength as a tidy slider with a right hand value 5, Impact Sound / None (AudioClip).
Align all field labels in a single column. Place the Add Component button just below this stack. Calm visual hierarchy and generous legibility in a very usable panel.
```

### 15 · Searchable property grid

[Output](15-Property-Grid.png)

```text
Alternative high-density Inspector for technical artists. A precise two-column details grid with a single straight vertical divider for labels versus values, fine horizontal row rules and flush full-width collapsible section bars. Stronger grid alignment than the original. No large separate cards or large padding. At top directly below the object name and Tag / Layer row add one persistent slim search field "Filter properties" with a magnifying glass and an adjacent filter funnel icon.
Expanded "Transform": rows Position X 2.840 Y 0.000 Z -1.720, Rotation X 0 Y 0 Z 0, Scale X 1 Y 1 Z 1, each with three compact aligned cells. Put a tiny curved reset arrow at far right of the Position row. "Mesh Filter": Mesh / Planter (Mesh). "Mesh Renderer": Materials > Element 0 / Terracotta (Material) with an orange ceramic sphere, Cast Shadows / On, Receive Shadows checked, Light Probes / Blend. "Mesh Collider" is expanded: Convex checkbox, Is Trigger checkbox, Physics Material / None (Physics Material). "Breakable (Script)" is expanded: Script / Breakable, Strength / 5 with reset arrow, Impact Sound / None (AudioClip). Underneath, the Add Component button.
Compact table-like row height, dense precise numeric editing, color only on the axis letters and material icon, visual cleanness of a premium technical property editor. The search line and thin two-column grid are the distinguishing features.
```

### 16 · Pinned properties

[Output](16-Pinned-Properties.png)

```text
Explore a personal pinned-properties shelf at the top of the Inspector. Immediately under the Clay Pot header and Tag / Layer, show a compact slightly lighter graphite "Pinned" section with a small white pushpin icon. This is the visual centerpiece, but keep it quiet. Three directly editable properties appear here: "Material" with an orange material sphere and Terracotta (Material), "Strength" with a slider and value 5, and "Impact Sound" with None (AudioClip). Small white pushpins at row ends. Make the field labels and values legible. No graphs or giant tiles.
Below the pinned shelf use a narrow search bar "Filter components" and the full regular component list. "Transform" expanded with Position X 2.840 Y 0.000 Z -1.720, Rotation X 0 Y 0 Z 0, Scale X 1 Y 1 Z 1 in three tidy rows, each with three numerical cells. "Mesh Filter" open with Mesh / Planter (Mesh). "Mesh Renderer" collapsed. "Mesh Collider" expanded with Convex toggle, Is Trigger toggle, Physics Material / None (Physics Material). "Breakable (Script)" collapsed. Finish with one Add Component button. Keep the pinned properties visible for quick edits while their owner components are collapsed. No duplicate pinned shelf, no extra component tabs. Beautifully restrained, highly focused developer software.
```

</details>

<details>
<summary>Prompts for the corrected 14, 17 and 18</summary>

### Shared edit instructions

```text
Use case: precise-object-edit. The source is a tall, single Inspector panel screenshot in Cosmic Studio Orbit Dark. Preserve its portrait aspect ratio and original cropping. Only one panel should fill the image. Keep the clean black and neutral charcoal theme, silver-white glyphs and text, same compact component headers, sharp spacing, extremely legible English typography, material preview and tiny colored axis letters. No surrounding desktop, separate frames, explanatory notes or extra screens. Preserve every detail not explicitly changed.
```

### 14 · Script field refinement

[Output](14-Component-Stack-Refined.png)

```text
A very localized typography correction ONLY: In the lower "Breakable (Script)" section, replace the gray text "Breakable (Breakable)" in the single Script field with the exact source document name "Breakable.cs". Preserve the header text "Breakable (Script)". Do not change any other text, values, controls, size, composition or sections. Keep the same tall portrait crop, no new elements.
```

### 17 · Editing three objects

[Output](17-Multi-Edit.png)

```text
Show how this Inspector looks while editing three clay pots at once. Keep the original orderly component stack and vertical proportions. In the top name field replace Clay Pot with the exact phrase "3 objects selected" beside a stacked cube icon. Just below the Tag and Layer row put one compact muted inline status label "Editing shared properties" with a small layers icon. Keep Tag / Untagged and Layer / Default.
In Transform, show independent mixed positions: X and Z each display just an em dash "—" in place of numbers, and Y displays 0.000. Keep Rotation 0 0 0 and Scale 1 1 1. In Mesh Filter all objects still use Planter (Mesh). Under Mesh Renderer the Element 0 reference is now a mixed material slot labeled "Mixed (Material)" with a neutral overlapping-spheres glyph and its little circular picker. Cast Shadows still reads On. Receive Shadows is a proper indeterminate checkbox with a horizontal minus inside. Keep Mesh Collider collapsed. In Breakable (Script), Script reads "Breakable.cs". Show the numeric Strength field with a thin white keyboard-focus outline and a value 5, plus the same slider. Keep the empty Impact Sound field. Maintain one Add Component button. Only mark the fields explicitly identified as different. Use no other messages or tooltips.
```

### 18 · Finding a C# component

[Output](18-Add-Component.png)

```text
Show the same Clay Pot Inspector just after the user clicks the bottom "+ Add Component" button. Keep the object and Transform visible above. One compact, sharply typeset menu opens UPWARD immediately above that button, anchored to it, overlaying only the lower portion of the Inspector. Charcoal panel surface, subtle light 1 px rim, subdued drop shadow, 6px corners, pure white focus and muted gray selection. The underlying Inspector stays bright and unchanged, no dimmer. This is a polished, realistic working screenshot.
Inside this one popup show a small semibold "Add Component" title and one focused search field with a magnifying glass and the typed query "impact". Three neat rows, each with a little white source-document icon bearing a hash symbol, the component's name at left and a small muted source label at right. Exact first row "Impact Audio" with right label "Project", second row "Impact Damage" with "Project", third row "Impact Particles" with "Effects". Highlight the first row with a medium graphite fill and a fine vertical white indicator on the left. Beneath the list show a slim muted line "Scripts / Audio / ImpactAudio.cs" for the highlighted result. Add a fine divider then one "+ New Script" row. The popup stops immediately above the main "+ Add Component" button, leaving the button visible. No Apply, Assign, Save or OK buttons. No annotations. The action is pending, no Impact Audio component is attached yet.
```

</details>

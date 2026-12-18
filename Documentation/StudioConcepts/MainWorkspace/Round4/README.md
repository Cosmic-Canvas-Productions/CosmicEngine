# Cosmic Studio · Orbit Dark

**17 December 2026 · Round 4 · Selected workspace reference**

**[14 · Component Stack](../../Inspector/14-Component-Stack-Refined.png) is the selected Inspector.** Use 12 for the workspace and refined 14 for the right panel. Use 13 as a focus and selection study. See the [Inspector comparison](../../Inspector/README.md) and [agent handoff](../../../Phase3Handoff.md).

[Phase 3 design notes](../../../Phase3.md#visual-identity-and-concept-preparation) · [Earlier Orbit](../Round3/10-Orbit.png) · [Reference assignment](../Round2/README.md)

The owner selected Orbit as the starting point, asked for dark panels with white accents inspired by Unreal Engine 5 and disliked the visible Activity section. These revisions keep the component Inspector, centered playback controls and material shelf. The left column now belongs to Hierarchy from top to bottom.

| [12 · Main workspace](12-Orbit-Dark.png) | [13 · Audio reference picker](13-Orbit-Dark-Audio-Picker.png) |
| --- | --- |
| [![Neutral charcoal workspace with the Sponza scene, full-height Hierarchy and selected Clay Pot](12-Orbit-Dark.png)](12-Orbit-Dark.png) | [![White focus outline on the Impact Sound field with Ceramic Shatter highlighted in the picker](13-Orbit-Dark-Audio-Picker.png)](13-Orbit-Dark-Audio-Picker.png) |
| Selection uses a gray fill and a white leading edge. The slim status bar shows Edit, Sponza and Saved. | A white outline identifies the field being edited. The highlighted clip can be previewed before assignment. |

## Guide for later screens

- Use neutral charcoal for panels, a darker background for fields and slightly lighter component headers. Give primary labels and icons white emphasis. Retain the natural colors of the scene and previews, object outlines and the functional XYZ axis colors.
- Keep the white orbit mark and small satellite dot. Reuse the thin white tab underline, selection marker and field focus outline consistently. Preserve direct editing, the small picker button and searchable Add Component.
- Keep the main workspace free of Activity cards, progress rings and permanent task or agent counters. For this iteration, [Decision 6.6](../../../Phase3.md#notifications-and-activity) remains available on demand. Removing the underlying job and permission tools was outside this visual revision.
- These PNGs are 1672 × 941 as generated. The scene lighting varies slightly across edits. Treat hexadecimal colors in the prompts, numeric values and labels as illustrative. The audio clips and script fields are examples. Keep later screen concepts consistent with the selected workspace.

## Generation record

The built-in image generator edited [Orbit 10](../Round3/10-Orbit.png) to produce 12. Frame 13 uses [12](12-Orbit-Dark.png) so the picker can be reviewed in the same visual context.

<details>
<summary>Exact prompts for 12 and 13</summary>

### 12 · Main workspace

```text
Use case: precise-object-edit. Refine the supplied Cosmic Studio screenshot into a neutral dark-mode editor with crisp WHITE accents, in the spirit of Unreal Engine 5 dark desktop tools. Two changes only: replace the old warm teal palette and remove Activity entirely. This is a polished, realistic, working Windows game editor screenshot, full-frame, straight on. Match the input's wide landscape crop, legibility, spacing and visual identity. The attached image is the target to edit.
1. Make the whole editor chrome absolutely achromatic graphite and white. Dark neutral charcoal dock surfaces (#202124), slightly lighter neutral headers (#2B2C2F), near-black neutral gutters and recessed input boxes (#141517), subtle crisp charcoal hairline separators, high-contrast white text, white line icons and cool light gray secondary type. Eliminate all brown, coffee, teal, mint, cyan or colorful accent tinting in the interface. Flat matte surfaces, no glows, gradients or glass. Cosmic's C orbit logo including its little satellite dot must be white. Preserve the exact typography of "Cosmic Studio". White Play triangle and white pause and step icons, centered exactly as in the original at the physical midpoint of the full application. Pale gray active toolbar background with white tool glyph, fine white active Scene underline. Selected Clay Pot row in Hierarchy uses medium gray fill plus a bright white thin left selection indicator. Bright white breadcrumb text in Project. Maintain strong contrast.
2. Remove the entire lower-left "Activity" area including its header, border, cards, icons, ring graphics, tasks and all related labels. The left Hierarchy is ONE continuous full-height dark panel from the search box down to the bottom of the window. Fill some space naturally by expanding Architecture, Arches, Columns and Lighting with short indented scene items like Arch 01, Arch 02, Key Light, Fill Light, Courtyard, Plants, Orange Tree, Clay Pot and Camera. Leave clean uninterrupted charcoal below the last object. Remove the task and agent counters from the bottom strip. The slim status bar reads "Edit" and "Sponza" at left and "Saved" with a tiny white check at right. No activity, tasks, AI UI, notifications or agents anywhere.
Preserve everything else: the full top menu, centered playback controls, command search and General selector, Scene and Game tabs, the exact Sponza framing with the selected orange pot, the Project dock with the same six material thumbnails underneath Scene, and the full-height right Inspector for "Clay Pot". Maintain its continuous compact component stack with Transform, Mesh Filter, Mesh Renderer, Materials, Element 0, Terracotta (Material), Mesh Collider, Breakable (Script), Strength, Impact Sound, None (AudioClip), tiny circular object-picker buttons and "Add Component". No popup. Crucial: keep all of the original full color and warm lighting INSIDE the Sponza 3D viewport. Keep material spheres in natural full color. Only the scene, material previews and functional red green blue XYZ indicators have color. All other UI is neutral gray, black and white. No other brand names, no comparison board, no labels over the screenshot.
```

### 13 · Audio reference picker

```text
Use case: precise-object-edit. Add one small floating audio asset picker to the existing dark Cosmic Studio screenshot. Keep the entire supplied screenshot edge to edge, its exact straight-on framing, centered Play controls, full-height Hierarchy, selected Clay Pot, Project materials, complete Inspector and dark gray and white interface. Change ONLY the Impact Sound field's focus border and the region covered by the new popup. Retain the original colors of the scene and all material previews. No dimming.
The small circle beside Breakable (Script) > Impact Sound in the lower right has just been clicked. Show a thin bright WHITE focus outline around that field, which still reads "None (AudioClip)". Open a neat dark floating search palette immediately to the LEFT of the Inspector near that field, over the right edge of the viewport. Keep the selected pot, the field itself, and the rest of the Inspector visible. The compact popover should occupy approximately 16% of image width and 30% of height. Use the same neutral charcoal, white and silver palette. Light hairline edge, precise typography, small icons. No hue in this popover or its focus rings.
Title "Select Audio Clip" with a tiny waveform glyph. Search box showing "ceramic" and a magnifying glass. Three rows: "Ceramic Crack" 0.4s, "Ceramic Shatter" 1.2s, "Ceramic Tap" 0.3s. Highlight the middle row in light graphite gray with a narrow white marker on the left and bright white text. Add a precise white audio waveform and a small white audition speaker icon below the results. At bottom show muted text "Assets / Audio / Impacts". The result is highlighted for preview, no confirmation or apply buttons. No color accents in the editor UI (no teal, yellow, or blue). No Activity panel, no agent labels. Keep the original bottom bar with Edit, Sponza and Saved. No commentary, diagrams or external labels.
```

</details>

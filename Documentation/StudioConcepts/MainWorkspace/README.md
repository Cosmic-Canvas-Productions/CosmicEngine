# Cosmic Studio · Main workspace concepts

**17 December 2026 · Round 1 · Superseded**

**[Open the selected Orbit Dark workspace](Round4/README.md)** and [its selected Inspector 14](../Inspector/README.md). The owner found the first set too close to the previous Studio editor. The [Round 2 Inspector](Round2/README.md) remains the interaction reference. Preserve the first-round images for comparison.

[Phase 3 visual direction](../../Phase3.md#visual-identity-and-concept-preparation) · [Earlier Studio workspace](../../Studio.png) · [Relay scene reference](../../Relay.png)

Hybrid density is approved. The three studies explored how it could look during the same editing task. Each shows Relay in Edit mode with Marble selected, a central Play group, the Scene tab, the Inspector and a lower Project dock.

| [01 · Graphite](01-Graphite.png) | [02 · Indigo](02-Indigo.png) | [03 · Porcelain](03-Porcelain.png) |
| --- | --- | --- |
| [![Graphite workspace with mint accents and a horizontal Scene toolbar](01-Graphite.png)](01-Graphite.png) | [![Indigo workspace with a vertical tool strip and material previews](02-Indigo.png)](02-Indigo.png) | [![Porcelain workspace with a light background and a compact asset table](03-Porcelain.png)](03-Porcelain.png) |
| Charcoal surfaces, mint highlights, separate Scene toolbar and four large material previews. | Navy panels, labeled Play control, filled tabs, a vertical tool strip inside Scene and a wider range of asset previews. | Light surfaces, dark teal controls, flat Inspector sections and a Project list with type and size columns. |

Open the linked images at full size to compare the property labels, tab states and icon spacing. All three PNGs are 1672 × 941 as generated. The 1920 × 1080 drawing guide in Phase 3 is an example for later design work.

## Original review guide

1. **Workspace.** Which frame should guide the next revision? Look at the available Scene area and how clearly you can follow Marble from Hierarchy to Inspector.
2. **Controls.** Compare Graphite's separate tool row with Indigo's overlaid tool strip. One keeps the scene clear of tools and the other makes more vertical room for the scene.
3. **Details.** Choose the tab treatment, Inspector grouping, Play control and preferred Project view independently. A light theme and alternative asset views are still open for discussion.

**Review outcome.** The owner retained the hybrid density and main-workspace-first sequence. No first-round image was selected. See the [Phase 3 notes](../../Phase3.md#visual-identity-and-concept-preparation) for current direction.

**Implementation caution.** These are generated studies. The scene framing, small icons, menu wording, numeric values and asset metadata vary. The images show design possibilities and do not establish the scene state or a binding UI specification. The protected Play group and other agreed behaviors in Phase 3 still apply. No source changes are part of this review.

## Generation record

The built-in image generator produced each alternative separately. Each used the [Studio screenshot](../../Studio.png) as the edit target and the [Relay render](../../Relay.png) as the second input for the viewport. The full prompt for each image consists of the common text followed by a newline and its individual direction.

<details>
<summary>Shared prompt and individual directions</summary>

### Shared prompt

```text
Use case: ui-mockup, high-fidelity desktop editor redesign using the two attached images.
Edit image 1, the existing Cosmic Studio editor screenshot. Completely redesign its UI following the art direction below. Keep its small orbit symbol, Relay project, real object names, selection and editing purpose. Use image 2 as the image insert for the Scene viewport. Preserve the richly textured wooden Relay board, brass trim, turquoise circular sockets and ivory marble seen there. Use the render only inside the viewport. Keep it recognizably the same scene. Place a fine three-axis transform gizmo on the marble.
Deliver ONE refined, believable, pixel-sharp Windows 3D game editor screenshot in very wide 16:9 landscape format, with the entire maximized application filling the canvas, straight on and edge to edge. Crisp small but legible English typography throughout. This is a working creative tool in Edit mode. Avoid decorative presentation, perspective, device frames, desktop wallpaper, extra windows, concept labels, banners, captions or watermarks.
Study the balance of a generous viewport with compact information-rich side panels. Everything aligns on a meticulous grid. One narrow top application menu with a tiny orbit mark, "Cosmic Studio", "File  Edit  Assets  Create  Tools  Build  Window  Help", project "Relay", and window controls. Directly below it a global toolbar. Put a small distinctive Play triangle and the Pause and Step icons in ONE protected group exactly at window center. No duplicates. Left undo, redo, save. Right "General" workspace selector and small icons.
Left Hierarchy about 16% width, search, fine tree lines and small type icons, expanded Marble selected, nested Porcelain, Gold band, Lapis button, then Camera, Deck, Slate, Table, Post, Path. Center about 64% wide, active "Scene" and inactive "Game" dock tabs, compact viewport tool icons with Move selected, tiny orientation widget on the image. Large uninterrupted landscape viewport is the star. Below it a shallow dock with active "Project" and inactive "Console", folder column and real assets. Right "Inspector" about 20% width, lock, name "Marble", expanded "Transform" with aligned X Y Z numeric entry columns for Position, Rotation, Scale, then "Relay.Marble" with Drive, Workers, Bounce controls and "+ Add Component". Slim quiet bottom status strip showing "Edit", "2 Tasks", "1 Agent" and "Vulkan". No popup. Limit copy to UI labels. Render symbols as precise designed vector icons. No ornamental sci-fi HUD, marketing text, dashboards or gratuitous glows.
```

### 01 · Graphite

```text
Art direction: Graphite. Evoke a premium professional workstation. Deep warm charcoal and graphite, matte, nearly neutral. A restrained seafoam mint signature on the tiny orbit mark, slim active tab line, small filled Play button and the selected tree row. Hairline separators, continuous flush docked panels with straight edges, understated 3px rounding on inset fields, a disciplined density of text and icons. Neutral white labels, cool secondary text, fine uniform outline glyphs, crisp tabular numbers with subtle RGB axis ticks. Structure the Inspector with compact disclosure strips and beautifully aligned field clusters. Use a single row of four or five beautifully rendered mesh and material previews in Project, with short legible names like Marble, Brass, Slate, Wood. Make a recognizably new polished design, richer and more developed than the old screenshot. Calm, elegant, studio-grade.
```

### 02 · Indigo

```text
Art direction: Indigo. Create a distinctly designed modern tool for artists, restrained and quiet. Use ink navy gutters, layered smoky blue-black panels, periwinkle accents, softly inset fields, thin etched dividers and pale cool typography. One violet-blue filled Play button in a small segmented transport. Inset docking surfaces with breathing room at the edges, tight 5px gutters and gentle 6px corners. Use softly filled selected tabs and a dark periwinkle highlight for the selected row. Give the viewport a compact vertical transform tool shelf tucked just inside the left edge, in addition to the Scene and Game tabs above. Inspector uses distinct, precisely grouped component sections with subtle tonal layering and inline reset icons. Bottom Project uses a filmstrip of large square 3D thumbnails of material spheres, marble, brass, lapis, walnut and slate. Artful detail with a reserved saturation level, thin custom duotone icons, simple lines, purposeful negative space, no gradients or glass.
```

### 03 · Porcelain

```text
Art direction: Porcelain. Entire editor interface uses a sophisticated LIGHT theme for daylight studios. Warm pale stone backgrounds, ivory work areas, dove-gray tab strips and fine cool-gray rules. Deep legible charcoal text, restrained deep petrol blue for the Play button, selection markers and active controls. A crisp pale azure tint for the selected row. Preserve natural colors and dark richness of the original 3D render in contrast. Meticulously precise editorial typography, aligned tabular measurements, minimalist dark monoline icons, light filled numeric cells, small colored axis labels. Calm minimal integrated dock surfaces, flat square joins with subtle dividers, no drop shadows. Emphasize visually quiet, aligned, table-like Inspector rows and open section headers. The shallow Project panel is a compact asset detail list with a left folder tree and thin columns Name / Type / Size with tiny preview swatches. Professional, refined and designed for high visual clarity.
```

</details>

# Cosmic asset import requirements

Agreed with the project owner on 25 December 2026. These requirements govern the asset work in the [general-purpose audit](GeneralPurposeAudit.md#asset-import-acceptance-criteria). They describe expected behavior. See the [implementation record](GeneralPurposeFixes.md) for what has passed.

## What artists should experience

1. **Drop the asset and use it.** Match the everyday drag-and-drop workflow artists expect from Unity and Unreal. Studio discovers dependencies and makes the model available for placement. A scene drop places the model. The same import rules apply through the file picker, reimport and export.
2. **Treat glTF, GLB, FBX and OBJ as first-class formats.** Each belongs in the standard import UI, file filters, project browser and supported drop targets. An internal decoder or conversion step is an engine detail. Artists should never need to run an external converter, install a workaround or re-export a file to make it fit Cosmic.
3. **Adapt Cosmic to artists’ files.** Use the authored hierarchy, transforms, units, material slots, UVs, colors and texture settings. Preserve rigs and animation where the source supplies them. Find related files automatically, including OBJ material libraries, external textures, embedded images and glTF buffers. Support reuse and reimport without losing scene edits.
4. **Preserve quality during import.** Retain original source bytes and their dependencies. Preserve the authored data in the assets used for rendering and export. Keep the two UV layouts of a material distinct. Honor the authored shading workflow, transparency, clearcoat, transmission, sidedness, filtering, color space and texture detail. A fallback that loses detail, removes a feature or changes the appearance fails this criterion even if it loads.
5. **Support native 8K textures.** Preserve 8,192 × 8,192 images, original aspect ratios and smaller or mixed texture sizes in the same project. An editor thumbnail, a temporary streaming mip or a project default such as 512 must never become the only available runtime image. Full detail must be reachable in Studio and the exported Player. Artists should not have to set every texture to 8K.
6. **No asset whitelist or routine loss approvals.** Base handling on the file’s data and declared format. No exceptions for particular filenames, downloads, demos, paths, vendors or projects. Do not rely on artists to repack maps, scale models, apply custom presets or accept degraded materials to complete an ordinary import.

7. **Zero failed imports for valid glTF, GLB, FBX and OBJ assets.** A valid source with all dependencies must import without manual intervention. An unsupported feature is an open engineering issue. An apparently successful import that loses authored detail or motion is also a failure. Record the input, cause, fix and independent regression evidence for each failure. Report the scope of any passing corpus accurately. A pass on a finite sample does not establish universal coverage.

## How to verify

- Exercise each format through an actual drop into a clean project. Test the file picker and a second unrelated project as well. Rename and relocate examples and include unseen inputs. Check dependencies, material assignments, object count, transforms, source hashes and selected animation poses after reopening.
- Inspect magnified native-resolution texture detail and verify the largest mip delivered to the GPU. Use high-frequency reference patterns, mixed resolutions and rectangular images. Compare decoded texels or channel values at known positions before and after cooking, including across tile boundaries. Check the exported game independently.
- Verify representative material features in rendered images under controlled lighting and camera settings. Compare independent UV sets, colored specular response, transparency, glass effects, back faces, normal maps, emission and occlusion. An import log, matching counts or a replay digest alone cannot establish visual fidelity.
- Edit the source and a linked resource, reimport, save, reopen, cook and run the exported game. Existing scene placements and overrides must stay attached to the right assets. Check that the artist's original files were never rewritten.
- Test missing dependencies, invalid files, cancellation and exhausted resources. Diagnose the specific problem and preserve the last working project. A safe rejection of an otherwise valid asset stays open as a compatibility gap.
- **Always obtain independent verification.** Once a change passes its implementation checks, assign separate subagents to challenge the result, reproduce failures and look for regressions. Fix their findings, retest and repeat independent review. Record the evidence, scope and remaining limitations in the implementation record.

## Regression examples

The user’s models exposed different issues. They are test inputs only. They must never determine production behavior.

| Input | What to check |
|---|---|
| Sci-fi character and Adam Head | Independent material sampling, deep surface layers, camera framing, save and export |
| Drawing room | Native 8K unlit texture and detail at close range |
| Outlined character | Single-sided inverted outline shells and textured inner surfaces |
| Postwar city | Diffuse and specular maps using different UV coordinates |
| Ship in a bottle | Clearcoat, surface normals, roughness, transmission and transparency |
| Rain scene | Large meshes, units, chart memory and mixed texture dimensions |
| FBX and OBJ fixtures | Direct import, linked or embedded textures, material libraries, hierarchy or animation where defined, relocation and reimport |

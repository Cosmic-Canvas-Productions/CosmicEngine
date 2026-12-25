#pragma once

#include <Renderer/Pane.hpp>

namespace cosmic::standard {

// Embedded SPIR-V for the built-in textured pipeline. Includes forward,
// deferred, cache and reference variants on both traversal backends.
// Geometry chooses the G-buffer vertex stream for rigid or posed meshes.
ShaderPair shaders(const Geometry& geometry);
void validateTable(std::span<const SceneMaterial> materials, uint32_t layers);

// Every layer pairs an sRGB base-color array with a linear surface
// array. Decode surface RG from [0,1] to [-1,1]. Positive red tilts
// toward increasing U, positive green toward decreasing V. Reconstruct
// positive Z. B is GGX roughness, A is metalness or, for foliage,
// relative leaf thickness. Base alpha controls cutout coverage or
// straight blend opacity or legacy decal transmittance.
struct Surface {
    float wettable{}; // response to View::lighting.film on upward faces
    float cutoff{};   // zero disables alpha testing
};

struct Sheet {
    float transmission{};
    float cutoff{};
};

SceneMaterial opaque(uint32_t layer, Surface settings = {});
SceneMaterial textile(uint32_t layer, Sheet settings = {});
SceneMaterial foliage(uint32_t layer, Sheet settings = {1,0});
SceneMaterial glass(uint32_t layer, ThinPane settings = {});
SceneMaterial decal(uint32_t layer, float opacity = 1);
SceneMaterial blend(uint32_t layer);
// Thin-walled transmission follows the authored opacity mode. A mask
// clips both transmitted and reflected light at the same coverage edge.
SceneMaterial transmission(uint32_t layer,float cutoff=0,bool blend=false);
// Double-sided visible radiance (cd/m²), independent of direct lighting.
SceneMaterial unlit(uint32_t layer,glm::vec3 radiance);
// Display the base map and vertex tint directly. This surface does not
// contribute a light source, cast a shadow or receive scene illumination.
SceneMaterial unlitColor(uint32_t layer,float cutoff=0,bool transparent=false,UnlitTexture mode=UnlitTexture::BaseColor);
SceneMaterial meshEmitter(uint32_t layer);

} // namespace cosmic::standard

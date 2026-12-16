#pragma once

#include <Renderer/StandardModel.hpp>

namespace cosmic::gallery {

// Model order is the public binding contract for gallery/* catalog keys.
enum Mesh : uint32_t { Block, Globe, Column, Ring, Button, Floor };
enum Finish : uint32_t { Travertine, Teak, Gilt, Turquoise, Lapis, Porcelain, Patina, Inlay, Basalt, Count };

enum class Style { Classic, Carnelian };
inline constexpr glm::vec2 inlayHalfExtent{2.65f,1.66f};
standard::Model createModel(Style style = Style::Classic);

} // namespace cosmic::gallery

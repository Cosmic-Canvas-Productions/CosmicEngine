#pragma once

#include <Assets/Mesh.hpp>

#include <array>
#include <cmath>
#include <string_view>
#include <vector>

namespace cosmic::gallery {

// Model order is the public binding contract for gallery/* catalog keys.
enum Mesh : uint32_t { Block, Globe, Column, Ring, Button, Floor };
enum Finish : uint32_t { Travertine, Teak, Gilt, Turquoise, Lapis, Porcelain, Patina, Inlay, Basalt, Count };

enum class Style { Classic, Carnelian };
inline constexpr glm::vec2 inlayHalfExtent{2.65f,1.66f};

// Keys follow the procedural provider's model slots. Document IDs and
// artist-facing names live in the project catalog, independent of order.
inline constexpr std::array<std::string_view,6> meshSources{
    "gallery/block","gallery/globe","gallery/column","gallery/ring","gallery/button","gallery/floor"
};
inline constexpr std::array<std::string_view,10> materialSources{
    "gallery/travertine","gallery/teak","gallery/gilt","gallery/turquoise","gallery/lapis",
    "gallery/porcelain","gallery/patina","gallery/inlay","gallery/basalt","gallery/emitter"
};

static_assert(meshSources.size() == Floor + 1 && materialSources.size() == Count + 1);

struct Shape {
    std::vector<cosmic::Vertex> vertices;
    std::vector<uint32_t> indices;

    void cell(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
        auto triangle = [&](uint32_t i, uint32_t j, uint32_t k) {
            glm::vec3 p = vertices[i].position;
            glm::vec3 area = glm::cross(vertices[j].position-p,vertices[k].position-p);
            if (glm::dot(area,area) > 1e-16f) indices.insert(indices.end(),{i,j,k});
        };
        triangle(a,b,c);
        triangle(a,c,d);
    }
};

struct Layer {
    std::vector<uint8_t> rgb, maps;
    static constexpr uint32_t side = 768;
    void bake(uint32_t material,Style style);
};

std::array<Shape,Floor+1> shapes(Style style);

} // namespace cosmic::gallery

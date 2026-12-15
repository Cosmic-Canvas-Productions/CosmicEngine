#include "DecorationMaps.hpp"

#include <Assets/SceneCache.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace sponza {
namespace {
using glm::vec2;
using glm::vec3;
using namespace cosmic::cache;
constexpr float tau = std::numbers::pi_v<float> * 2;

float grain(uint32_t x, uint32_t y) {
    uint32_t n = x * 2654435761u + y * 2246822519u;
    n ^= n >> 16;
    n *= 0x7feb352du;
    n ^= n >> 15;
    return float(n >> 8) * (1.f / 16777216.f) - 0.5f;
}

struct Pattern {
    bool lace{}, gold{}, silk{};
    float relief{};
};

// Distances in warp widths, folded about the two central axes. The large
// wheel, interlocking knotwork and the two rows of pierced running trim are
// designed in textile space so the threads follow the pleats and hem.
Pattern brocade(vec2 uv, bool canopy) {
    const vec2 p = glm::abs(uv - 0.5f) * vec2(1.f,2.25f);
    const float hem = std::min(0.5f-p.x,1.125f-p.y);
    const float along = (0.5f-p.x < 1.125f-p.y ? p.y : p.x) * 8;
    Pattern b;
    if (hem < 0.102f) {
        const float stitch = std::abs(along - std::round(along));
        const float knot = stitch * 0.102f + std::abs(hem-0.052f);
        b.silk = hem > 0.019f && hem < 0.085f;
        b.gold = std::abs(knot - 0.031f) < 0.005f || std::abs(hem - 0.015f) < 0.004f ||
                 std::abs(hem - 0.088f) < 0.005f || std::abs(hem - 0.097f) < 0.0016f;
        b.lace = knot < 0.014f && 0.5f-p.x <= 1.125f-p.y && p.y < 0.99f;
        b.relief = b.gold ? 0.95f : (hem < 0.01f ? 0.8f : 0.15f);
        return b;
    }

    // Three compass roses form a vertical triptych. Fold twelve rays around
    // the centre petal, then add rings of contrasting stitching and eyelets.
    const bool outer = p.y > 0.47f;
    const float scale = outer ? 0.66f : 1.f;
    const vec2 q = vec2(p.x, p.y - (outer ? 0.735f : 0.f)) / scale;
    const float r = glm::length(q);
    if (r < 0.366f) {
        const float angle = std::atan2(q.y,q.x);
        const float phase = angle * (12.f / tau);
        const float a = std::abs(phase - std::round(phase)) * (tau/12.f);
        const float x = r * std::cos(a);
        const float y = r * std::sin(a);
        const float petal = std::abs(x-0.20f)*0.32f + y;
        const float crown = std::abs(0.305f + 0.032f*std::cos(angle*12) - r);
        const float arc = std::abs(glm::length(vec2(x-0.304f,y-0.040f)) - 0.018f);
        b.silk = r < 0.258f || crown < 0.023f;
        b.gold = petal < 0.036f || crown < 0.0058f || arc < 0.004f ||
                 std::abs(r-0.356f) < 0.003f || std::abs(r-0.347f) < 0.002f ||
                 std::abs(r-0.096f) < 0.006f || (r < 0.078f && std::abs(y) < 0.007f);
        if (r < 0.056f) b.gold = r > 0.038f;
        b.lace = (petal < (canopy ? 0.029f : 0.0195f) && r > 0.1f) ||
                 (canopy && ((r > 0.275f && r < 0.326f && crown > 0.013f && y > 0.006f) || r < 0.03f));
        b.relief = b.gold ? 0.9f : 0.28f;
    } else {
        const vec2 tiles = p*vec2(4.f,4.f);
        const vec2 local = glm::abs(tiles-glm::round(tiles));
        const float d = local.x+local.y;
        const float bud = glm::length(local - vec2(0.25f));
        b.silk = bud < 0.122f;
        b.gold = std::abs(d-0.44f) < 0.019f || std::abs(d-0.56f) < 0.019f ||
                 std::abs(bud-0.119f) < 0.026f || bud < 0.044f;
        b.lace = (d < (canopy ? 0.344f : 0.117f) || d > (canopy ? 0.656f : 0.883f))
                 && hem > 0.115f;
        b.relief = b.gold ? 0.76f : ((d < 0.44f || d > 0.56f) ? 0.25f : 0.12f);
    }
    return b;
}

uint8_t octet(float value) {
    return uint8_t(std::clamp(value + 0.5f,0.f,255.f));
}

} // namespace

void appendTextileMaps(std::vector<uint8_t>& paint, std::vector<uint8_t>& maps, bool canopy) {
    const size_t base = paint.size(), detail = maps.size();
    paint.resize(base + colorBytes);
    maps.resize(detail + surfaceBytes);
    const vec3 ground = canopy ? vec3(24,78,87) : vec3(150,25,37);
    const vec3 silk = canopy ? vec3(94,24,39) : vec3(18,53,64);
    const vec3 brass(231,171,84);
    std::vector<float> height(surfaceSize * surfaceSize);
    for (uint32_t y = 0; y < colorSize; ++y) {
        const float weft = 0.10f*grain(y,425);
        for (uint32_t x = 0; x < colorSize; ++x) {
            const vec2 uv = (vec2(x,y)+0.5f)/float(colorSize);
            const auto b = brocade(uv,canopy);
            const float irregularity = grain(x,y);
            const float fiber = 0.08f*grain(x,91) + 0.16f*irregularity + weft;
            const float thread = ((x/2 + y) & 1u) ? 0.05f : -0.05f;
            const vec3 dye = b.gold ? brass : (b.silk ? silk : ground);
            const float tint = 1.f + fiber + thread + 0.08f*(b.relief-0.35f)
                             + 0.04f*std::sin(uv.y*82 + uv.x*5)*std::sin(uv.x*62);
            const auto c = base + (x+y*colorSize)*4;
            paint[c+0] = octet(dye.r*tint);
            paint[c+1] = octet(dye.g*tint);
            paint[c+2] = octet(dye.b*tint);
            paint[c+3] = b.lace ? 0 : 255;
            static_assert(colorSize == surfaceSize*2);
            if ((x&1u) && (y&1u)) {
                const auto k = x/2 + y/2*surfaceSize;
                height[k] = (b.lace ? -0.4f : b.relief) + 0.27f*irregularity;
                maps[detail+4*k+2] = octet((b.gold ? 102.f : (b.silk ? 138.f : 175.f)) + fiber*65);
                maps[detail+4*k+3] = b.gold ? 162 : 0;
            }
        }
    }
    for (uint32_t y = 0; y < surfaceSize; ++y) {
        for (uint32_t x = 0; x < surfaceSize; ++x) {
            const auto k = x + y*surfaceSize;
            const float dx = height[x+1 == surfaceSize ? k : k+1] - height[x ? k-1 : k];
            const float dy = height[y+1 == surfaceSize ? k : k+surfaceSize] - height[y ? k-surfaceSize : k];
            maps[detail+4*k] = octet(127.5f-54*dx);
            maps[detail+4*k+1] = octet(127.5f+31*dy);
        }
    }
}
} // namespace sponza

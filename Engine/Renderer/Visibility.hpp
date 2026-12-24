#pragma once

#include <Renderer/RenderScene.hpp>
#include <array>

namespace cosmic::visibility {

constexpr uint32_t groupSize = 64;
constexpr float margin = 0.001f; // meters, along each normalized world-space plane
using Frustum = std::array<glm::vec4, 6>;

struct Batch {
    uint32_t first, count, material, blended;
};
static_assert(sizeof(Batch) == 16);

enum class Mode { Direct, Fixed, Count };
struct Capabilities {
    bool compute{}, multiDraw{}, firstInstance{}, drawCount{};
    uint32_t maxDrawCount{}, maxDispatchX{};
};

Mode select(DrawMode request, const Capabilities& caps);
// An opaque visibility packet fetches its own material. All other
// paths still bind one material per contiguous run.
std::vector<Batch> batches(std::span<const Draw> draws, uint32_t maxDrawCount, bool packetIds = false);
glm::mat4 camera(const View& view, float aspect, bool reverseZ = false);
Frustum extract(const glm::mat4& viewProjection);
// Conservative support for mobile analytical sources in a direct-only view.
bool lightingChange(glm::mat4 projection, glm::vec2 texel, uint64_t changed,
                    std::span<const PointLight> previous, std::span<const PointLight> current);
// Packed UNORM8 bounds of moving overlays for the final color resolve.
uint32_t overlayRegion(const glm::mat4& current, const glm::mat4& previous,
                       std::span<const Bounds> changes, glm::vec2 texel);
void orderPanes(std::vector<uint32_t>& order, std::span<const Draw> draws,
                const RenderScene& world, const glm::mat4& camera);
// Independent eight-corner reference for tests and validation captures.
bool visible(const Frustum& frustum, const glm::mat4& world, Bounds local);

} // namespace cosmic::visibility

#pragma once

#include <Renderer/SurfaceLayers.hpp>
#include <Renderer/SurfaceRefresh.hpp>
#include <memory>

namespace cosmic { class JobScheduler; }
namespace cosmic::cards {

struct SurfaceLookup {
    Coverage coverage;
    LayerIndex layers;
};

// Built without a GPU, scene or renderer reference. The indexed upload can
// die with the load request. Only the small read-only lookup survives on
// the renderer. The immutable library must keep all source spans stable.
class PreparedSurface final {
public:
    static uint64_t requiredBytes(const Geometry& geometry, SurfacePlan plan);
    // An absent result means the feature is inactive or its derived data
    // would exceed the caller's separate preparation allowance.
    static std::shared_ptr<const PreparedSurface> build(const Geometry& geometry, SurfacePlan plan,
        JobScheduler& jobs, uint64_t limit, std::stop_token cancel = {});
    bool matches(const Geometry& geometry, SurfacePlan plan) const noexcept;
    const std::shared_ptr<const SurfaceLookup>& lookup() const noexcept { return search; }
    const std::vector<uint32_t>& upload() const noexcept { return words; }
    uint64_t bytes() const noexcept;

private:
    PreparedSurface() = default;
    SurfacePlan settings{};
    GeometryKey identity;
    const SurfaceAtlas* atlas{};
    const void* vertices{};
    const void* indices{};
    size_t vertexCount{}, indexCount{};
    std::shared_ptr<const SurfaceLookup> search;
    std::vector<uint32_t> words;
};

} // namespace cosmic::cards

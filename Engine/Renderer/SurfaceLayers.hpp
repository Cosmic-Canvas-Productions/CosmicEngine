#pragma once

#include <Renderer/RenderScene.hpp>
#include <Assets/SurfaceAtlas.hpp>
#include <atomic>
#include <span>
#include <stop_token>
#include <vector>

namespace cosmic::cards {

// Optional acceleration for deep cells of an orthographic chart. The
// on-disk atlas, receiver order and all per-instance addresses stay fixed.
// The upper bits of a projected word address select the GPU decoding path.
class LayerIndex {
public:
    static constexpr uint32_t indexed = 0x80000000u;
    static constexpr uint32_t narrow = 0x40000000u;
    static constexpr uint32_t minLayers = 4;
    // Returns a replacement upload, or an empty vector for the original.
    std::vector<uint32_t> build(const SurfaceAtlas& atlas, std::span<const Vertex> vertices,
                                std::span<const uint32_t> indices, uint32_t maxBytes,
                                std::stop_token cancel = {});
    static size_t wordCapacity(size_t words, uint32_t maxBytes) noexcept;
    size_t bytes() const noexcept { return extent.capacity()*sizeof(float); }
    uint32_t projection(const SurfaceAtlas::Range& range, uint32_t primitive, const InstanceData& instance,
                        bool fixedPoint) const;
    uint32_t cells() const { return accelerated; }

    // Independent pages can be evaluated out of order. Temporary table
    // offsets are private until finish compacts them in packed page order.
    // A caller without space for the scratch buffers uses build instead.
    class Batch {
    public:
        bool begin(const SurfaceAtlas& source, std::span<const Vertex> positions,
                   std::span<const uint32_t> stream, uint32_t maxBytes, uint64_t scratch,
                   std::stop_token cancel);
        size_t tasks() const noexcept { return (pages.size()+chunk-1)/chunk; }
        void run(size_t task, std::stop_token cancel);
        // False requests a scalar rebuild with the original prefix budget.
        bool finish(LayerIndex& index, std::vector<uint32_t>& upload, std::stop_token cancel);
        uint64_t scratchBytes() const noexcept;

    private:
        struct Page { uint32_t primitive, axis, offset; float radius; };
        static constexpr size_t chunk=32;
        const SurfaceAtlas* atlas{};
        std::span<const Vertex> vertices;
        std::span<const uint32_t> indices;
        std::vector<Page> pages;
        std::vector<uint32_t> packed, tables;
        std::atomic_size_t used{};
        size_t capacity{};
    };

private:
    std::vector<float> extent;
    uint32_t accelerated{};
};

} // namespace cosmic::cards

#pragma once

#include <glm/mat4x4.hpp>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#if (defined(__SSE2__) || defined(_M_X64)) && !defined(COSMIC_SCALAR_TRANSFORMS)
#include <emmintrin.h>
#endif

namespace cosmic {
class WorkBatch;
namespace scene {
class Session;

// Internal view of a frozen, fixed-stride row buffer owned by the caller.
// The compiled slot map is authoritative. A read-only or absent row never
// supplies a local transform. All storage must be independent of the graph
// and remain valid until apply returns. No writes change links or visibility.
struct PoseStream final {
    std::span<const uint32_t> rowBySlot;
    std::span<const uint64_t> written;
    std::span<const std::byte> rows;
    size_t stride,offset;
    uint32_t writable;

    uint32_t apply(Session& session,uint64_t generation,WorkBatch* workers) const;

    // Preserve either sign of zero and reject NaNs through normal matrix
    // validation. Sparse and dense row writes must compare identically.
    static bool equal(const glm::mat4& prior,const glm::mat4& value) noexcept {
#if (defined(__SSE2__) || defined(_M_X64)) && !defined(COSMIC_SCALAR_TRANSFORMS)
        const auto column=[&](uint32_t i) {
            return _mm_cmpeq_ps(std::bit_cast<__m128>(prior[i]),std::bit_cast<__m128>(value[i]));
        };
        const auto ab=_mm_and_ps(column(0),column(1));
        const auto cd=_mm_and_ps(column(2),column(3));
        return _mm_movemask_ps(_mm_and_ps(ab,cd))==15;
#else
        return prior==value;
#endif
    }
};
} // namespace scene
} // namespace cosmic

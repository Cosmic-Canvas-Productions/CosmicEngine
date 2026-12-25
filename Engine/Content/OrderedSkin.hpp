#pragma once

#include <glm/glm.hpp>
#include <cstdint>
#include <type_traits>

namespace cosmic::content {

// Cluster order is significant for additive skinning and for the
// hemisphere of a running dual quaternion sum. Positive influences use
// their regular JOINTS order with a parallel table of unnormalized,
// binary64 weights. firstDual is the first surviving DQ term after the
// last modifier reset. frame is the mesh's own rig-space joint.
struct OrderedSkin {
    enum class Mode:uint16_t { None, Normalize, TotalOne, Additive };
    uint32_t first{},count{},frame{};
    uint16_t firstDual{};
    Mode mode{};
    bool operator==(const OrderedSkin&) const = default;
};
static_assert(sizeof(OrderedSkin)==16 && std::is_trivially_copyable_v<OrderedSkin>);

// Additive links may measure displacement against another animated
// model. The ordered palette retains both raw world transforms. Left
// and right bind matrices bring their relative motion back to the
// mesh's local system. All 12 affine coefficients retain source precision.
struct AssociateFrame {
    uint32_t joint{},reference{};
    glm::dmat4x3 left{},right{};
    bool operator==(const AssociateFrame&) const = default;
};
static_assert(sizeof(AssociateFrame)==200 && std::is_trivially_copyable_v<AssociateFrame>);

} // namespace cosmic::content

#pragma once

#include <Renderer/RenderScene.hpp>
#include <stdexcept>

namespace cosmic {

// Two plane-parallel interfaces in air, collapsed to one triangle sheet.
// Neutral volume absorption is specified per meter. Thickness affects
// extinction inside the material but introduces no geometric displacement.
struct ThinPane {
    float index = 1.52f;
    float thickness = 0.006f;
    float absorption = 3.f;

    SceneMaterial material(uint32_t layer, uint32_t kind) const {
        if (!(index >= 1 && index <= 3 && thickness >= 0 && thickness <= 1 &&
              absorption >= 0 && absorption <= 10000))
            throw std::invalid_argument("Invalid thin pane optical parameters");
        // Positive W is reserved for opacity cutoffs. The signs also
        // distinguish this payload from water and textile controls.
        return {{float(layer), float(kind), -index, -absorption*thickness},
                false, true, 0, false, false, true};
    }
};

} // namespace cosmic

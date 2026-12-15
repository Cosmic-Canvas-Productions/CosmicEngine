#pragma once

#include <cstdint>

namespace cosmic {

// Standard surface identifiers shared by cooked assets and all built-in
// shader paths. The original fixed lamp is retained for legacy scenes.
enum class MaterialKind : uint32_t {
    opaque = 0, glass = 1, lamp = 2, decal = 3, textile = 4, emitter = 5, leaf = 6
};

} // namespace cosmic

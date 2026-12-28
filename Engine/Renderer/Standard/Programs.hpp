#pragma once

#include <Renderer/Renderer.hpp>

namespace cosmic::standard::detail {

// Only known standard stage pairs have a matching second blend output.
// An empty result preserves both stages of a custom program.
std::span<const uint32_t> dualTransmissionShader(const ShaderPair& shaders) noexcept;

// Choose a pre-specialized module only for built-ins whose effective
// profile uses basic image layouts and no extended material channels.
std::span<const uint32_t> materialProgram(std::span<const uint32_t> program,
                                          uint32_t maps, uint32_t attributes, uint32_t additional) noexcept;

// Only these shadow programs restrict texture reads to alpha coverage.
bool standardShadows(const ShaderPair& shaders) noexcept;

// Return a fullscreen program that needs no material resolve, or an empty
// span when either stage is custom or the requested view needs materials.
std::span<const uint32_t> backgroundOrDepth(std::span<const uint32_t> lighting,
                                            std::span<const uint32_t> resolve,
                                            DebugView debug, bool backgroundOnly);

} // namespace cosmic::standard::detail

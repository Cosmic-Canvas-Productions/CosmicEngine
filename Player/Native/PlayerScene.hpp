#pragma once

#include <Interop/Runtime.h>
#include <Interop/TickProfiler.hpp>
#include <Content/Character.hpp>
#include <Scene/Session.hpp>

// These owner-thread borrows never cross a dynamic library boundary.
// The application and script runtime are built into the same player.
// An active scene is valid only until the next managed operation.
namespace cosmic::managed {
class PlayerStream;
PlayerStream* playerStream(CosmicRuntime&) noexcept;
scene::Session& playerScene(CosmicRuntime&) noexcept;
content::LibraryPtr playerLibrary(const CosmicRuntime&) noexcept;
content::CharacterPtr playerCharacter(const CosmicRuntime&) noexcept;
TickProfiler& playerProfiler(CosmicRuntime&) noexcept;
} // namespace cosmic::managed

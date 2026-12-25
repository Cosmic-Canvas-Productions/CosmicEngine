#pragma once

#include <Interop/Runtime.h>
#include <Interop/TickProfiler.hpp>
#include <Core/Telemetry.hpp>
#include <Core/Diagnostics.hpp>
#include <Content/Character.hpp>
#include <Scene/Session.hpp>

// These owner-thread borrows never cross a dynamic library boundary.
// The application and script runtime are built into the same player.
// An active scene is valid only until the next managed operation.
namespace cosmic::managed {
class PlayerStream;
PlayerStream* playerStream(CosmicRuntime&) noexcept;
uint32_t playerWorkers(const CosmicRuntime&) noexcept;
std::span<const scene::AssetId> playerMovement(const CosmicRuntime&) noexcept;
scene::Session& playerScene(CosmicRuntime&) noexcept;
content::LibraryPtr playerLibrary(const CosmicRuntime&) noexcept;
content::CharacterPtr playerCharacter(const CosmicRuntime&) noexcept;
TickProfiler& playerProfiler(CosmicRuntime&) noexcept;
const DiagnosticLog* playerJournal(const CosmicRuntime&) noexcept;
// Inspection commits multiple scenes inside the managed driver callback.
// The outer player scope must retain the original sink through every commit.
std::shared_ptr<trace::Recorder> playerRecorder(CosmicRuntime&) noexcept;
} // namespace cosmic::managed

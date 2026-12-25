#pragma once

#include "Session.hpp"

namespace cosmic::scene::detail {

// Local node, mesh and light properties outside the ordinary creation fields.
// The sealed placement baseline stores one entry per prefab member.
// An empty result means all of these fields have their default values.
std::string placementData(const Prefab& prefab);

// Apply to detached drafts before the owning session validates and commits
// the complete change. Malformed input may leave those drafts incomplete.
enum class PlacementPart { All, Mesh, Light };
// Compare fields the managed lamp profile cannot represent, after its
// visible properties have matched the original placement.
bool matchesLightDetails(const PointLight& current,std::string_view bytes);
void restorePlacementData(std::span<Creation> drafts,std::string_view bytes,PlacementPart part=PlacementPart::All);

} // namespace cosmic::scene::detail

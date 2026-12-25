#pragma once

#include <Renderer/RenderScene.hpp>
#include <Scene/AssetCatalog.hpp>

#include <functional>

namespace cosmic::scene {

// The resolver borrows the visible record. It can skip a record with
// nullopt, give it an authored name or parent it under an existing anchor.
struct InstancePlacement {
    ObjectId parent{};
    std::string name;
};
using ResolveInstance=std::function<std::optional<InstancePlacement>(
    InstanceHandle,std::optional<InstanceKey>,const InstanceData&)>;

// Project visible instances into ordinary editable objects using source
// mesh and material slots. All parent IDs refer to the supplied document.
// World poses are preserved and new IDs start past its high-water mark.
// The source must remain unchanged during capture. Geometry is referenced
// by asset ID, so a transient cloth/skin deformation is not baked.
Document captureInstances(const RenderScene& source,const AssetBindings& assets,
                          Document anchors={},const ResolveInstance& resolve={});

} // namespace cosmic::scene

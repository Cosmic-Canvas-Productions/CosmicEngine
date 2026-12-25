#pragma once

#include <Scene/Session.hpp>
#include <algorithm>
#include <stdexcept>
#include <vector>

namespace cosmic::scene {

// Resolve authored outputs in a headless session too. Inactive instances
// and hidden branches never contribute a view. Only explicit outputs can
// opt a spawned camera into gameplay, so copies of a template cannot steal
// the legacy document-order camera when a pool becomes active.
struct CameraSelection {
    ObjectId primary{};
    std::vector<ObjectId> overlays;
    static constexpr size_t maxOverlays=UINT8_MAX;

    void select(const Document& doc,std::span<const uint32_t> members={},std::span<const uint8_t> hidden={}) {
        if ((!members.empty() && members.size()!=doc.objects.size()) ||
            (!hidden.empty() && hidden.size()!=doc.objects.size()))
            throw std::invalid_argument("Camera selection requires the current scene population");
        primary=0;
        overlays.clear();
        bool explicitPrimary=false;
        uint32_t priority=0;
        struct Layer { uint32_t priority; ObjectId id; };
        std::vector<Layer> layers;
        for (size_t i=0;i<doc.objects.size();++i) {
            const auto& object=doc.objects[i];
            if (!object.camera || (!hidden.empty() && hidden[i])) continue;
            const auto& camera=*object.camera;
            const auto id=object.transform.id;
            switch (camera.output) {
            case CameraOutput::Disabled: break;
            case CameraOutput::Automatic:
                if (!primary && (members.empty() || members[i]==Session::ordinarySlot)) primary=id;
                break;
            case CameraOutput::Primary:
                if (!explicitPrimary || camera.priority>priority || (camera.priority==priority && id<primary)) {
                    explicitPrimary=true;
                    priority=camera.priority;
                    primary=id;
                }
                break;
            case CameraOutput::Overlay:
                if (layers.size()==maxOverlays)
                    throw std::length_error("The display supports up to 255 additional camera views");
                layers.push_back({camera.priority,id});
                break;
            }
        }
        std::ranges::sort(layers,[](Layer a,Layer b) {
            return a.priority!=b.priority ? a.priority<b.priority : a.id<b.id;
        });
        for (auto layer:layers) overlays.push_back(layer.id);
    }

    void select(const Session& scene) {
        select(scene.document(),scene.playMembership(),scene.visibilityFlags());
    }

    ObjectId requirePrimary() const {
        if (!primary) throw std::invalid_argument("The scene needs a camera with visible automatic or primary output");
        return primary;
    }
};

} // namespace cosmic::scene

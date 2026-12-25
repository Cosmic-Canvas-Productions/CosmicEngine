#pragma once

#include "Runtime.h"
#include <Scene/Session.hpp>
#include <bit>
#include <cstring>
#include <utility>
#include <vector>

static_assert(sizeof(CosmicPrefabInfo)==160 && offsetof(CosmicPrefabInfo,local)==88 &&
              offsetof(CosmicPrefabInfo,storageBytes)==152);
static_assert(sizeof(CosmicPrefabInput)==40 && offsetof(CosmicPrefabInput,script)==24);
static_assert(sizeof(CosmicPrefabPlacement)==88 && offsetof(CosmicPrefabPlacement,local)==24);
static_assert(sizeof(CosmicInstances)==48 && offsetof(CosmicInstances,migration)==16);

struct CosmicPrefabEncoding {
    std::string source;
};

// All pointers in the C view refer to immutable memory owned by this
// handle. Build them once, after the last move of the native object.
struct CosmicPrefab {
    cosmic::scene::Prefab value;
    std::vector<CosmicPrefabInput> inputs;
    CosmicPrefabInfo info{};
    // Only the source-model path may request a scene lighting change.
    // Generic object snapshots do not own an environment.
    uint64_t modelLight{};

    explicit CosmicPrefab(cosmic::scene::Prefab asset) : value(std::move(asset)), inputs(value.inputs().size()) {
        const auto& id=value.info();
        std::memcpy(info.project,id.project.data(),sizeof(info.project));
        std::memcpy(info.id,id.id.data(),sizeof(info.id));
        info.name=id.name.c_str();
        info.root=value.objects().front().name.c_str();
        info.local=std::bit_cast<CosmicMatrix>(value.objects().front().transform.local);
        info.objects=uint32_t(value.objects().size());
        info.inputs=inputs.empty() ? nullptr : inputs.data();
        info.inputCount=uint32_t(inputs.size());
        info.storageBytes=value.storageBytes()+sizeof(CosmicPrefab)-sizeof(value)+
            inputs.capacity()*sizeof(CosmicPrefabInput);
        for (size_t i=0; i<inputs.size(); ++i) inputs[i].name=value.inputs()[i].c_str();
        for (const auto& obj : value.objects()) {
            info.meshes+=uint32_t(obj.mesh.has_value());
            info.lights+=uint32_t(obj.light.has_value());
            info.cameras+=uint32_t(obj.camera.has_value());
            info.bodies+=uint32_t(bool(obj.body));
            info.scripts+=uint32_t(obj.scripts.size());
            if (inputs.empty()) continue;
            for (const auto& field : obj.scriptFields.all()) {
                const auto* ref=std::get_if<cosmic::scene::ObjectReference>(&field.value);
                if (!ref || ref->id<=info.objects) continue;
                auto& slot=inputs[size_t(ref->id-info.objects-1)];
                if (!slot.uses++) {
                    slot.object=obj.transform.id;
                    slot.source=obj.name.c_str();
                    slot.script=field.script;
                    slot.field=field.id;
                }
            }
        }
    }

    CosmicPrefab(const CosmicPrefab&)=delete;
    CosmicPrefab& operator=(const CosmicPrefab&)=delete;
};

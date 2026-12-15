#pragma once

#include "DecorationScene.hpp"

namespace sponza {

enum class Garden { Off, Citrus, Ivy, Both };
struct GardenOptions {
    Garden selection = Garden::Off;
    float thickness = 1.f;
};
// The root is fixed in the pot. Each parent binding names one or two
// earlier joints on the actual curve from which a shoot grew.
enum class Growth { Fixed, Limb, Fork, Shoot, Arch, Vine, Leaf, Flower, Fruit };
struct PlantJoint {
    Growth kind = Growth::Fixed;
    cosmic::SkinWeights parent;
    glm::vec3 origin{}, axis{}, normal{};
    float compliance{};
};

struct PlantRig {
    uint32_t firstPrimitive;
    glm::mat4 world;
    std::vector<PlantJoint> joints;
};

struct PlantBindings {
    std::vector<PlantRig> rigs;
    std::vector<std::vector<cosmic::SkinWeights>> influences;
    void append(std::vector<uint32_t>& parts, std::vector<cosmic::SkinBinding>& skins) const;
};

void plantGarden(DecorationScene& scene, GardenOptions options, PlantBindings* animation = nullptr);

} // namespace sponza

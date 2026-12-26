#pragma once

#include "Fabric.hpp"
#include "Garden.hpp"

#include <Renderer/RenderScene.hpp>
#include <Renderer/Emitters.hpp>
#include <Renderer/Pane.hpp>
#include <Assets/Environment.hpp>
#include <Assets/SurfaceAtlas.hpp>
#include <string>
#include <unordered_map>
#include <vector>

struct Sponza {
    std::vector<cosmic::Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<uint8_t> color, surface;
    std::shared_ptr<const cosmic::TextureSource> textures;
    cosmic::Environment sky;
    cosmic::SurfaceAtlas atlas;
    cosmic::EmitterGeometry emitters;
    std::shared_ptr<const cosmic::DeformationLayout> deformation;
    std::vector<sponza::Panel> panels;
    std::vector<sponza::PlantRig> plantRigs;
    std::unique_ptr<cosmic::RenderScene> scene;
    std::unordered_map<std::string, cosmic::InstanceHandle> instances;

    explicit Sponza(sponza::Fabric fabric = sponza::Fabric::Off, float transmission = -1.f, bool meshLamps = true,
                    cosmic::ThinPane pane = {}, uint32_t layers = 1, float decalOpacity = 0.55f,
                    sponza::GardenOptions garden = {}, bool wind = false,
                    uint32_t budgetMiB = 0, uint32_t uploadKiB = 2048, bool bc7 = false, uint32_t halfMiB = 0);
    cosmic::Geometry geometry(const cosmic::RenderScene& world) const;
    static std::vector<cosmic::PointLight> lamps(cosmic::RenderScene& scene);

private:
    size_t baseVertices{}, baseIndices{}, basePrimitives{};
    bool angularEmitters{};
    std::vector<cosmic::MeshPrimitive> primitives;
};

struct FlyCamera {
    static FlyCamera preset(int number);
    glm::vec3 eye{7.2f, 1.65f, -0.65f};
    float yaw = 0.065f, pitch = 0.21f, speed = 3.5f;
    float fov = 70.f;
    glm::vec3 direction() const;
    cosmic::View view(float time) const;
    void move(float dt, glm::vec3 local, bool sprint);
};

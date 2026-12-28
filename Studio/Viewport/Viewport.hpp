#pragma once

#include "Viewport.h"
#include "DragPreview.hpp"
#include <Content/ModelUpload.hpp>
#include <Content/LevelAssets.hpp>
#include <Content/GraphicsAssets.hpp>
#include <Content/CharacterScene.hpp>
#include <Scene/Prefab.hpp>
#include <Scene/CameraRig.hpp>
#include <Interop/GameOverlay.hpp>
#include <Core/Telemetry.hpp>
#include <Core/LightBudget.hpp>

void cosmicStudioMaterialCheck(std::span<const uint32_t> code,uint32_t side,std::span<const float> inputs,
                               std::span<float> output,bool validate);

struct CosmicViewSource {
    cosmic::scene::MotionPlan movement;
    std::shared_ptr<const cosmic::scene::AssetCatalog> catalog;
    cosmic::content::LibraryPtr library;
    std::optional<cosmic::content::SceneAssets::Selection> selection;
    uint64_t playGeneration{};
    cosmic::content::CharacterPtr character;
    std::unique_ptr<cosmic::animation::Pose> skeleton;
    uint32_t slots{};
    cosmic::content::SceneAssets::Limits limits;
    uint32_t modelThumbnail(const cosmic::scene::Prefab& model,uint32_t side,float yaw,float pitch,
                        std::span<uint32_t> bgra) const;
    uint32_t thumbnail(uint64_t mesh, uint64_t material, uint32_t side, float yaw, float pitch,
                   std::span<uint32_t> bgra, std::span<const uint8_t> base={},
                   std::span<const uint8_t> surface={},uint32_t textureSide=0,float cutoff=0,
                   cosmic::content::SurfaceProfile profile={},std::span<const uint8_t> reflectance={},
                   cosmic::MaterialSampling sampling={},bool frontOnly=false,bool blend=true,
                   const CosmicOpacityPreview* opacity=nullptr) const;
};

struct CosmicViewport final {
    CosmicViewport(uint32_t flags, const std::filesystem::path& cache, const std::filesystem::path& application,
                   const std::filesystem::path& assets={});

    std::unique_ptr<CosmicViewSource> sync(const cosmic::scene::Session& scene,
                                          cosmic::content::LibraryPtr library, CosmicStamp stamp,
                                          const CosmicViewDrag& gesture,
                                          cosmic::content::CharacterPtr character={},
                                          const CosmicViewMotion* animation=nullptr, uint64_t gameOrigin=0,
                                          bool timeline=false,std::span<const CosmicViewDrag> roots={});
    void build(const CosmicViewSource& input, cosmic::OffscreenTarget output);
    const cosmic::scene::EnvironmentSettings& lightingSettings() const { return environment; }
    void previewLighting(CosmicStamp expected, const cosmic::scene::EnvironmentSettings& settings);
    void previewParticles(CosmicStamp expected,uint64_t id,const cosmic::scene::ParticleState& settings);
    CosmicViewFrameV2 draw(const CosmicViewRequestV2& request, std::span<uint32_t> pixels,
                         std::span<const uint32_t>* mapped = nullptr);
    bool retainDisplay() { return renderer && renderer->retainMappedDisplay(); }
    CosmicViewStats statistics() const;
    CosmicViewProfile profile() const;
    CosmicViewReadings readings() const;
    void saveReference(const char* filename, uint32_t samples) const;
    void timings(bool enabled);
    bool quality(uint32_t preset);
    CosmicCanvasStats canvasStats() const;
    uint64_t pickDisplay(float u, float v);
    CosmicViewPoint point(bool nearest);
    void exclude(std::span<const uint64_t> ids);
    uint32_t box(glm::vec4 rectangle, std::span<uint64_t> output);
    cosmic::managed::GameOverlay overlay;

    void observe(const std::shared_ptr<cosmic::trace::Recorder>& recorder, CosmicStamp scene) noexcept {
        if (telemetry != recorder) observationIds.frame = 0;
        telemetry = recorder;
        observationIds.world = scene.generation;
        observationIds.tick = scene.tick;
    }
    cosmic::trace::Context observation(bool drawing) noexcept {
        if (drawing) ++observationIds.frame;
        return {telemetry.get(),observationIds};
    }

private:
    std::shared_ptr<cosmic::trace::Recorder> telemetry;
    cosmic::trace::Ids observationIds{};
    cosmic::RendererOptions options;
    double gpuMs = -1;
    uint32_t lightingMode{};
    bool timestamps{};
    CosmicGpuTimes gpuTimes{};
    std::optional<CosmicViewReadings> displayed;
    bool sampled{};
    cosmic::ui::Transfer canvasTransfer;
    cosmic::OffscreenTarget size{};
    std::shared_ptr<const cosmic::scene::AssetCatalog> catalog;
    cosmic::content::PublishedModel model;
    std::unique_ptr<cosmic::content::SceneAssets> resident;
    uint64_t residentPlay{};
    std::vector<glm::vec3> galleryPositions;
    std::vector<uint32_t> galleryIndices;
    cosmic::content::CharacterPtr displayedCharacter;
    cosmic::scene::MotionPlan movement;
    uint64_t motionGeneration{},motionComponents{},castHierarchy{};
    std::unique_ptr<cosmic::content::CharacterScene> cast;
    std::vector<cosmic::content::CharacterFrame> frames;
    std::vector<cosmic::animation::Local> frozen;
    std::vector<float> frozenWeights;
    std::vector<cosmic::content::FrozenMorphPose> frozenPoses;
    std::vector<cosmic::animation::LocalEdit> edits;
    std::unique_ptr<cosmic::WorkBatch> workers;
    cosmic::RenderScene& targetScene() { return cast ? cast->target() : *model.target; }
    const cosmic::scene::Publication& bindings() const { return cast ? cast->bindings() : *model.publication; }
    std::unique_ptr<cosmic::Renderer> renderer;
    cosmic::scene::CameraRig cameras;
    std::optional<cosmic::CameraPose> camera;
    cosmic::scene::EnvironmentSettings environment;
    cosmic::content::SceneAssets::Limits residentLimits;
    cosmic::content::GraphicsAssets graphicsAssets;
    std::optional<cosmic::scene::EnvironmentSettings> displayedLighting;
    std::vector<cosmic::PointLight> displayedLights;
    std::optional<cosmic::ParticleSource> emitterPreview;
    std::vector<size_t> hiddenParticles;
    std::vector<cosmic::ParticleSource> filteredParticles;
    bool previewedLamps{};
    uint32_t displayedGroup{};
    std::optional<cosmic::PickHit> picked;
    std::optional<cosmic::CameraFrame> latest;
    struct ExcludedMesh { cosmic::InstanceHandle handle; bool restore{}; };
    std::vector<ExcludedMesh> hidden;
    struct LightSlot { uint32_t slot; uint64_t object; };
    std::vector<LightSlot> lightIds;
    std::vector<uint32_t> hiddenLights;
    std::vector<cosmic::PointLight> activeLights;
    uint64_t lightScene{}, requiredLights{}, lightCapacity=cosmic::LightBudget::capacity;
    bool excessLights() const { return requiredLights>lightCapacity; }
    CosmicStamp stamp{};
    double seconds{};
    cosmic::studio::DragPreview preview;
    uint64_t previewObject{};
    std::vector<cosmic::scene::ObjectId> previewObjects;
    std::vector<glm::mat4> previewLocals;
    uint64_t token{}, cameraRevision{}, cameraGeneration{}, cameraId{}, lastDrawTick{};
    bool cut = true, restartLighting = true, available{};
};

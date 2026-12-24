#pragma once

#include "Viewport.h"
#include "DragPreview.hpp"
#include <Content/ModelUpload.hpp>
#include <Content/CharacterScene.hpp>
#include <Interop/GameOverlay.hpp>
#include <Core/Telemetry.hpp>

void cosmicStudioMaterialCheck(std::span<const uint32_t> code,uint32_t side,std::span<const float> inputs,
                               std::span<float> output,bool validate);

struct CosmicViewSource {
    std::shared_ptr<const cosmic::scene::AssetCatalog> catalog;
    cosmic::content::LibraryPtr library;
    cosmic::content::CharacterPtr character;
    std::unique_ptr<cosmic::animation::Pose> skeleton;
    uint32_t slots{};
    cosmic::content::CharacterBudget budget{};
    uint64_t gpuBytes{};
    void thumbnail(uint64_t mesh, uint64_t material, uint32_t side, float yaw, float pitch,
                   std::span<uint32_t> bgra, std::span<const uint8_t> base={},
                   std::span<const uint8_t> surface={},uint32_t textureSide=0,float cutoff=0,
                   cosmic::content::SurfaceProfile profile={}) const;
};

struct CosmicViewport final {
    CosmicViewport(uint32_t flags, const std::filesystem::path& cache, const std::filesystem::path& application);

    std::unique_ptr<CosmicViewSource> sync(const cosmic::scene::Session& scene,
                                          cosmic::content::LibraryPtr library, CosmicStamp stamp,
                                          const CosmicViewDrag& gesture,
                                          cosmic::content::CharacterPtr character={},
                                          const CosmicViewMotion* animation=nullptr, uint64_t gameOrigin=0,
                                          bool timeline=false);
    void build(const CosmicViewSource& input, cosmic::OffscreenTarget output);
    void previewLighting(CosmicStamp expected, const cosmic::scene::EnvironmentSettings& settings);
    CosmicViewFrame draw(const CosmicViewRequest& request, std::span<uint32_t> pixels,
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
    std::unique_ptr<cosmic::content::CharacterScene> cast;
    std::vector<cosmic::content::CharacterFrame> frames;
    std::unique_ptr<cosmic::WorkBatch> workers;
    cosmic::RenderScene& targetScene() { return cast ? cast->target() : *model.target; }
    const cosmic::scene::Publication& bindings() const { return cast ? cast->bindings() : *model.publication; }
    std::unique_ptr<cosmic::Renderer> renderer;
    std::optional<cosmic::CameraPose> camera;
    cosmic::scene::EnvironmentSettings environment;
    std::optional<cosmic::scene::EnvironmentSettings> displayedLighting;
    std::vector<cosmic::PointLight> displayedLights;
    bool previewedLamps{};
    uint32_t displayedGroup{};
    std::optional<cosmic::PickHit> picked;
    std::optional<cosmic::CameraFrame> latest;
    std::vector<cosmic::InstanceHandle> hidden;
    std::array<uint64_t,64> lightIds{};
    std::array<bool,64> hiddenLights{};
    CosmicStamp stamp{};
    double seconds{};
    cosmic::studio::DragPreview preview;
    uint64_t previewObject{};
    glm::mat4 previewLocal{1};
    uint64_t token{}, cameraRevision{}, cameraGeneration{}, cameraId{}, lastDrawTick{};
    bool cut = true, restartLighting = true, available{};
};

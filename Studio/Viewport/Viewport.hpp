#pragma once

#include "Viewport.h"
#include "DragPreview.hpp"
#include <Content/ModelUpload.hpp>
#include <Content/CharacterScene.hpp>
#include <Interop/GameOverlay.hpp>
#include <Core/Telemetry.hpp>

struct CosmicViewSource {
    std::shared_ptr<const cosmic::scene::AssetCatalog> catalog;
    cosmic::content::LibraryPtr library;
    cosmic::content::CharacterPtr character;
    uint32_t slots{};
    cosmic::content::CharacterBudget budget{};
    uint64_t gpuBytes{};
};

struct CosmicViewport final {
    CosmicViewport(uint32_t flags, const std::filesystem::path& cache, const std::filesystem::path& application);

    std::unique_ptr<CosmicViewSource> sync(const cosmic::scene::Session& scene,
                                          cosmic::content::LibraryPtr library, CosmicStamp stamp,
                                          const CosmicViewDrag& gesture,
                                          cosmic::content::CharacterPtr character={},
                                          const CosmicViewMotion* animation=nullptr);
    void build(const CosmicViewSource& input, cosmic::OffscreenTarget output);
    CosmicViewFrame draw(const CosmicViewRequest& request, std::span<uint32_t> pixels);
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
    CosmicStamp stamp{};
    cosmic::studio::DragPreview preview;
    uint64_t previewObject{};
    glm::mat4 previewLocal{1};
    uint64_t token{}, cameraRevision{}, cameraGeneration{}, cameraId{};
    bool cut = true, restartLighting = true, available{};
};

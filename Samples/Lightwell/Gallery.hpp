#pragma once

#include "Board.hpp"

#include <Content/ProceduralGallery.hpp>
#include <Renderer/Emitters.hpp>

namespace lightwell {

using cosmic::gallery::Style;
using cosmic::gallery::createModel;

class Gallery {
public:
    explicit Gallery(const cosmic::standard::Model& model, const Level& level);
    void update(const Level& level, const Board& board, std::optional<ObjectId> selection = {});
    cosmic::View camera(const Level& level, size_t index, float seconds, bool cut) const;
    cosmic::RenderScene& scene() { return *world; }
    cosmic::InstanceHandle player() const { return marble; }
    cosmic::InstanceHandle beacon() const { return marker; }
    std::optional<ObjectId> pickedObject(const cosmic::PickResult& result) const;
    std::optional<glm::vec2> pickedPosition(const cosmic::PickResult& result) const;

private:
    std::unique_ptr<cosmic::RenderScene> world;
    cosmic::InstanceHandle marble{}, marker{}, inlay{};
    std::vector<cosmic::InstanceInput> display;
    cosmic::EmitterGeometry emitter;
    cosmic::MeshLights lights;

    cosmic::InstanceHandle place(uint32_t mesh, uint32_t material, glm::vec3 center, glm::vec3 size);
};

} // namespace lightwell

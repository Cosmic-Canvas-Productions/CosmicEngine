#include "Gallery.hpp"
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace lightwell {
using glm::vec2;
using glm::vec3;
using glm::mat4;
using cosmic::gallery::Mesh;
using cosmic::gallery::Finish;
using enum Mesh;
using enum Finish;
static_assert(halfBoard.x == cosmic::gallery::inlayHalfExtent.x &&
              halfBoard.y == cosmic::gallery::inlayHalfExtent.y);

cosmic::InstanceHandle Gallery::place(uint32_t mesh, uint32_t material, vec3 center, vec3 size) {
    return world->add(mesh,glm::scale(glm::translate(mat4(1),center),size),std::array{material});
}

Gallery::Gallery(const cosmic::standard::Model& model, const Level& level) : world(model.createScene()) {
    // Colonnade and overhead slats cast actual geometric shadows. A single
    // immutable mesh supplies all of the independently editable columns.
    const auto source = model.mesh(Globe).firstPrimitive;
    const auto geometry = model.geometry();
    emitter.add(source,model.primitive(source).range,geometry.vertices,geometry.indices);
    place(Floor,Travertine,{0,-.15f,0},{16,.3f,16});
    place(Floor,Travertine,{0,2.7f,-5.7f},{16,5.4f,.35f});
    for (float x : {-5.6f,-3.8f,-2.f,0.f,2.f,3.8f,5.6f}) {
        place(Column,Travertine,{x,2.6f,-4.75f},{.48f,5.2f,.48f});
        for (auto y : {.25f,4.84f}) {
            place(Button,Basalt,{x,y,-4.75f},{.64f,.5f,.64f});
            place(Button,Gilt,{x,y+.19f,-4.75f},{.66f,.035f,.66f});
        }
    }
    for (float x : {-4.7f,4.7f}) {
        const float side = glm::sign(x);
        place(Floor,Travertine,{side*6.86f,1.36f,0},{.4f,2.88f,14.f});
        place(Block,Basalt,{side*6.64f,.18f,0},{.12f,.36f,14.f});
        place(Block,Gilt,{side*6.54f,.39f,0},{.2f,.055f,14.f});
        for (int i = -10; i <= 10; ++i)
            place(Block,Teak,{side*6.59f,1.45f,.69f*i},{.115f,2.05f,.043f});
        for (float z : {-2.7f,-.2f,2.3f,4.8f}) {
            place(Column,Travertine,{x,2.5f,z},{.51f,5.f,.51f});
            place(Button,Basalt,{x,.19f,z},{.71f,.38f,.71f});
        }
        place(Block,Teak,{x,5.04f,0},{.52f,.45f,10});
    }
    for (float z : {-4.6f,-3.55f,-2.5f,1.3f,2.35f,3.4f,4.45f})
        place(Block,Teak,{0,5.24f,z},{10,.35f,.29f});

    for (float x : {-2.15f,2.15f}) for (float z : {-1.34f,1.34f}) {
        place(Column,Teak,{x,.34f,z},{.32f,.68f,.32f});
        place(Button,Gilt,{x,.06f,z},{.36f,.12f,.36f});
    }
    place(Block,Teak,{0,.65f,0},{5.62f,.34f,3.64f});
    place(Block,Gilt,{0,.77f,0},{5.65f,.033f,3.67f});
    inlay = place(Block,Inlay,{0,surfaceY-.05f,0},{2*halfBoard.x,.10f,2*halfBoard.y});
    for (float sign : {-1.f,1.f}) {
        place(Block,Teak,{0,.88f,sign*1.737f},{5.62f,.182f,.155f});
        place(Block,Teak,{sign*2.726f,.88f,0},{.155f,.182f,3.32f});
        place(Block,Gilt,{0,.972f,sign*1.733f},{5.47f,.011f,.023f});
        place(Block,Gilt,{sign*2.733f,.972f,0},{.023f,.011f,3.41f});
        for (float z : {-1.73f,1.73f})
            place(Button,Gilt,{sign*2.73f,.976f,z},{.104f,.018f,.104f});
    }
    // The architecture is static. A board object owns every piece
    // of its ornament, including the base that can receive a mouse hit.
    display.reserve(4*level.targets.size()+4*level.posts.size()+3);
    update(level,Board(level));
}

void Gallery::update(const Level& level, const Board& board, std::optional<ObjectId> selection) {
    if (board.reached > level.targets.size()) throw std::invalid_argument("Invalid board progress");
    static constexpr std::array<uint32_t,Count+1> binding{Travertine,Teak,Gilt,Turquoise,Lapis,Porcelain,
                                                          Patina,Inlay,Basalt,Count};
    display.clear();
    auto add = [&](ObjectId id, uint64_t part, Mesh mesh, Finish finish, vec3 at, vec3 size) {
        display.push_back({{id,part},mesh,glm::scale(glm::translate(mat4(1),at),size),
                           std::span(binding).subspan(finish,1)});
    };
    const vec3 p{board.center.x,surfaceY+marbleRadius,board.center.y};
    auto model = glm::translate(mat4(1),p)*glm::mat4_cast(board.rotation);
    display.push_back({{playerId,0},Globe,glm::scale(model,vec3(2*marbleRadius)),std::span(binding).subspan(Lapis,1)});
    if (selection == playerId)
        add(playerId,1,Ring,Turquoise,{board.center.x,surfaceY+.015f,board.center.y},{.5f,.5f,.5f});
    std::optional<ObjectId> active;
    for (size_t i = 0; i < level.targets.size(); ++i) {
        const auto [t,id] = level.targets[i];
        const auto center = vec3(t.x,surfaceY,t.y);
        auto finish = i == board.reached ? Gilt : i < board.reached ? Turquoise : Patina;
        add(id,0,Ring,selection == id ? Porcelain : finish,center+vec3(0,.012f,0),{.54f,.39f,.54f});
        if (i == board.reached) {
            active = id;
            add(id,1,Globe,Count,center+vec3(0,.365f,0),vec3(.143f));
        }
        add(id,2,Button,Basalt,center,{.69f,.009f,.69f});
        add(id,3,Ring,selection == id ? Turquoise : Gilt,center+vec3(0,.01f,0),{.74f,.34f,.74f});
    }
    for (const auto& post : level.posts) {
        const float d = 2*post.radius;
        const auto center = vec3(post.center.x,surfaceY,post.center.y);
        add(post.id,0,Column,Porcelain,center+vec3(0,.155f,0),{d,.31f,d});
        add(post.id,1,Button,Gilt,center+vec3(0,.03f,0),{d*1.06f,.06f,d*1.06f});
        add(post.id,2,Button,Gilt,center+vec3(0,.305f,0),{d*1.03f,.05f,d*1.03f});
        add(post.id,3,Button,selection == post.id ? Turquoise : Patina,center+vec3(0,.33f,0),{d*.80f,.02f,d*.80f});
    }
    world->extract(display);
    marble = world->find({playerId,0}).value();
    marker = active ? world->find({*active,1}).value() : cosmic::InstanceHandle{};
    if (lights.revision != world->emissionRevision())
        lights = emitter.build(*world,vec3(92,1730,1160),2.1f);
}

std::optional<ObjectId> Gallery::pickedObject(const cosmic::PickResult& result) const {
    if (auto key = world->pickedKey(result)) return key->object;
    return {};
}

std::optional<glm::vec2> Gallery::pickedPosition(const cosmic::PickResult& result) const {
    if (result.scene != world->id() || !result.hit || result.hit->instance != inlay) return {};
    return glm::vec2(result.hit->world.x,result.hit->world.z);
}

cosmic::View Gallery::camera(const Level& level, size_t index, float seconds, bool cut) const {
    const auto& camera = level.cameras.at(index);
    cosmic::View view{};
    view.setCamera(camera);
    view.time = seconds;
    view.cut = cut;
    view.lighting.daylight.direction = {-.46f,1.f,-.29f};
    view.lighting.daylight.color = {1.065f,.998f,.825f};
    view.lighting.daylight.skyTint = {.78f,.98f,1.41f};
    view.lighting.sunLux = 65000;
    view.lighting.skyLux = 13500;
    view.lighting.ev100 = 13.35f;
    lights.bind(view.lighting);
    view.lens.bloom = .038f;
    view.lens.vignette = .37f;
    return view;
}
} // namespace lightwell

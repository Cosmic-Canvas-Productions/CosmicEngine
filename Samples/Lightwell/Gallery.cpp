#include "Gallery.hpp"
#include <Core/WorkBatch.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace lightwell {
namespace {
using glm::vec2;
using glm::vec3;
using glm::mat4;
constexpr float tau = glm::two_pi<float>();
enum Mesh : uint32_t { Block, Globe, Column, Ring, Button, Floor };
enum Finish : uint32_t { Travertine, Teak, Gilt, Turquoise, Lapis, Porcelain, Patina, Inlay, Basalt, Count };

struct Shape {
    std::vector<cosmic::Vertex> vertices;
    std::vector<uint32_t> indices;

    void cell(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
        auto triangle = [&](uint32_t i, uint32_t j, uint32_t k) {
            vec3 p = vertices[i].position;
            vec3 area = glm::cross(vertices[j].position-p,vertices[k].position-p);
            if (glm::dot(area,area) > 1e-16f) indices.insert(indices.end(),{i,j,k});
        };
        triangle(a,b,c);
        triangle(a,c,d);
    }
};

// A rounded unit box. Each face has its own UV island. Rounded corners
// retain continuous normals across the six patches under nonuniform scale.
Shape block(float repeat) {
    Shape result;
    constexpr float shoulder = .464f;
    constexpr std::array offsets{-.5f,-.476f,-shoulder,shoulder,.476f,.5f};
    constexpr uint32_t n = uint32_t(offsets.size());
    for (int axis = 0; axis < 3; ++axis) for (float sign : {-1.f,1.f}) {
        const auto first = uint32_t(result.vertices.size());
        for (auto y : offsets) for (auto x : offsets) {
            vec3 p;
            p[axis] = sign*.5f;
            p[(axis+1)%3] = x*sign;
            p[(axis+2)%3] = y;
            const auto corner = glm::clamp(p,-shoulder,shoulder);
            const auto normal = glm::normalize(p-corner);
            vec2 uv = axis == 1 ? vec2(p.x,p.z) : vec2(x,y);
            result.vertices.push_back({corner+normal*(.5f-shoulder),normal,(uv+.5f)*repeat});
        }
        for (uint32_t j = 0; j+1 < n; ++j) for (uint32_t i = 0; i+1 < n; ++i) {
            const auto a = first+j*n+i;
            result.cell(a,a+1,a+n+1,a+n);
        }
    }
    return result;
}

struct Section { float r, y, nr, ny; };
Shape lathe(const std::vector<Section>& profile, uint32_t steps) {
    Shape result;
    for (uint32_t j = 0; j < profile.size(); ++j) {
        auto s = profile[j];
        const float v = float(j)/float(profile.size()-1);
        for (uint32_t i = 0; i <= steps; ++i) {
            float u = float(i)/steps;
            float a = i == steps ? 0 : u*tau;
            vec3 unit{std::sin(a),0,std::cos(a)};
            vec3 p = unit*s.r + vec3(0,s.y,0);
            vec3 normal = unit*s.nr + vec3(0,s.ny,0);
            result.vertices.push_back({p,glm::normalize(normal),vec2(u,1-v)});
            if (i && j) {
                uint32_t last = uint32_t(result.vertices.size()-1);
                result.cell(last-steps-2,last-steps-1,last,last-1);
            }
        }
    }
    return result;
}

Shape globe() {
    std::vector<Section> sections;
    for (int j = 0; j <= 32; ++j) {
        float a = tau*(j/64.f-.25f);
        float r = j == 0 || j == 32 ? 0 : std::cos(a);
        float y = std::sin(a);
        sections.push_back({.5f*r,.5f*y,r,y});
    }
    return lathe(sections,64);
}

Shape ring() {
    std::vector<Section> sections;
    for (int j = 0; j <= 14; ++j) {
        float a = tau*float(j%14)/14;
        float r = std::cos(a), y = std::sin(a);
        sections.push_back({.46f+.04f*r,.04f*y,r,y});
    }
    return lathe(sections,64);
}

// A fluted profile changes positions, normals, topology and all the
// subsequent mesh offsets. The two libraries cannot share a draw table.
Shape flutedColumn() {
    constexpr uint32_t steps = 160;
    auto shape = lathe({{0,-.5f,0,-1},{.45f,-.5f,0,-1},{.485f,-.48f,.65f,-.75f},
                        {.5f,-.44f,1,0},{.5f,.44f,1,0},{.485f,.48f,.65f,.75f},
                        {.45f,.5f,0,1},{0,.5f,0,1}},steps);
    for (auto& vertex : shape.vertices) {
        const float angle = tau*glm::fract(vertex.uv.x);
        const float phase = angle*20;
        const float radius = .963f+.037f*std::cos(phase);
        vertex.position.x *= radius;
        vertex.position.z *= radius;
        const auto horizontal = glm::length(vec2(vertex.normal.x,vertex.normal.z));
        const vec3 tangent{std::cos(angle),0,-std::sin(angle)};
        vertex.normal = glm::normalize(vertex.normal+horizontal*tangent*(.74f*std::sin(phase)/radius));
    }
    return shape;
}

Shape cylinder(float shoulder) {
    return lathe({{0,-.5f,0,-1},{.45f,-.5f,0,-1},{.485f,-.5f+.25f*shoulder,.75f,-.7f},
                  {.5f,-.5f+shoulder,1,0},{.5f,.5f-shoulder,1,0},
                  {.485f,.5f-.25f*shoulder,.75f,.7f},{.45f,.5f,0,1},{0,.5f,0,1}},48);
}

// Periodic value noise keeps stone and grain continuous across UV seams.
float noise(vec2 uv, int xCount, int yCount) {
    auto random = [=](int x,int y) {
        uint32_t h = uint32_t((x%xCount+xCount)%xCount)*0x9e3779b9u ^
                     uint32_t((y%yCount+yCount)%yCount)*0x68bc21ebu;
        h = (h ^ (h >> 16))*0x7feb352du;
        h = (h ^ (h >> 15))*0x846ca68bu;
        return float(h >> 8)/16777216.f;
    };
    vec2 p = uv * vec2(xCount,yCount);
    glm::ivec2 cell = glm::ivec2(glm::floor(p));
    auto u = glm::smoothstep(vec2(0),vec2(1),glm::fract(p));
    int x = cell.x, y = cell.y;
    return glm::mix(glm::mix(random(x,y),random(x+1,y),u.x),
                    glm::mix(random(x,y+1),random(x+1,y+1),u.x),u.y);
}

constexpr uint32_t mapSize = 768;

struct Paint {
    vec3 srgb;
    float rough, metal;
    float height;
};

// The engraved rim and compass rose have strokes narrower than a
// texture pixel. Integrate their area before building the mip chain.
float linework(vec2 p) {
    constexpr float pixel = 2*halfBoard.x/mapSize;
    float d = glm::length(p);
    float a = std::atan2(p.y,p.x)/tau;
    float compass = std::abs(glm::fract(a*64+.5f)-.5f);
    vec2 edge = glm::abs(p)-halfBoard;
    float frame = std::max(edge.x,edge.y);
    float stroke = std::max({.009f-std::abs(frame+.24f),.006f-std::abs(frame+.29f),
                             .008f-std::abs(d-1.22f),.006f-std::abs(d-1.26f),
                             .009f-std::abs(d-.345f),.006f-std::abs(d-.395f)});
    float tick = std::abs(glm::fract(a*8+.5f)-.5f)<.03f ? .128f : .07f;
    stroke = std::max(stroke,std::min({d-1.22f+tick,1.22f-d,(.066f-compass)*.12f}));
    for (float turn : {0.f,.0625f}) {
        float angle = (glm::fract((a-turn)*8+.5f)-.5f)*tau/8;
        vec2 v = d*vec2(std::cos(angle),std::abs(std::sin(angle)));
        float length = turn == 0 ? .317f : .214f;
        stroke = std::max(stroke,std::min(.036f*(1-v.x/length)-v.y,.35f*v.x-v.y));
    }
    stroke = std::max(stroke,.008f-std::abs(d-.083f));
    return glm::smoothstep(-.55f*pixel,.55f*pixel,stroke);
}

Paint paint(uint32_t material, vec2 uv, Style style) {
    const bool red = style == Style::Carnelian;
    float rough = noise(uv,73,71)-.5f;
    float fleck = noise(uv,234,244)-.5f;
    float seam = noise(uv + .023f*rough,5,5)-.5f;
    float vein = std::exp(-std::abs(seam)*36);
    float grain = noise(uv + vec2(0,.04f*noise(uv,2,5)),4,89);
    float h = rough*.13f+fleck*.055f;
    const vec3 brass = red ? vec3(.976f,.814f,.565f) : vec3(.928f,.715f,.342f);
    const Paint trim{brass + .05f*rough,.255f+fleck*.09f,1,h*.24f};
    switch (material) {
    case Gilt: return trim;
    case Travertine: {
        float grout = glm::smoothstep(.486f,.496f,std::max(std::abs(uv.x-.5f),std::abs(uv.y-.5f)));
        return {vec3(.86f,.792f,.67f)+.09f*grain+.07f*seam-.04f*vein+rough*.034f-.25f*grout,
                .52f+rough*.1f,0,h-.65f*grout};
    }
    case Teak:
        if (red) return {vec3(.09f,.056f,.062f)+.15f*grain+.07f*rough,.235f+.1f*fleck,.06f,h*.28f};
        return {glm::mix(vec3(.25f,.113f,.048f),vec3(.54f,.277f,.12f),grain) + .08f*rough,
                .385f+fleck*.12f,0,h*.4f+grain*.08f};
    case Lapis:
        if (vein > .73f) return trim;
        return {glm::mix(vec3(.028f,.075f,.33f),vec3(.14f,.45f,.97f),.5f+.81f*seam)+.08f*rough,
                .134f+vein*.12f,.09f,h*.12f};
    case Porcelain: return {vec3(.944f,.906f,.778f)+.038f*rough,.17f,0,h*.15f};
    case Patina: if (red) return {vec3(.58f,.29f,.19f)+.12f*rough+.21f*seam,.36f,.81f,h*.7f};
        return {vec3(.094f,.32f,.268f)+seam*.16f+rough*.1f,.49f,.65f,h};
    case Turquoise: return {vec3(.095f,.824f,.739f)+.12f*rough,.25f,.38f,h*.26f};
    case Inlay: {
        vec2 p = (uv-.5f)*2.f*halfBoard;
        float metal = linework(p);
        if (red) {
            // Petal-shaped engraving over polished banded stone.
            const float a = std::atan2(p.y,p.x);
            const float radius = glm::length(p);
            const float petals = std::abs(radius-(.42f+.66f*std::abs(std::cos(a*6))));
            metal = std::max(metal,1-glm::smoothstep(.004f,.011f,petals));
            const float band = std::sin(radius*17 + seam*8 + rough*.64f);
            const float line = std::pow(1-std::abs(band),8.f);
            const vec3 base = glm::mix(vec3(.274f,.043f,.064f),vec3(.664f,.184f,.115f),
                                       .34f+.12f*band+.27f*seam+.04f*rough) + .12f*line;
            return {glm::mix(base,trim.srgb,metal),.26f+.08f*rough,metal,.1f*h+.05f*metal};
        }
        float parquet = glm::smoothstep(.482f,.5f,std::abs(glm::fract(p.x*1.7f+.5f)-.5f));
        vec3 base = vec3(.104f,.246f,.264f) + grain*.045f + seam*.075f + .065f*rough + .05f*vein - .068f*parquet;
        return {glm::mix(base,trim.srgb,metal),glm::mix(.36f+.11f*rough,trim.rough,metal),metal,
                glm::mix(h*.29f-.19f*parquet,trim.height+.07f,metal)};
    }
    default:
        return {vec3(.176f,.17f,.192f)+rough*.05f+vein*.07f,.45f+rough*.14f,.08f,h};
    }
}

struct Layer {
    std::vector<uint8_t> rgb, maps;
    static constexpr uint32_t side = mapSize;

    cosmic::standard::TextureLayer bake(uint32_t material, Style style) {
        constexpr uint32_t size = side*side;
        std::vector<float> height(size);
        rgb.resize(4*size);
        maps.resize(4*size);
        auto byte = [](float x) { return uint8_t(255*std::clamp(x,0.f,1.f)+.5f); };
        for (uint32_t i = 0; i < size; ++i) {
            Paint value = paint(material,(vec2(i%side,i/side)+.5f)/float(side),style);
            for (int c = 0; c < 3; ++c) rgb[i*4+c] = byte(value.srgb[c]);
            rgb[i*4+3] = 255;
            maps[i*4+2] = byte(value.rough);
            maps[i*4+3] = byte(value.metal);
            height[i] = value.height;
        }
        for (uint32_t i = 0; i < size; ++i) {
            const auto row = i - i%side;
            maps[i*4] = byte(.5f+.25f*(height[row+(i+side-1)%side]-height[row+(i+1)%side]));
            maps[i*4+1] = byte(.5f+.25f*(height[(i+side)%size]-height[(i+size-side)%size]));
        }
        return {{side,rgb},{side,maps}};
    }
};
} // namespace

cosmic::standard::Model createModel(Style style) {
    auto column = style == Style::Carnelian ? flutedColumn() : cylinder(.035f);
    const std::array shapes{block(1),globe(),std::move(column),ring(),cylinder(.2f),block(8)};
    std::vector<cosmic::standard::MeshSource> sources;
    for (const auto& shape : shapes) sources.push_back({shape.vertices,shape.indices});
    std::array<Layer,Count> pixels;
    std::array<cosmic::standard::TextureLayer,Count> layers;
    std::array<cosmic::SceneMaterial,Count+1> table;
    cosmic::WorkBatch work(6);
    work.run(Count,[&](size_t i) {
        layers[i] = pixels[i].bake(uint32_t(i),style);
        table[i] = cosmic::standard::opaque(uint32_t(i));
    });
    table[Count] = cosmic::standard::meshEmitter(Turquoise);
    return {sources,layers,table,32};
}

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

#include "StudioLayout.hpp"
#include "Gallery.hpp"
#include <Content/GalleryBindings.hpp>
#include <Scene/InstanceCapture.hpp>
#include <Platform/PublishFile.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <map>
#include <random>
#include <stdexcept>

namespace lightwell {
namespace {
namespace fs=std::filesystem;
namespace sc=cosmic::scene;
using glm::vec3;
using glm::mat4;

// The saved V2 board keeps target order, game IDs and the high-water
// mark. Assign anchor IDs deterministically before adding render parts.
// Renaming a group or reordering scene rows does not change its role.
struct Layout {
    sc::Document document;
    std::map<ObjectId,sc::ObjectId> anchors;
    std::vector<sc::ObjectId> cameras;
    sc::ObjectId gallery{};

    explicit Layout(const Level& level) {
        auto group=[&](std::string name,mat4 pose) {
            auto& item=document.objects.emplace_back();
            item.transform={++document.lastId,0,pose};
            item.name=std::move(name);
            return item.transform.id;
        };
        auto place=[&](ObjectId id,std::string name,glm::vec2 p,float scale=1.f) {
            const auto pose=glm::translate(mat4(1),{p.x,surfaceY,p.y});
            anchors.emplace(id,group(std::move(name),glm::scale(pose,{scale,1.f,scale})));
        };
        gallery=group("Architecture",mat4(1));
        place(playerId,"Start",level.start);
        unsigned rank{};
        for (const auto& target:level.targets)
            place(target.id,"Target "+std::to_string(++rank),target.center);
        for (const auto& post:level.posts)
            place(post.id,"Post "+std::to_string(post.id),post.center,post.radius);
        for (const auto& camera:level.cameras) {
            auto pose=glm::inverse(glm::lookAt(camera.eye,camera.target,camera.up));
            pose[3]=glm::vec4(camera.eye,1);
            cameras.push_back(group("Camera "+std::to_string(cameras.size()+1),pose));
            document.objects.back().camera=sc::Camera{camera.verticalFovRadians,camera.projection};
        }
    }

    sc::Document snapshot(Gallery& visual,const Level& level,const sc::AssetBindings& assets) {
        const auto view=visual.camera(level,0,0,false);
        auto& env=document.environment.emplace();
        env.sunDirection=view.lighting.daylight.direction;
        env.sunColor=view.lighting.daylight.color;
        env.skyTint=view.lighting.daylight.skyTint;
        env.sunLux=view.lighting.sunLux;
        env.skyLux=view.lighting.skyLux;
        env.ev100=view.lighting.ev100;
        env.bloom=view.lens.bloom;
        env.vignette=view.lens.vignette;
        return sc::captureInstances(visual.scene(),assets,document,[&](auto,std::optional<cosmic::InstanceKey> key,
                                                                     const cosmic::InstanceData& data) {
            const auto& source=cosmic::gallery::meshSources.at(data.identity.z);
            return sc::InstancePlacement{key ? anchors.at(key->object) : gallery,
                std::string(source.substr(source.find_last_of('/')+1))+" "+std::to_string(data.identity.x+1)};
        });
    }

    void apply(Level& level,const sc::Document& edited) const {
        const auto graph=edited.compile();
        auto find=[&](sc::ObjectId id) {
            auto entity=graph->find(id);
            if (!entity) throw std::invalid_argument("Missing layout anchor #"+std::to_string(id));
            return entity;
        };
        auto move=[&](ObjectId id,glm::vec2& position,float* radius=nullptr) {
            const auto entity=find(anchors.at(id));
            const auto& group=edited.objects.at(entity.slot);
            const auto& world=graph->world(entity);
            const float size=radius ? world[0][0] : 1.f;
            const auto expected=glm::scale(glm::translate(mat4(1),{world[3].x,surfaceY,world[3].z}),
                                           {size,1.f,size});
            if (group.mesh || group.camera || group.light)
                throw std::invalid_argument("Expected a board group at #"+std::to_string(group.transform.id));
            for (int i=0;i<4;i++) {
                if (glm::any(glm::greaterThan(glm::abs(world[i]-expected[i]),glm::vec4(1e-5f))))
                    throw std::invalid_argument("Move board groups only on X and Z. Posts allow matching X and Z scales.");
            }
            position={world[3].x,world[3].z};
            if (radius) *radius=size;
        };
        move(playerId,level.start);
        for (auto& target:level.targets) move(target.id,target.center);
        for (auto& post:level.posts) move(post.id,post.center,&post.radius);
        auto original=document.compile();
        for (size_t i=0;i<cameras.size();++i) {
            const auto id=cameras[i];
            const auto entity=find(id);
            const auto& camera=edited.objects.at(entity.slot).camera;
            if (!camera || *camera!=sc::Camera{camera->verticalFovRadians})
                throw std::invalid_argument("A board camera supports perspective pose and vertical field of view only");
            auto& target=level.cameras.at(i);
            target.verticalFovRadians=camera->verticalFovRadians;
            const auto& world=graph->world(entity);
            if (world==original->world(original->find(id))) continue;
            const glm::mat3 basis(world);
            const auto metric=glm::transpose(basis)*basis;
            for (int j=0;j<3;j++)
                if (glm::any(glm::greaterThan(glm::abs(metric[j]-glm::mat3(1)[j]),vec3(1e-4f))) ||
                    glm::determinant(basis)<0)
                    throw std::invalid_argument("Board cameras require a rigid, right-handed transform");
            const auto viewDistance=glm::distance(target.eye,target.target);
            sc::positionCamera(target,world);
            target.target=target.eye+(target.target-target.eye)*viewDistance;
        }
        level.validate();
    }
};

sc::AssetCatalog catalog(const cosmic::standard::Model& model) {
    std::vector<sc::Asset> entries;
    std::vector<sc::MeshBounds> bounds;
    sc::AssetId id{};
    auto label=[](std::string_view key) {return std::string(key.substr(key.find_last_of('/')+1));};
    for (const auto& mesh:cosmic::gallery::meshSlots(model)) {
        entries.push_back({sc::AssetKind::Mesh,++id,label(mesh.source),std::string(mesh.source),mesh.slots});
        bounds.push_back({id,mesh.bounds.value()});
    }
    for (const auto& key:cosmic::gallery::materialSources)
        entries.push_back({sc::AssetKind::Material,++id,label(key),std::string(key)});
    return sc::AssetCatalog::fromEntries(std::move(entries),std::move(bounds));
}

sc::Document snapshot(const Level& level,const cosmic::standard::Model& model,const sc::AssetCatalog& assets) {
    Gallery visual(model,level);
    auto bindings=assets.bind(cosmic::gallery::meshSlots(model),cosmic::gallery::materialSources);
    auto result=Layout(level).snapshot(visual,level,bindings);
    for (const auto& object:result.objects) if (object.mesh) assets.validate(*object.mesh);
    return result;
}
} // namespace

void exportLayout(const fs::path& source,const fs::path& destination) {
    const auto target=fs::absolute(destination);
    if (target.filename().empty() || fs::exists(target)) throw std::invalid_argument("Choose a new layout directory");
    const auto level=Level::load(source);
    auto model=createModel();
    auto assets=catalog(model);
    auto scene=snapshot(level,model,assets);
    const auto temporary=target.parent_path()/(".board-"+std::to_string(std::random_device{}()));
    if (!fs::create_directory(temporary)) throw std::runtime_error("Cannot stage layout export");
    try {
        level.saveNew(temporary/"Original.level");
        scene.saveNew(temporary/"Board.scene.json");
        assets.saveNew(temporary/"Board.assets.json");
        cosmic::platform::publishNewDirectory(temporary,target);
    } catch (...) {
        std::error_code ignored;
        fs::remove_all(temporary,ignored);
        throw;
    }
    std::cout<<"Exported "<<scene.objects.size()<<" objects. Open Board.scene.json with Board.assets.json.\n";
}

void applyLayout(const fs::path& folder,const fs::path& edited,const fs::path& destination) {
    auto level=Level::load(folder/"Original.level");
    const auto document=sc::Document::load(edited);
    Layout(level).apply(level,document);
    level.saveNew(destination);
    std::cout<<"Saved the board positions, radii and cameras. Other edits stay in the Studio scene.\n";
}

void checkLayout(const fs::path& file) {
    auto level=Level::load(file);
    auto model=createModel();
    auto assets=catalog(model);
    Layout layout(level);
    auto scene=sc::Document::decode(snapshot(level,model,assets).encode());
    auto copy=level;
    layout.apply(copy,scene);
    auto check=[](bool ok) { if (!ok) throw std::runtime_error("Lightwell layout round trip failed"); };
    check(copy.nextId==level.nextId && copy.targets==level.targets && copy.posts==level.posts && copy.start==level.start);
    for (size_t i=0;i<level.cameras.size();++i) {
        const auto& a=level.cameras[i];
        const auto& b=copy.cameras[i];
        check(a.eye==b.eye && a.target==b.target && a.up==b.up && a.verticalFovRadians==b.verticalFovRadians);
    }

    // Identities survive renaming and document row reordering.
    std::ranges::reverse(scene.objects);
    auto anchors=scene.compile();
    auto& start=scene.objects.at(anchors->find(layout.anchors.at(playerId)).slot);
    auto& target=scene.objects.at(anchors->find(layout.anchors.at(level.targets.front().id)).slot);
    target.name="First checkpoint";
    auto& camera=scene.objects.at(anchors->find(layout.cameras.front()).slot);
    camera.camera->verticalFovRadians=.8f;
    layout.apply(copy,scene);
    check(copy.cameras.front().verticalFovRadians==.8f);
    start.transform.local=target.transform.local;
    try {
        layout.apply(copy,scene);
        throw std::runtime_error("Overlapping board anchors accepted");
    } catch (const std::runtime_error& error) {
        if (std::string_view(error.what())!="Overlapping Lightwell objects") throw;
    }
    std::cout<<"Layout round trip preserved the board, camera roll and ordering, and rejected an overlap.\n";
}
} // namespace lightwell

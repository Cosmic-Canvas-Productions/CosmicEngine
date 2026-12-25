#pragma once

#include <Scene/CameraSelection.hpp>
#include <Scene/Publication.hpp>

namespace cosmic::scene {

// Host-owned snapshot. No pointers to a live session survive capture().
// A level change can replace the geometry while keeping the same renderer.
class CameraRig {
    struct Shot {
        ObjectId id{};
        CameraPose pose{};
        glm::vec4 viewport{0,0,1,1};

        void capture(const Session& source,ObjectId object) {
            id=object;
            const auto entity=source.world().find(object);
            pose=cameraPose(source,entity);
            viewport=source.document().objects[entity.slot].camera->viewport;
        }
    };
    struct Slot { ViewportHandle handle{}; ObjectId id{}; };
    CameraSelection selection;
    Shot main;
    std::vector<Shot> additional;
    std::vector<Slot> slots;
    std::vector<ViewportLayer> layers;
    std::vector<CameraRender> views;
    uint64_t generation{},components{},visibility{};
    bool changed=true;
    ViewportHandle pickTarget{};
    bool picking{};

public:
    // Reserve descriptors only. Per-camera buffers, commands, images and
    // histories appear on demand, even in a level loaded later in the run.
    static void configure(RendererOptions& options) {
        options.viewportCapacity=uint8_t(CameraSelection::maxOverlays);
        options.lazyViewports=true;
    }

    bool capture(const Session& source) {
        const auto next=source.world().generation();
        if (generation!=next || components!=source.componentRevision() || visibility!=source.visibilityRevision()) {
            selection.select(source);
            changed |= next!=generation || main.id!=selection.primary;
            generation=next;
            components=source.componentRevision();
            visibility=source.visibilityRevision();
        }
        if (selection.primary) main.capture(source,selection.primary);
        else main={};
        additional.resize(selection.overlays.size());
        for (size_t i=0;i<additional.size();++i) additional[i].capture(source,selection.overlays[i]);
        return changed;
    }

    ObjectId primary() const { return main.id; }
    const CameraPose& pose() const { return main.pose; }
    bool multi() const { return !additional.empty(); }
    bool submittedPick() const { return picking; }
    ViewportHandle pickedViewport() const { return pickTarget; }

    // Preview a transformed subtree without changing the authored world.
    void preview(ObjectId object,const glm::mat4& world) {
        if (object==main.id) positionCamera(main.pose,world);
        for (auto& shot:additional) if (object==shot.id) positionCamera(shot.pose,world);
    }

    void sample(const Publication& published) {
        auto update=[&](Shot& shot) {
            if (const auto* link=published.mount(shot.id);link && link->camera) {
                shot.pose.verticalFovRadians=link->sample.verticalFovRadians;
                shot.pose.projection=link->sample.projection;
                positionCamera(shot.pose,link->world());
            }
        };
        update(main);
        for (auto& shot:additional) update(shot);
    }

    void apply(View& view) const {
        selection.requirePrimary();
        view.setCamera(main.pose);
        view.viewport=main.viewport;
        view.cut |= changed;
    }

    // One world submission keeps skeletal motion, GI and texture demand
    // shared. The final camera owns the display transform, HUD and capture.
    bool submit(Renderer& renderer,RenderScene& scene,View primaryView,OffscreenTarget output,
                bool reference,float renderScale,const char* captureFile=nullptr,DisplayReadback display={}) {
        if (!output.width || !output.height) throw std::invalid_argument("Invalid game display dimensions");
        const auto request=primaryView.pick;
        primaryView.pick.reset();
        picking=false;
        pickTarget={};
        while (slots.size()>additional.size()) {
            renderer.destroyViewport(slots.back().handle);
            slots.pop_back();
        }
        slots.reserve(additional.size());
        layers.clear();
        views.clear();
        const glm::vec2 pixels(output.width,output.height);
        for (size_t i=0;i<additional.size();++i) {
            const auto& shot=additional[i];
            const auto rect=shot.viewport;
            const auto origin=glm::vec2(rect);
            const glm::vec2 size{rect.z,rect.w};
            const auto extent=glm::round((origin+size)*pixels)-glm::round(origin*pixels);
            if (!(extent.x>0 && extent.y>0)) throw std::invalid_argument("Camera overlay is smaller than one pixel");
            const auto width=uint32_t(extent.x),height=uint32_t(extent.y);
            if (i==slots.size()) slots.push_back({renderer.createViewport(width,height)});
            auto& target=slots[i];
            renderer.resizeViewport(target.handle,width,height);
            renderer.setPathTracing(target.handle,reference);
            renderer.setRenderScale(target.handle,renderScale);
            View view=primaryView;
            view.setCamera(shot.pose);
            view.viewport={0,0,1,1};
            view.layers={};
            view.canvas=nullptr;
            view.cut |= target.id!=shot.id || changed;
            target.id=shot.id;
            views.push_back({target.handle,view});
            layers.push_back({target.handle,origin,size});
        }
        primaryView.layers=layers;
        views.push_back({{},primaryView,captureFile});
        if (request) {
            // Hit-test the foremost view at this display coordinate.
            auto route=[&](size_t index,const ViewportLayer& area) {
                if (auto local=area.coordinates(request->uv)) {
                    auto& target=views[index];
                    target.view.pick=request;
                    target.view.pick->uv=*local;
                    pickTarget=target.target;
                    picking=true;
                }
            };
            for (auto i=layers.size();i && !picking;--i) route(i-1,layers[i-1]);
            if (!picking) {
                const auto rect=primaryView.viewport;
                route(views.size()-1,{{},glm::vec2(rect),{rect.z,rect.w}});
            }
        }
        if (!renderer.renderViews(scene,views,display)) return false;
        changed=false;
        return true;
    }
};

} // namespace cosmic::scene

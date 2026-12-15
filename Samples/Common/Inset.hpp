#pragma once

#include <Renderer/RenderScene.hpp>
#include <Renderer/RendererRestart.hpp>
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string>

namespace sample {

// The small camera shares the simulation tick with the window. Painting
// it as a texture keeps its lens, resolution and temporal history local.
class Inset {
public:
    Inset(bool enabled, size_t preset, float ratio = 16.f/9) : active(enabled), index(preset), aspect(ratio) {}
    bool visible() const { return active; }
    size_t camera() const { return index; }
    cosmic::ViewportHandle handle() const { return layer.source; }

    void rebind(const cosmic::RestoredRenderer& session) {
        layer.source = session.remap(layer.source);
        cut = true;
    }

    void change(cosmic::Renderer& renderer, size_t count, bool cycle) {
        if (cycle) index = (index+1)%count;
        active = cycle || !active;
        if (!active && layer.source) {
            renderer.destroyViewport(layer.source);
            layer.source = {};
        }
        cut = true;
    }

    struct Layout {
        uint32_t width{}, height{};
        glm::vec2 origin{}, size{};
        float border{};
        glm::vec2 window(glm::vec2 uv) const { return origin+size*uv; }
    };

    Layout layout(SDL_Window* window) const {
        int w{}, h{};
        if (!SDL_GetWindowSizeInPixels(window,&w,&h)) throw std::runtime_error(SDL_GetError());
        return layout(w,h);
    }

    Layout layout(int w, int h) const {
        if (w < 8 || h < 8) return {};
        const auto margin = std::max(1.f,std::round(.022f*std::min(w,h)));
        const auto width = std::round(std::min(.296f*w,.34f*h*aspect));
        const auto height = std::max(1.f,std::round(width/aspect));
        return {uint32_t(width),uint32_t(height),{(w-width-margin)/w,margin/h},
                {width/w,height/h},h >= 144 ? std::max(1.f,std::round(h/770.f)) : 0.f};
    }

    bool submit(cosmic::Renderer& renderer, SDL_Window* window, cosmic::RenderScene& world,
                cosmic::View game, const cosmic::CameraPose& camera, const char* capture,
                cosmic::OffscreenTarget output = {}) {
        if (!active) return renderer.render(game,world,capture);
        const auto area = window ? layout(window) : layout(int(output.width),int(output.height));
        if (!area.width || area.width < 2*area.border+1 || area.height < 2*area.border+1)
            return renderer.render(game,world,capture);
        if (!layer.source) layer.source = renderer.createViewport(area.width,area.height);
        else renderer.resizeViewport(layer.source,area.width,area.height);
        layer.origin = area.origin;
        layer.size = area.size;
        layer.border = area.border;
        layer.color = {.75f,.686f,.54f};

        auto side = game;
        side.setCamera(camera);
        side.cut = cut;
        side.pick.reset();
        side.exposure.reset();
        side.shutter.previous.reset();
        side.apertureRadius = 0;
        if (game.pick) {
            if (auto local = layer.coordinates(game.pick->uv)) {
                side.pick = game.pick;
                side.pick->uv = *local;
                game.pick.reset();
            }
        }
        game.layers = {&layer,1};
        const std::array<cosmic::CameraRender,2> requests{{{layer.source,side},{{},game,capture}}};
        if (!renderer.renderViews(world,requests)) return false;
        cut = false;
        return true;
    }

private:
    bool active{}, cut{true};
    size_t index{};
    float aspect{};
    cosmic::ViewportLayer layer{};
};

inline void cycleRenderScale(cosmic::Renderer& renderer, SDL_Window* window, const Inset& inset, bool secondary) {
    const auto info = renderer.info();
    if (!info.temporalAA || (secondary ? !inset.handle() : info.pathTracingActive)) return;
    const auto scale = secondary ? renderer.viewportInfo(inset.handle()).renderScale : info.renderScale;
    const float next = scale > .84f ? 5.f/6 : scale > .67f ? 2.f/3 : scale > .5f ? .5f : 1.f;
    if (secondary) renderer.setRenderScale(inset.handle(),next);
    else renderer.setRenderScale(next);
    std::string text = SDL_GetWindowTitle(window);
    constexpr auto marker = "    |    Input ";
    if (const auto i = text.find(marker); i != std::string::npos) text.resize(i);
    text += marker + std::to_string(std::lround(100*renderer.info().renderScale)) + "%";
    if (inset.handle()) text += "    inset " +
        std::to_string(std::lround(100*renderer.viewportInfo(inset.handle()).renderScale)) + "%";
    SDL_SetWindowTitle(window,text.c_str());
}
} // namespace sample

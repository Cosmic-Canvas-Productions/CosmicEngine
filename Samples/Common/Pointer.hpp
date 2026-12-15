#pragma once
#include <Renderer/RenderScene.hpp>
#include <SDL3/SDL.h>

namespace sample {

// SDL mouse positions are in window coordinates. Normalize there so the
// renderer can select the output pixel independently of DPI or TAA scale.
class Pointer {
public:
    bool press(SDL_Window* window, const SDL_MouseButtonEvent& button, bool panes = false) {
        if (button.button != SDL_BUTTON_LEFT || !button.down || SDL_GetWindowRelativeMouseMode(window)) return false;
        int w{},h{};
        if (!SDL_GetWindowSize(window,&w,&h) || w <= 0 || h <= 0) return false;
        if (!(button.x >= 0 && button.y >= 0 && button.x < w && button.y < h)) return false;
        const glm::vec2 uv = (glm::floor(glm::vec2(button.x,button.y))+.5f)/glm::vec2(w,h);
        point(uv,panes);
        return true;
    }

    void point(glm::vec2 uv, bool panes = false) {
        request = cosmic::PickRequest{uv,++latest,panes};
    }

    void cancel() {
        request.reset();
        ++latest;
    }

    void prepare(cosmic::View& view) const { view.pick = request; }
    void presented() { request.reset(); }

    // Consume every completed entry even if the click has been superseded,
    // a new world was loaded or the target slot has since been reused.
    std::optional<cosmic::PickResult> poll(cosmic::Renderer& renderer, const cosmic::RenderScene& world) {
        std::optional<cosmic::PickResult> current;
        while (auto result = renderer.pollPick()) {
            if (result->id != latest || result->scene != world.id()) continue;
            if (result->hit && !world.contains(result->hit->instance)) continue;
            current = *result;
        }
        return current;
    }

private:
    uint64_t latest{};
    std::optional<cosmic::PickRequest> request;
};
} // namespace sample

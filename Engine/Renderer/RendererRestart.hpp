#pragma once

#include <Renderer/Renderer.hpp>

namespace cosmic {

// GPU images expire with the old device. A restored camera receives a
// fresh identity, including when its size and projection are unchanged.
struct RestoredRenderer {
    std::unique_ptr<Renderer> renderer;
    ViewportHandle remap(ViewportHandle previous) const;
private:
    friend class RendererRestartPlan;
    struct Mapping { ViewportHandle old, current; };
    std::vector<Mapping> cameras;
};

// Capture on the render thread between calls. Retain the immutable frame
// expression. No device resources, pixel histories, picks, shader spans or
// source images survive in the plan.
// The application owns the game state, window, shader and geometry sources.
class RendererRestartPlan {
public:
    explicit RendererRestartPlan(const Renderer& current);
    // Destroy the old renderer before rebuilding. Pass the original library
    // and shaders. A failed creation leaves the plan available for another try.
    RestoredRenderer create(SDL_Window& window, Geometry geometry, ShaderPair shaders) const;
    RestoredRenderer create(Geometry geometry, ShaderPair shaders) const; // Offscreen

private:
    struct Camera {
        ViewportHandle previous;
        uint32_t width{}, height{};
        float scale{};
        bool reference{};
    };
    void validate(const Geometry& geometry) const;
    RestoredRenderer restore(std::unique_ptr<Renderer> next) const;
    RendererOptions options;
    GeometryKey library;
    std::shared_ptr<const FrameProgram> program;
    OffscreenTarget output;
    float primaryScale{};
    bool primaryReference{};
    std::string displayName;
    std::vector<uint32_t> displayCode;
    std::vector<Camera> cameras;
};

} // namespace cosmic

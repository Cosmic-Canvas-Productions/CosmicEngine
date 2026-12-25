#include <Renderer/RendererRestart.hpp>

#include <utility>

namespace cosmic {

ViewportHandle RestoredRenderer::remap(ViewportHandle previous) const {
    if (!previous) return {};
    for (const auto& entry : cameras)
        if (entry.old == previous) return entry.current;
    throw std::invalid_argument("Viewport did not belong to this restart plan");
}

void RendererRestartPlan::validate(const Geometry& geometry) const {
    if (geometry.library != library)
        throw std::invalid_argument("Device restart requires the same geometry library");
}

RestoredRenderer RendererRestartPlan::create(SDL_Window& window, Geometry geometry, ShaderPair shaders) const {
    if (output.width) throw std::logic_error("An offscreen restart does not use a window");
    validate(geometry);
    return restore(std::make_unique<Renderer>(window,std::move(geometry),shaders,options));
}

RestoredRenderer RendererRestartPlan::create(Geometry geometry, ShaderPair shaders) const {
    if (!output.width) throw std::logic_error("A windowed restart requires an SDL window");
    validate(geometry);
    return restore(std::make_unique<Renderer>(output,std::move(geometry),shaders,options));
}

RestoredRenderer RendererRestartPlan::restore(std::unique_ptr<Renderer> next) const {
    next->setRenderScale(primaryScale);
    next->setPathTracing(primaryReference);
    if (program) next->setFrameProgram(program.get());
    if (!displayName.empty()) next->setDisplayPass({displayName,displayCode});
    RestoredRenderer result;
    result.cameras.reserve(cameras.size());
    for (const auto& camera : cameras) {
        const auto id = next->createViewport(camera.width,camera.height);
        next->setRenderScale(id,camera.scale);
        next->setPathTracing(id,camera.reference);
        result.cameras.push_back({camera.previous,id});
    }
    result.renderer = std::move(next);
    return result;
}

} // namespace cosmic

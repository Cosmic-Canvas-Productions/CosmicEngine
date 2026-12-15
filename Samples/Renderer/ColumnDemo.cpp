#include "ColumnDemo.hpp"
#include <Renderer/Visibility.hpp>

#include <SDL3/SDL.h>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

void ColumnDemo::advance(cosmic::RenderScene& scene) {
    const auto& original = scene.instance(source);
    const auto center = glm::vec3(original.lower + original.upper) * 0.5f;
    const glm::vec3 target{3.0f, (original.upper.y - original.lower.y) * 0.5f, step == 0 ? -0.5f : 1.0f};
    const auto world = glm::translate(glm::mat4(1), target - center) * original.world;
    if (step == 0) copy = scene.duplicate(source, world);
    if (step == 1) scene.setTransform(copy, world);
    if (step == 2) scene.remove(copy);
    step = (step + 1) % 3;
}

void ColumnDemo::animate(cosmic::RenderScene& scene, double seconds) {
    // A repeatable four-second sweep through the sun and the gallery's
    // lamp beams. Use the original pose, never accumulate rotation error.
    const auto& original = scene.instance(source);
    const auto center = glm::vec3(original.lower+original.upper)*0.5f;
    const auto phase = float(std::fmod(seconds,4.0))*1.570796327f;
    const glm::vec3 target{3.f+1.6f*std::sin(phase),0.5f*(original.upper.y-original.lower.y),
                           -1.6f*std::cos(phase)};
    auto world = glm::rotate(glm::translate(glm::mat4(1),target),phase,glm::vec3(0,1,0));
    scene.setTransform(copy,glm::translate(world,-center)*original.world);
}

void ColumnDemo::testFrame(int frame, cosmic::RenderScene& scene, cosmic::SceneStats stats,
                           const cosmic::View& view, bool mappedSun) {
    // Frames 12-15 edit on consecutive submissions with two frames in flight.
    // The second sequence holds each position long enough to inspect a capture.
    const bool changed = (frame >= 12 && frame <= 15) || frame == 18 || (frame >= 20 && frame <= 22);
    if (stats.geometryBuilds && frame != 1)
        throw std::runtime_error("Duplicating or moving a column rebuilt immutable ray geometry");
    if (stats.raySceneBuilt && (frame >= 3 && frame <= 11))
        throw std::runtime_error("Stationary ray scene rebuilt across resize");
    if (stats.shadowRendered != (mappedSun && (frame == 1 || changed)))
        throw std::runtime_error("Unexpected shadow invalidation on frame " + std::to_string(frame));
    if (frame > 2 && (stats.materialUploads || stats.instanceUploads > 1 ||
        (changed && stats.instanceUploads != 1) || (frame == 24 && stats.instanceUploads != 0)))
        throw std::runtime_error("Unexpected scene uploads on frame " + std::to_string(frame));
    if ((frame >= 11 && frame <= 14) || frame == 17 || frame == 19) {
        const auto old = copy;
        advance(scene);
        if (frame == 14 && (old.slot != copy.slot || scene.contains(old) || !scene.contains(copy)))
            throw std::runtime_error("Stale instance survived slot reuse");
    }
    if (frame == 20) {
        // Suspend the column over the courtyard. Its entire box is above the
        // resized camera frustum, but its shadow must cross the visible paving.
        const auto& original = scene.instance(source);
        const auto center = glm::vec3(original.lower + original.upper) * 0.5f;
        const glm::vec3 overhead{4.4f, 11.5f, 1.9f};
        const auto world = glm::translate(glm::mat4(1), overhead - center) * original.world;
        copy = scene.duplicate(source, world);
        const auto& caster = scene.instance(copy);
        const auto planes = cosmic::visibility::extract(cosmic::visibility::camera(view, 960.f / 600.f));
        if (cosmic::visibility::visible(planes, glm::mat4(1), {glm::vec3(caster.lower), glm::vec3(caster.upper)}))
            throw std::runtime_error("Shadow test caster entered the camera frustum");
    }
    if (frame == 21) scene.remove(copy);
}

std::string ColumnDemo::capturePath(const char* base, int frame) {
    if (!base) return {};
    if (frame == 11) return std::string(base) + ".before.png";
    if (frame == 17) return std::string(base) + ".duplicate.png";
    if (frame == 19) return std::string(base) + ".moved.png";
    if (frame == 21) return std::string(base) + ".shadow.png";
    return {};
}

void ColumnDemo::verify(const char* base) {
    auto load = [](const std::string& path) {
        std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> image(SDL_LoadPNG(path.c_str()), SDL_DestroySurface);
        if (!image) throw std::runtime_error(SDL_GetError());
        return image;
    };
    const auto before = load(capturePath(base, 11));
    const auto added = load(capturePath(base, 17));
    const auto moved = load(capturePath(base, 19));
    const auto shadow = load(capturePath(base, 21));
    const auto removed = load(base);
    auto difference = [](SDL_Surface* a, SDL_Surface* b, int threshold) {
        if (a->w != b->w || a->h != b->h) throw std::runtime_error("Scene capture dimensions changed");
        unsigned changed = 0;
        for (int y = 0; y < a->h; ++y) {
            for (int x = 0; x < a->w; ++x) {
                Uint8 ar, ag, ab, br, bg, bb;
                if (!SDL_ReadSurfacePixel(a, x, y, &ar, &ag, &ab, nullptr) ||
                    !SDL_ReadSurfacePixel(b, x, y, &br, &bg, &bb, nullptr))
                    throw std::runtime_error(SDL_GetError());
                changed += std::max({std::abs(ar-br), std::abs(ag-bg), std::abs(ab-bb)}) > threshold;
            }
        }
        return changed;
    };
    const auto duplicatePixels = difference(before.get(), added.get(), 8);
    const auto movePixels = difference(added.get(), moved.get(), 8);
    const auto shadowPixels = difference(before.get(), shadow.get(), 8);
    const auto restoredPixels = difference(before.get(), removed.get(), 0);
    std::cout << "Column pixel differences: add " << duplicatePixels << ", move " << movePixels
              << ", offscreen shadow " << shadowPixels << ", restored " << restoredPixels << '\n';
    if (duplicatePixels < 1000 || movePixels < 1000 || shadowPixels < 100 || restoredPixels)
        throw std::runtime_error("Column edit or restoration failed");
}

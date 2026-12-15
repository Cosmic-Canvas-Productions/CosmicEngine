#include "ReferenceScene.hpp"
#include <SDL3/SDL.h>

namespace {
using namespace cosmic::test;

float visibilityAt(SDL_Surface* image, int x, int y) {
    Uint8 r{}, g{}, b{};
    if (!SDL_ReadSurfacePixel(image, x, y, &r, &g, &b, nullptr) || r != g || r != b)
        throw std::runtime_error("Expected a grayscale AO capture");
    const float s = float(r) / 255.f;
    return s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
}

struct Region {
    int view;
    const char* name;
    int x, y, width, height, stride;
};
constexpr Region probes[]{
    {1, "column bases", 320, 550, 630, 95, 6},
    {2, "gallery railing", 40, 185, 600, 160, 7},
    {3, "lantern brackets", 785, 145, 75, 190, 3}
};
} // namespace

// The depth diagnostic is logarithmic and monotonic. Its largest encoded
// distance is the minimum reversed depth. Reproduce the full footprint of
// each level-5 texel, including both neighbors of the odd 45-row level.
static void checkHierarchy(const std::string& prefix) {
    auto load = [&](const char* name) {
        const auto path = prefix + name;
        std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> image(SDL_LoadPNG(path.c_str()), SDL_DestroySurface);
        if (!image || image->w != 1280 || image->h != 720) throw std::runtime_error("Missing or invalid " + path);
        return image;
    };
    const auto full = load("-depth.png"), mip = load("-hiz.png");
    auto red = [](SDL_Surface* s, int x, int y) {
        Uint8 r{};
        if (!SDL_ReadSurfacePixel(s, x, y, &r, nullptr, nullptr, nullptr))
            throw std::runtime_error(SDL_GetError());
        return int(r);
    };
    int maximumError = 0;
    for (int row = 0; row < 22; ++row) {
        const int first = 16 * (row * 45 / 22);
        const int end = 16 * (((row + 1) * 45 + 21) / 22);
        for (int col = 0; col < 40; ++col) {
            int farthest = 0;
            for (int y = first; y < end; ++y) {
                for (int x = col * 32; x < (col + 1) * 32; ++x) {
                    const auto value = red(full.get(), x, y);
                    farthest = std::max(farthest, value == 0 ? 255 : value);
                }
            }
            const auto actual = red(mip.get(), col * 32 + 16, (row * 720 + 360) / 22);
            maximumError = std::max(maximumError, std::abs(farthest - actual));
        }
    }
    std::cout << "Conservative depth checked 880 tiles, maximum encoded error " << maximumError << '\n';
    if (maximumError > 1) throw std::runtime_error("Non-conservative reversed depth pyramid");
}

int compareAmbient(const char* prefix) {
    checkHierarchy(prefix);
    ReferenceScene scene;
    double spatialError = 0, temporalError = 0, unoccludedError = 0;
    for (const auto& area : probes) {
        auto load = [&](const char* mode) {
            std::string file = std::string(prefix) + "-" + mode + "-" + std::to_string(area.view) + ".png";
            std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> image(SDL_LoadPNG(file.c_str()), SDL_DestroySurface);
            if (!image || image->w != 1280 || image->h != 720) throw std::runtime_error("Missing or invalid " + file);
            return image;
        };
        auto spatial = load("spatial"), temporal = load("temporal");
        const auto view = FlyCamera::preset(area.view).view(0);
        const auto inverse = glm::inverse(cosmic::visibility::camera(view, 1280.f / 720.f, true));
        int count = 0;
        double spatialSum = 0, temporalSum = 0, openSum = 0;
        for (int y = area.y; y < area.y + area.height; y += area.stride) {
            for (int x = area.x; x < area.x + area.width; x += area.stride) {
                auto p = inverse * vec4((float(x) + 0.5f) / 640.f - 1, (float(y) + 0.5f) / 360.f - 1, 0, 1);
                Ray primary(view.eye, glm::normalize(vec3(p) / p.w - view.eye));
                float expected = scene.visibility(primary, float((x * 23 + y * 41) % 97) * 0.06478f);
                if (expected < 0) continue;
                auto square = [](double x) { return x * x; };
                spatialSum += square(visibilityAt(spatial.get(), x, y) - expected);
                temporalSum += square(visibilityAt(temporal.get(), x, y) - expected);
                openSum += square(1 - expected);
                ++count;
            }
        }
        if (count < 500) throw std::runtime_error("Insufficient reference coverage");
        std::cout << "Ambient reference " << area.name << " (" << count << " pixels, 256 rays each) RMSE"
                  << " spatial " << std::sqrt(spatialSum/count) << " temporal " << std::sqrt(temporalSum/count)
                  << " off " << std::sqrt(openSum/count) << '\n';
        spatialError += spatialSum;
        temporalError += temporalSum;
        unoccludedError += openSum;
    }
    if (std::max(spatialError, temporalError) >= unoccludedError)
        throw std::runtime_error("Filtered visibility failed to improve on the unoccluded baseline");
    return 0;
}

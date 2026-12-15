#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace {
auto load(const std::string& path) {
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> image(SDL_LoadPNG(path.c_str()), SDL_DestroySurface);
    if (!image || image->w != 1280 || image->h != 720) throw std::runtime_error("Invalid capture " + path);
    return image;
}

int red(SDL_Surface* image, int x, int y) {
    Uint8 r{};
    if (!SDL_ReadSurfacePixel(image, x, y, &r, nullptr, nullptr, nullptr))
        throw std::runtime_error(SDL_GetError());
    return r;
}
} // namespace

int checkRays(const std::string& prefix) {
    for (int i = 1; i <= 3; ++i) {
        const auto raster = load(prefix + "-raster" + std::to_string(i) + ".png");
        const auto traced = load(prefix + "-ray" + std::to_string(i) + ".png");
        int outliers = 0, hits = 0;
        double total = 0;
        for (int y = 0; y < raster->h; ++y) {
            for (int x = 0; x < raster->w; ++x) {
                const int a = red(raster.get(), x, y), b = red(traced.get(), x, y);
                hits += b > 0;
                const auto error = std::abs(a - b);
                total += error;
                outliers += error > 2;
            }
        }
        const int area = raster->w * raster->h;
        std::cout << "Primary ray depth, camera " << i << " mean " << total/area
                  << "/255, pixels above 2 codes " << outliers << '/' << area << '\n';
        // At silhouette edges the rasterizer uses snapped subpixel positions.
        if (hits < area/2 || outliers > area/2000 || total/area > 0.05)
            throw std::runtime_error("Ray scene and raster depth disagree");
    }

    // Compare matched light samples. The lamp housing and nearby
    // blockers should remove energy, while visible emission stays intact.
    const auto lit = load(prefix + "-open.png"), occluded = load(prefix + "-blocked.png");
    int darker = 0, brighter = 0, emission = 0;
    for (int y = 0; y < lit->h; ++y) {
        for (int x = 0; x < lit->w; ++x) {
            const int a = red(lit.get(), x, y), b = red(occluded.get(), x, y);
            darker += a - b > 8;
            brighter += b - a > 1;
            emission += a > 240 && a == b;
        }
    }
    std::cout << "Local visibility reduced " << darker << " pixels, brighter " << brighter
              << ", retained highlights " << emission << '\n';
    if (darker < 5000 || brighter > 20 || emission < 100)
        throw std::runtime_error("Invalid local light occlusion or double-counted emission");
    return 0;
}

#include "LinearCapture.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <iostream>
#include <memory>

namespace {
constexpr int width = 384, height = 216;
struct Error {
    double absolute{}, log{}, shadow{};
    void add(double measured, double target, bool shaded) {
        absolute += std::abs(measured - target);
        log += std::abs(std::log2(1 + measured * 100) - std::log2(1 + target * 100));
        if (shaded) shadow += measured;
    }
};

template<typename Predicate>
size_t countPixels(const std::string& path, Predicate test) {
    std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> image(SDL_LoadPNG(path.c_str()), SDL_DestroySurface);
    if (!image || image->w != width || image->h != height) throw std::runtime_error("Invalid capture " + path);
    size_t count = 0;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            Uint8 r{}, g{}, b{};
            if (!SDL_ReadSurfacePixel(image.get(), x, y, &r, &g, &b, nullptr))
                throw std::runtime_error(SDL_GetError());
            count += test(r, g, b);
        }
    }
    return count;
}
}

int checkGI(const std::string& prefix) {
    auto load = [&](const char* name, uint32_t samples = 0) {
        LinearCapture frame(prefix + "-" + name + ".exr", width, height);
        if (frame.samples != samples || (samples && frame.componentSize != 4u))
            throw std::runtime_error("Incorrect GI capture format");
        return frame;
    };
    auto target = load("reference", 256), direct = load("direct", 128);
    auto stable = load("stable"), raw = load("raw"), environment = load("environment"), black = load("black");
    if (target.gain != direct.gain || raw.gain != target.gain || stable.gain != target.gain ||
        environment.gain != target.gain) throw std::runtime_error("Inconsistent exposure in GI comparison");
    Error filtered{}, unfiltered{}, ibl{};
    double referenceShadow = 0;
    size_t shadows = 0;
    constexpr size_t count = width * height;
    for (size_t i = 0; i < count; ++i) {
        const auto luma = LinearCapture::luma;
        double expected = luma(target.rgb[i]);
        bool shaded = luma(direct.rgb[i]) < 0.03;
        if (shaded) {
            ++shadows;
            referenceShadow += expected;
        }
        if (luma(glm::abs(black.rgb[i])) > 1e-5)
            throw std::runtime_error("GI leaked energy with all emitters disabled");
        filtered.add(luma(stable.rgb[i]), expected, shaded);
        unfiltered.add(luma(raw.rgb[i]), expected, shaded);
        ibl.add(luma(environment.rgb[i]), expected, shaded);
    }
    if (shadows < count / 3 || referenceShadow < shadows * 0.005)
        throw std::runtime_error("Insufficient indirectly lit samples");
    std::cout << "GI linear MAE vs 256 spp, environment " << ibl.absolute / count << ", raw "
              << unfiltered.absolute / count << ", filtered " << filtered.absolute / count
              << "\nGI log error " << ibl.log / count << ", " << unfiltered.log / count << ", " << filtered.log / count
              << "\nGI mean shadow level, environment " << ibl.shadow / shadows << ", cache " << filtered.shadow / shadows
              << ", reference " << referenceShadow / shadows << '\n';
    if (filtered.absolute > 0.5 * ibl.absolute || filtered.log > 0.35 * ibl.log ||
        filtered.absolute > 0.8 * unfiltered.absolute || filtered.log > 0.6 * unfiltered.log ||
        std::abs(filtered.shadow - referenceShadow) > 0.25 * referenceShadow)
        throw std::runtime_error("Indirect lighting or reconstruction diverged from the reference");
    auto hits = countPixels(prefix + "-coverage.png", [](int r, int g, int b) { return g > r && g > b; });
    auto misses = countPixels(prefix + "-coverage.png", [](int r, int g, int b) { return r > 245 && g < 10 && b > 245; });
    auto accumulated = countPixels(prefix + "-history.png", [](int r, int, int) { return r > 155; });
    std::cout << "GI coverage, " << hits << " hits, " << misses << " misses, " << accumulated << " stable histories\n";
    if (hits < count * 0.85 || misses > hits * 0.005 || accumulated < hits * 0.8)
        throw std::runtime_error("Incomplete surface coverage or unusable lighting history");
    return 0;
}

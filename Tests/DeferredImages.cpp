#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>

// Compare display-referred output on the same GPU. Independent interpolation
// and helper lanes can differ by a few levels, especially at subpixel edges.
int compareDeferred(const char* visibility, const char* reference) {
    auto load = [](const char* path) {
        std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> image(SDL_LoadPNG(path), SDL_DestroySurface);
        if (!image) throw std::runtime_error(SDL_GetError());
        return image;
    };
    const auto a = load(visibility);
    const auto b = load(reference);
    if (a->w != b->w || a->h != b->h) throw std::runtime_error("Mismatched deferred capture dimensions");
    const auto pixels = uint64_t(a->w) * a->h;
    uint64_t sum = 0, outliers = 0, dark = 0, bright = 0;
    int peak = 0;
    for (int y = 0; y < a->h; ++y) {
        for (int x = 0; x < a->w; ++x) {
            Uint8 ar, ag, ab, br, bg, bb;
            if (!SDL_ReadSurfacePixel(a.get(), x, y, &ar, &ag, &ab, nullptr) ||
                !SDL_ReadSurfacePixel(b.get(), x, y, &br, &bg, &bb, nullptr))
                throw std::runtime_error(SDL_GetError());
            const int r = std::abs(ar - br), g = std::abs(ag - bg), blue = std::abs(ab - bb);
            const int error = std::max({r, g, blue});
            sum += r + g + blue;
            outliers += error > 8;
            peak = std::max(peak, error);
            dark += ag < 80;
            bright += ag > 145;
        }
    }
    const double mean = double(sum) / (3.0 * double(pixels));
    std::cout << "Deferred RGB mean absolute error " << mean << "/255, peak " << peak
              << ", pixels above 8 levels " << outliers << "/" << pixels << '\n';
    if (dark < pixels / 100 || bright < pixels / 1000)
        throw std::runtime_error("Missing Sponza shadows or highlights");
    if (mean > 0.25 || outliers > pixels / 1000)
        throw std::runtime_error("Triangle resolve diverged from rasterized G-buffer");
    return 0;
}

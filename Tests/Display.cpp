#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>

int compareLighting(const char* baseline, const char* brighter) {
    constexpr double pi = 3.141592653589793;
    const double card = 0.18 / (pi * 1.2 * 2048);
    double gain = 1;
    for (const char* path : {baseline, brighter}) {
        std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> image(SDL_LoadPNG(path), SDL_DestroySurface);
        if (!image) throw std::runtime_error(SDL_GetError());
        int index = 0;
        std::cout << path << " linear photometry";
        for (const double lux : {16000., 4000., 1000., 0., 9000.}) {
            Uint8 r{}, g{}, b{};
            if (!SDL_ReadSurfacePixel(image.get(), (2*index+1)*image->w/10, image->h/2, &r, &g, &b, nullptr))
                throw std::runtime_error(SDL_GetError());
            const double code = r/255.;
            const double actual = code <= 0.04045 ? code/12.92 : std::pow((code+0.055)/1.055, 2.4);
            std::cout << " " << actual;
            const double expected = gain * lux * card;
            // Last card includes the error of the three-band sky approximation.
            const double tolerance = (index == 4 ? 0.05 : 0.015) * expected + 0.001;
            if (r != g || g != b || std::abs(actual - expected) > tolerance)
                throw std::runtime_error("Light meter disagrees with expected gray card luminance");
            ++index;
        }
        std::cout << '\n';
        gain *= 2;
    }
    return 0;
}

int compareDisplay(const char* reference, const char* aces, const char* agx) {
    std::ifstream input(reference, std::ios::binary);
    for (const char* path : {aces, agx}) {
        std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> image(SDL_LoadPNG(path), SDL_DestroySurface);
        if (!image) throw std::runtime_error(SDL_GetError());
        int peak = 0, sum = 0, outliers = 0;
        for (int y = 0; y < 8; ++y) {
            for (int x = 0; x < 64; ++x) {
                std::array<Uint8, 3> actual, expected;
                if (!input.read(reinterpret_cast<char*>(expected.data()), 3))
                    throw std::runtime_error("Incomplete OpenColorIO reference chart");
                if (!SDL_ReadSurfacePixel(image.get(), (2*x+1)*image->w/128, (2*y+1)*image->h/16,
                                          &actual[0], &actual[1], &actual[2], nullptr))
                    throw std::runtime_error(SDL_GetError());
                for (int i = 0; i < 3; ++i) {
                    const int error = std::abs(actual[i] - expected[i]);
                    sum += error;
                    peak = std::max(peak, error);
                    outliers += error > 2;
                }
            }
        }
        constexpr int count = 64 * 8 * 3;
        const double mean = double(sum) / count;
        std::cout << path << " vs OCIO over 512 patches, mean " << mean << ", peak " << peak
                  << ", channels above 2 codes " << outliers << '/' << count << '\n';
        if (mean > 0.4 || peak > 10 || outliers > count/100)
            throw std::runtime_error("GPU display transform diverged from OCIO");
    }
    return 0;
}

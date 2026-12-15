#include <SDL3/SDL.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {
using Pixel = std::array<uint8_t,3>;
using Image = std::vector<Pixel>;

Image load(const std::filesystem::path& path, bool carnelian = false) {
    using Surface = std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)>;
    Surface raw(SDL_LoadPNG(path.string().c_str()),SDL_DestroySurface);
    if (!raw) throw std::runtime_error(SDL_GetError());
    Surface rgb(SDL_ConvertSurface(raw.get(),SDL_PIXELFORMAT_RGB24),SDL_DestroySurface);
    if (!rgb || rgb->w != 480 || rgb->h != 270) throw std::runtime_error("Lightwell frame missing or wrong size");
    Image pixels;
    int marble = 0, inlay = 0, felt = 0, brass = 0, beacon = 0;
    for (int y = 0; y < rgb->h; ++y) {
        const auto row = static_cast<const uint8_t*>(rgb->pixels) + y*rgb->pitch;
        for (int x = 0; x < rgb->w; ++x) {
            const auto r = row[3*x], g = row[3*x+1], b = row[3*x+2];
            pixels.push_back({r,g,b});
            if (x > 70 && x < 120 && y > 155 && y < 200)
                marble += b > 1.6f*g && b > 1.8f*r && b > 50;
            if (x > 130 && x < 174 && y > 68 && y < 107)
                beacon += g > 222 && b > 198 && g > r+20;
            inlay += r > 1.8f*g && r > 1.75f*b && r > 55;
            felt += g > 1.3f*r && b > 1.18f*r && g > 33;
            brass += r > 1.18f*g && g > 1.2f*b && r > 105;
        }
    }
    std::cout << path.filename() << " marble " << marble << ", beacon " << beacon
              << ", table " << felt << ", red inlay " << inlay << ", warm surfaces " << brass << '\n';
    const auto board = carnelian ? (inlay > 18000 && felt < 3000) : (felt > 14000 && inlay < 14000);
    if (marble < 100 || beacon < 15 || !board || brass < 1500)
        throw std::runtime_error("Missing or misplaced objects, lights or textures in Lightwell");
    return pixels;
}

void match(const Image& fresh, const Image& reloaded) {
    double total = 0;
    size_t large = 0;
    for (size_t i = 0; i < fresh.size(); ++i) for (int c = 0; c < 3; ++c) {
        const int difference = std::abs(int(fresh[i][c])-int(reloaded[i][c]));
        total += difference;
        large += difference > 16;
    }
    const auto count = double(3*fresh.size());
    std::cout << "Reload vs clean launch mean absolute sRGB difference " << total/count << "/255, "
              << large << " channels over 16\n";
    // A few stochastic samples may vary with wave scheduling on another device.
    if (total/count > .2 || large/count > .0004)
        throw std::runtime_error("After reload, Lightwell no longer matches an independent scene");
}
} // namespace

void checkLightwell(const std::filesystem::path& directory) {
    const auto fresh = load(directory/"fresh.png");
    const auto reloaded = load(directory/"reloaded.png");
    load(directory/"raster.png");
    match(fresh,reloaded);
    auto inset = load(directory/"inset.png");
    // The top-down view in this case occupies 138 x 92 pixels with a
    // six-pixel margin. Keep the whole original image outside that area.
    size_t changed = 0, blue = 0;
    for (unsigned y = 6; y < 98; ++y) for (unsigned x = 336; x < 474; ++x) {
        const auto i = y*480+x;
        const auto p = inset[i];
        changed += std::abs(int(p[1])-int(fresh[i][1])) > 8;
        blue += p[2] > 1.6f*p[1] && p[2] > 1.8f*p[0] && p[2] > 50;
        inset[i] = fresh[i];
    }
    if (changed < 5000 || blue < 5)
        throw std::runtime_error("Companion view or its marble missing");
    match(fresh,inset);
}

void checkLibrary(const std::filesystem::path& directory) {
    match(load(directory/"classic.png"),load(directory/"back.png"));
    match(load(directory/"carnelian.png",true),load(directory/"replaced.png",true));
    load(directory/"raster.png",true);
}

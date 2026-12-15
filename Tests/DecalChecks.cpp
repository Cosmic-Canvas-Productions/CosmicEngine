#include "LinearCapture.hpp"

#include <algorithm>
#include <iostream>

namespace {
double Y(glm::vec3 rgb) { return LinearCapture::luma(rgb); }

struct Coverage {
    double a{}, b{}, aa{}, bb{}, ab{}, error{};

    void add(double raster, double path) {
        a += raster;
        b += path;
        aa += raster*raster;
        bb += path*path;
        ab += raster*path;
        error += std::abs(raster-path);
    }

    bool consistent(double power, const char* label) const {
        const double alignment = ab/std::sqrt(aa*bb);
        std::cout << label << " removed energy, raster " << a/power << ", path " << b/power
                  << ", cosine " << alignment << ", relative difference " << error/std::abs(a) << '\n';
        return a > power*0.01 && std::abs(b/a-1) < 0.1 && alignment > 0.91 && error < 0.35*a;
    }
};
} // namespace

int checkDecals(const std::string& base) {
    auto load = [&](const char* name, unsigned w = 320, unsigned h = 180) {
        return LinearCapture(base+"-"+name+".exr",w,h);
    };
    const auto r0 = load("r0"), r55 = load("r55"), r1 = load("r1");
    const auto p0 = load("p0"), p55 = load("p55"), p1 = load("p1");
    for (auto* capture : {&p0,&p55,&p1})
        if (capture->samples != 256 || capture->gain != r0.gain)
            throw std::runtime_error("Mismatched decal exposure or sample budget");
    Coverage partial, full;
    double power = 0;
    for (size_t i = 0; i < r0.rgb.size(); ++i) {
        power += Y(r0.rgb[i]);
        partial.add(Y(r0.rgb[i]-r55.rgb[i]),Y(p0.rgb[i]-p55.rgb[i]));
        full.add(Y(r0.rgb[i]-r1.rgb[i]),Y(p0.rgb[i]-p1.rgb[i]));
    }
    const auto hardware = load("hw",161,91), software = load("sw",161,91);
    double delta = 0, total = 0;
    for (size_t i = 0; i < hardware.rgb.size(); ++i) {
        delta += Y(glm::abs(hardware.rgb[i]-software.rgb[i]));
        total += Y(hardware.rgb[i]);
    }
    std::cout << "Decal camera hardware/software relative difference " << delta/total << '\n';
    const auto raw = load("raw",256,144), sky = load("sky",256,144);
    double rawLight = 0, pathLight = 0, difference = 0;
    for (size_t i = 0; i < sky.rgb.size(); ++i) {
        rawLight += Y(raw.rgb[i]);
        pathLight += Y(sky.rgb[i]);
        difference += std::abs(Y(raw.rgb[i]) - Y(sky.rgb[i]));
    }
    std::cout << "Unfiltered cache sky energy ratio " << rawLight/pathLight
              << ", relative error " << difference/pathLight << '\n';
    const bool cached = pathLight > 0 && raw.gain == sky.gain && sky.samples == 256 &&
                        std::abs(rawLight/pathLight-1) < 0.1 && difference < 0.30*pathLight;
    const bool ordinary = partial.consistent(power,"Default");
    const bool matches = full.consistent(power,"Full") && ordinary;
    return cached && matches && partial.b > 0.45*full.b && partial.b < 0.70*full.b && delta < 0.005*total ? 0 : 1;
}

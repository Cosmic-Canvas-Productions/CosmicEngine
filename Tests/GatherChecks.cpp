#include "LinearCapture.hpp"

#include <algorithm>
#include <iostream>

namespace {
void compare(const std::string& base, uint32_t width, uint32_t height) {
    const LinearCapture graphics(base+"-fragment.exr",width,height);
    const LinearCapture grouped(base+"-grouped.exr",width,height);
    if (graphics.samples || grouped.samples || graphics.gain != grouped.gain)
        throw std::runtime_error("Mismatched gather settings");

    // Check each dispatch region independently. Whole-frame statistics can
    // hide a dropped row, a stale queue counter, or an unwritten corner.
    // The 3105-wide case uses 1344 rows, then 65. Also isolate its
    // last 65 columns to catch errors in partial horizontal groups.
    constexpr auto band = 1344u;
    for (uint32_t y = 0; y < height; y += band) {
        for (uint32_t x = 0; x < width; x += 3040) {
            double delta = 0, total = 0, stops = 0;
            uint32_t count = 0, outliers = 0;
            for (auto v = y; v < std::min(y+band,height); ++v) {
                for (auto u = x; u < std::min(x+3040,width); ++u) {
                    const auto i = size_t(v)*width+u;
                    const auto a = graphics.rgb[i], b = grouped.rgb[i];
                    const auto difference = glm::abs(a-b);
                    delta += difference.r+difference.g+difference.b;
                    total += a.r+a.g+a.b;
                    const auto error = std::abs(std::log2((0.002+LinearCapture::luma(a)) /
                                                          (0.002+LinearCapture::luma(b))));
                    stops += error;
                    if (error > 0.25) ++outliers;
                    ++count;
                }
            }
            const auto relative = delta/std::max(total,1e-8);
            std::cout << base << " at " << x << "," << y << " relative RGB " << relative
                      << ", mean stops " << stops/count << ", outliers " << outliers << '\n';
            if (!(relative < 0.003 && stops/count < 0.004 && outliers <= count/1000))
                throw std::runtime_error("Grouped ray mismatch in "+base);
        }
    }
}

// This stone floor has no small light sources. A clipped second moment
// can leave a single noisy reflection brighter than every neighbor for
// dozens of frames. Check the floor exposure and real highlights too.
void nightReflections(const std::string& path) {
    constexpr uint32_t width = 2560, height = 1440;
    const LinearCapture night(path,width,height);
    auto value = [&](uint32_t x, uint32_t y) { return LinearCapture::luma(night.rgb[size_t(y)*width+x]); };
    double floor = 0;
    uint32_t peaks = 0;
    for (uint32_t y = 918; y < 1438; ++y) {
        for (uint32_t x = 1420; x < 2170; ++x) {
            double l = value(x,y);
            floor += l;
            if (l > 0.5 && l > 5 * std::max({value(x-1,y),value(x+1,y),value(x,y-1),value(x,y+1)}))
                ++peaks;
        }
    }
    floor /= 750*520;
    auto bright = std::ranges::count_if(night.rgb,[](auto color) { return LinearCapture::luma(color) > 6; });
    std::cout << "Night floor " << floor << ", isolated reflections " << peaks
              << ", highlights " << bright << '\n';
    if (peaks > 3 || !(floor > .08 && floor < .18) || bright < 1500)
        throw std::runtime_error("Unstable reflections or incorrect night exposure");
}

// The camera tracks past a sharp boundary reflected in wet stone.
// The path tracer at the same pose and time measures .112 on the
// floor, with .044 and .192 on either side of the reflected edge.
void wetReflections(const std::string& path) {
    constexpr uint32_t width = 2560, height = 1440;
    const LinearCapture wet(path,width,height);
    auto mean = [&](uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
        double sum = 0;
        for (auto v = y; v < y+h; ++v)
            for (auto u = x; u < x+w; ++u)
                sum += LinearCapture::luma(wet.rgb[size_t(v)*width+u]);
        return sum/(w*h);
    };
    const auto floor = mean(1880,1170,370,270);
    const auto dark = mean(2144,1240,16,24), light = mean(2160,1240,16,24);
    std::cout << "Wet floor " << floor << ", reflected edge " << dark << " to " << light << '\n';
    if (!(floor > .09 && floor < .135 && dark > .025 && dark < .063 &&
          light > .135 && light < .25 && light > 2.75*dark))
        throw std::runtime_error("Incorrect wet reflection energy or contrast in motion");
}
// The variance view displays sigma/(0.2+sigma). With identical rays
// and weights, opening eight stops scales the recovered deviation by
// 256. Restrict the comparison to a resolvable range at both gains.
void diffuseExposure(const std::string& prefix) {
    const LinearCapture normal(prefix+"-ev10.exr",384,216), high(prefix+"-ev2.exr",384,216);
    uint32_t count = 0, outliers = 0;
    for (size_t i = 0; i < normal.rgb.size(); ++i) {
        const double a = normal.rgb[i].r, b = high.rgb[i].r;
        if (!(a >= 0 && a <= 1 && b >= 0 && b <= 1))
            throw std::runtime_error("Invalid diffuse variance");
        if (a <= 0.05 || a >= 0.45) continue;
        ++count;
        const double expected = 256*a/(1-a);
        if (!(b > 0 && b < 1 && std::abs(std::log2(b/(1-b)/expected)) < 0.5)) ++outliers;
    }
    std::cout << "Diffuse variance changed by half a stop at " << outliers << " of " << count << " pixels\n";
    if (count < 5000 || outliers > count/50)
        throw std::runtime_error("Diffuse history lost variance under increased exposure");
}
} // namespace

int checkGather(const std::string& prefix) {
    compare(prefix+"-regions",3105,1409);
    compare(prefix+"-cut",385,217);
    compare(prefix+"-budget",385,217);
    compare(prefix+"-balanced",451,257);
    compare(prefix+"-spatial",513,297);
    compare(prefix+"-close",451,257);
    compare(prefix+"-sheets",641,361);
    nightReflections(prefix+"-night.exr");
    wetReflections(prefix+"-wet.exr");
    diffuseExposure(prefix);
    return 0;
}

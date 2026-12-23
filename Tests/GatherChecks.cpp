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
} // namespace

int checkGather(const std::string& prefix) {
    compare(prefix+"-regions",3105,1409);
    compare(prefix+"-cut",385,217);
    compare(prefix+"-budget",385,217);
    compare(prefix+"-balanced",451,257);
    compare(prefix+"-spatial",513,297);
    compare(prefix+"-close",451,257);
    return 0;
}

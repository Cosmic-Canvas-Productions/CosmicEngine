#include "LinearCapture.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <numeric>

namespace {
constexpr int width = 385, height = 217;
constexpr int count = 256;

// Independent double-precision histogram from a raw scene readback. The
// fixed one-stop compensation comparison checks pre-exposure cancellation.
double reference(const LinearCapture& scene) {
    std::array<double,count> bins{};
    auto pixel = [&](int x, int y) {
        return LinearCapture::luma(scene.rgb[std::min(y,height-1)*width + std::min(x,width-1)]);
    };
    for (int y = 0; y < height; y += 2) {
        for (int x = 0; x < width; x += 2) {
            double value = 0.25 * (pixel(x,y) + pixel(x+1,y) + pixel(x,y+1) + pixel(x+1,y+1));
            const double a = 2. * (x+1) / width - 1, b = 2. * (y+1) / height - 1;
            const double mass = std::nearbyint(64. * (0.25 + 0.75 * std::exp2(-3. * (a*a+b*b))));
            double ev = std::log2(std::max(value,1e-10) / (0.18 * 1.2 * scene.gain));
            double bin = (std::clamp(ev,-16.,32.)+16) * 255 / 48;
            int first = std::min(int(bin),254);
            double split = std::nearbyint(mass * (bin-first));
            bins[first] += mass - split;
            bins[first+1] += split;
        }
    }
    const double total = std::accumulate(bins.begin(), bins.end(), 0.);
    double used = 0, sum = 0;
    for (int i = 0; i < count; ++i) {
        double lower = std::max(used, total*0.15);
        used += bins[i];
        double share = std::max(0., std::min(used, total*0.9) - lower);
        sum += share * (i * 48. / 255 - 16);
    }
    return std::clamp(sum/(0.75*total),1.,16.);
}

double ev(const LinearCapture& frame) { return -std::log2(1.2 * frame.gain); }
} // namespace

int checkMeter(const std::string& prefix) {
    auto load = [&](const char* n) { return LinearCapture(prefix + "-" + n + ".exr", width, height); };
    auto scene = load("source"), normal = load("normal"), shifted = load("shifted"), bright = load("bright");
    auto limit = load("limit");
    auto first = load("first"), last = load("last"), moving = load("moving"), cut = load("cut");
    double measured = ev(normal), target = reference(scene);
    double change = ev(last) - ev(first);
    double travel = change > 0 ? 0.6 : 0.35;
    double straight = std::min(travel, std::max(0., std::abs(change)-1));
    double expected = ev(last) - std::copysign((std::abs(change)-straight)*std::exp(straight-travel),change);
    std::cout << "Meter EV100 " << measured << ", CPU " << target << ", moving " << ev(moving)
              << ", expected " << expected << ", cut error " << std::abs(ev(cut)-ev(first)) << '\n';
    if (std::abs(measured-target) > 0.001 || std::abs(ev(limit)-12.5) > 0.001 ||
        std::abs(ev(shifted)-measured) > 0.001 || std::abs(ev(bright)-measured+1) > 0.001 ||
        std::abs(change) < 0.03 || std::abs(ev(moving)-expected) > 0.001 ||
        std::abs(ev(cut)-ev(first)) > 1e-5 || cut.rgb != first.rgb)
        throw std::runtime_error("Metering, metadata or adaptation disagrees with reference");
    double relative = 0, total = 0;
    for (size_t i = 0; i < scene.rgb.size(); ++i) {
        const auto color = normal.rgb[i];
        total += LinearCapture::luma(color);
        relative += LinearCapture::luma(glm::abs(color - shifted.rgb[i]) + glm::abs(color*2.f - bright.rgb[i]) +
                                       glm::abs(color - scene.rgb[i]*(normal.gain/scene.gain)));
    }
    if (total <= 0 || relative > total*0.002)
        throw std::runtime_error("Exposure changed the underlying scene or was applied more than once");
    return 0;
}

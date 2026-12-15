#include "LinearCapture.hpp"
#include <algorithm>
#include <iostream>

namespace {
void compare(const LinearCapture& a, const LinearCapture& b) {
    // Layer composition is an SDR operation. In particular neither the
    // inset nor its own metering should be present in scene-linear output.
    double energy = 0, error = 0, worst = 0;
    for (size_t i = 0; i < a.rgb.size(); ++i) {
        energy += LinearCapture::luma(glm::abs(a.rgb[i]));
        const auto d = LinearCapture::luma(glm::abs(a.rgb[i]-b.rgb[i]));
        error += d;
        worst = std::max(worst,d);
    }
    const auto relative = error/std::max(1e-8,energy);
    std::cout << "Animated inset relative linear error " << relative << " max " << worst << '\n';
    // Allow slight variation from the order of parallel reductions.
    if (!(energy > 10 && relative < .00025 && worst < .05))
        throw std::runtime_error("Companion view changed primary HDR output");
}
} // namespace

int checkInset(const std::string& prefix) {
    const LinearCapture baseline(prefix+"/main.exr",640,360);
    for (auto variant : {"/paired.exr","/headless.exr"})
        compare(baseline,LinearCapture(prefix+variant,640,360));
    return 0;
}

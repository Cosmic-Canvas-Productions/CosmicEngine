#include "LinearCapture.hpp"

#include <algorithm>
#include <iostream>

namespace {
constexpr int width = 384, height = 216;
using Image = LinearCapture;
Image readWet(const std::string& prefix, const std::string& name) {
    return Image(prefix + "-" + name + ".exr", width, height);
}
} // namespace

int checkWet(const std::string& prefix) {
    for (const std::string view : {"1", "3"}) {
        const auto dry = readWet(prefix,"dry-"+view);
        const auto half = readWet(prefix,"half-"+view);
        const auto wet = readWet(prefix,"wet-"+view);
        double changed = 0, meanError = 0, power = 0, worst = 0;
        size_t pixels{};
        for (size_t i = 0; i < dry.rgb.size(); ++i) {
            const auto delta = Image::luma(glm::abs(wet.rgb[i]-dry.rgb[i]));
            changed += delta;
            if (delta < 0.0001) continue;
            const auto average = 0.5f * (wet.rgb[i] + dry.rgb[i]);
            const auto difference = Image::luma(glm::abs(half.rgb[i] - average));
            const double level = Image::luma(average);
            ++pixels;
            power += level;
            meanError += difference;
            worst = std::max(worst, difference / std::max(level, 0.001));
        }
        std::cout << "View " << view << " wet pixels " << pixels << ", delta " << changed
                  << ", mean error " << meanError / power << ", worst " << worst << '\n';
        if (!(pixels > 150 && changed > 0.5 && power > 1 && meanError < 0.0008 * power && worst < 0.004))
            throw std::runtime_error("Coverage failed linear-light endpoint test");
    }
    const auto wet = readWet(prefix, "wet-1"), tinted = readWet(prefix, "absorbing");
    const auto alternate = readWet(prefix,"gbuffer"), forward = readWet(prefix,"forward");
    glm::dvec3 loss(0);
    double gbufferError = 0, forwardError = 0;
    for (size_t i = 0; i < wet.rgb.size(); ++i) {
        loss += glm::dvec3(wet.rgb[i] - tinted.rgb[i]);
        gbufferError += Image::luma(glm::abs(wet.rgb[i] - alternate.rgb[i]));
        forwardError += Image::luma(glm::abs(wet.rgb[i] - forward.rgb[i]));
    }
    std::cout << "Tint loss " << loss.r << ", " << loss.g << ", " << loss.b
              << ", G-buffer and forward MAE " << gbufferError/wet.rgb.size() << ", " << forwardError/wet.rgb.size() << '\n';
    if (!(loss.r > 0.5 && loss.r > 30 * std::abs(loss.g) && loss.r > 30 * std::abs(loss.b) &&
          gbufferError < 0.002 * wet.rgb.size() && forwardError < 0.01 * wet.rgb.size()))
        throw std::runtime_error("Film absorption or raster paths inconsistent");
    return 0;
}

int checkWetRays(const std::string& prefix) {
    const auto filtered = readWet(prefix,"filtered"), raw = readWet(prefix,"raw");
    const auto paths = readWet(prefix,"paths"), dry = readWet(prefix,"dry");
    double target = 0, power = 0, error = 0, unfiltered = 0, baseline = 0;
    // The lower third of this low camera contains the reflected pillars.
    for (size_t i = width * height * 2 / 3; i < filtered.rgb.size(); ++i) {
        const double reference = Image::luma(paths.rgb[i]);
        const double estimated = Image::luma(filtered.rgb[i]);
        target += reference;
        power += estimated;
        auto distance = [&](double y) { return std::abs(std::log2((y+0.01)/(reference+0.01))); };
        error += distance(estimated);
        unfiltered += distance(Image::luma(raw.rgb[i]));
        baseline += distance(Image::luma(dry.rgb[i]));
    }
    constexpr double count = width*height/3;
    std::cout << "Wet floor reference " << target/count << ", estimate " << power/count
              << ", log error " << error/count << ", raw " << unfiltered/count << ", dry " << baseline/count << '\n';
    if (!(target > 0 && std::abs(target-power) < 0.1 * target && error < 0.13 * count &&
          paths.samples == 2048 && error < 0.7 * unfiltered && error < 0.8 * baseline))
        throw std::runtime_error("Filtered water diverges from reference");
    return 0;
}

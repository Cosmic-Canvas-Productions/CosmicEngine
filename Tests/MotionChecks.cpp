#include "LinearCapture.hpp"
#include <iostream>

namespace {
constexpr int width = 384, height = 216;
double perceptual(glm::vec3 rgb) {
    // Smooth display proxy. Keep the comparison independent of the chosen
    // display LUT while retaining contrast in the dark arcade.
    const auto y = LinearCapture::luma(glm::max(rgb, glm::vec3(0)));
    return std::sqrt(y / (0.18 + y));
}

struct Score {
    double mae{}, squared{};
    void add(double residual) {
        mae += std::abs(residual);
        squared += residual * residual;
    }
    void report(const char* label) const {
        constexpr double count = width * height;
        std::cout << label << " MAE " << mae / count << ", RMSE " << std::sqrt(squared / count) << '\n';
    }
};
}

int checkMotion(const std::string& prefix) {
    auto load = [&](const char* name, unsigned scale = 1) {
        return LinearCapture(prefix + "-" + name + ".exr", width * scale, height * scale);
    };
    if (load("cut").rgb != load("reset").rgb)
        throw std::runtime_error("Previous view leaked across a camera cut");
    const auto aliased = load("aliased"), still = load("still"), moving = load("moving"), reference = load("super", 4);
    const auto settled = load("settled");
    const auto first = load("first");
    Score raw, fixed, dolly, shimmer, startup;
    double initialEnergy = 0, rawEnergy = 0;
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            glm::vec3 sum(0);
            for (unsigned j = 0; j < 4; ++j)
                for (unsigned i = 0; i < 4; ++i)
                    sum += reference.rgb[(4*y+j) * 4*width + 4*x+i];
            const double target = perceptual(sum / 16.f);
            const auto idx = y * width + x;
            raw.add(perceptual(aliased.rgb[idx]) - target);
            startup.add(perceptual(first.rgb[idx]) - target);
            initialEnergy += LinearCapture::luma(first.rgb[idx]);
            rawEnergy += LinearCapture::luma(aliased.rgb[idx]);
            fixed.add(perceptual(still.rgb[idx]) - target);
            dolly.add(perceptual(moving.rgb[idx]) - target);
            // Compare different jitter phases in stops, including dark
            // architecture and silhouettes. Ignore changes below black.
            auto stops = [](glm::vec3 color) { return std::log2(0.004 + LinearCapture::luma(color)); };
            shimmer.add(stops(still.rgb[idx]) - stops(settled.rgb[idx]));
        }
    }
    raw.report("Single sample");
    startup.report("First TAA frame");
    std::cout << "First frame energy ratio " << initialEnergy/rawEnergy << '\n';
    if (!(rawEnergy > 0 && std::abs(initialEnergy/rawEnergy-1) < 0.0005 &&
          startup.squared < 0.95 * raw.squared && startup.mae < raw.mae))
        throw std::runtime_error("First-frame reconstruction lost detail or changed flux");
    fixed.report("Static TAA");
    dolly.report("Moving TAA");
    shimmer.report("Static TAA temporal change in stops");
    if (!(shimmer.mae < width*height*0.007 && shimmer.squared < width*height*0.018*0.018))
        throw std::runtime_error("Static image changed between jitter phases");
    if (raw.mae <= 0 || fixed.squared > 0.45 * raw.squared || fixed.mae > 0.88 * raw.mae ||
        dolly.squared > 0.8 * raw.squared || dolly.mae > 1.15 * raw.mae)
        throw std::runtime_error("Excessive error relative to 16 spatial samples");
    return 0;
}

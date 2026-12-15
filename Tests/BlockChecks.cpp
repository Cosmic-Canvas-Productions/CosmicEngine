#include "LinearCapture.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>

int checkBlocks(const std::string& base) {
    auto load = [&](const char* variant) {
        return LinearCapture(base+"-"+variant+".exr",513,289);
    };
    const auto fixed = load("raw-color"), packed = load("bc-color");
    if (fixed.samples || packed.samples || fixed.gain != packed.gain)
        throw std::runtime_error("Mismatched BC7 capture settings");

    double rawEnergy = 0, packedEnergy = 0, difference = 0, reference = 0, stopError = 0;
    for (size_t i = 0; i < fixed.rgb.size(); ++i) {
        const auto a = fixed.rgb[i], b = packed.rgb[i];
        const double x = LinearCapture::luma(a), y = LinearCapture::luma(b);
        rawEnergy += x;
        packedEnergy += y;
        for (int c = 0; c < 3; ++c) {
            difference += std::abs(a[c]-b[c]);
            reference += std::abs(a[c]);
        }
        stopError += std::abs(std::log2((x+.002)/(y+.002)));
    }
    const double mean = stopError/fixed.rgb.size();
    std::cout << "BC7 linear RGB relative L1 " << difference/reference
              << ", luminance ratio " << packedEnergy/rawEnergy
              << ", mean absolute log2 error " << mean << '\n';
    if (!(rawEnergy > .001*fixed.rgb.size() && difference > 0 && difference < .07*reference &&
          std::abs(packedEnergy/rawEnergy-1) < .02 && mean < .095))
        throw std::runtime_error("BC7 material error or luminance bias is too high");
    return 0;
}

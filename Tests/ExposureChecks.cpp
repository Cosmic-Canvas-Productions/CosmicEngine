#include "LinearCapture.hpp"

#include <algorithm>
#include <array>
#include <iostream>

namespace {
LinearCapture read(const std::string& base, const std::string& frame, uint32_t samples,
                   uint32_t width = 256, uint32_t height = 144) {
    LinearCapture image(base+"/"+frame+".exr",width,height);
    if (image.samples != samples || image.componentSize != 4)
        throw std::runtime_error(frame+" has an incorrect sample count or precision");
    return image;
}

double delta(const LinearCapture& a, const LinearCapture& b) {
    if (a.gain != b.gain || a.rgb.size() != b.rgb.size())
        throw std::runtime_error("Mismatched shutter frames");
    double error = 0, energy = 0;
    for (size_t i = 0; i < a.rgb.size(); ++i) {
        error += LinearCapture::luma(glm::abs(a.rgb[i]-b.rgb[i]));
        energy += LinearCapture::luma(b.rgb[i]);
    }
    if (!(energy > 0)) throw std::runtime_error("Dark shutter reference");
    return error/energy;
}
} // namespace

int checkExposure(const std::string& dir) {
    const auto moving = read(dir,"moving",8);
    auto mean = read(dir,"a",2);
    if (moving.subframes != 4 || moving.seed != 237 || moving.firstSample != 0 ||
        mean.subframes || mean.firstSample != 0 || mean.seed != 237)
        throw std::runtime_error("Missing or incorrect path metadata");
    for (const auto* name : {"b","c","d"}) {
        const auto instant = read(dir,name,2);
        if (instant.gain != mean.gain) throw std::runtime_error("Shutter sample gain changed");
        for (size_t i = 0; i < mean.rgb.size(); ++i) mean.rgb[i] += instant.rgb[i];
    }
    for (auto& pixel : mean.rgb) pixel *= 0.25f;
    const auto error = delta(moving,mean);
    const auto frozen = delta(read(dir,"frozen",8),mean);
    std::cout << "Animated shutter L1 vs independent samples " << error << ", frozen " << frozen << '\n';
    if (!(error < 0.00005 && frozen > 0.02))
        throw std::runtime_error("Shutter integration differs from independent path samples");
    const std::array names{"before","cut","after"};
    for (size_t i = 0; i < names.size(); ++i) {
        const auto output = read(dir,"take/frame-00000"+std::to_string(i),8);
        if (output.firstSample != 103 || output.subframes != 4 || output.seed != 237)
            throw std::runtime_error("Sample range changed during the take");
        if (i && delta(output,read(dir,"chunk/frame-00000"+std::to_string(i),8)) > 1e-6)
            throw std::runtime_error("Restart changed frame time, numbering or sequence");
        const double diff = delta(output,read(dir,names[i],8));
        std::cout << names[i] << " closed shutter L1 " << diff << '\n';
        if (diff > 0.00001) throw std::runtime_error("Path sample sequence crosses output frames");
    }
    const double portable = delta(read(dir,"portable",4,64,64),read(dir,"progressive",4,64,64));
    if (portable > 1e-6) throw std::runtime_error("Software exposure differs from progressive reference");
    return 0;
}

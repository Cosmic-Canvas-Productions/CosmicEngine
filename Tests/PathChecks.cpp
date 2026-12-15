#include "LinearCapture.hpp"
#include <algorithm>
#include <iostream>

int checkPaths(const std::string& prefix) {
    auto load = [&](const char* name, uint32_t samples) {
        LinearCapture frame(prefix + "-" + name + ".exr", 384, 216);
        if (frame.samples != samples || frame.componentSize != 4u)
            throw std::runtime_error("Incorrect progressive sample count or precision");
        return frame;
    };
    auto base = load("base", 16), batched = load("batched", 16), gain = load("gain", 16);
    auto fine = load("fine", 64), target = load("reference", 256), direct = load("direct", 128);
    auto lens = load("lens", 16);
    const auto count = base.rgb.size();
    double batching = 0, exposure = 0, coarseError = 0, fineError = 0, defocus = 0, indirect = 0;
    for (size_t i = 0; i < count; ++i) {
        const auto luma = LinearCapture::luma;
        batching += luma(glm::abs(base.rgb[i] - batched.rgb[i]));
        exposure += luma(glm::abs(2.f * batched.rgb[i] - gain.rgb[i]));
        coarseError += std::abs(luma(base.rgb[i] - target.rgb[i]));
        fineError += std::abs(luma(fine.rgb[i] - target.rgb[i]));
        defocus += std::abs(luma(lens.rgb[i] - base.rgb[i]));
        indirect += luma(target.rgb[i] - direct.rgb[i]);
    }
    std::cout << "Path error vs independent 256 spp, 16 spp " << coarseError / count << ", 64 spp "
              << fineError / count << ", indirect gain " << indirect / count << ", batch error " << batching / count
              << ", gain error " << exposure / count << ", lens change " << defocus / count << '\n';
    if (batching / count > 0.00001 || exposure / count > 0.00001 || gain.gain != 2 * base.gain)
        throw std::runtime_error("Sample grouping, camera gain or tone mapping leaked into the transport estimate");
    if (fineError > 0.78 * coarseError || indirect / count < 0.006 || defocus / count < 0.002)
        throw std::runtime_error("Missing convergence, bounced light or aperture response");
    return 0;
}

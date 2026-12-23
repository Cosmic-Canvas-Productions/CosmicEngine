#include "LinearCapture.hpp"

#include <iostream>

namespace {
auto visibility(const std::string& base, int frame) {
    auto pixels = LinearCapture(base+"/frame-"+std::to_string(1000000+frame).substr(1)+".exr",451,257).rgb;
    for (auto v : pixels)
        if (v.x < 0 || v.x > 1.001f || v.y != v.x || v.z != v.x)
            throw std::runtime_error("Solar debug view is not a scalar visibility");
    return pixels;
}

bool partial(float v) { return v > 0.02f && v < 0.98f; }

void compare(const std::string& name, double edgeLimit, double travelLimit, double flickerLimit=0.155) {
    double sum = 0, edge = 0, travel = 0, change = 0;
    size_t count = 0, edges = 0, moving = 0, differences = 0;
    std::vector<double> prior;
    for (int frame = 14; frame < 26; ++frame) {
        const auto image = visibility(name+"-filtered-sun",frame);
        const auto target = visibility(name+"-sun-reference",frame);
        const auto past = visibility(name+"-sun-reference",frame-4);
        std::vector<double> current(image.size());
        for (size_t i = 0; i < image.size(); ++i) {
            const double error = current[i] = double(image[i].x) - target[i].x;
            sum += std::abs(error);
            ++count;
            if (partial(target[i].x) || partial(past[i].x)) {
                edge += std::abs(error);
                ++edges;
                if (!prior.empty()) {
                    const double step = error-prior[i];
                    change += step*step;
                    ++differences;
                }
            }
            if (std::abs(past[i].x-target[i].x) > 0.2f) {
                travel += std::abs(error);
                ++moving;
            }
        }
        prior.swap(current);
    }
    const bool animated = travelLimit > 0;
    if (edges < 1000 || (animated && moving < 500) || !differences)
        throw std::runtime_error("Not enough penumbra samples");
    const double rms = std::sqrt(change/differences);
    const double lag = moving ? travel/moving : 0;
    std::cout << name << " visibility MAE " << sum/count << ", penumbra " << edge/edges
              << ", travel " << lag << " over " << moving << " samples, residual RMS " << rms << '\n';
    if (!(sum/count < 0.006 && edge/edges < edgeLimit && (!animated || lag < travelLimit) && rms < flickerLimit))
        throw std::runtime_error("Excessive shadow lag, blur or flicker in "+name);
}

void compareLighting(const std::string& dir) {
    const auto now = visibility(dir+"/fast-sun-reference",25);
    const auto earlier = visibility(dir+"/fast-sun-reference",21);
    const LinearCapture reference(dir+"/reference.exr",451,257);
    if (reference.samples != 256) throw std::runtime_error("Expected 256 samples per pixel");
    for (const std::string name : {"native","upscaled"}) {
        const LinearCapture image(dir+"/"+name+".exr",451,257);
        if (image.samples || image.gain != reference.gain)
            throw std::runtime_error("Mismatched moving-sun exposure");
        size_t count = 0;
        double total = 0, bias = 0;
        for (size_t i = 0; i < now.size(); ++i) {
            if (std::abs(now[i].x-earlier[i].x) <= 0.2f) continue;
            const double error = std::log2((0.002+LinearCapture::luma(image.rgb[i])) /
                                           (0.002+LinearCapture::luma(reference.rgb[i])));
            total += std::abs(error);
            bias += earlier[i].x > now[i].x ? error : -error;
            ++count;
        }
        if (count < 350) throw std::runtime_error("Insufficient contrast in sunlight reference");
        std::cout << name << " moving-shadow lighting MAE " << total/count << " stops, lag " << bias/count
                  << " over " << count << " pixels\n";
        if (total/count > (name == "native" ? 0.70 : 0.96) || std::abs(bias)/count > 0.66)
            throw std::runtime_error("Antialiasing retained a moving shadow");
    }
}
} // namespace

int checkPenumbra(const std::string& dir) {
    compare(dir+"/fast",0.08,0.09);
    compare(dir+"/slow",0.08,0.11);
    compare(dir+"/cloth",0.11,0.10);
    compare(dir+"/casters",0.055,0.042,0.090);
    // A held camera should spend more rays on a soft shadow boundary
    // even when nothing else moves. Measure flicker against the disk integral.
    compare(dir+"/still",0.04,0,0.015);
    compareLighting(dir);
    return 0;
}

#include "LinearCapture.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>

namespace {
struct Difference {
    double signedEnergy{}, error{}, stops{};
    uint32_t count{}, outliers{};
    void add(glm::vec3 sample, glm::vec3 expected) {
        const double a = LinearCapture::luma(sample);
        const double b = LinearCapture::luma(expected);
        if (a < 0) throw std::runtime_error("Negative raster luminance");
        const auto delta = std::abs(std::log2((a+.002)/(b+.002)));
        signedEnergy += a-b;
        error += LinearCapture::luma(glm::abs(sample-expected));
        stops += delta;
        outliers += delta > .25;
        ++count;
    }
};

void study(const std::string& base, bool close) {
    const LinearCapture adaptive(base+".exr",480,270);
    const LinearCapture dense(base+"-dense.exr",480,270);
    const LinearCapture fixed(base+"-fixed.exr",480,270);
    Difference actual, baseline;
    double energy = 0;
    for (size_t i = 0; i < dense.rgb.size(); ++i) {
        const double y = LinearCapture::luma(dense.rgb[i]);
        // Exclude the very bright visible emitters and the black sky.
        // Neither integrates light from the lamps.
        if (y <= .0005 || y >= 10) continue;
        actual.add(adaptive.rgb[i],dense.rgb[i]);
        baseline.add(fixed.rgb[i],dense.rgb[i]);
        energy += y;
    }
    if (actual.count < 54000 || energy < 500)
        throw std::runtime_error("Missing mesh-light response");
    std::cout << base << " flux drift " << actual.signedEnergy/energy << ", relative RGB L1 "
              << actual.error/energy << " (fixed " << baseline.error/energy << "), mean delta "
              << actual.stops/actual.count << " stops, fraction beyond 1/4 stop "
              << double(actual.outliers)/actual.count << '\n';
    if (std::abs(actual.signedEnergy) > .016*energy || actual.error > (close ? .035 : .024)*energy ||
        actual.error > .92*baseline.error || actual.stops > .035*actual.count ||
        actual.outliers > (close ? .012 : .003)*actual.count)
        throw std::runtime_error("Raster mesh-light projection no longer agrees with dense triangle integration");
}
} // namespace

int checkRasterLights(const std::string& prefix) {
    for (std::string name : {"arcade","lamp","wet","textile"}) study(prefix+"-"+name,name == "lamp");
    return 0;
}

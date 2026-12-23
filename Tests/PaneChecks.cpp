#include "LinearCapture.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>

namespace {
using Image = LinearCapture;
using V = glm::dvec3;

// Independent scalar ray splitting. Walk successive interface encounters
// instead of using the geometric series evaluated by the shader.
V walk(double cosine, double eta, double depth) {
    double angle = std::acos(cosine), refracted = std::asin(std::sin(angle)/eta);
    double r = 0;
    if (eta != 1) {
        double s = std::sin(angle-refracted)/std::sin(angle+refracted);
        double p = std::tan(angle-refracted)/std::tan(angle+refracted);
        r = 0.5*(s*s+p*p);
    }
    const double factor = std::exp(-depth/std::cos(refracted));
    V result(r,0,0);
    double power = 1-r;
    for (unsigned leg = 0; leg < 16000 && power > 1e-13; ++leg) {
        result.z += power*(1-factor);
        power *= factor;
        result[(leg+1)&1] += power*(1-r);
        power *= r;
    }
    return result;
}

void checkChart(const std::string& path) {
    Image image(path,320,128);
    const double depths[]{0,0.08,1.05,5.25};
    double worst = 0, mean = 0;
    for (unsigned y = 0; y < 128; ++y) {
        for (unsigned x = 0; x < 320; ++x) {
            V reference = walk((double(x)+0.5)/320,1+double(y%32)/16,depths[y/32]);
            V delta = glm::abs(reference-V(image.rgb[y*320+x]));
            worst = std::max({worst,delta.x,delta.y,delta.z});
            mean += delta.x+delta.y+delta.z;
        }
    }
    mean /= 3*image.rgb.size();
    std::cout << "Glass energy mean error " << mean << ", peak " << worst << '\n';
    if (worst > 0.0015 || mean > 0.00015) throw std::runtime_error("Incorrect thin dielectric response");
}

void checkWindow(const std::string& prefix) {
    const auto load = [&](const char* name) { return Image(prefix+"-"+name+".exr",384,216); };
    auto visible = load("vis"), clear = load("clear"), half = load("half");
    auto gbuffer = load("gbuf"), forward = load("forward");
    auto hardware = load("hw"), software = load("sw");
    const auto room = load("room"), dim = load("dim"), reference = load("rear");
    double measured = 0, expected = 0, error = 0, environmentError = 0, dimError = 0;
    double total = 0, attenuation = 0, outside = 0, primary = 0, geometry = 0, transmission = 0;
    double gError = 0, fError = 0;
    unsigned covered = 0, mismatches = 0;
    for (unsigned y = 0; y < 216; ++y) {
        for (unsigned x = 0; x < 384; ++x) {
            size_t i = y*384+x;
            const auto v = hardware.rgb[i], sw = software.rgb[i];
            if (glm::any(glm::greaterThan(glm::abs(v-sw),glm::vec3(0.002f)))) ++mismatches;
            if (v.x == 0) {
                outside += Image::luma(glm::abs(clear.rgb[i]-half.rgb[i]));
                continue;
            }
            ++covered;
            // Measured on the -Z windows of the courtyard. The camera is
            // perpendicular to the window and every pane is a single sheet.
            double width = std::tan(glm::radians(20.0))/108;
            double dx = (x+0.5-192)*width, dy = (y+0.5-108)*width;
            double cosine = 1/std::sqrt(1+dx*dx+dy*dy);
            auto model = walk(cosine,1.52,0.006*3);
            geometry += std::abs(v.x-model.x) + std::abs(v.y-model.y);
            transmission += std::abs(v.z-model.y);
            double rear = Image::luma(clear.rgb[i]);
            total += rear;
            const auto current = Image::luma(room.rgb[i]), target = Image::luma(reference.rgb[i]);
            measured += current;
            expected += target;
            error += std::abs(current-target);
            environmentError += std::abs(rear-target);
            dimError += std::abs(Image::luma(dim.rgb[i])-current*std::exp2(-1/cosine));
            attenuation += std::abs(Image::luma(half.rgb[i]) - rear*std::exp2(-1/cosine));
            primary += Image::luma(visible.rgb[i]);
            gError += Image::luma(glm::abs(visible.rgb[i]-gbuffer.rgb[i]));
            fError += Image::luma(glm::abs(visible.rgb[i]-forward.rgb[i]));
        }
    }
    std::cout << "Visible panes " << covered << ", hardware/software outliers " << mismatches
              << ", interface " << geometry/std::max(1u,covered) << ", beam " << transmission/std::max(1u,covered)
              << ", attenuation " << attenuation/std::max(1.,total) << ", beyond windows " << outside
              << ", forward " << fError/std::max(1.,primary) << ", G-buffer " << gError/std::max(1.,primary) << '\n';
    if (covered < 32000 || covered > 34000 || mismatches > 15 || geometry > covered*0.0008 || transmission > covered*0.0008 ||
        total < 4000 || primary < 5000 || outside > 2 || attenuation > 0.002*total ||
        fError > 0.015*primary || gError > 0.003*primary)
        throw std::runtime_error("Window transport, blending or visibility regression");
    std::cout << "Through glass at EV 11, unoccluded " << total << ", raster " << measured
              << ", path traced " << expected << ", relative attenuation error " << dimError/measured << '\n';
    if (reference.samples < 192 || expected < 10 || measured < .25*expected || measured > 2*expected ||
        error > .05*environmentError || dimError > .002*measured)
        throw std::runtime_error("Occluded sky or attenuation behind the window regressed");
}

// The 12 mm air gaps cause parallax. Some pixels under the grille see
// fewer than three panes. Infer the intersection count independently
// from beam transmittance and the attenuated opaque receiver.
void checkStack(const std::string& prefix) {
    auto load = [&](const char* name) { return Image(prefix+"-"+name+".exr",384,216); };
    auto hardware = load("triple"), software = load("triple-sw");
    auto clear = load("clear"), dark = load("stack"), manual = load("stack-direct");
    auto reference = load("path"), estimated = load("cache");
    std::array<unsigned,4> count{};
    unsigned outliers = 0, differences = 0;
    double total = 0, estimate = 0, error = 0;
    for (unsigned y = 0; y < 216; ++y) {
        for (unsigned x = 0; x < 384; ++x) {
            auto i = y*384+x;
            const auto beam = hardware.rgb[i];
            if (glm::any(glm::greaterThan(glm::abs(beam-software.rgb[i]),glm::vec3(0.002f)))) ++differences;
            if (manual.rgb[i] != dark.rgb[i]) throw std::runtime_error("Pane order differs with indirect draws");
            double width = std::tan(glm::radians(20.0))/108;
            double dx = (x+0.5-192)*width, dy = (y+0.5-108)*width;
            double cosine = 1/std::sqrt(1+dx*dx+dy*dy);
            double rear = Image::luma(clear.rgb[i]), shaded = Image::luma(dark.rgb[i]);
            double transmittance = walk(cosine,1.52,0.006*3).y;
            double observed = beam.x > 0 ? std::log(std::max(1e-8,double(beam.z)))/std::log(transmittance) : 0.;
            auto sheets = int(std::round(observed));
            if (sheets < 0 || sheets > 3 || std::abs(sheets-observed)>0.02 ||
                std::abs(shaded-rear*std::exp2(-sheets/cosine)) > 0.0003*rear + 1e-7) {
                ++outliers;
                continue;
            }
            ++count[sheets];
            if (sheets == 0) continue;
            double path = Image::luma(reference.rgb[i]), gi = Image::luma(estimated.rgb[i]);
            total += path;
            estimate += gi;
            error += std::abs(std::log2((0.01+gi)/(0.01+path)));
        }
    }
    error /= std::max(1u,count[1]+count[2]+count[3]);
    std::cout << "Coverage per pane count " << count[0] << ", " << count[1] << ", " << count[2] << ", " << count[3]
              << ", beam and raster outliers " << outliers << ", traversal differences " << differences
              << ", reflection energy ratio " << estimate/std::max(1.,total) << ", mean error " << error << " stops\n";
    if (outliers > 20 || differences > 12 || count[1] < 500 || count[2] < 500 || count[3] < 30000 ||
        reference.samples < 128 || total < 2200 || total > 5000 || estimate < 0.8*total || estimate > 1.2*total || error > 0.46)
        throw std::runtime_error("Stacked window transport regression");
}
} // namespace

int checkPanes(const std::string& prefix) {
    checkChart(prefix+"-chart.exr");
    checkWindow(prefix);
    checkStack(prefix);
    return 0;
}

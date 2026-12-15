#include "LinearCapture.hpp"

#include <algorithm>
#include <iostream>

int checkTracking(const std::string& directory) {
    for (std::string shot : {"hall","wet","lamps"}) {
        auto load = [&](const char* variant) {
            return LinearCapture(directory+"/"+shot+"-"+variant+".exr",448,252);
        };
        auto live = load("live"), reference = load("ref"), velocity = load("motion");
        if (reference.samples != 512 || live.samples || live.gain != reference.gain)
            throw std::runtime_error("Mismatched motion study exposures or samples");
        double power = 0, target = 0, error = 0, absolute = 0, moving = 0, subject = 0;
        for (size_t i = 0; i < live.rgb.size(); ++i) {
            double a = LinearCapture::luma(live.rgb[i]), b = LinearCapture::luma(reference.rgb[i]);
            double stops = std::abs(std::log2((a+0.002)/(b+0.002)));
            power += a;
            target += b;
            error += stops;
            absolute += LinearCapture::luma(glm::abs(live.rgb[i]-reference.rgb[i]));
            // The camera is fixed and unjittered in the velocity pass.
            // Isolate the moving material from the static background.
            auto v = velocity.rgb[i];
            if (v.b > 0.01f && std::max(std::abs(v.r-v.b),std::abs(v.g-v.b)) > 0.009f) {
                ++moving;
                subject += stops;
            }
        }
        if (!(moving > 0 && target > 0)) throw std::runtime_error("Empty tracking comparison");
        error /= live.rgb.size();
        absolute /= target;
        subject /= moving;
        std::cout << shot << " flux ratio " << power/target << ", normalized L1 " << absolute
                  << ", mean error in stops " << error << ", moving " << subject << " over " << moving << " px\n";
        if (!(target > 0 && moving > 3000 && std::abs(power/target-1) < 0.05 &&
              error < (shot == "hall" ? 0.28 : 0.235) && absolute < (shot == "lamps" ? 0.14 : 0.11) &&
              subject < (shot == "hall" ? 0.47 : 0.255)))
            throw std::runtime_error("Moving surface or shadow history failed for "+shot);
    }
    return 0;
}

// A sequence catches unstable edges that a last-frame comparison misses.
// Compute residuals against each frame's own 4x4 box average. Subtracting
// residuals, rather than raw frames, removes true motion in the scene.
int checkTemporalHDR(const std::string& directory) {
    constexpr uint32_t w = 384, h = 216, samples = 4;
    constexpr int first = 8, frames = 30;
    auto display = [](double x) { return std::sqrt(x/(.18+x)); };
    auto square = [](double x) { return x*x; };
    for (int start : {247,791}) {
        std::vector<double> reference(w*h), prior(w*h);
        double energy = 0, absolute = 0, drift = 0, errors = 0, temporal = 0;
        double brightError = 0, brightDelta = 0, highlights = 0, pairs = 0;
        for (int frame = first; frame < frames; ++frame) {
            auto path = [&](const char* key) {
                return directory+"/"+key+std::to_string(start)+"/frame-000"+std::to_string(start+frame)+".exr";
            };
            const LinearCapture live(path("live"),w,h), super(path("ref"),w*samples,h*samples);
            if (live.samples || super.samples || live.gain != super.gain)
                throw std::runtime_error("Mismatched temporal reference");
            double power = 0, target = 0;
            for (uint32_t y = 0; y < h; ++y) {
                for (uint32_t x = 0; x < w; ++x) {
                    const auto i = size_t(y)*w+x;
                    double sum = 0;
                    for (uint32_t v = y*samples; v < (y+1)*samples; ++v)
                        for (uint32_t u = x*samples; u < (x+1)*samples; ++u)
                            sum += LinearCapture::luma(super.rgb[size_t(v)*super.width+u]);
                    reference[i] = sum/(samples*samples);
                    target += reference[i];
                    power += LinearCapture::luma(live.rgb[i]);
                }
            }
            energy += target;
            drift += std::abs(power/target-1);
            for (uint32_t y = 0; y < h; ++y) {
                for (uint32_t x = 0; x < w; ++x) {
                    const auto i = size_t(y)*w+x;
                    double peak = 0;
                    for (auto v = y ? y-1 : y; v <= std::min(h-1,y+1); ++v)
                        for (auto u = x ? x-1 : x; u <= std::min(w-1,x+1); ++u)
                            peak = std::max(peak,reference[size_t(v)*w+u]);
                    const double a = LinearCapture::luma(live.rgb[i]);
                    const double residual = display(a)-display(reference[i]);
                    const double delta = residual-prior[i];
                    absolute += std::abs(a-reference[i]);
                    errors += square(residual);
                    if (frame > first) temporal += square(delta);
                    if (peak > .9) {
                        ++highlights;
                        brightError += square(residual);
                        if (frame > first) {
                            ++pairs;
                            brightDelta += square(delta);
                        }
                    }
                    prior[i] = residual;
                }
            }
        }
        const bool distant = start == 791;
        const double count = frames-first;
        const double edge = std::sqrt(brightError/highlights), flicker = std::sqrt(brightDelta/pairs);
        const double rms = std::sqrt(errors/(count*w*h)), delta = std::sqrt(temporal/((count-1)*w*h));
        std::cout << "Temporal HDR " << start << ", normalized L1 " << absolute/energy
                  << ", mean energy error " << drift/count << ", display RMS " << rms
                  << ", temporal RMS " << delta << ", highlight RMS " << edge
                  << ", temporal highlight RMS " << flicker << '\n';
        if (!(energy > 0 && pairs > 500 && absolute < .178*energy && drift/count < .088 &&
              rms < (distant ? .020 : .027) && delta < (distant ? .020 : .030) &&
              edge < (distant ? .18 : .082) && flicker < (distant ? .226 : .089)))
            throw std::runtime_error("Temporal highlights diverged from supersampled sequence");
    }
    return 0;
}

// The direct footprint crosses the balcony column rapidly. Noise in the
// unlit arcade and a lingering bright beam have different signatures.
int checkMovingLights(const std::string& directory) {
    for (std::string frame : {"80","488","620","675","800"}) {
        const auto base = directory+"/"+frame+"-";
        const LinearCapture live(base+"live.exr",641,361), reference(base+"ref.exr",641,361);
        if (reference.samples != 512 || live.samples || live.gain != reference.gain)
            throw std::runtime_error("Mismatched moving light exposures or sample counts");
        double target = 0, error = 0, tail = 0, energy = 0, absolute = 0, peak = 0, refPeak = 0;
        for (size_t i = 0; i < live.rgb.size(); ++i) {
            const double a = LinearCapture::luma(live.rgb[i]), b = LinearCapture::luma(reference.rgb[i]);
            const double stops = std::abs(std::log2((a+.002)/(b+.002)));
            target += b;
            energy += a;
            absolute += std::abs(a-b);
            peak = std::max(peak,a);
            refPeak = std::max(refPeak,b);
            error += stops;
            if (stops > 1) ++tail;
        }
        error /= live.rgb.size();
        tail /= live.rgb.size();
        std::cout << "Moving light frame " << frame << " mean error " << error
                  << " stops, " << 100*tail << "% over one stop, normalized L1 " << absolute/target
                  << ", energy ratio " << energy/target << ", peak " << peak << " vs " << refPeak << '\n';
        // A log-error mean can hide an arbitrarily bright isolated sample.
        // Also bound the brightest pixel and linear HDR error before tone mapping.
        if (!(target > 0 && error < (frame == "80" ? .19 : .25) && tail < .024 &&
              peak < 1.6*refPeak && energy > .885*target && energy < 1.10*target &&
              absolute < (frame == "488" ? .075 : .183)*target))
            throw std::runtime_error("Flashlight motion diverged from reference on frame "+frame);
    }
    return 0;
}

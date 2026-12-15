#include "LinearCapture.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <numbers>

namespace {
constexpr int columns = 24, rows = 12, tile = 16;
constexpr int width = columns*tile, height = rows*tile;
constexpr double metalF0 = 0.72;

// Independent double-precision reference. Draw uniformly over the stretched
// reflection cap (Dupuy and Benyoub 2023) instead of warping a disk as in
// the production bake. G2/G1 remains after the half-vector PDF cancels.
glm::dvec2 capIntegral(double nv, double rough, unsigned count) {
    const double alpha = rough*rough;
    const auto smith = [alpha](double n) { return std::hypot(n,alpha*std::sqrt(std::max(0.,1-n*n))); };
    const double vx = std::sqrt(1-nv*nv), sv = smith(nv);
    const double sx = alpha*vx/sv, sz = nv/sv;
    glm::dvec2 total(0);
    // Golden-angle equal-area spiral in the spherical cap.
    constexpr double turn = 2*std::numbers::pi_v<double>*(2-std::numbers::phi_v<double>);
    for (unsigned j = 0; j < count; ++j) {
        const double z = 1-(1+sz)*(j+0.5)/count;
        const double r = std::sqrt(1-z*z);
        const double hX = alpha*(sx+r*std::cos(j*turn));
        const double hY = alpha*r*std::sin(j*turn);
        const double hZ = sz+z;
        const double inv = 1/std::sqrt(hX*hX+hY*hY+hZ*hZ);
        const double vh = std::clamp((vx*hX+nv*hZ)*inv,0.,1.);
        const double nl = 2*vh*hZ*inv-nv;
        if (nl <= 0) continue;
        const double g = nl*(nv+sv)/(nl*sv + nv*smith(nl));
        total.x += g;
        total.y += g*std::pow(1-vh,5.);
    }
    return total/double(count);
}

double meanReflectance(double rough) {
    constexpr unsigned steps = 128;
    double sum = 0;
    for (unsigned i = 0; i < steps; ++i) {
        const double nv = (i+0.5)/steps;
        sum += 2*nv*capIntegral(nv,rough,4096).x;
    }
    return sum/steps;
}

double conductor(double nv, double rough, double mean) {
    const auto single = capIntegral(nv,rough,65536);
    constexpr double average = metalF0+(1-metalF0)/21;
    const double multiple = average*average*mean/(1-average*(1-mean));
    return metalF0*single.x + (1-metalF0)*single.y + multiple*(1-single.x);
}
} // namespace

int checkFurnace(const std::string& prefix) {
    const LinearCapture energy(prefix+"-furnace.exr",width,height);
    const LinearCapture reciprocal(prefix+"-reciprocity.exr",width,height);
    glm::dvec3 maxError(0), average(0);
    double maxSwap = 0, singleLoss = 0;
    for (int row = 0; row < rows; ++row) {
        const double rough = 0.08 + 0.92*row/(rows-1);
        const double mean = meanReflectance(rough);
        if (row == rows-1) singleLoss = 1-capIntegral(1,rough,65536).x;
        for (int col = 0; col < columns; ++col) {
            glm::dvec3 measured(0);
            for (int y = 0; y < tile; ++y) {
                for (int x = 0; x < tile; ++x) {
                    const auto i = (row*tile+y)*width+col*tile+x;
                    const auto j = (row*tile+x)*width+col*tile+y;
                    measured += glm::dvec3(energy.rgb[i]);
                    const auto a = glm::dvec3(reciprocal.rgb[i]), b = glm::dvec3(reciprocal.rgb[j]);
                    if (glm::any(glm::lessThan(a,glm::dvec3(0))))
                        throw std::runtime_error("Negative BRDF");
                    maxSwap = std::max(maxSwap,glm::length(a-b)/std::max(1e-6,glm::length(a+b)*0.5));
                }
            }
            const double t = double(col)/(columns-1);
            const double nv = 0.01+0.99*t*t;
            const glm::dvec3 target(1,1,conductor(nv,rough,mean));
            const auto delta = glm::abs(measured/double(tile*tile)-target);
            average += delta;
            maxError = glm::max(maxError,delta);
        }
    }
    average /= double(columns*rows);
    std::cout << "GGX single loss at roughness one " << singleLoss
              << ", furnace MAE " << average.x << ", " << average.y << ", " << average.z
              << ", peak " << maxError.x << ", " << maxError.y << ", " << maxError.z
              << ", relative swap error " << maxSwap << '\n';
    if (std::abs(singleLoss-std::log(2.)) > 1e-4 ||
        glm::any(glm::greaterThan(average,glm::dvec3(0.0025))) ||
        glm::any(glm::greaterThan(maxError,glm::dvec3(0.012))) || maxSwap > 0.004)
        throw std::runtime_error("GGX energy or Helmholtz reciprocity regression");
    return 0;
}

// Independent projected-area quadrature. Integrate both angles explicitly
// so a bug in the baker's clipped-cosine antiderivative cannot cancel.
namespace {
struct Fibers {
    static constexpr int rings = 128, azimuths = 192;
    static constexpr double pi = std::numbers::pi_v<double>;
    double exponent;
    std::array<double,rings> areas;
    std::array<double,azimuths> angles;
    explicit Fibers(double rough) : exponent(1/rough) {
        for (int j = 0; j < azimuths; ++j) angles[j] = std::cos(pi*(j+0.5)/azimuths);
        for (int i = 0; i < rings; ++i) areas[i] = area((i+0.5)/rings);
    }
    double area(double mu) const {
        const double s = std::sqrt(1-mu*mu);
        double total = 0;
        for (int i = 0; i < rings; ++i) {
            const double n = (i+0.5)/rings;
            const double b = s*std::sqrt(1-n*n);
            double sum = 0;
            for (double c : angles) sum += std::max(mu*n + b*c,0.);
            total += sum*std::pow(1-n*n,0.5*exponent);
        }
        return total*(2+exponent)/(rings*azimuths);
    }
    double albedo(double nv) const {
        const double av = area(nv);
        double total = 0;
        for (int i = 0; i < rings; ++i) {
            const double nl = (i+0.5)/rings;
            const double g2 = 1/(av/nv + areas[i]/nl - 1);
            const double x = std::sqrt((1-nv*nv)*(1-nl*nl));
            double sum = 0;
            for (double c : angles) {
                const double nh = (nv+nl)/std::sqrt(2*(1+nv*nl+x*c));
                sum += std::pow(std::max(0.,1-nh*nh),0.5*exponent);
            }
            total += g2*sum;
        }
        return total*(2+exponent)/(4*nv*rings*azimuths);
    }
};

void checkLeafOptics(const std::string& prefix) {
    // Independent hyperbolic solution of the two-flux equations.
    // Normalize by cosh to stay finite as optical thickness increases.
    const LinearCapture chart(prefix+"-optics.exr",width,height);
    double peak = 0, mean = 0;
    for (int y = 0; y < height; ++y) {
        const double q = double(y)/(height-1);
        for (int x = 0; x < width; ++x) {
            const double r = double(x)/(width-1);
            double front = r, back = 0;
            if (r == 1 || q == 1) {
                front = 1-q;
                back = q;
            } else if (r > 0 && q > 0) {
                const double a = 0.5*(1/r+r);
                const double b = std::sqrt(a*a-1);
                const double depth = b*(1/q-1);
                const double t = std::tanh(depth);
                const double denominator = a*t+b;
                front = t/denominator;
                back = depth > 80 ? 0 : b/(denominator*std::cosh(depth));
            }
            const auto response = glm::dvec3(chart.rgb[y*width+x]);
            const auto expected = glm::dvec3(front,back,1-front-back);
            const double error = glm::length(response-expected);
            if (!std::isfinite(error) || glm::any(glm::lessThan(response,glm::dvec3(-1e-5))))
                throw std::runtime_error("Invalid leaf reflection or transmission");
            peak = std::max(peak,error);
            mean += error;
        }
    }
    mean /= width*height;
    std::cout << "Leaf slab mean RGB error " << mean << ", peak " << peak << '\n';
    if (peak > 0.0015 || mean > 0.0004)
        throw std::runtime_error("Two-flux slab disagrees with hyperbolic solution");
}

void sheetChart(const std::string& prefix, bool leaf) {
    const LinearCapture chart(prefix+"-furnace.exr",width,height);
    const LinearCapture swap(prefix+"-reciprocity.exr",width,height);
    double peak = 0, avg = 0, transmission = 0, difference = 0;
    for (int y = 0; y < rows; ++y) {
        const double rough = 0.08 + 0.92*y/(rows-1);
        const Fibers cloth(rough);
        const double mean = meanReflectance(rough);
        for (int x = 0; x < columns; ++x) {
            const double t = double(x)/(columns-1);
            const double nv = 0.01+0.99*t*t;
            const auto response = capIntegral(nv,rough,32768);
            constexpr double f = 0.04+0.96/21;
            const double ms = f*f*mean/(1-f*(1-mean));
            const double ggx = 0.04*response.x+0.96*response.y + ms*(1-response.x);
            const double expected = leaf ? 0.5*(1-ggx) : 0.5*(1-0.16*ggx-0.84*0.54*cloth.albedo(nv));
            glm::dvec3 value(0);
            for (int j = 0; j < tile; ++j) {
                for (int i = 0; i < tile; ++i) {
                    const auto a = (tile*y+j)*width+x*tile+i;
                    const auto b = (tile*y+i)*width+x*tile+j;
                    value += glm::dvec3(chart.rgb[a]);
                    auto u = glm::dvec3(swap.rgb[a]), v = glm::dvec3(swap.rgb[b]);
                    difference = std::max(difference,glm::length(u-v)/std::max(1e-6,glm::length(u+v)*0.5));
                }
            }
            value /= double(tile*tile);
            peak = std::max(peak,std::abs(value.r-1));
            avg += std::abs(value.r-1);
            transmission = std::max(transmission,std::abs(value.b-expected));
            if (std::abs(value.r-value.g-value.b) > 0.001)
                throw std::runtime_error("Sheet energy and hemispherical components disagree");
        }
    }
    avg /= rows*columns;
    std::cout << (leaf ? "Leaf" : "Textile") << " furnace MAE " << avg << ", peak " << peak << ", peak transmission error "
              << transmission << ", relative swap error " << difference << '\n';
    if (peak > 0.012 || avg > 0.0025 || transmission > 0.005 || difference > 0.004)
        throw std::runtime_error("Thin sheet energy or reciprocity regression");
}
} // namespace

int checkSheets(const std::string& prefix) {
    sheetChart(prefix,false);
    sheetChart(prefix+"-leaf",true);
    checkLeafOptics(prefix);
    auto load = [&](std::string suffix) { return LinearCapture(prefix+"-"+suffix+".exr",384,216); };
    const auto mask = load("mask"), dense = load("none"), half = load("half"), full = load("full");
    const auto forward = load("forward"), gbuffer = load("gbuffer");
    double change = 0, outside = 0, linear = 0, gain = 0, forwardError = 0, deferredError = 0;
    int count = 0, brighter = 0;
    for (size_t i = 0; i < mask.rgb.size(); ++i) {
        const auto a = dense.rgb[i], b = full.rgb[i], v = half.rgb[i];
        if (mask.rgb[i].b < 0.48f) {
            outside += glm::length(b-a);
            continue;
        }
        ++count;
        if (LinearCapture::luma(b-a) > 0.05) ++brighter;
        change += glm::length(b-a);
        gain += glm::length(v);
        linear += glm::length(v-0.5f*(a+b));
        forwardError += glm::length(v-forward.rgb[i]);
        deferredError += glm::length(v-gbuffer.rgb[i]);
    }
    std::cout << "Canopy " << count << " samples, " << brighter << " backlit, transmission mix error "
              << linear/std::max(change,1.) << ", outside " << outside << ", forward "
              << forwardError/std::max(1.,gain) << ", G-buffer " << deferredError/std::max(1.,gain) << '\n';
    if (count < 6000 || brighter < 3000 || change < 100 || outside > 0.01 ||
        linear > 0.002*change || forwardError > 0.08*gain || deferredError > 0.035*gain)
        throw std::runtime_error("Canopy coverage, transmission or raster paths disagree");
    return 0;
}

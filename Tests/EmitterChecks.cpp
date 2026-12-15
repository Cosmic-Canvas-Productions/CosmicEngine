#include "LinearCapture.hpp"
#include "../Samples/Renderer/Sponza.hpp"
#include <glm/gtc/constants.hpp>
#include <algorithm>
#include <iostream>

namespace {
using Image = LinearCapture;
using V = glm::dvec3;

// Signed vector area on the unit sphere. The integral of direction over
// a spherical polygon equals half the sum of oriented great-circle arcs.
// In this chart every triangle is in front of the receiver's tangent plane.
V integral(const cosmic::MeshLights& rig, const cosmic::PointLight& source, V axis, double distance) {
    const V p = V(source.position) + axis*(source.sourceRadius*distance);
    double projected = 0, solid = 0;
    for (const auto& t : std::span(rig.triangles).subspan(source.mesh.first,source.mesh.count)) {
        const auto origin = V(t.a)-p;
        if (glm::dot(origin,glm::cross(V(t.u),V(t.v))) >= 0) continue;
        const V v[]{glm::normalize(origin),glm::normalize(origin+V(t.u)),glm::normalize(origin+V(t.v))};
        double denominator = 1;
        V sum(0);
        for (int i = 0; i < 3; ++i) {
            const V a = v[i], b = v[(i+1)%3];
            const V cross = glm::cross(a,b);
            const double sine = glm::length(cross), cosine = glm::dot(a,b);
            denominator += cosine;
            if (sine > 1e-14) sum += cross*(std::atan2(sine,cosine)/sine);
        }
        projected += 0.5*glm::dot(sum,axis);
        solid += 2*std::atan2(std::abs(glm::dot(v[2],glm::cross(v[0],v[1]))),denominator);
    }
    return {projected*4.*source.intensity.r/source.mesh.area*0.001,projected,solid};
}

void checkChart(const std::string& path, double distance) {
    Sponza scene{sponza::Fabric::Off,-1,true};
    const auto rig = scene.emitters.build(*scene.scene,glm::vec3(1.63f,0.88f,0.32f)*450.f,18.f);
    if (rig.sources.size() != 22 || rig.triangles.size() != 8272)
        throw std::runtime_error("Missing Sponza emitting geometry");
    const Image chart(path,384,192);
    V sum(0), peak(0);
    for (unsigned y = 0; y < 12; ++y) {
        const double h = (y+0.5)/6-1, r = std::sqrt(1-h*h);
        for (unsigned x = 0; x < 24; ++x) {
            const double phi = 2*glm::pi<double>()*(x+0.25)/24;
            const auto& source = rig.sources[(y*24+x)%rig.sources.size()];
            const auto expected = integral(rig,source,V(r*std::cos(phi),h,r*std::sin(phi)),distance);
            V sample(0);
            for (unsigned j = 0; j < 16; ++j)
                for (unsigned i = 0; i < 16; ++i)
                    sample += V(chart.rgb[(16*y+j)*384+16*x+i]);
            auto error = glm::abs(sample/256.-expected)/expected;
            sum += error;
            peak = glm::max(peak,error);
        }
    }
    sum /= 288.;
    std::cout << distance << " radii, emitter mean relative error, irradiance " << sum.x << ", projected " << sum.y
              << ", solid angle " << sum.z << ", peak " << peak.x << ", " << peak.y << ", " << peak.z << '\n';
    if (glm::any(glm::greaterThan(sum,V(0.01))) || glm::any(glm::greaterThan(peak,V(0.05))))
        throw std::runtime_error("Mesh emitter density disagrees with geometric integral");
}

// The visible sides of the actual diffuser must agree for all three
// raster pipelines. Test integrated emission as well as receiver shading.
void checkPrimary(const std::string& prefix) {
    const Image vis(prefix+"-vis.exr",480,270);
    for (const auto* mode : {"forward","gbuf","vis"}) {
        const Image img(prefix+"-"+mode+".exr",480,270);
        unsigned bright = 0, mismatches = 0;
        double total = 0, error = 0;
        for (size_t i = 0; i < vis.rgb.size(); ++i) {
            double y = Image::luma(img.rgb[i]);
            if (y > 2.5) {
                ++bright;
                if (std::abs(y-3.748)>0.025 || std::abs(img.rgb[i].r/img.rgb[i].g-1.63/0.88) > 0.01)
                    throw std::runtime_error("Incorrect emitter luminance or color");
            }
            mismatches += (Image::luma(vis.rgb[i]) > 2.5) != (y > 2.5);
            total += y;
            error += Image::luma(glm::abs(img.rgb[i]-vis.rgb[i]));
        }
        std::cout << mode << " visible emitter pixels " << bright << ", coverage differences " << mismatches
                  << ", relative RGB L1 " << error/std::max(total,1.) << '\n';
        if (bright < 1200 || bright > 1450 || mismatches > 15 || total < 5000 || error > total*0.015)
            throw std::runtime_error("Mesh emitter changed with raster pipeline");
    }
}

void checkTransport(const std::string& prefix) {
    const Image reference(prefix+"-pt.exr",384,216), image(prefix+"-gi.exr",384,216);
    if (reference.samples < 128) throw std::runtime_error("Missing mesh emitter path samples");
    double total = 0, estimate = 0, error = 0, dim = 0, dimEstimate = 0;
    for (size_t i = 0; i < image.rgb.size(); ++i) {
        double r = Image::luma(reference.rgb[i]), e = Image::luma(image.rgb[i]);
        total += r;
        estimate += e;
        if (r < 1) {
            dim += r;
            dimEstimate += e;
        }
        error += std::abs(std::log2((e+0.01)/(r+0.01)));
    }
    error /= double(image.rgb.size());
    std::cout << "Lamp-only arcade, path mean " << total/image.rgb.size() << ", energy ratio " << estimate/total
              << ", indirect and midtones " << dimEstimate/dim << ", mean error " << error << " stops\n";
    if (total < 9000 || total > 16000 || estimate < 0.83*total || estimate > 1.15*total ||
        dim < 4000 || dimEstimate < 0.78*dim || dimEstimate > 1.22*dim || error > 0.22)
        throw std::runtime_error("Area light transport differs from reference");
}
} // namespace

int checkEmitters(const std::string& prefix) {
    checkChart(prefix+"-chart.exr",3.);
    checkChart(prefix+"-near.exr",1.1);
    checkPrimary(prefix);
    checkTransport(prefix);
    return 0;
}

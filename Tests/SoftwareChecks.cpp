#include "LinearCapture.hpp"
#include "ReferenceScene.hpp"

namespace {
constexpr int w = 320, h = 180;

void primary(const cosmic::test::ReferenceScene& scene, const std::string& prefix, int viewIndex) {
    using namespace cosmic::test;
    auto read = [&](std::string mode) {
        return LinearCapture(prefix + "-" + mode + std::to_string(viewIndex) + ".exr",w,h);
    };
    const auto hit = read("h"), identity = read("i"), caster = read("c");
    const auto view = FlyCamera::preset(viewIndex).view(0);
    const auto inverse = glm::inverse(cosmic::visibility::camera(view,float(w)/h,true));
    int hitCount = 0, depthErrors = 0, identityErrors = 0, uvErrors = 0, maskDifferences = 0;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t index = size_t(y)*w+x;
            const auto p = inverse * vec4((float(x)+0.5f)*2/w-1,(float(y)+0.5f)*2/h-1,0,1);
            const Ray ray(view.eye,glm::normalize(vec3(p)-view.eye*p.w));
            const auto id = identity.rgb[index];
            if (id.y < 0 || id.z < 0) throw std::runtime_error("Diagnostic ID overflow");
            const auto camera = hit.rgb[index], shadow = caster.rgb[index];
            maskDifferences += camera.x != shadow.x;
            for (bool shadowOnly : {false,true}) {
                Hit cpu{150.f};
                const auto gpu = shadowOnly ? shadow : camera;
                const bool valid = scene.closest(ray,cpu,shadowOnly);
                if (valid != (gpu.x > 0) || (valid && std::abs(gpu.x-cpu.distance) > 0.001f*cpu.distance + 0.0005f)) {
                    ++depthErrors;
                    continue;
                }
                if (!valid) continue;
                hitCount++;
                if (!shadowOnly && (std::abs(id.x) != float(cpu.packet+1) || (id.x > 0) != cpu.front ||
                    uint32_t(id.y) + 2048u*uint32_t(id.z) != cpu.triangle)) {
                    ++identityErrors;
                    continue;
                }
                uvErrors += glm::length(glm::vec2(gpu.y,gpu.z) - cpu.uv) > 0.005f;
            }
        }
    }
    std::cout << prefix << " camera " << viewIndex << ", " << hitCount << " hits, " << maskDifferences
              << " mask differences, errors in depth " << depthErrors << ", primitive or facing " << identityErrors
              << ", barycentrics " << uvErrors << '\n';
    // Accept a few silhouette, coplanar and shared-edge ties. Coordinates
    // are read in FP16 while the CPU uses independent world-space triangles.
    if (hitCount < w*h || depthErrors > 20 || identityErrors > 50 || uvErrors > 80)
        throw std::runtime_error("Ray geometry differs from independent triangle intersections");
}
} // namespace

int checkSoftware(const std::string& prefix) {
    const cosmic::test::ReferenceScene scene;
    for (int view = 1; view <= 3; ++view) primary(scene,prefix,view);
    return 0;
}

int compareBackends(const std::string& prefix) {
    for (const std::string name : {"paths","shadows","column","fog","volume","cache"}) {
        const auto sw = LinearCapture(prefix + "-sw-" + name + ".exr",193,109);
        const auto hw = LinearCapture(prefix + "-hw-" + name + ".exr",193,109);
        if (sw.gain != hw.gain || sw.samples != hw.samples) throw std::runtime_error("Mismatched sensor metadata");
        double power = 0, error = 0;
        int outliers = 0;
        for (size_t i = 0; i < sw.rgb.size(); ++i) {
            const auto a = sw.rgb[i], b = hw.rgb[i];
            const float distance = glm::length(a-b);
            const float magnitude = glm::length(glm::max(a,b));
            power += magnitude;
            error += distance;
            outliers += distance > 0.01f + 0.01f*magnitude;
        }
        std::cout << name << " software and hardware normalized error " << error / power << ", large errors "
                  << outliers << '/' << sw.rgb.size() << '\n';
        if (power < 1 || error > 0.01*power || outliers > 0.01*sw.rgb.size())
            throw std::runtime_error("Software transport diverges from hardware");
    }
    return 0;
}

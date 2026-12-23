#include "MotionProjection.hpp"
#include "../Samples/Renderer/Sponza.hpp"
#include "../Samples/Renderer/WindMotion.hpp"
#include <Renderer/Visibility.hpp>

#include <algorithm>
#include <chrono>
#include <iostream>

namespace {
constexpr int w = 448, h = 252;
using glm::vec2;
using glm::vec3;
using glm::vec4;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

std::vector<cosmic::Vertex> copyPose(const cosmic::RenderScene& scene) {
    auto v = scene.posedVertices();
    return {v.begin(),v.end()};
}

void validate(const Sponza& asset) {
    const auto& layout = *asset.deformation;
    const auto stream = asset.scene->posedVertices();
    for (const auto& p : asset.panels) {
        const auto* part = layout.section(p.primitive);
        const auto rest = layout.rest(p.primitive);
        const auto live = stream.subspan(part->firstVertex-layout.firstVertex(),part->vertexCount);
        const auto& b = asset.scene->primitive(p.primitive).bounds;
        float maxDisplacement = 0;
        for (size_t i = 0; i < live.size(); ++i) {
            require(live[i].uv == rest[i].uv && live[i].uv1 == rest[i].uv1,"Texture coordinates slipped under wind");
            auto x = live[i].position;
            require(std::abs(glm::length(live[i].normal)-1) < 0.0001f &&
                    glm::all(glm::greaterThanEqual(x,b.lower)) && glm::all(glm::lessThanEqual(x,b.upper)),
                    "Invalid deformed normal or primitive bounds");
            if (i < p.columns || (p.canopy && i >= rest.size()-p.columns))
                require(x == rest[i].position,"Detached pin on the render mesh");
            maxDisplacement = std::max(maxDisplacement,glm::distance(x,rest[i].position));
        }
        require(maxDisplacement > 0.01f && maxDisplacement < 4.f,"Frozen or unstable cloth");
    }
}

} // namespace

int checkTextiles(const std::string& prefix) {
    auto read = [&](const char* id) { return LinearCapture(prefix+id+".exr",w,h); };
    const auto raster = read("raster"), velocity = read("velocity"), gbuffer = read("gbuffer");
    const auto coverage = read("coverage"), local = read("local"), full = read("full");
    const auto sw = read("sw"), hw = read("hw");
    uint32_t badHW = 0, badSW = 0, different = 0, missing = 0, moving = 0;
    for (size_t i = 0; i < raster.rgb.size(); ++i) {
        badHW += std::abs(raster.rgb[i].r-hw.rgb[i].r) > 0.001f;
        badSW += std::abs(raster.rgb[i].r-sw.rgb[i].r) > 0.001f;
        different += glm::length(velocity.rgb[i]-gbuffer.rgb[i]) > 0.0015f;
        const auto v = velocity.rgb[i];
        if (std::max(std::abs(v.r-v.b),std::abs(v.g-v.b)) > 0.009f) {
            ++moving;
            missing += coverage.rgb[i].g < 0.5f;
        }
    }
    std::cout << "Cloth HW/SW depth outliers " << badHW << '/' << badSW << ", velocity mismatches " << different
              << ", card misses " << missing << '/' << moving << '\n';
    require(badHW < 45 && badSW < 45 && different < 25,"Raster/traced cloth mismatch");
    require(moving > 25000 && missing < moving/80,"Poor card attachment under deformation");
    require(full.rgb == local.rgb,"Dirty pose capture did not reproduce dense indirect lighting");

    const auto visible = read("edge-direct"), count = read("edge-count"),
               fixed = read("edge-fixed"), seek = read("edge-seek");
    unsigned entering = 0, differences = 0;
    for (size_t i = 0; i < visible.rgb.size(); ++i) {
        const auto v = visible.rgb[i];
        if (i%w < 52 && std::max(std::abs(v.r-v.b),std::abs(v.g-v.b)) > 0.009f) ++entering;
        if (glm::length(count.rgb[i]-v) > 0.001f || glm::length(fixed.rgb[i]-v) > 0.001f ||
            glm::length(seek.rgb[i]-v) > 0.001f) ++differences;
    }
    std::cout << entering << " banner pixels entered the frustum, " << differences
              << " disagreements between submission modes or initial poses\n";
    require(entering > 2000 && differences < 10,"Stale local bounds on a deformed indirect draw");

    const auto mask = read("flow"), truth = read("truth");
    require(truth.samples == 512,"Missing cloth reference samples");
    const auto oldMask = read("old-flow"), oldDepth = read("old-depth"), newDepth = read("new-depth");
    auto speed = [](vec3 v) { return std::max(std::abs(v.r-v.b),std::abs(v.g-v.b)); };
    auto motionQuality = [&](const char* name, double limit, double revealLimit, double tailLimit) {
        const auto image = read(name);
        require(image.gain == truth.gain && !image.samples,"Wrong moving cloth exposure");
        size_t pixels = 0, revealed = 0, outliers = 0;
        double total = 0, target = 0, stops = 0, revealError = 0;
        for (size_t i = 0; i < mask.rgb.size(); ++i) {
            const auto v = mask.rgb[i];
            if (v.b <= 0.01f) continue;
            const double y = LinearCapture::luma(image.rgb[i]);
            const double ref = LinearCapture::luma(truth.rgb[i]);
            const double error = std::abs(std::log2((y+0.002)/(ref+0.002)));
            if (speed(v) > 0.009f) {
                total += y;
                target += ref;
                stops += error;
                ++pixels;
            } else if (speed(v) < 0.0005f && speed(oldMask.rgb[i]) > 0.009f &&
                       newDepth.rgb[i].r > oldDepth.rgb[i].r+0.01f) {
                // Both masks are unjittered. A jump in log depth rules out
                // cloth that simply stopped moving in screen space.
                revealError += error;
                outliers += error > 1;
                ++revealed;
            }
        }
        require(pixels > 25000 && target > 1,"Missing moving textile samples");
        std::cout << name << " cloth energy " << total/target << ", log error " << stops/pixels
                  << " over " << pixels << " moving pixels\n";
        require(total/target > 0.85 && total/target < 1.07 && stops/pixels < limit,
                "Temporal reconstruction lost moving cloth illumination");
        require(revealed > 1000,"Missing newly exposed background samples");
        std::cout << name << " revealed background MAE " << revealError/revealed << " over " << revealed
                  << " pixels, more than one stop off " << outliers << '\n';
        require(revealError/revealed < revealLimit && outliers < tailLimit*revealed,
                "Lighting failed to recover behind moving cloth");
    };
    motionQuality("moving",0.38,0.62,0.20);
    motionQuality("reconstructed",0.505,0.77,0.27);

    Sponza scene{sponza::Fabric::Both,-1,true,{},1,0.55f,{},true};
    require(scene.panels.size() == 7 && scene.deformation,"Missing animated decorations");
    sponza::WindMotion motion(*scene.deformation,scene.panels,{},{3.8f,2.3f});
    auto& world = *scene.scene;
    const auto topology = world.topologyRevision();
    sponza::WindMotion serial(*scene.deformation,scene.panels,{},{3.8f,2.3f},1);
    serial.sample(world,11.0/12.0);
    const auto before = copyPose(world);
    serial.sample(world,1);
    const auto after = copyPose(world);
    validate(scene);
    const cosmic::View view{{5.2f,4.12f,-0.53f},{3.92f,4.49f,-2.37f},glm::radians(64.f)};
    std::vector<deformation::Surface> panels;
    for (const auto& p : scene.panels)
        if (!p.canopy) panels.push_back({p.primitive,p.world});
    const auto flow = deformation::flow(w,h,view,panels,world,before,raster,velocity);
    std::cout << "CPU cloth reprojection over " << flow.samples << " samples, mean " << flow.mean
              << " pixels, above 0.1 px " << flow.outliers << '\n';
    require(flow.samples > 12000 && flow.mean < 0.04 && flow.outliers < flow.samples/250,
            "Deformed vertices failed reprojection");
    const auto revision = world.worldRevision();
    serial.sample(world,1);
    require(revision == world.worldRevision(),"Stationary photo changed simulation");
    motion.sample(world,0);
    auto equal = [&](std::span<const cosmic::Vertex> ref) {
        return std::ranges::equal(world.posedVertices(),ref,[](const auto& a, const auto& b) {
            return a.position == b.position && a.normal == b.normal;
        });
    };
    require(equal(scene.deformation->rest()),"Rewinding did not restore the authored pose");
    const auto start = std::chrono::steady_clock::now();
    for (int i = 1; i <= 30; ++i) motion.sample(world,double(i)/30);
    auto elapsed = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    std::cout << motion.particleCount() << " particles, CPU simulation, reconstruction and bounds "
              << elapsed/30.0 << " ms/frame at 30 Hz\n";
    require(equal(after),"Cloth changes when the frame rate changes");
    const auto priorPose = world.deformationRevision();
    world.resetDeformation(scene.panels.front().primitive);
    motion.sample(world,1);
    require(equal(after) && world.deformationRevision()==priorPose+2,
            "An intervening pose edit was not repaired at the same timestamp");
    motion.sample(world,1e6);
    validate(scene);
    require(world.topologyRevision() == topology,"Simulation changed topology");
    return 0;
}

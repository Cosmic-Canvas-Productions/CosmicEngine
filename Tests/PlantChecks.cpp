#include "MotionProjection.hpp"
#include "../Samples/Renderer/WindMotion.hpp"
#include "../Samples/Renderer/Sponza.hpp"
#include <chrono>
#include <cmath>
#include <iostream>

namespace {
constexpr int w = 448, h = 252;
using glm::vec3;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void checkPose(const Sponza& asset) {
    const auto& layout = *asset.deformation;
    const auto& scene = *asset.scene;
    auto posed = scene.posedVertices();
    int plants = 0, hinges = 0;
    float largest = 0;
    for (const auto& rig : asset.plantRigs) {
        ++plants;
        const auto* part = layout.section(rig.firstPrimitive);
        const auto controls = scene.jointTransforms().subspan(part->skin.firstJoint,part->skin.jointCount);
        require(controls.size()==rig.joints.size() && controls[0]==cosmic::SkinTransform{},"Unpinned garden root");
        for (size_t j = 1; j < controls.size(); ++j) {
            const auto& joint = rig.joints[j];
            auto jointPoint = controls[j].point(joint.origin);
            auto stemPoint = joint.parent.evaluate(controls).point(joint.origin);
            require(glm::distance(jointPoint,stemPoint)<0.00001f,"Detached leaf, flower or stem");
            ++hinges;
        }
        for (uint32_t surface = 0; surface < 2; ++surface) {
            const auto primitive = rig.firstPrimitive+surface;
            const auto& section = *layout.section(primitive);
            const auto& b = scene.primitive(primitive).bounds;
            auto current = posed.subspan(section.firstVertex-layout.firstVertex(),section.vertexCount);
            auto rest = layout.rest(primitive);
            size_t fixed = 0, moving = 0;
            for (size_t j = 0; j < current.size(); ++j) {
                const auto& q = current[j];
                const auto& p = rest[j];
                require(q.uv==p.uv && q.uv1==p.uv1 && std::abs(glm::length(q.normal)-1)<0.0001f &&
                        glm::all(glm::greaterThanEqual(q.position,b.lower)) &&
                        glm::all(glm::lessThanEqual(q.position,b.upper)),"Invalid plant frame or support");
                const float distance = glm::distance(p.position,q.position);
                largest = std::max(largest,distance);
                moving += distance>0.001f;
                const auto& weight = layout.skinWeights()[section.skin.firstWeight+j];
                if (weight.joint(0)==0 && weight.weight(0)==65535) {
                    require(q.position==p.position && q.normal==p.normal,"Ceramic or ground geometry moved");
                    ++fixed;
                }
            }
            require(surface ? moving > current.size()/2 : fixed > 1200 && moving > 1000,"Invalid plant attachments");
        }
    }
    std::cout << plants << " plants, " << hinges << " attachments, peak displacement " << largest << " m\n";
    require(plants == 15 && hinges > 20000 && largest > 0.02f && largest < 0.7f,"Frozen or unstable garden motion");
}

// Undo the cache inspector's visualization for a linear energy comparison.
double lampIntensity(vec3 c) {
    require(glm::all(glm::greaterThanEqual(c,vec3(0))) && glm::all(glm::lessThan(c,vec3(1))),
            "Invalid cache inspection color");
    return double(glm::dot(0.18f*c/(1.f-c),vec3(0.2126f,0.7152f,0.0722f)));
}

void checkLampEnergy(const LinearCapture& sampled, const LinearCapture& dense,
                     const LinearCapture* velocity, const LinearCapture* coverage) {
    double total = 0, target = 0, mse = 0, ref = 0;
    size_t count = 0;
    for (size_t i = 0; i < dense.rgb.size(); ++i) {
        if (velocity) {
            const auto v = velocity->rgb[i];
            if (std::max(std::abs(v.r-v.b),std::abs(v.g-v.b)) <= 0.009f) continue;
        }
        if (coverage) {
            if (coverage->rgb[i].g < 0.5f) continue;
        } else if (glm::any(glm::greaterThanEqual(dense.rgb[i],vec3(.95f)))) {
            // Exclude the few sunlit pixels using the reference alone.
            continue;
        }
        double a = lampIntensity(sampled.rgb[i]), b = lampIntensity(dense.rgb[i]);
        total += a;
        target += b;
        mse += (a-b)*(a-b);
        ref += b*b;
        ++count;
    }
    require(count > (velocity ? 3000 : 80000) && target > 1 && ref > 0,"No lamp-lit receivers");
    std::cout << (!velocity ? "Fixed" : coverage ? "Moving" : "Shaded") << " lamp energy " << total/target
              << ", normalized RMS " << std::sqrt(mse/ref) << ", receivers " << count << '\n';
    const double limit = !velocity ? .07 : coverage ? .40 : .34;
    if (!velocity) require(mse > 0,"No fixed receiver changed its mesh light samples");
    require(std::abs(total/target-1) < (velocity ? .07 : .015) && mse/ref < limit*limit,
            "Receiver radiance diverged from all-emitter integration");
}

// The cache inspector compresses bright values. Compare in that same
// bounded space. A stationary background must not hide a flickering leaf.
void checkMovingBounces(const LinearCapture& local, const LinearCapture& every,
                        const LinearCapture& settled, const LinearCapture& mask) {
    double sum=0, target=0, error=0, fullError=0, square=0;
    size_t count=0;
    for (size_t i=0; i<local.rgb.size(); ++i) {
        const auto v=mask.rgb[i];
        if (std::max(std::abs(v.r-v.b),std::abs(v.g-v.b)) <= .003f) continue;
        const vec3 weights(.2126f,.7152f,.0722f);
        const double a=glm::dot(local.rgb[i],weights), b=glm::dot(every.rgb[i],weights);
        const double ref=glm::dot(settled.rgb[i],weights);
        sum+=a;
        target+=ref;
        square+=ref*ref;
        error+=(a-ref)*(a-ref);
        fullError+=(b-ref)*(b-ref);
        ++count;
    }
    require(count>5000 && square>0 && target>1,"Missing moving indirect receivers");
    std::cout << "Moving inspector brightness " << sum/target << ", normalized RMS "
              << std::sqrt(error/square) << ", full-rate " << std::sqrt(fullError/square)
              << ", pixels " << count << '\n';
    require(std::abs(sum/target-1)<.16 && error<.52*.52*square && fullError<.48*.48*square,
            "Moving indirect lighting diverged from the stationary pose");
}

void checkMovingSun(const LinearCapture& adaptive, const LinearCapture& full, const LinearCapture& mask) {
    double difference=0, target=0, error=0, square=0;
    const vec3 weights(.2126f,.7152f,.0722f);
    for (size_t i=0; i<full.rgb.size(); ++i) {
        const auto v=mask.rgb[i];
        if (std::max(std::abs(v.r-v.b),std::abs(v.g-v.b)) <= .003f) continue;
        const double a=glm::dot(adaptive.rgb[i],weights), b=glm::dot(full.rgb[i],weights);
        target+=b;
        difference+=std::abs(a-b);
        error+=(a-b)*(a-b);
        square+=b*b;
    }
    require(target>1 && square>0,"Missing moving sunlit receivers");
    std::cout << "Moving solar visibility, relative L1 " << difference/target
              << ", normalized RMS " << std::sqrt(error/square) << '\n';
    require(difference < .01*target && error < .08*.08*square,
            "Early shadow exit lost sunlight on moving receivers");
}

void images(const std::string& prefix, const LinearCapture& raster, const LinearCapture& velocity) {
    auto read = [&](const char* id) { return LinearCapture(prefix+id+".exr",w,h); };
    const auto hw = read("hw"), sw = read("sw"), cpu = read("cpu"), gbuffer = read("gbuffer");
    const auto coverage = read("coverage"), normal = read("normal"), cpuNormal = read("cpuNormal");
    uint32_t badHW = 0, badSW = 0, badCpu = 0, badMotion = 0, badNormal = 0, moving = 0, missing = 0;
    for (size_t i = 0; i < raster.rgb.size(); ++i) {
        badHW += std::abs(raster.rgb[i].r-hw.rgb[i].r) > 0.001f;
        badSW += std::abs(raster.rgb[i].r-sw.rgb[i].r) > 0.001f;
        const auto v = velocity.rgb[i];
        badCpu += glm::length(v-cpu.rgb[i]) > 0.0015f;
        badMotion += glm::length(v-gbuffer.rgb[i]) > 0.0015f;
        badNormal += glm::length(normal.rgb[i]-cpuNormal.rgb[i]) > 0.01f;
        if (std::max(std::abs(v.r-v.b),std::abs(v.g-v.b)) > 0.009f) {
            ++moving;
            missing += coverage.rgb[i].g < 0.5f;
        }
    }
    std::cout << "Garden HW/SW depth outliers " << badHW << '/' << badSW << ", pose " << badCpu
              << ", G-buffer " << badMotion << ", normals " << badNormal << ", misses " << missing << '/' << moving << '\n';
    require(badHW < 60 && badSW < 60 && badCpu < 30 && badMotion < 30 && badNormal < 55,
            "CPU/GPU skin or ray traversal mismatch");
    require(moving > 3200 && missing < moving/40,"Missing deforming leaf charts");
    checkLampEnergy(read("sampled"),read("dense"),&velocity,&coverage);
    const auto shadeVelocity = read("shadeVelocity");
    checkLampEnergy(read("shade"),read("shadeDense"),&shadeVelocity,nullptr);
    checkLampEnergy(read("shadeBalanced"),read("shadeDense"),&shadeVelocity,nullptr);
    checkLampEnergy(read("fixed"),read("fixedDense"),nullptr,nullptr);
    const auto local = read("local"), every = read("every");
    require(local.rgb==read("full").rgb,"Mixed fabric and plant cache update lost radiance");
    const auto movingMask = read("movingMask");
    checkMovingBounces(local,every,read("converged"),movingMask);
    checkMovingSun(read("sun"),read("sunFull"),movingMask);
    // The indirect inspector is bounded and tone compressed. Check both
    // average brightness and absolute deviation so a frozen black region
    // cannot be masked by a brighter region elsewhere.
    double sum = 0, expected = 0, absolute = 0;
    for (size_t i = 0; i < local.rgb.size(); ++i) {
        const vec3 weights(0.2126f,0.7152f,0.0722f);
        const double a = glm::dot(local.rgb[i],weights), b = glm::dot(every.rgb[i],weights);
        sum += a;
        expected += b;
        absolute += std::abs(a-b);
    }
    require(expected > 1 && absolute > 0,"No motion sampling difference in the indirect field");
    std::cout << "Indirect brightness " << sum/expected << ", relative L1 " << absolute/expected << '\n';
    require(std::abs(sum/expected-1) < 0.05 && absolute/expected < 0.15,
            "Staggered indirect lighting diverged from full-rate transport");
}
} // namespace

int checkPlants(const std::string& prefix) {
    const auto raster = LinearCapture(prefix+"raster.exr",w,h);
    const auto velocity = LinearCapture(prefix+"velocity.exr",w,h);
    images(prefix,raster,velocity);
    Sponza garden{sponza::Fabric::Off,-1,true,{},1,0.55f,{sponza::Garden::Both},true};
    auto& scene = *garden.scene;
    const auto topology = scene.topologyRevision();
    sponza::WindMotion serial(*garden.deformation,{},garden.plantRigs,{3.8f,2.3f},1);
    sponza::WindMotion parallel(*garden.deformation,{},garden.plantRigs,{3.8f,2.3f});
    serial.sample(scene,11.0/12.0);
    const auto vertices = scene.posedVertices();
    std::vector<cosmic::Vertex> prior(vertices.begin(),vertices.end());
    serial.sample(scene,1);
    checkPose(garden);
    const auto revision = scene.worldRevision();
    const auto joints = scene.jointTransforms();
    const std::vector<cosmic::SkinTransform> photo(joints.begin(),joints.end());
    const cosmic::View view{{2.71f,1.64f,0.62f},{4.25f,1.42f,1.84f},glm::radians(66.f)};
    std::vector<deformation::Surface> surfaces;
    for (const auto& rig : garden.plantRigs)
        if (glm::distance(vec3(rig.world[3]),vec3(4.25f,0,1.84f)) < 0.01f)
            surfaces.push_back({rig.firstPrimitive+1,rig.world});
    const auto flow = deformation::flow(w,h,view,surfaces,scene,prior,raster,velocity);
    std::cout << "Leaf reprojection over " << flow.samples << " samples, mean " << flow.mean
              << " pixels, above 0.1 px " << flow.outliers << '\n';
    require(flow.samples > 1500 && flow.mean < 0.05 && flow.outliers < flow.samples/20,"Incorrect leaf motion");
    parallel.sample(scene,1);
    require(scene.worldRevision()==revision,"Parallel sample changed the same pose");
    parallel.sample(scene,0);
    require(std::ranges::equal(scene.posedVertices(),garden.deformation->rest(),[](const auto& p, const auto& q) {
        return p.position==q.position && p.normal==q.normal;
    }),"Wind rewind left a deformed plant");
    const auto start = std::chrono::steady_clock::now();
    for (int j = 1; j <= 30; ++j) parallel.sample(scene,j/30.0);
    const auto elapsed = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    std::cout << "Garden response and support bounds " << elapsed/30.0 << " ms/frame\n";
    require(std::ranges::equal(photo,scene.jointTransforms()),"Frame rate changed garden response");
    parallel.sample(scene,1e6);
    checkPose(garden);
    require(scene.topologyRevision()==topology,"Plant motion changed topology");
    return 0;
}

#include <Renderer/RenderScene.hpp>
#include <Renderer/Visibility.hpp>
#include <Renderer/Lighting.hpp>
#include <Renderer/Emitters.hpp>
#include <Renderer/Pane.hpp>
#include <Renderer/Photography.hpp>
#include <Content/GalleryBindings.hpp>
#ifdef COSMIC_SPONZA
#include "../Samples/Renderer/Shots.hpp"
#endif
#include <algorithm>
#include <Assets/SurfaceAtlas.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/packing.hpp>
#include <array>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string_view>

namespace {
// Independent integration of the two proposal hemispheres. Check the
// normalization, first moment and support before looking at rendered noise.
void checkProposals() {
    using glm::dvec3;
    constexpr double share = 0.985;
    constexpr int orientations = 96, samples = 8192;
    constexpr double pi = std::numbers::pi_v<double>;
    double worst = 0, peak = 0;
    for (int j = 0; j < orientations; ++j) {
        const double z = 2*(j+0.5)/orientations-1;
        const double radius = std::sqrt(1-z*z);
        const auto n = dvec3(radius*std::cos(j*2.4),radius*std::sin(j*2.4),z);
        const auto q = glm::normalize(glm::round(n*64.0));
        const auto error = n-share*q;
        const double length = glm::length(error), sum = share+length;
        if (!(glm::length(n-q)<0.04 && length>0 && sum>=1.0-1e-14))
            throw std::runtime_error("Invalid directional proposal");
        double integral = 0, energy = 0;
        dvec3 moment(0);
        const auto pdf = [&](dvec3 d) {
            return (share*std::max(0.0,glm::dot(q,d))+std::max(0.0,glm::dot(error,d)))/sum;
        };
        // Integrate the PDF independently on a Fibonacci sphere.
        for (int k = 0; k < samples; ++k) {
            double h = 2*(k+0.5)/samples-1;
            double r = std::sqrt(1-h*h), a = k*pi*(3-std::sqrt(5.0));
            dvec3 d(r*std::cos(a),r*std::sin(a),h);
            double density = pdf(d);
            const double cosine = glm::dot(n,d);
            integral += density;
            if (cosine <= 0) continue;
            // The broad GGX proposal can see V+L throughout the domain.
            if (!(density>0 && glm::dot(q,d)>-0.04))
                throw std::runtime_error("Sampling dropped a grazing direction");
            peak = std::max(peak,cosine/density);
        }
        // Sample both oriented disks directly, independent of the uniform
        // sphere above. Correcting by the mixture density must give unit
        // response and a first directional moment of (2/3)n.
        for (int disk = 0; disk < 2; ++disk) {
            const auto axis = disk ? error/length : q;
            const double probability = (disk ? length : share)/sum;
            const auto pole = std::abs(axis.y)>0.9 ? dvec3(1,0,0) : dvec3(0,1,0);
            const auto x = glm::normalize(glm::cross(axis,pole)), y = glm::cross(axis,x);
            for (int k = 0; k < samples; ++k) {
                const double r2 = (k+0.5)/samples, angle = k*pi*(3-std::sqrt(5.0));
                const auto d = (x*std::cos(angle)+y*std::sin(angle))*std::sqrt(r2)+axis*std::sqrt(1-r2);
                const double value = probability*std::max(0.0,glm::dot(n,d))/pdf(d);
                energy += value;
                moment += value*d;
            }
        }
        worst = std::max({worst,std::abs(1-4*integral/samples),std::abs(1-energy/samples),
                          glm::length(moment*(1.0/samples)-n*(2.0/3.0))});
    }
    std::cout << "Cosine proposal quadrature error " << worst << ", peak importance ratio " << peak << '\n';
    if (!(worst < 0.0005 && peak < 1.01))
        throw std::runtime_error("Directional PDF is biased or unstable");
}
} // namespace

namespace {
using namespace cosmic;
const glm::mat4 origin(1);
constexpr Bounds box{{-1, -2, -3}, {1, 2, 3}};
constexpr std::array<uint32_t, 2> bindings{1, 0};

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void rejects(auto operation) {
    try {
        operation();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Invalid scene edit accepted");
}

void exposureGeometry() {
    using cosmic::ExposureSlice;
    const ExposureSlice a{7,0,4}, b{7,1,4}, c{7,3,4};
    require(b.follows(a) && !a.follows(b) && !c.follows(b) && !ExposureSlice{8,1,4}.follows(a) &&
            !ExposureSlice{7,1,5}.follows(a) && !a.last() && c.last(),"Exposure ordering");
    require(a.midpoint(-1,1) == -0.75 && c.midpoint(-1,1) == 0.75 && b.midpoint(2,2) == 2,
            "Shutter midpoint");
    rejects([] { ExposureSlice{0,0,0}.validate(); });
    rejects([] { ExposureSlice{0,2,2}.validate(); });
    rejects([] { ExposureSlice{0,0,65537}.validate(); });
    rejects([&] { (void)a.midpoint(2,1); });
    rejects([&] { (void)b.midpoint(0,std::numeric_limits<double>::quiet_NaN()); });
#ifdef COSMIC_SPONZA
    CameraTrack track;
    track.fps = 4;
    track.play = true;
    const auto first = track.exposure({0,0,4},1,std::nullopt,true);
    const auto cut = track.exposure({24,0,4},1,std::nullopt,true);
    require(first.camera == 1./64 && first.camera == first.scene &&
            cut.camera == 6+1./64 && cut.scene == cut.seconds,"Shutter reached through a camera cut");
    track.startSeconds = 5.96875;
    const auto prior = track.exposure({0,3,4},1,std::nullopt,true);
    require(prior.camera == 6.-0.15625/8 && prior.camera == prior.scene,"Shutter reached next shot");
    track.play = false;
    track.startSeconds = 7.5;
    const auto moving = track.exposure({1,1,4},1,1.,true);
    require(moving.camera == 7.46875 && moving.scene == 0.96875 && moving.seconds == 0.21875,
            "Timeline for shutter, world and lens");
    track.startSeconds.reset();
    const auto still = track.exposure({4,0,1},0,std::nullopt,true);
    require(still.scene == 1 && still.camera == 0 && still.seconds == 1,"Zero duration shutter");
    require(track.exposure({0,0,4},1,0.,true).scene == 1./64,"Negative simulation time");
    rejects([&] { (void)track.exposure(a,1.1,1.,false); });
#endif
}

void cameraGeometry() {
    using namespace photography;
    auto close = [](float a, float b) { return std::abs(a-b) <= 0.00001f*std::max(1.f,std::abs(b)); };
    require(close(ev100(4.f,1.f/64,100),10),"EV100 base");
    require(close(ev100(4.f,1.f/128,200),10),"EV100 reciprocity");
    require(close(ev100(8.f,1.f/64,100),12),"Aperture area response");
    for (float distance : {0.15f,1.f,6.f,1200.f}) {
        for (float f : {0.018f,0.05f,0.1f}) {
            float angle = verticalFov(0.024f,f,distance);
            require(close(focalLength(0.024f,angle,distance),f),"Lens inverse");
            for (float z : {0.13f,0.5f,distance,1.5f,20.f,100000.f}) {
                // Thin-lens conjugates solved independently by similar triangles.
                const double image = double(distance)*f/(double(distance)-f);
                const double sharp = double(z)*f/(double(z)-f);
                const float expected = float(0.01*(image/sharp-1)*1080/0.024);
                require(close(circleOfConfusion(0.01f,distance,angle,1080,z),expected),"Signed blur radius");
            }
        }
    }
    for (unsigned blades = 3; blades <= 16; ++blades) {
        Iris iris{blades};
        float r = iris.circumradius();
        float area = 0.5f*blades*r*r*std::sin(glm::two_pi<float>()/blades);
        require(close(area,glm::pi<float>()),"Iris solid angle changes with blade count");
    }
    rejects([] { Iris{1}.validate(); });
    rejects([] { Iris{17}.validate(); });
    rejects([] { Iris{5,0,0}.validate(); });
    rejects([] { validate(-0.02f,2,{}); });
    rejects([] { validate(0.01f,0.01f,{}); });
    rejects([] { ev100(0.0f,1,100); });
    rejects([] { ev100(2.0f,0,200); });
    rejects([] { verticalFov(0.02f,0.1f,0.07f); });
}

RenderScene makeScene() {
    return RenderScene({{box, 23, 0, 2, 2}}, {{{0, 3}, box, 4}, {{3, 6}, box, 1}},
                       {{{0, 0, 0, 0}, true, false}, {{1, 3, 0, 0}, false, true}});
}

void instances() {
    auto scene = makeScene();
    auto other = makeScene();
    auto source = scene.add(0, origin, bindings);
    auto foreign = other.add(0, origin, bindings);
    rejects([&] { scene.remove(foreign); });
    rejects([&] { scene.add(0, origin, std::array<uint32_t, 2>{0, 3}); });
    auto copy = scene.duplicate(source, origin);
    auto topology = scene.topologyRevision();
    require(scene.draws().size() == 4 && scene.draws()[0].mesh.firstIndex == 3 &&
            scene.draws()[1].mesh.firstIndex == 3 && scene.draws()[2].alphaBlend, "Shared primitives or draw order");
    const auto oldShadow = scene.shadowRevision();
    const auto oldWorld = scene.worldRevision();
    scene.setMaterial(copy, 1, 1);
    require(scene.worldRevision() != oldWorld, "Material mask change left ray data stale");
    require(scene.topologyRevision() != topology, "Material reassignment must rebuild indirect batches");
    topology = scene.topologyRevision();
    require(scene.shadowRevision() != oldShadow && scene.draws()[0].instanceSlot == source.slot &&
            scene.draws()[1].alphaBlend, "Per-primitive override affected source or shadow");
    const auto newShadow = scene.shadowRevision();
    scene.setTransform(copy, glm::translate(origin, {2, 3, 4}));
    require(scene.topologyRevision() == topology, "Transform edit rebuilt candidate packets");
    require(scene.shadowRevision() == newShadow, "Non-caster invalidated the shadow");
    scene.remove(copy);
    require(scene.topologyRevision() != topology, "Deleted instance is still in candidate packets");
    require(!scene.contains(copy) && scene.draws().size() == 2, "Deleted instance is still visible");
    const auto replacement = scene.duplicate(source, origin);
    require(copy.slot == replacement.slot && copy.generation != replacement.generation,
            "Slot reused without new generation");
    rejects([&] { scene.setTransform(copy, origin); });
    rejects([&] { scene.remove(copy); });
    scene.submitted();
    require(scene.instance(replacement).previous == origin && scene.contains(source), "History leaked into reused slot");
    scene.setTransform(replacement,glm::translate(origin,{1,0,0}));
    require(!scene.motionHistoryValid(),"Blended motion inherited the opaque velocity");
    require(scene.overlayMotion().size()==2 && scene.overlayMotion().front().lower==box.lower &&
            scene.overlayMotion().back().upper==box.upper+glm::vec3(1,0,0),"Missing either end of a blended move");
    scene.submitted();
    require(scene.overlayMotion().empty(),"Submitted overlay motion persisted");
    scene.setVisible(replacement,false);
    require(scene.overlayMotion().size()==1 && scene.overlayMotion().front().lower==box.lower+glm::vec3(1,0,0),
            "Hidden glass retained its coverage");
    scene.submitted();
    scene.setTransform(replacement,origin);
    require(scene.overlayMotion().empty(),"Parked glass discarded screen history");
    scene.setVisible(replacement,true);
    require(scene.overlayMotion().size()==1 && scene.overlayMotion().front().lower==box.lower,"Missed newly visible glass");
    for (unsigned i=1;i<=12;++i)
        scene.setTransform(replacement,glm::translate(origin,{float(i),0,0}));
    require(!scene.overlayMotion().empty() && scene.overlayMotion().back().upper.x>=box.upper.x+12,
            "An overflow of overlay motion lost the final position");
    scene.setTransform(replacement,glm::translate(origin,{1,0,0}));
    scene.submitted();
    scene.setMaterial(replacement,0,0);
    require(!scene.motionHistoryValid(),"Material edit retained motion history");
    scene.submitted();
    scene.setTransform(replacement,origin);
    require(scene.motionHistoryValid(),"Opaque motion lost its previous transform");
    scene.setVisible(replacement,false);
    scene.setVisible(replacement,true);
    require(!scene.motionHistoryValid(),"Revealed coverage retained old velocity");
}

void clearSky() {
    Atmosphere air;
    air.enabled = true;
    air.altitude = 0;
    const auto beam = solarBeam(air,1,0.00465f);
    const auto depth = rayleighPerKm*(8.f*(1-std::exp(-100.f/8)))+ozonePerKm*15.f+miePerKm*1.2f;
    const auto error = glm::length(glm::exp(-depth)-beam.transmittance);
    require(error < 0.00015f,"Solar transmittance differs from analytic vertical optical depth");
    const auto low = solarBeam(air,0.07f,0.00465f);
    require(beam.illuminance > low.illuminance && low.illuminance > 0 &&
            low.tint.x > low.tint.z && low.tint.x > beam.tint.x,"Low sun should dim and redden");
    require(solarBeam(air,-0.01f,0.00465f).illuminance == 0,"Planet failed to block sun");
    air.altitude = 9000;
    require(solarBeam(air,1,0.00465f).illuminance > beam.illuminance,"Altitude ignored in optical depth");
    Lighting rig;
    rig.daylight.atmosphere = air;
    LightState prior;
    prior.assign(rig);
    rig.daylight.atmosphere.ozone *= 0.9f;
    require(!prior.matches(rig),"Atmosphere edit did not invalidate lighting");
    rejects([&] { auto bad = air; bad.aerosol = -1.f; bad.validate(); });
    rejects([&] { auto bad = air; bad.ground.g = 2.f; bad.validate(); });
    rejects([&] { auto bad = air; bad.ozone = std::numeric_limits<float>::quiet_NaN(); bad.validate(); });
    rejects([&] { auto bad = air; bad.sourceTint = {}; bad.validate(); });
    std::cout << "Zenith atmosphere analytical transmittance error " << error << '\n';
}

void coverage() {
    const auto one = [](float cutoff, bool blend) {
        SceneMaterial single{{0,0,0,0}};
        single.frontOnly=true;
        return RenderScene({{box,0,0,1,1}},{{{0,3},box,0}},
                           {{{0,0,0,0}},{{1,0,0,0},true,blend,cutoff},{{1,0,0,0},true,false,0.8f},single});
    };
    rejects([&] { one(0.5f,true); });
    rejects([&] { one(-0.2f,false); });
    rejects([&] { one(std::numeric_limits<float>::infinity(),false); });
    auto hidden=one(1.05f,false);
    hidden.add(0,origin,std::array<uint32_t,1>{1});
    require(hidden.draws()[0].masked && hidden.materials()[1].parameters.w==1.05f,
            "A cutoff above one should hide even fully opaque samples");
    rejects([&] { one(std::numeric_limits<float>::quiet_NaN(),false); });
    auto scene = one(0.35f,false);
    const auto id = scene.add(0,origin,std::array<uint32_t,1>{0});
    require(!scene.draws()[0].masked,"Opaque material has a coverage map");
    for (uint32_t slot : {1u,2u,0u,3u,0u}) {
        const auto shadow = scene.shadowRevision(), world = scene.worldRevision();
        scene.setMaterial(id,0,slot);
        const auto& draw = scene.draws()[0];
        require(draw.masked == (slot != 0) && draw.castShadow && !draw.alphaBlend &&
            scene.materials()[slot].parameters.w == scene.materials()[slot].alphaCutoff,
            "Cutout flag or threshold missing in draw");
        require(scene.shadowRevision() != shadow && scene.worldRevision() != world,
                "Coverage change did not invalidate visibility");
    }
}

void transforms() {
    auto scene = makeScene();
    const auto first = scene.add(0, origin, bindings);
    const auto second = scene.add(0, origin, bindings);
    const auto placement = glm::translate(origin, {-1, 0, 0});
    scene.setTransform(first, placement);
    require(scene.instance(first).previous == placement, "New instances must start without motion");
    scene.submitted();
    const auto unchanged = scene.recordRevision(first.slot);
    const auto packets = scene.draws().data();
    const auto stationary = scene.worldRevision();
    const auto move = glm::translate(origin, {3, 2, 1});
    scene.setTransform(second, move);
    const auto scaled = glm::scale(move, {-2, 3, 4});
    scene.setTransform(second, scaled);
    const auto& data = scene.instance(second);
    require(data.world == scaled && data.previous == origin, "History must refer to the last submitted transform");
    require(data.lower == glm::vec4(1, -4, -11, 0) && data.upper == glm::vec4(5, 8, 13, 0),
            "Mirrored nonuniform world bounds");
    require(data.normal[0].x == -0.5f && data.normal[2].z == 0.25f, "Inverse transpose normal");
    require(packets == scene.draws().data() && scene.recordRevision(first.slot) == unchanged,
            "Moving one instance disturbed another");
    const auto changed = scene.worldRevision();
    require(changed != stationary, "Ray scene missed transformed instance");
    scene.submitted();
    require(scene.worldRevision() == changed, "Motion history invalidated the ray scene");
    const auto steady = scene.revision();
    scene.setTransform(second, scaled);
    scene.submitted();
    require(scene.instance(second).previous == scaled && scene.revision() == steady, "Stationary history changed");
    rejects([&] { scene.setTransform(second, glm::mat4(0)); });
    require(scene.revision() == steady, "Rejected transform mutated scene");
    const auto plane=glm::scale(move,{2,-3,0});
    scene.setTransform(second,plane);
    require(data.projected() && !data.hasInverse() && data.hasArea() && data.visible() && data.world==plane &&
            data.lower.z==move[3].z && data.upper.z==move[3].z &&
            glm::mat3(data.normal)*glm::vec3(1,1,1)==glm::vec3(0,0,-1),
            "Flattened mirrored surface changed positions or orientation");
    scene.submitted();
    scene.setVisible(second,false);
    for (auto scale : {glm::vec3(0),glm::vec3(0,2,0)}) {
        const auto line=glm::scale(move,scale);
        scene.setTransform(second,line);
        require(data.projected() && !data.hasInverse() && !data.hasArea() && !data.visible() && data.world==line,
                "Non-surface instance changed visibility or pose");
    }
    // Well-conditioned unit conversions can overflow or underflow the determinant
    // without collapsing any axis. Exercise both handednesses and test
    // the recovered inverse independently against the placement.
    constexpr float tiny=0x1p-55f;
    const auto turn=glm::rotate(move,.61f,glm::normalize(glm::vec3(3,-2,1)));
    for (float sign:{-1.f,1.f}) for (float unit:{0x1p-42f,tiny,0x1p-80f,0x1p43f,0x1p70f,0x1p120f}) {
        const auto units=glm::scale(turn,{sign*unit,2*unit,.25f*unit});
        scene.setTransform(second,units);
        require(data.projected() && data.hasInverse() && data.hasArea() && !data.visible(),
                "An invertible unit conversion lost its chart inverse");
        const auto residual=glm::transpose(glm::mat3(data.normal))*glm::mat3(units)-glm::mat3(1);
        for (int i=0;i<3;++i)
            require(glm::length(residual[i])<2.e-6f,"Unit conversion changed chart coordinates");
    }
    // One huge and one tiny reciprocal direction can leave the determinant
    // finite while overflowing or erasing an individual inverse cofactor.
    for (float s:{0x1p70f,0x1p-70f,0x1p120f,0x1p-120f}) for (float sign:{-1.f,1.f}) {
        const auto units=glm::scale(origin,{sign*s,s,1.f/s});
        scene.setTransform(second,units);
        require(data.projected() && data.hasInverse() && data.world==units &&
                glm::transpose(glm::mat3(data.normal))*glm::mat3(units)==glm::mat3(1),
                "A mixed-axis unit conversion lost an inverse cofactor");
    }
    auto flattened=glm::scale(origin,glm::vec3(tiny));
    flattened[1]=glm::vec4(tiny,tiny*1.e-7f,0,0);
    for (const auto& unstable:{flattened,glm::scale(origin,glm::vec3(std::numeric_limits<float>::denorm_min()))}) {
        scene.setTransform(second,unstable);
        require(data.projected() && !data.hasInverse() && data.hasArea() && !data.visible(),
                "An unrepresentable or unreliable inverse reached chart lookup");
    }
    scene.setTransform(second,scaled);
    require(!data.projected() && data.hasInverse() && data.hasArea() && !data.visible() && data.normal[0].x==-.5f,
            "Restored scale overrode hidden state");
    scene.setVisible(second,true);
    require(data.visible() && data.world==scaled,"A restored instance could not be shown");
}
void reversedDepth() {
    using namespace cosmic::visibility;
    const View view{{0, 0, 0}, {0, 0, -1}, glm::radians(70.f), 0};
    const auto vp = camera(view, 1.8f, true);
    auto depth = [&](float distance) {
        const auto clip = vp * glm::vec4(0, 0, -distance, 1);
        return clip.z / clip.w;
    };
    require(std::abs(depth(0.05f) - 1.f) < 1e-6f && std::abs(depth(150.f)) < 1e-6f, "Reversed near and far");
    require(depth(1.f) > depth(10.f) && depth(10.f) > 0.f && depth(0.01f) > 1.f, "Depth ordering");
    const auto planes = extract(vp);
    const auto point = Bounds{{0, 0, 0}, {0, 0, 0}};
    auto inside = [&](float distance) {
        return visible(planes, glm::translate(origin, {0, 0, -distance}), point);
    };
    require(inside(0.05f) && inside(150.f) && !inside(0.01f) && !inside(151.f), "Reversed camera frustum");
    for (float distance : {0.05f, 0.3f, 10.f, 149.f}) {
        const auto p = glm::vec4(distance * 0.1f, 0, -distance, 1);
        const auto clip = vp * p;
        const auto h = glm::inverse(vp) * (clip / clip.w);
        require(glm::length(h / h.w - p) < 1e-4f, "Depth reconstruction");
    }
}

void frustum() {
    using namespace cosmic::visibility;
    const auto planes = extract(origin);
    const Bounds b{{-0.1f, -0.1f, -0.1f}, {0.1f, 0.1f, 0.1f}};
    const auto inside = [&](float x, float y, float z) {
        return visible(planes, glm::translate(origin, {x, y, z}), b);
    };
    require(inside(0, 0, 0.5f) && inside(0, 0, -0.1f) && inside(0, 0, 1.1f), "Clip plane contact");
    require(!inside(0, 0, -0.2f) && !inside(0, 0, 1.2f), "Vulkan depth range");
    for (float sign : {-1.f, 1.f}) {
        require(inside(sign * 1.1f, 0, 0) && inside(0, sign * 1.1f, 0), "Side plane contact");
        require(!inside(sign * 1.2f, 0, 0) && !inside(0, sign * 1.2f, 0), "Outside side planes");
    }
    const auto projection = extract(glm::perspective(glm::radians(70.f), 1.8f, 0.05f, 150.f));
    require(visible(projection, origin, box), "Enclosing the camera");
    require(!visible(projection, glm::translate(origin, {0, 0, 5}), box), "Behind the eye");
    require(!visible(projection, glm::translate(origin, {0, 0, -160}), box), "Beyond far plane");
    const auto mirrored = glm::scale(glm::translate(origin, {0, 0, -4}), {-2, 0.5f, 1});
    require(visible(projection, mirrored, box), "Mirrored bounds");
    rejects([] { (void)extract(glm::mat4(0)); });
}

void layeredCards() {
    // Two overlapping segments face opposite ways in the same three pages.
    const std::array<Vertex, 6> vertices{{
        {{-2.f,-2.f,0.f}, {0,0,1}}, {{2.f,-2.f,0.f}, {0,0,1}}, {{-2.f,2.f,0.f}, {0,0,1}},
        {{-2.f,-2.f,0.01f}, {0,0,-1}}, {{-2.f,2.f,0.01f}, {0,0,-1}}, {{2.f,-2.f,0.01f}, {0,0,-1}}
    }};
    const std::array<uint32_t, 6> indices{0,1,2,3,4,5};
    std::array<SurfaceAtlas::Request, 1> requests{{{{0,6}, 4.f}}};
    const auto atlas = SurfaceAtlas::bake(vertices, indices, requests);
    const auto repeat = SurfaceAtlas::bake(vertices, indices, requests);
    require(atlas.ranges.size() == 1 && atlas.words == repeat.words, "Non-deterministic atlas");
    const auto& r = atlas.ranges.front();
    const auto& data = atlas.words;
    const auto info = r.projection + 2 * 5;
    require(atlas.pages == 3 && atlas.texels == 272 && data[r.projection+15] == 10, "Card projection selection");
    const auto page = data[data[info+4]];
    for (unsigned i = 0; i < 64; ++i) {
        const auto layers = data[page+i];
        require((layers >> 24) == 2, "Back of a thin wall merged with its front");
        auto sample = r.samples + (layers & SurfaceAtlas::maxTexels) * 2;
        require(data[sample] != data[sample+2], "Incorrect deep texel references");
        for (auto k : {sample, sample+2}) {
            const auto v = data[k] * 3;
            const auto uv = glm::unpackUnorm2x16(data[k+1]);
            auto p = (1.f - uv.x - uv.y) * vertices[v].position + uv.x * vertices[v+1].position +
                     uv.y * vertices[v+2].position;
            auto cell = glm::ivec2(glm::floor(glm::vec2(p) * r.density)) + 8;
            require(cell == glm::ivec2(i%8, i/8), "Capture barycentric coordinate outside texel");
        }
    }
    requests[0].mesh.indexCount = 9;
    rejects([&] { (void)SurfaceAtlas::bake(vertices, indices, requests); });
    requests[0] = {{0,6}, 0.f};
    rejects([&] { (void)SurfaceAtlas::bake(vertices, indices, requests); });
}

void skyImportanceSampling() {
    Environment sky;
    rejects([&] { (void)SkyDistribution(sky); });
    sky.radiance.resize(Environment::cubeWords);
    auto validate = [&](bool uniform) {
        const auto cells = SkyDistribution(sky).entries;
        require(cells.size() == SkyDistribution::width * SkyDistribution::height, "Sky table size");
        std::vector<double> mass(cells.size());
        for (size_t i = 0; i < cells.size(); ++i) {
            const auto& e = cells[i];
            require(e.threshold >= 0 && e.threshold <= 1 && e.alternate < cells.size(), "Invalid alias pair");
            mass[i] += e.threshold;
            mass[e.alternate] += 1.0 - e.threshold;
        }
        double total = 0;
        for (size_t i = 0; i < cells.size(); ++i) {
            const double advertised = 4 * glm::pi<double>() * cells[i].density;
            require(std::abs(mass[i] - advertised) < 1e-5 && mass[i] >= 0.049999,
                    "Sky sampler PDF disagrees with alias table");
            require(uniform ? mass[i] == 1 : std::abs(mass[i] - 1) > 0.01, "Unexpected sky distribution");
            total += advertised;
        }
        require(std::abs(total / cells.size() - 1) < 1e-6, "Sky PDF does not integrate to one");
    };
    validate(true);
    // One bright cube face. The remaining five still need nonzero support.
    std::fill_n(sky.radiance.begin(), Environment::side * Environment::side * 2, glm::packHalf2x16({8.f, 8.f}));
    validate(false);
    sky.radiance.assign(Environment::cubeWords, glm::packHalf2x16({-1.f, -1.f}));
    rejects([&] { (void)SkyDistribution(sky); });
}

void daylight() {
    constexpr glm::vec3 observer(0.2126f, 0.7152f, 0.0722f);
    const auto warm = blackbody(2700), neutral = blackbody(6500), cool = blackbody(12000);
    require(warm.x > neutral.x && neutral.x > cool.x && warm.z < neutral.z && neutral.z < cool.z,
            "Incorrect Planckian color response");
    for (auto k : {1667, 2200, 4000, 6400, 15000, 25000}) {
        const auto color = blackbody(float(k));
        require(glm::all(glm::greaterThanEqual(color, glm::vec3(0))) &&
                std::abs(glm::dot(color, observer) - 1.f) < 1e-5f, "Color temperature changed luminance");
    }
    rejects([] { (void)blackbody(1000); });
    rejects([] { (void)sunDirection(0, 2.f); });
    auto scene = makeScene();
    const auto transform = glm::translate(origin, {31.f, 4.f, -9.f}) * glm::scale(origin, {-1.f, 3.f, 4.f});
    scene.add(0, transform, bindings);
    scene.add(0, origin, bindings);
    for (auto direction : {glm::vec3(0,1,0), glm::vec3(1,0,0), sunDirection(-1.5f, 0.26f)}) {
        auto projection = sunProjection(scene, direction);
        for (auto world : {origin, transform})
            for (int i = 0; i < 8; ++i) {
                auto p = world * glm::vec4(i & 1 ? 1.f : -1.f, i & 2 ? 2.f : -2.f, i & 4 ? 3.f : -3.f, 1);
                const auto clip = projection * p;
                require(std::abs(clip.x) < 1 && std::abs(clip.y) < 1 && clip.z > 0 && clip.z < 1 &&
                        clip.z > (projection * (p + glm::vec4(direction, 0))).z, "Clipped or inverted shadow map");
            }
    }
    constexpr glm::vec3 sun{0,1,0};
    const auto near=lightFocus({0,0,0},8,4096);
    require(lightFocus({.001f,0,0},8,4096)==near && lightFocus({.004f,0,0},8,4096)!=near,
            "Unstable light-map snapping");
    const auto direct=sunProjection(scene,sun,near);
    const auto remote=glm::vec3(50000,0,-20000);
    scene.add(0,glm::translate(origin,remote),bindings);
    require(sunProjection(scene,sun,near)==direct,"Remote caster reduced local shadow resolution");
    const auto shifted=sunProjection(scene,sun,lightFocus(remote,8,4096));
    const auto uv=shifted*glm::vec4(remote+glm::vec3(1,0,0),1);
    require(std::abs(glm::length(glm::vec2(uv))-.125f)<1e-5f,"Shifted projection lost world scale");
    const auto wide=sunProjection(scene,sun)*glm::vec4(1,0,0,0);
    require(glm::length(glm::vec2(wide))<.0001f,"Full caster fit did not include the distant mesh");
    scene.add(0,glm::translate(origin,{0.f,600.f,0.f}),bindings);
    const auto overhead=sunProjection(scene,sun,near)*glm::vec4(0,600,0,1);
    require(overhead.z>0 && overhead.z<1,"Local projection omitted an offscreen occluder above the receiver");
    Lighting lights;
    LightState previous;
    previous.assign(lights);
    lights.ev100 -= 2;
    require(previous.matches(lights), "Changing EV invalidated incident lighting");
    lights.daylight.skyRotation += 0.05f;
    require(!previous.matches(lights), "Sky rotation didn't invalidate incident lighting");
    LightGrid grid{};
    grid.build(lights, origin, {});
    require(std::abs(glm::length(glm::vec3(grid.solar)) - 1.f) < 1e-6f &&
            std::abs(glm::dot(glm::vec3(grid.solarColor), observer) - 1.f) < 1e-6f &&
            grid.solarColor.w > 1e-5f && grid.solarColor.w < 1.1e-5f, "Incorrect solar parameters");
    {
        View longView;
        for (auto distance:{5.f,2500.f,LightingRange::maximum,4*LightingRange::maximum}) {
            longView.farClip=distance;
            gallery::illuminate(longView,{});
            auto camera=longView.camera();
            LightGrid clipped{};
            clipped.build(longView.lighting,origin,{},nullptr,&camera);
            require(clipped.cameraClip.y==distance &&
                    clipped.cameraClip.w==std::clamp(distance,Daylight{}.rayDistance,LightingRange::maximum),
                    "Automatic ray coverage changed the projection or exceeded the transport range");
        }
        scene::EnvironmentSettings authored;
        authored.rayDistance=72;
        gallery::illuminate(longView,{},authored);
        require(longView.lighting.daylight.rayDistance==72,"Wide view lost explicit secondary ray distance");
        authored.rayDistance=LightingRange::maximum+1;
        gallery::illuminate(longView,{},authored);
        rejects([&] { grid.build(longView.lighting,origin,{}); });
    }
    lights.daylight.rayDistance=2500;
    lights.daylight.cloudShadowDistance=128;
    CameraPose lens;
    lens.eye=remote;
    grid.build(lights,origin,{},nullptr,&lens);
    require(grid.cameraClip.w==2500 && grid.cloudRegion==glm::vec4(remote,128),"World lighting bounds lost on upload");
    lights.daylight.rayDistance=-1;
    rejects([&] { grid.build(lights,origin,{}); });
    lights.daylight.rayDistance=120;
    lights.daylight.direction = {};
    rejects([&] { grid.build(lights, origin, {}); });
    lights.daylight = {};
    lights.daylight.color = {-1,1,1};
    rejects([&] { grid.build(lights, origin, {}); });
}

void spotLighting() {
    // Integrate an independent outgoing hemisphere by solid angle. The
    // profile should preserve specified luminous flux even for narrow beams.
    double worst = 0;
    for (const glm::vec2 angles : {glm::vec2(0,90),glm::vec2(9,24),glm::vec2(1,1.05f),
                                    glm::vec2(.0002f,.00055f),glm::vec2(67,89)}) {
        SpotCone cone{{0,0,-3},glm::radians(angles.x),glm::radians(angles.y)};
        const auto lamp = spotLight({0,0,-3},cone,2500.f,blackbody(3600),20.f,.025f);
        const double candela = glm::dot(lamp.intensity,glm::vec3(.2126f,.7152f,.0722f));
        require(spotResponse(cone,{0,0,-2}) > .99999f && spotResponse(cone,{0,0,1}) == 0,
                "Spotlight orientation or peak changed");
        const auto angle = double(cone.outer);
        const auto height = 2*std::pow(std::sin(angle*.5),2);
        double flux = 0;
        constexpr int count = 8192;
        for (int i = 0; i < count; ++i) {
            const double h = height*(i+.5)/count;
            const auto response = spotResponse(cone,{float(std::sqrt(h*(2-h))),0,float(h-1)});
            flux += candela*response;
        }
        flux *= 2*std::numbers::pi_v<double>*height/count;
        worst = std::max(worst,std::abs(flux/2500.-1));
    }
    std::cout << "Spotlight peak flux error " << worst << '\n';
    require(worst < .00002,"Spotlight lost luminous flux");

    auto source = spotLight({0,2,-3},{{1,-1,0},.2f,.3f},1500,glm::vec3(1),15,.03f);
    const View view{{0,0,0},{0,0,-1},glm::radians(70.f),0};
    const auto camera = visibility::camera(view,16.f/9,true);
    LightGrid grid{};
    Lighting lighting;
    lighting.points = {&source,1};
    grid.build(lighting,camera,{});
    const auto& g = grid.points[0].mesh.guide;
    require(std::abs(g.x.w-(1-std::cos(.3f))) < 1e-6f && g.y.x > 0 &&
            std::abs(glm::length(glm::vec3(g.x))-1) < 1e-6f,"Spotlight GPU profile is invalid");
    LightState saved;
    saved.assign(lighting);
    source.spot.direction.x += .25f;
    require(!saved.matches(lighting) && !saved.tracks(lighting),"Spotlight edit retained incompatible illumination");
    const auto valid = source;
    source.spot={{0,0,-1},.4f,.4f};
    source.emission.falloff={.25f,.1f,.2f,5.f,9.f,true,true};
    grid.build(lighting,camera,{});
    require(g.y.x==0 && g.x.w>0 && spotResponse(source.spot,{0,0,-1})==1 &&
            spotResponse(source.spot,{1,0,0})==0,"Hard-edged spot changed");
    require(grid.points[0].attenuation==glm::vec4(.1f,.2f,5.f,9.f) &&
            grid.points[0].decayStart==.25f && grid.points[0].attenuationFlags==3,
            "Light attenuation omitted from the GPU profile");
    source.spot={{0,0,-1},1.57079632,std::numbers::pi_v<double>/2};
    grid.build(lighting,camera,{});
    const auto middle=float((source.spot.outer-source.spot.inner)/2);
    require(g.y.x>0 && std::abs(spotResponse(source.spot,{1,0,-middle})-.25f)<1e-5f,
            "Equatorial cone below one float ULP lost its falloff");
    auto& controls=source.emission.controls;
    controls.shadowColor={.2f,.4f,.7f};
    controls.fogIntensity=.4f;
    controls.barnDoors=true;
    controls.doorAngles={0,.25f,.5f,-.1f};
    source.frame={{0,2,0},{-3,0,0},{0,0,4}};
    grid.build(lighting,camera,{});
    require(grid.points[0].shadowFog==glm::vec4(.2f,.4f,.7f,.4f) && g.end.w==1 &&
            g.z==glm::vec4(0,1,0,1) && g.areas.x==0 && g.offset.x==1 && g.areas.w<0,
            "Missing shutter direction, shadow tint or fog weight");
    controls.volumetric=false;
    source.frame[0]*=-1.f;
    grid.build(lighting,camera,{});
    require(!grid.points[0].shadowFog.w && g.z==glm::vec4(0,-1,0,-1),
            "Fog switch or mirrored shutter handedness lost");
    controls={};
    controls.groundProjection=controls.frontFacingVolumetric=false;
    source.projectionMaterial=37;
    source.spot={{0,0,-1},.2,.6};
    grid.build(lighting,camera,{});
    require(grid.points[0].projectionMaterial==37 && g.end.w==6 &&
            std::abs(double(grid.points[0].projectionScale)-.5/std::tan(.6))<1e-6 &&
            g.z==glm::vec4(0,-1,0,-1),"Missing projection image, basis, mode or perspective scale");
    source.spot={{0,0,-1},1.6f,2.4f};
    grid.build(lighting,camera,{});
    require(std::abs(double(grid.points[0].projectionScale)+.5/2.4)<1e-6,
            "Wide projected image lost its edges");
    source.projectionMaterial=UINT32_MAX;
    controls={};
    source.frame=glm::mat3(1);
    grid.build(lighting,camera,{});
    require(spotResponse(source.spot,{1,0,0})==1 && spotResponse(source.spot,{0,0,1})==0,
            "Wide beam clipped at 90 degrees");
    source.spot={{0,0,-1},glm::pi<float>()-.0002f,glm::pi<float>()-.0001f};
    grid.build(lighting,camera,{});
    const auto edge=spotResponse(source.spot,{.00015f,0,1});
    require(g.y.z>0 && edge>.17f && edge<.18f,"Near-180-degree beam lost its narrow falloff");
    source.spot={};
    source.emission.cone=true;
    grid.build(lighting,camera,{});
    require(grid.points[0].intensity==glm::vec3(0),"Closed cone emitted like a point lamp");
    source=valid;
    for (auto cone : {SpotCone{{0,0,0},.1f,.2f},SpotCone{{1,0,0},-.1f,.6f},
                      SpotCone{{0,1,0},.4f,.3f},SpotCone{{0,0,1},.1f,3.2f},
                      SpotCone{{1,0,0},.1f,0},SpotCone{{1,0,0},0,std::numeric_limits<float>::quiet_NaN()}}) {
        source.spot = cone;
        rejects([&] { grid.build(lighting,camera,{}); });
    }
    rejects([&] { (void)spotLight({},valid.spot,-1.f,glm::vec3(1),18,.01f); });
    rejects([&] { (void)spotLight({},valid.spot,1.f,glm::vec3(0),18,.01f); });
    source = valid;
    source.spot = {};
    source.mesh.guide.x.w = 1;
    grid.build(lighting,camera,{});
    require(g.x == glm::vec4(0) && g.y == glm::vec4(0),"Stale spotlight in omni light");

    // Changing light identity, power or shape cannot reuse bounced
    // lighting. Tiny movement is opt-in and must still restart a path trace.
    std::array<PointLight,LightGrid::capacity> lamps;
    source = valid;
    source.moving = true;
    lamps.fill(source);
    lamps[31].spot = {};
    lighting.points = lamps;
    saved.assign(lighting);
    uint64_t mask = UINT64_MAX;
    require(saved.tracks(lighting,&mask) && mask == 0,"Unchanged lights marked as moving");
    lamps[0].position.z += .01f;
    lamps[31].position.z -= .45f;
    lamps[32].spot.direction.y += .05f;
    lamps[63].position.x += .25f;
    require(!saved.matches(lighting) && saved.tracks(lighting,&mask) &&
            mask == 0x8000000180000001ull,"Lost mobile emitter at a word boundary");
    grid.build(lighting,camera,{});
    grid.movement(saved,mask);
    const auto& back = grid.points[63].mesh.guide;
    require(grid.moving == glm::uvec4(0x80000001u,0x80000001u,0,0) &&
            back.y.y == 1 && back.z == glm::vec4(source.position,source.range) &&
            back.offset == back.x && grid.points[31].mesh.guide.offset == glm::vec4(0),
            "Wrong previous source in lighting buffer");
    grid.build(lighting,camera,{});
    require(grid.moving == glm::uvec4(0) && back.z == glm::vec4(0) && back.offset == glm::vec4(0),
            "Stale moving-source data");
    for (unsigned edit = 0; edit < 6; ++edit) {
        auto& lamp = lamps[63];
        lamp = source;
        if (edit == 0) lamp.position.x += .76f;
        if (edit == 1) lamp.spot.direction *= -1.f;
        if (edit == 2) lamp.intensity *= 1.01f;
        if (edit == 3) lamp.sourceRadius += .001f;
        if (edit == 4) lamp.moving = false;
        if (edit == 5) lamp.spot.inner += .01f;
        require(!saved.tracks(lighting,&mask) && !mask,"Incompatible lamp edit retained history");
    }
}

void clusteredLighting() {
    const View view{{0,0,0}, {0,0,-1}, glm::radians(70.f), 0};
    const auto camera = visibility::camera(view, 16.f/9, true);
    const auto region=[&](glm::mat4 current, Bounds bounds) {
        const std::array changes{bounds,Bounds{{-80,-1,-1},{-70,1,-1}},Bounds{{60,-1,-1},{75,1,-1}}};
        return visibility::overlayRegion(current,camera,changes,{1.f/320,1.f/180});
    };
    require(!region(camera,{{1,1,1},{2,2,2}}) && !region(camera,{{25,1,-2},{28,4,-1}}),
            "Off-screen glass discarded visible detail");
    require(region(camera,box)==0xffff0000u,"An overlay crossing the eye plane lost coverage");
    const auto shift=glm::translate(camera,glm::vec3(2,0,0));
    const auto rect=glm::unpackUnorm4x8(region(shift,{{0,0,-4},{0,0,-4}}));
    const auto clip=shift*glm::vec4(0,0,-4,1);
    require(rect.x<=.5f-3.f/320 && rect.z>=.5f+.5f*clip.x/clip.w+3.f/320 &&
            rect.x>.45f && rect.z<.8f && rect.y>.45f && rect.w<.55f,
            "Incorrect projection of old and new overlay coverage");
    std::array<PointLight, 65> points;
    points.fill({{0,0,5}, 1, glm::vec3(100), 0.1f});
    points[0].position.z = -5;
    points[63].position.z = 0;
    auto previous = points;
    constexpr uint64_t last = 1ull<<63;
    const auto affects = [&](uint64_t mask) {
        return visibility::lightingChange(camera,{1.f/320,1.f/180},mask,previous,points);
    };
    require(!affects(2) && affects(1) && affects(last),"Projected lamp reach");
    previous[63].position.z = 5;
    require(affects(last),"Newly visible lamp ignored");
    std::swap(previous[63],points[63]);
    require(affects(last),"Departing lamp left its old illumination");
    points[63].position.z = 0;
    previous[1].position = points[1].position = {0,0,1.25f};
    previous[1].range = points[1].range = 2;
    require(affects(2),"Culled light sphere straddling the eye");
    points[1] = points[2];
    Lighting lights;
    lights.points = std::span(points).first<64>();
    LightGrid grid{};
    grid.build(lights, camera, {});
    const auto scale = grid.photometry.z;
    {
        const auto old=points[63];
        auto& beam=points[63];
        beam.directional=true;
        beam.spot={{0,-3,-4},0,0};
        beam.intensity={123,231,124};
        grid.build(lights,camera,{});
        const auto& at=grid.points[63];
        require(at.directional && at.intensity==beam.intensity && at.sourceRadius==0 &&
                glm::distance(at.position,glm::vec3(0,.6f,.8f))<1e-6f && at.range==lights.daylight.rayDistance &&
                std::ranges::all_of(grid.masks,[](auto m){return (m.y&0x80000000u)!=0;}),
                "Parallel light lost a cluster, orientation or intensity");
        beam.intensity={};
        grid.build(lights,camera,{});
        require(std::ranges::none_of(grid.masks,[](auto m){return (m.y&0x80000000u)!=0;}),
                "Disabled directional light retained stale clusters");
        beam=old;
        grid.build(lights,camera,{});
        require(!grid.points[63].directional,"Stale directional flag on a local lamp");
        beam.range=0;
        beam.sourceRadius=.5f;
        beam.frame={{-4,0,0},{1,2,0},{0,0,3}};
        beam.emission={LightShape::Rectangle,LightDecay::Linear,false,true};
        grid.build(lights,camera,{});
        const auto& g=at.mesh.guide;
        require(g.end==glm::uvec4(1,2,1,0) && glm::vec3(g.areas)==glm::vec3(0,0,-1) &&
                std::abs(at.sourceRadius-std::sqrt(7.25f))<.00001f &&
                std::abs(g.areas.w*at.sourceRadius*at.sourceRadius-8)<.00001f,
                "Changed rectangular emitter size, direction, shadows or falloff");
        for (auto shape:{LightShape::Sphere,LightShape::Volume}) {
            beam.emission={shape,LightDecay::Cubic,true,true};
            grid.build(lights,camera,{});
            require(g.end==glm::uvec4(uint32_t(shape),3,0,0) && g.areas.x<0 &&
                    glm::length(glm::vec3(g.x)*at.sourceRadius-beam.frame[0]*.5f)<.00001f &&
                    glm::length(glm::vec3(g.z)*at.sourceRadius-beam.frame[1]*.5f)<.00001f &&
                    glm::length(glm::vec3(g.offset)*at.sourceRadius-beam.frame[2]*.5f)<.00001f,
                    "Changed transformed sphere or volume axes");
        }
        beam.emission.enabled=false;
        grid.build(lights,camera,{});
        require(at.intensity==glm::vec3{},"A disabled emitter still provides light");
        beam=old;
        grid.build(lights,camera,{});
    }
    // At 5 m the center light straddles the middle two rows and columns.
    const int z = int(std::log2(5.f / 0.05f) * grid.clusters.z);
    for (int y : {8,9}) for (int x : {15,16})
        require(grid.masks[(z*18+y)*32+x] == glm::uvec2(1,0), "Light disappeared across a tile boundary");
    require(grid.masks[0] == glm::uvec2(0,0x80000000u) &&
            grid.masks[32*18-1] == grid.masks[0], "Eye-straddling light lost at screen edge");
    require(grid.masks.back() == glm::uvec2(0), "Light leaked to far slice");
    lights.points = {};
    lights.compensation = 1;
    grid.build(lights, camera, {});
    require(grid.photometry.z == scale * 2 && grid.masks[0] == glm::uvec2(0), "Stale light or exposure");
    lights.ev100 += 1;
    grid.build(lights, camera, {});
    require(grid.photometry.z == scale, "EV100 sign");
    lights.points = points;
    try {
        grid.build(lights, camera, {});
        throw std::runtime_error("Light capacity exceeded silently");
    } catch (const std::length_error&) {}
    {
        std::vector<LightGrid> pages;
        std::vector<PointLight> unlimited(260,points[0]);
        for (size_t i=0;i<unlimited.size();++i) {
            unlimited[i].range=0;
            unlimited[i].intensity={float(i+1),1,0};
        }
        constexpr size_t storage=5*sizeof(LightGrid);
        for (size_t count : {65u,129u,260u,255u,128u,64u,1u,0u}) {
            lights.points=std::span(unlimited).first(count);
            buildLightPages(pages,storage,lights,camera,{});
            require(pages.size()==std::max<size_t>(1,(count+63)/64) &&
                    pages.front().skyFrame.z==float(count),"Incorrect light page count");
            for (size_t page=0;page<pages.size();++page) {
                glm::uvec2 mask{};
                for (unsigned j=0;j<64 && page*64+j<count;++j) {
                    mask[j/32]|=1u<<(j%32);
                    require(pages[page].points[j].intensity==unlimited[page*64+j].intensity,
                            "Incorrect light identifier at a page boundary");
                }
                require(std::ranges::all_of(pages[page].masks,[&](auto m){return m==mask;}),
                        "Stale or missing light cluster bits across pages");
            }
        }
        lights.points=unlimited;
        LightState prior;
        prior.assign(lights);
        uint64_t changed=UINT64_MAX;
        require(prior.tracks(lights,&changed) && !changed,"Stable large rig discarded history");
        unlimited[256].intensity.x+=1;
        require(!prior.tracks(lights,&changed) && !changed,"Light 257 left stale transport history");
        try {
            buildLightPages(pages,storage-1,lights,camera,{});
            throw std::runtime_error("Light pages exceeded the device range");
        } catch (const std::length_error&) {}
    }
    lights.points = std::span(points).first<1>();
    // A sphere behind the eye can graze one edge of the frustum
    // without covering all columns of every slice it touches.
    points[0] = {{1.55f,0,0.2f},1.6f,glm::vec3(10),0.05f};
    grid.build(lights,camera,{});
    const int close = int(std::log2(0.3f/0.05f)*grid.clusters.z);
    const int row = (close*18+9)*32;
    require(grid.masks[row].x == 0 && grid.masks[row+31].x == 1, "Excessive near-light coverage");

    // Independently sample the actual frustum in perspective. A source
    // reaching any tested point must be present in that point's bit mask.
    auto jitter = glm::mat4(1);
    jitter[3] = {0.0031f,-0.0027f,0,1};
    const auto baseCamera = visibility::camera({{2.1f,4.7f,-3.2f},{-4.1f,0,8.2f},glm::radians(77.f),0},1.65f,true);
    const auto tilted = jitter*baseCamera;
    const auto inverse = glm::inverse(tilted);
    const auto unproject = [&](float u, float v, float depth) {
        // Reversed Z, near 0.05 and far 150.
        const auto z = 0.05f*(150-depth)/(150.f-0.05f);
        return glm::vec3(inverse*glm::vec4((2*u-1)*depth,(2*v-1)*depth,z,depth));
    };
    uint32_t state = 0x714a351u;
    auto random = [&] {
        state = 1664525u*state + 1013904223u;
        return float(state >> 8)/16777216.f;
    };
    for (auto& source : points) {
        float u = 1.4f*random()-0.2f, v = 1.4f*random()-0.2f;
        float z0 = 0.04f*std::exp2(random()*12);
        source = {unproject(u,v,z0),0.05f+z0*0.9f*random(),glm::vec3(1),0.01f};
    }
    lights.points = std::span(points).first<64>();
    grid.build(lights,tilted,{});
    uint64_t affecting = 0;
    for (int i = 0; i < 64; ++i) {
        const auto bit = uint64_t(1)<<i;
        if (visibility::lightingChange(baseCamera,{1.f/320,1.f/180},bit,lights.points,lights.points))
            affecting |= bit;
    }
    uint32_t visible = 0;
    for (int slice = 0; slice < 16; ++slice) for (int y = 0; y < 18; ++y) for (int x = 0; x < 32; ++x) {
        const auto mask = grid.masks[(slice*18+y)*32+x];
        for (float f : {0.0001f,0.5f,0.9999f}) {
            float depth = 0.05f*std::exp2((slice+f)/grid.clusters.z);
            const auto p = unproject((x+f)/32.f,(y+1-f)/18.f,depth);
            for (int i = 0; i < 64; ++i) {
                const auto& light = points[i];
                auto d = light.position-p;
                if (glm::dot(d,d) > light.range*light.range) continue;
                require((affecting & (uint64_t(1)<<i)) != 0, "Lost jittered sample in lamp history test");
                require((mask[i/32] & (1u << (i%32))) != 0, "In-range light culled from a jittered cluster");
                ++visible;
            }
        }
    }
    require(visible > 1000, "Insufficient cluster test coverage");
    lights.points = std::span(points).first<1>();
    points[0].sourceRadius = 0;
    points[0].range = 0;
    grid.build(lights,camera,{});
    require(std::ranges::all_of(grid.masks,[](auto m){return m==glm::uvec2(1,0);}),
            "Unbounded point light vanished in a far cluster");
    points[0].sourceRadius = -.01f;
    rejects([&] { grid.build(lights, camera, {}); });
}

void decalRouting() {
    SceneMaterial layer{{0,3,0.55f,0},false,true};
    layer.decal = true;
    for (int i = 0; i < 4; ++i) {
        auto wrong = layer;
        if (!i) wrong.castShadow = true;
        if (i == 1) wrong.alphaBlend = false;
        if (i == 2) wrong.thinSheet = true;
        if (i == 3) wrong.pane = true;
        rejects([&] { RenderScene unused({},{},{wrong}); });
    }
    constexpr Bounds bounds{{-1,-1,0},{1,1,0}};
    RenderScene world({{bounds,0,0,1,1}},{{{0,6},bounds,0}},
                      {layer,{{0,0,0,0}},{{0,0,0,0},false},{{0,0,0,0},false,true},ThinPane{}.material(0,1)});
    const std::array<uint32_t,1> decalBinding{0};
    auto handle = world.add(0,origin,decalBinding);
    unsigned material = 0;
    for (unsigned mask : {16,3,2,0,8}) {
        world.setMaterial(handle,0,material++);
        require(world.draws().front().rayMask() == mask,"Incorrect transport visibility on material edit");
    }
}

void paneOrdering() {
    ThinPane optics{};
    rejects([&] { (void)ThinPane{0.95f}.material(0,1); });
    rejects([&] { (void)ThinPane{1.5f,-1,2}.material(0,1); });
    auto glass = optics.material(0,1);
    auto invalid = glass;
    invalid.castShadow = true;
    rejects([&] { RenderScene unused({},{},{invalid}); });
    constexpr Bounds bounds{{-1,-1,0},{1,1,0}};
    RenderScene world({{bounds,0,0,1,1}},{{{0,6},bounds,0}}, {glass,{{0,0,0,0}}});
    const std::array<uint32_t,1> panes{0};
    auto near = world.add(0,glm::translate(origin,glm::vec3(0,0,-1)),panes);
    auto far = world.duplicate(near,glm::translate(origin,glm::vec3(0,0,-2)));
    auto hidden = world.duplicate(near,glm::translate(origin,glm::vec3(7,0,-1)));
    std::vector<uint32_t> order;
    auto matrix = visibility::camera({{0,0,0},{0,0,-1},glm::radians(65.f),0},1,true);
    auto sorted = [&](std::initializer_list<uint32_t> expected) {
        auto draws = world.draws();
        visibility::orderPanes(order,draws,world,matrix);
        std::vector<uint32_t> slots;
        for (auto i : order) slots.push_back(draws[i].instanceSlot);
        require(std::ranges::equal(slots,expected),"Pane visibility or depth order");
    };
    sorted({far.slot,near.slot});
    world.setTransform(hidden,glm::translate(origin,glm::vec3(0,0,-3)));
    sorted({hidden.slot,far.slot,near.slot});
    View parallel{{0,0,0},{0,0,-1},glm::radians(65.f),0};
    parallel.orthographicHeight=4;
    for (bool reverseZ:{false,true}) {
        matrix=visibility::camera(parallel,1,reverseZ);
        sorted({hidden.slot,far.slot,near.slot});
    }
    parallel.eye.z=-4;
    parallel.target.z=0;
    matrix=visibility::camera(parallel,1,true);
    sorted({near.slot,far.slot,hidden.slot});
    matrix=visibility::camera({{0,0,0},{0,0,-1},glm::radians(65.f),0},1,true);
    world.setMaterial(far,0,1);
    sorted({hidden.slot,near.slot});
    world.remove(hidden);
    sorted({near.slot});
    world.remove(near);
    sorted({});

    // Both planes fit comfortably in the camera once the model scale
    // is applied. Adding either pair of local Z bounds overflows float.
    constexpr float front=-0x1.4p127f, back=-0x1.8p127f;
    constexpr Bounds all{{-1,-1,back},{1,1,0}};
    RenderScene large({{all,0,0,2,1}},
        {{{0,6},{{-1,-1,front},{1,1,front}},0},{{6,6},{{-1,-1,back},{1,1,back}},1}},{glass});
    const std::array<uint32_t,2> pair{0,0};
    large.add(0,glm::scale(origin,glm::vec3(1,1,0x1p-126f)),pair);
    auto parts=large.draws();
    visibility::orderPanes(order,parts,large,matrix);
    require(order.size()==2 && parts[order.front()].primitiveIndex==1 &&
            parts[order.back()].primitiveIndex==0,"Transparent parts lost order during unit conversion");
}

void meshEmitters() {
    // Two perpendicular triangles, local areas 1 and 2. A nonuniform
    // transform changes the ratio to 6:4, exposing stale local-space PDFs.
    const std::array<Vertex,4> vertices{{
        {{0,0,0},{1,0,0}},{{2,0,0},{1,0,0}},{{0,1,0},{1,0,0}},{{0,0,4},{1,0,0}}}};
    constexpr std::array<uint32_t,6> indices{0,1,2,0,2,3};
    constexpr Bounds bounds{{0,0,0},{2,1,4}};
    RenderScene scene({{bounds,0,0,1,1}},{{{0,6},bounds,0}},
                      {{{0,5,0,0},true,false,0,false,true},{{0,0,0,0}}});
    const std::array<uint32_t,1> surfaces{0};
    const auto a = scene.add(0,origin,surfaces);
    auto b = scene.duplicate(a,glm::scale(origin,glm::vec3(3,2,1)));
    EmitterGeometry geometry;
    rejects([&] { (void)geometry.build(scene,glm::vec3(1),15); });
    rejects([&] { geometry.add(0,{0,7},vertices,indices); });
    geometry.add(0,{0,6},vertices,indices);
    auto rig = geometry.build(scene,glm::vec3(2),15);
    require(rig.sources.size() == 2 && rig.triangles.size() == 4, "Emitter grouping");
    auto probability = [&](uint32_t slot, uint32_t triangle) {
        const auto& mesh = rig.sources.at(slot).mesh;
        double sum = 0;
        for (uint32_t i = 0; i < mesh.count; ++i) {
            const auto& item = rig.triangles.at(mesh.first+i);
            if (i == triangle) sum += item.threshold;
            if (item.alternate == triangle) sum += 1-item.threshold;
        }
        return sum/mesh.count;
    };
    require(rig.sources[0].mesh.area == 3 && rig.sources[1].mesh.area == 10 &&
            std::abs(probability(0,0)-1./3) < 1e-6 && std::abs(probability(1,1)-0.4) < 1e-6,
            "Incorrect world-space emission density");
    Lighting lighting;
    rig.bind(lighting);
    for (const auto& source : rig.sources) validateEmitter(source,rig.triangles);
    auto malformed = [&](auto damage) {
        auto source = rig.sources.front();
        auto faces = rig.triangles;
        damage(source,faces.front());
        rejects([&] { validateEmitter(source,faces); });
    };
    malformed([](auto& s,auto&) { s.mesh.first = UINT32_MAX; });
    malformed([](auto& s,auto&) { s.mesh.area = 1; });
    malformed([](auto& s,auto&) { s.sourceRadius = .1f; });
    malformed([](auto&,auto& t) { t.u = t.v; });
    malformed([](auto&,auto& t) { t.u.y = std::numeric_limits<float>::infinity(); });
    malformed([](auto&,auto& t) { t.a.x = std::numeric_limits<float>::quiet_NaN(); });
    malformed([](auto&,auto& t) { t.alternate = 2; });
    malformed([](auto&,auto& t) { t.threshold = 1.01f; });
    malformed([](auto&,auto& t) { t.threshold = .5f; });
    malformed([](auto&,auto& t) { t.alternate = 0; });

    // Four groups and an undirected tail. Every alias is group-relative
    // and crossing a group boundary would change the sampling density.
    std::array<LightTriangle,5> panels{};
    auto guided = rig.sources.front();
    guided.position = {};
    guided.mesh = {0,5,0,5};
    auto& guide = guided.mesh.guide;
    guide.end = {1,2,3,4};
    guide.areas = guide.z = glm::vec4(1);
    guide.offset = glm::vec4(-.5f);
    panels.fill({{0,0,.5f},1,{2,0,0},0,{0,1,0},0});
    validateEmitter(guided,panels);
    panels[1].alternate = 1;
    rejects([&] { validateEmitter(guided,panels); });
    panels[1].alternate = 0;
    guide.areas.w = .9f;
    rejects([&] { validateEmitter(guided,panels); });
    guide.areas.w = 1;
    guide.offset.y = -.45f;
    rejects([&] { validateEmitter(guided,panels); });
    guide.offset.y = -.5f;
    guide.z.w = -1;
    rejects([&] { validateEmitter(guided,panels); });
    LightState previous;
    previous.assign(lighting);
    require(previous.matches(lighting), "Emitter snapshot");
    rig.triangles[1].a.x += 1;
    require(!previous.matches(lighting), "Moved emission ignored by transport history");
    rig.triangles[1].a.x -= 1;
    LightGrid grid{};
    const auto camera = visibility::camera({{1,1,8},{1,1,0},glm::radians(70.f),0},1,true);
    grid.build(lighting,camera,{});
    grid.movement(previous,0);
    require(grid.moving == glm::uvec4(0,0,1,0),"Bound emissive geometry lost during light tracking");
    auto detached = lighting;
    detached.emitterScene = 0;
    grid.build(detached,camera,{});
    require(grid.moving.z == 0 && !previous.matches(detached) && !previous.tracks(detached),
            "Detached emitters reused the scene's visibility");
    {
        auto divided=lighting;
        std::vector<PointLight> sources(65,PointLight{});
        sources.front()=sources.back()=rig.sources[0];
        divided.points=sources;
        std::vector<LightGrid> pages;
        auto update=[&]{ buildLightPages(pages,2*sizeof(LightGrid),divided,camera,{}); };
        rejects(update);
        sources.front().emitterMaterial=4;
        rejects(update);
        sources.back().emitterMaterial=4;
        rejects(update);
        sources.back().emitterMaterial=3;
        update();
        require(pages.front().points[0].emitterMaterial==4 && pages.back().points[0].emitterMaterial==3,
                "Distinct material emitters on one mesh merged across pages");
    }
    const auto intensity = rig.sources[0].intensity;
    rig.sources[0].intensity.r = std::numeric_limits<float>::max();
    rejects([&] { grid.build(lighting,camera,{}); });
    rig.sources[0].intensity = intensity;
    ++rig.sources[1].mesh.count;
    rejects([&] { grid.build(lighting,camera,{}); });
    auto revision = scene.emissionRevision();
    scene.setMaterial(a,0,1);
    require(scene.emissionRevision() != revision, "Turning off emission kept a stale source");
    revision = scene.emissionRevision();
    scene.setTransform(a,glm::translate(origin,{0,1,0}));
    auto inert = scene.duplicate(a,origin);
    scene.remove(inert);
    require(scene.emissionRevision() == revision, "A non-light edit changed emitter state");
    scene.setTransform(b,origin);
    require(scene.emissionRevision() != revision, "Moving the emitter missed its invalidation");
    revision = scene.emissionRevision();
    auto single = geometry.build(scene,glm::vec3(2),15);
    require(single.sources.size() == 1 && single.sources[0].mesh.instanceSlot == b.slot &&
            single.sources[0].mesh.first == 0, "Invalidated emissive instance");
    scene.remove(b);
    require(scene.emissionRevision() != revision, "Removing a source missed its invalidation");
    require(geometry.build(scene,glm::vec3(2),15).sources.empty(), "Light survived removal");
}

void indirectBatches() {
    using namespace cosmic::visibility;
    Capabilities caps{true, true, true, true, 1024, 65535};
    require(select(DrawMode::Automatic, caps) == Mode::Count, "Expected count submission");
    require(select(DrawMode::Fixed, caps) == Mode::Fixed, "Fixed override");
    require(select(DrawMode::Direct, caps) == Mode::Direct, "Direct override");
    caps.drawCount = false;
    require(select(DrawMode::Automatic, caps) == Mode::Fixed, "Missing count support");
    for (auto member : {&Capabilities::compute, &Capabilities::multiDraw, &Capabilities::firstInstance}) {
        auto limited = caps;
        limited.*member = false;
        require(select(DrawMode::Automatic, limited) == Mode::Direct, "Missing indirect feature");
    }
    std::vector<Draw> packets(68);
    packets[65].materialIndex = packets[66].materialIndex = 1;
    packets[66].alphaBlend = packets[67].alphaBlend = true;
    const auto runs = batches(packets, 1024);
    require(runs.size() == 5 && runs[0].count == groupSize && runs[1].first == groupSize &&
            runs[1].count == 1 && runs[2].material == 1 && !runs[2].blended &&
            runs[3].blended && runs[4].first == 67, "Stable material and pipeline splits");
    size_t cursor = 0;
    for (auto group : batches(packets, 3)) {
        require(group.first == cursor && group.count && group.count <= 3, "Device batch limit");
        cursor += group.count;
    }
    require(cursor == packets.size() && batches({}, 64).empty(), "Candidate coverage");
    rejects([&] { (void)batches(packets, 0); });
    const auto ids = batches(packets, 1024, true);
    require(ids.size()==4 && ids[1].first==64 && ids[1].count==2 && ids[2].first==66 &&
            ids[2].blended && ids[3].material==0, "Packet IDs merged a blended material or split an opaque run");

    std::vector<Draw> unique(10000);
    for (uint32_t i=0;i<unique.size();++i) unique[i].materialIndex=i;
    const auto compact = batches(unique,1024,true);
    require(compact.size()==157 && compact.back().count==16 && batches(unique,1024).size()==unique.size(),
            "Visibility material diversity defeated multi-draw or escaped into forward shading");
    unique[1].masked=unique[2].masked=true;
    unique[5].alphaBlend=unique[6].alphaBlend=unique[7].alphaBlend=true;
    unique[6].pane=true;
    unique[5].materialIndex=unique[6].materialIndex=unique[7].materialIndex;
    const auto mixed = batches(unique,3,true);
    require(mixed.size()>=7 && mixed[0].count==1 && mixed[1].count==2 && mixed[2].count==2 &&
            mixed[3].first==5 && mixed[4].first==6 && mixed[5].first==7 && mixed[6].first==8,
            "Visibility mixed opaque, masked or sorted pane pipelines");
    cursor=0;
    for (auto group : mixed) {
        require(group.first==cursor && group.count && group.count<=3,"Packet order or device limit changed");
        cursor+=group.count;
    }
    require(cursor==unique.size(),"Visibility lost a packet");
}
} // namespace

int compareDeferred(const char* visibility, const char* reference);
int compareDisplay(const char* reference, const char* aces, const char* agx);
int compareLighting(const char* baseline, const char* brighter);
#ifdef COSMIC_SPONZA
int compareAmbient(const char* prefix);
int checkRays(const std::string& prefix);
int checkPaths(const std::string& prefix);
int checkGI(const std::string& prefix);
int checkFog(const std::string& prefix);
int checkLens(const std::string& prefix);
int checkMeter(const std::string& prefix);
int checkWet(const std::string& prefix);
int checkWetRays(const std::string& prefix);
int checkSoftware(const std::string& prefix);
int compareBackends(const std::string& prefix);
int checkFabric(const std::string& prefix);
int checkAtmosphere(const std::string& prefix);
int checkWeather(const std::string& prefix);
int checkFurnace(const std::string& prefix);
int checkSheets(const std::string& prefix);
int checkSolar(const std::string& prefix);
int checkRasterLights(const std::string& prefix);
int checkEmitters(const std::string& prefix);
int checkShutter(const std::string& prefix);
int checkDefocus(const std::string& prefix);
int checkFocusScenes(const std::string& prefix);
int checkPanes(const std::string& prefix);
int checkUpscale(const std::string& prefix);
int checkSampling(const std::string& prefix);
int checkBlocks(const std::string& prefix);
int checkDecals(const std::string& prefix);
int checkGarden(const std::string& prefix);
int checkMovingLights(const std::string& prefix);
int checkTracking(const std::string& prefix);
int checkTemporalHDR(const std::string& directory);
int checkTextiles(const std::string& prefix);
int checkPlants(const std::string& prefix);
int checkExposure(const std::string& prefix);
int checkGather(const std::string& prefix);
int checkLocalExposure(const std::string& prefix);
int checkPenumbra(const std::string& prefix);
int checkSkyMotion(const std::string& prefix);
int checkInset(const std::string& prefix);
int checkMotion(const std::string& prefix);
#endif

void testWaterFilm();
void hierarchyTests();
void checkSceneExtraction();
void benchmarkSceneExtraction();

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--benchmark-extraction") {
            benchmarkSceneExtraction();
            return 0;
        }
#ifdef COSMIC_SPONZA
        if (argc == 3 && std::string_view(argv[1]) == "--check-fog") return checkFog(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-lens") return checkLens(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-meter") return checkMeter(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-wet-rays") return checkWetRays(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-wet") return checkWet(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--compare-backends") return compareBackends(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-software") return checkSoftware(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-fabric") return checkFabric(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-atmosphere") return checkAtmosphere(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-weather") return checkWeather(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-furnace") return checkFurnace(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-sheets") return checkSheets(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-solar") return checkSolar(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-raster-lights") return checkRasterLights(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-emitters") return checkEmitters(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-shutter") return checkShutter(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-defocus") return checkDefocus(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-focus-scenes") return checkFocusScenes(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-panes") return checkPanes(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-upscale") return checkUpscale(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-sampling") return checkSampling(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-blocks") return checkBlocks(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-decals") return checkDecals(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-garden") return checkGarden(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-moving-lights") return checkMovingLights(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-tracking") return checkTracking(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-temporal-hdr") return checkTemporalHDR(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-textiles") return checkTextiles(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-plants") return checkPlants(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-exposure") return checkExposure(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-gather") return checkGather(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-local-exposure") return checkLocalExposure(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-penumbra") return checkPenumbra(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-sky-motion") return checkSkyMotion(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-inset") return checkInset(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-gi") return checkGI(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-motion") return checkMotion(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-paths") return checkPaths(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--check-rays") return checkRays(argv[2]);
        if (argc == 3 && std::string_view(argv[1]) == "--ao-reference") return compareAmbient(argv[2]);
#endif
        if (argc == 4 && std::string_view(argv[1]) == "--photometry") return compareLighting(argv[2], argv[3]);
        if (argc == 5 && std::string_view(argv[1]) == "--display-reference")
            return compareDisplay(argv[2], argv[3], argv[4]);
        if (argc == 3) return compareDeferred(argv[1], argv[2]);
        if (argc != 1) throw std::invalid_argument("Supply a visibility and reference capture");
        instances();
        checkSceneExtraction();
        transforms();
        coverage();
        clearSky();
        reversedDepth();
        frustum();
        indirectBatches();
        spotLighting();
        clusteredLighting();
        meshEmitters();
        paneOrdering();
        decalRouting();
        checkProposals();
        cameraGeometry();
        exposureGeometry();
        daylight();
        testWaterFilm();
        hierarchyTests();
        skyImportanceSampling();
        layeredCards();
        std::cout << "Scene handles, transforms, frustum planes, batching and feature fallbacks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Scene test failed: " << error.what() << '\n';
        return 1;
    }
}

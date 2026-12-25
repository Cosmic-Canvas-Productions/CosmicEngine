#include <Renderer/SurfaceRefresh.hpp>
#include <Renderer/SurfaceLayers.hpp>
#include <Renderer/PreparedSurface.hpp>
#include <Core/JobScheduler.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
using namespace cosmic;
using glm::vec3;
using glm::vec4;
using glm::mat4;

void verify(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void animatedCapture() {
    SceneMaterial solid{{0,0,0,0}};
    solid.animatedCutoff=true;
    MeshAsset mesh{};
    mesh.bounds={{0,0,0},{1,1,1}};
    mesh.primitiveCount=1;
    MeshPrimitive primitive{};
    primitive.bounds=mesh.bounds;
    primitive.range.indexCount=3;
    MaterialPose pose{};
    pose.transforms.emplace_back();
    RenderScene scene({mesh},{primitive},{solid},{},{},{pose});
    const auto item=scene.add(0,mat4(1),std::array<uint32_t,1>{0});
    scene.submitted();
    cards::CaptureKey key(scene);
    verify(!scene.sampleMaterials({&pose,1}) && key.canTrackPoses(scene),"An unchanged material discarded the capture");
    const auto change=[&] {
        verify(scene.sampleMaterials({&pose,1}) && key.sameBindings(scene) && !key.canTrackPoses(scene),
               "An animated material reused stale lighting");
        scene.submitted();
        key=cards::CaptureKey(scene);
        verify(key.canTrackPoses(scene),"A new capture failed to accept a material revision");
    };
    pose.cutoff=.9f;
    change();
    pose.emission.x=1;
    change();
    pose.transforms[0].rotation=.5f;
    change();
    scene.setTransform(item,glm::translate(mat4(1),vec3(.2f,0,0)));
    verify(key.canTrackPoses(scene),"Ordinary motion lost local surface updates");
    pose.factors[0].x=.3f;
    change();
}

// More moving bounds than the GPU's per-source projection budget.
// Teleports should still leave the empty middle of the room alone.
void crowdShadows() {
    std::array<PointLight,64> lamps;
    for (auto& lamp : lamps) lamp = {vec3(3,10,0),256.f,vec3(1),.15f};
    Lighting lights;
    lights.daylight.direction = vec3(0,1,0);
    lights.points = lamps;
    for (uint32_t count : {16u,17u,32u,33u,64u,257u}) for (bool teleport : {false,true}) {
        std::vector<cards::Pose> poses(count);
        std::vector<InstanceData> live(count);
        for (size_t i = 0; i < count; ++i) {
            vec3 p{float(int(i%8)-4),0,float(int(i/8)-16)};
            if (teleport) p.x -= 50;
            poses[i] = {mat4(1),{p-.25f,p+.25f}};
            if (teleport) p.x += 100;
            live[i].world = mat4(1);
            live[i].lower = vec4(p-.25f,0);
            live[i].upper = vec4(p+.25f,0);
            live[i].identity = {0,0,0,1};
        }
        const std::array shapes{MeshChange{1,.05}};
        const auto result = cards::compare(poses,live,lights,shapes);
        const auto& table = result.projections;
        const auto boxes = count*(teleport ? 2 : 1);
        verify(result.shapeOnly && result.deformation.size()==boxes,"Grouped shadows changed motion coverage");
        verify(table.size()==32+4*65*std::min(boxes,32u),"Missing or unbounded crowd shadow projections");
        for (uint32_t bit : {0u,1u,30u,31u}) {
            const auto group = table[bit];
            const unsigned aliases = bit<2 ? 3 : bit==31 ? 1 : 2;
            verify(group.y==aliases*std::min(boxes,32u),"Missing aliased crowd light");
            for (const auto& box : result.deformation) {
                bool covered = false;
                for (uint32_t j = 0; j < group.y; ++j) {
                    const auto k = group.x+j*4;
                    const vec3 lo = glm::uintBitsToFloat(table.at(k));
                    const vec3 hi = glm::uintBitsToFloat(table.at(k+1));
                    if (teleport) verify(lo.x>0 || hi.x<0,"Crowd shadow bound bridged a teleport");
                    if (glm::all(glm::lessThanEqual(lo,box.lower)) &&
                        glm::all(glm::greaterThanEqual(hi,box.upper))) covered = true;
                }
                verify(covered,"A moving caster escaped its shadow group");
            }
        }
        // Turn the same edits into rigid transforms. Each source must
        // still cover every occupied endpoint, including distant jumps.
        for (auto& item : live) {
            item.world[3].x = teleport ? 100.f : .01f;
            if (!teleport) {
                item.lower.x += .01f;
                item.upper.x += .01f;
            }
        }
        const auto rigid = cards::compare(poses,live,lights);
        verify(rigid.local && !rigid.shapeOnly && !rigid.mixed && rigid.beams.size()==16*65,
               "Rigid crowd lost lighting history or exceeded the per-light search budget");
        for (const auto& box : result.deformation) {
            uint32_t covered = 0;
            for (const auto& beam : rigid.beams) {
                const auto planes = beam.planes();
                const vec3 lo = glm::uintBitsToFloat(planes[0]), hi = glm::uintBitsToFloat(planes[1]);
                if (teleport) verify(lo.x>0 || hi.x<0,"Rigid group bridged a teleport");
                if (glm::all(glm::lessThanEqual(lo,box.lower)) && glm::all(glm::greaterThanEqual(hi,box.upper)))
                    covered |= 1u << beam.sourceBit();
            }
            verify(covered==UINT32_MAX,"A rigid endpoint escaped one or more lights");
        }
    }
}

void motionCells() {
    const std::array<Bounds,3> edits{{
        {vec3(-12,-9,-8),vec3(-11,-7,-7)},
        {vec3( 11, 7, 7),vec3( 12, 9, 8)},
        {vec3(-8, 6,-8),vec3(-7, 7, 8)}
    }};
    const auto table = cards::motionCells(edits);
    auto active = [&](vec3 p) {
        const auto cell = (p-vec3(glm::uintBitsToFloat(table[0])))*vec3(glm::uintBitsToFloat(table[1]));
        if (glm::any(glm::lessThan(cell,vec3(0))) || glm::any(glm::greaterThanEqual(cell,vec3(32)))) return false;
        const auto at = glm::uvec3(cell);
        return (table[2+at.y*8+at.x/4][at.x%4] & (1u<<at.z)) != 0;
    };
    for (const auto& box : edits) {
        verify(active(box.lower) && active(box.upper) && active((box.lower+box.upper)*0.5f),
               "Motion grid missed a changed receiver");
        verify(active(box.lower-0.1f) && active(box.upper+0.1f),"Missing contact region around animation");
    }
    verify(!active(vec3(0)) && !active(vec3(-40)) && !active(vec3(11,7,-7)),
           "Motion grid joined separate edits or wrapped a column");
}

// The opposite normal of a transmitting sheet need not agree with the
// front normal. Integrate both cosine kernels over the geometric half
// sphere, once under a uniform field and once under a cosine field.
void sheetQuadrature() {
    using glm::dvec2;
    using glm::dvec3;
    constexpr double pi = 3.14159265358979323846;
    constexpr int n = 1 << 16;
    double worst = 0;
    for (auto tilt : {dvec2(0),dvec2(0.1,0.12),dvec2(-0.2,0.7),dvec2(1.48,-1.34),dvec2(-1.5,0)}) {
        dvec3 normal[2];
        for (int i = 0; i < 2; ++i) normal[i] = {std::sin(tilt[i]),0,std::cos(tilt[i])};
        dvec2 sum{}, cosine{};
        for (const auto& axis : normal) {
            const dvec3 tangent(axis.z,0,-axis.x);
            for (int j = 0; j < n; ++j) {
                const double r2 = (j+0.5)/n;
                const double a = 2*pi*std::fmod(j*0.6180339887498949,1.);
                const auto direction = axis*std::sqrt(1-r2) + std::sqrt(r2)*
                    (std::cos(a)*tangent + dvec3(0,std::sin(a),0));
                if (direction.z <= 0) continue;
                dvec2 pdf = glm::max(dvec2(glm::dot(normal[0],direction),glm::dot(normal[1],direction)),dvec2(0));
                const auto w = pdf * (2./std::max(pdf.x + pdf.y,1e-8));
                verify(w.x <= 2.000001 && w.y <= 2.000001, "Unbounded sheet weight");
                sum += w;
                cosine += w*direction.z;
            }
        }
        for (int i = 0; i < 2; ++i) {
            const double a = std::abs(tilt[i]);
            const double expected = (std::sin(a) + (pi-a)*std::cos(a)) * (2./(3.*pi));
            worst = std::max({worst,std::abs(sum[i]/(2*n) - (1+normal[i].z)*0.5),
                              std::abs(cosine[i]/(2*n) - expected)});
        }
    }
    std::cout << "Paired sheet integration error " << worst << '\n';
    verify(worst < 0.0007,"Shared sheet path changed reflected or transmitted energy");
}

// Compare the packed replay walk with an independent scalar enumeration.
// Every potentially visible stratum must survive, even when bits alias.
// Skipped and wholly blocked emitters must not change later random pairs.
void sourceReplay() {
    std::array<PointLight,31> panels{};
    for (auto& panel : panels) panel.mesh.count=2;
    Lighting lights;
    verify(!cards::replayLights(lights),"Empty light set requested shadow storage");
    lights.points=panels;
    verify(!cards::replayLights(lights),"Too many sources for the replay word");
    lights.points=std::span(panels).first(30);
    verify(cards::replayLights(lights),"Lost the last distinct mesh light bit");
    lights.daylight.moving=true;
    verify(!cards::replayLights(lights),"Orbiting sun reused fixed shadow strata");
    lights.daylight.moving=false;
    panels[29].mesh.count=0;
    verify(!cards::replayLights(lights),"Analytical light used mesh replay");

    std::mt19937 gen(7301);
    constexpr unsigned solar = 1u << 31;
    for (unsigned count = 0; count <= 64; ++count) {
        for (unsigned caseIndex = 0; caseIndex < 256; ++caseIndex) {
            unsigned ordinal = 0;
            unsigned word = (caseIndex & 1u) ? solar : 0u;
            std::array<unsigned,64> used{}, potential{}, pair{}, replayed{};
            for (unsigned i = 0; i < count; ++i) {
                used[i] = caseIndex > 3 ? gen()%3 : caseIndex%2;
                if (!used[i]) continue;
                pair[i] = ++ordinal;
                potential[i] = (gen()%3 == 0) ? 0u : (gen() & 15u);
                if (!potential[i]) continue;
                const auto bit = 1u << (i%31);
                unsigned shift = count + 4*std::popcount(word & (bit-1u));
                word |= bit;
                if (shift <= 27) word |= potential[i] << shift;
            }
            verify(bool(word & solar) == bool(caseIndex & 1u),"Shadow samples overwrote the solar bit");
            unsigned sources = word & ((1u << std::min(count,31u))-1u);
            unsigned advanced = 0;
            for (unsigned start = 0; start < count; start += 31) {
                unsigned eligible = 0;
                for (unsigned i = start; i < std::min(count,start+31); ++i)
                    if (used[i]) eligible |= 1u << (i-start);
                for (unsigned live = sources & eligible; live; live &= live-1u) {
                    const unsigned i = start+std::countr_zero(live);
                    const unsigned prefix = (live & (0u-live))-1u;
                    verify(advanced+std::popcount(eligible & prefix)+1u == pair[i],"Replay shifted a light sample");
                    unsigned shift = count + 4*std::popcount(sources & prefix);
                    replayed[i] = shift <= 27 ? (word >> shift) & 15u : 15u;
                    if (shift <= 27) verify(replayed[i] == potential[i],"Incorrect area sample rank");
                }
                advanced += std::popcount(eligible);
            }
            for (unsigned i = 0; i < count; ++i)
                verify((replayed[i] & potential[i]) == potential[i],"Replay dropped a visible shadow ray");
            verify(advanced == ordinal,"Replay cursor lost an eligible light");
        }
    }
}

// Integrate each stratum against a hand-computed sum, with repeated
// emitters, zero-power intervals, grazing samples and independent RGBs.
void emitterQuadrature() {
    std::mt19937 gen(9134);
    std::uniform_real_distribution<float> random(0,1);
    double worst = 0;
    for (unsigned n : {1u,2u,3u,7u,22u,31u,32u,64u}) {
        std::array<float,64> weights{}, ends{};
        std::array<glm::dvec3,64> energy{};
        float total = 0;
        glm::dvec3 sum(0);
        for (unsigned i = 0; i < n; ++i) {
            float w = i%4 == 2 ? 0.f : std::exp2(12.f*random(gen)-6.f);
            weights[i] = w;
            total += w;
            ends[i] = total;
            energy[i] = glm::dvec3(random(gen),random(gen),random(gen))*double(w);
            if (i%6 == 5) energy[i] = glm::dvec3(0); // occluded, still in proposal
            sum += energy[i];
        }
        for (unsigned k : {4u,8u}) {
            constexpr int samples = 32768;
            glm::dvec3 integral(0);
            for (int j = 0; j < samples; ++j) {
                unsigned i = 0;
                for (unsigned m = 0; m < k; ++m) {
                    const float t = std::min((float(m)+(j+0.5f)/samples)*(total/k),std::nextafter(total,0.f));
                    while (i < n && t >= ends[i]) ++i;
                    verify(i < n && weights[i] > 0,"Selected empty light interval");
                    const float width = ends[i]-(i ? ends[i-1] : 0.f);
                    integral += energy[i]*(double(total)/(width*k));
                }
            }
            worst = std::max(worst,glm::length(integral/double(samples)-sum)/glm::length(sum));
        }
    }
    std::cout << "Emitter quadrature relative error " << worst << '\n';
    verify(worst < 0.0005,"Systematic light selection fails energy integral");
}


// The moving-receiver and fixed-receiver tails share a word. Roundtrip
// black, extremely bright values and correlated saturated lamp colors.
void lampPacking() {
    auto roundtrip = [](vec3 c) {
        const auto top = std::max({c.x,c.y,c.z});
        const uint32_t e = (glm::floatBitsToUint(top)>>23)+1;
        if (e < 8) return vec3(0);
        const auto b = glm::uvec3(glm::round(c*(255.f/glm::uintBitsToFloat(e<<23))));
        const uint32_t word = b.x | (b.y<<8) | (b.z<<16) | (e<<24);
        return vec3(glm::uvec3(word,word>>8,word>>16)&255u)*(glm::uintBitsToFloat((word>>24)<<23)/255.f);
    };
    verify(roundtrip(vec3(0))==vec3(0),"Unlit history gained energy");
    for (int exponent = -90; exponent <= 90; ++exponent) {
        for (vec3 chroma : {vec3(0,1,1.995f),vec3(1),vec3(1.63f,0.88f,0.32f),vec3(0,0,1.3f)}) {
            const auto v = chroma*std::exp2(float(exponent));
            const auto d = glm::abs(roundtrip(v)-v);
            verify(std::max({d.x,d.y,d.z}) <= std::max({v.x,v.y,v.z})/254.f,
                   "Lamp history exceeded a mantissa bin");
        }
    }
}

void faceReservations() {
    // All instances share an immutable chart. Masking for front-face
    // visibility alone leaves one receiver per point, including mirrors.
    const Bounds bounds{vec3(-1),vec3(1)};
    const SurfaceAtlas::Range range{{4,30},32,0,0,5000};
    const std::array ranges{range};
    std::vector<SceneMaterial> layers(8,SceneMaterial{{0,0,0,0}});
    for (unsigned i:{0u,1u,2u,3u,6u}) layers[i].frontOnly=true;
    layers[1].alphaCutoff=.25f;
    layers[2].animatedCutoff=true;
    layers[3].thinSheet=true;
    layers[4].diffuseTransmission=true;
    layers[5].alphaCutoff=.75f;
    layers[6].diffuseTransmission=true;
    RenderScene scene({{bounds,0,0,1,1}},{{range.mesh,bounds,0}},layers);
    const auto mirror=glm::scale(mat4(1),vec3(-1,1,1));
    const auto first=scene.add(0,mirror,std::array<uint32_t,1>{0});
    for (uint32_t i=1;i<layers.size();++i)
        scene.add(0,i%2 ? mat4(1) : mirror,std::array<uint32_t,1>{i});
    constexpr unsigned sides[]{1,2,2,2,2,2,2,2};
    const auto draws=scene.draws();
    for (size_t i=0;i<draws.size();++i) {
        const auto& d=draws[i];
        verify(d.masked==layers[i].needsCoverageTest() && d.thinSheet==layers[i].pairedLighting() &&
               cards::surfaceCount(ranges,d,scene.materials())==range.count*sides[i],
               "Chart allocation changed visibility or lost a cutout or transmissive side");
    }
    const auto full=15*range.count;
    const auto reserve=[&] {
        return cards::reserve(ranges,scene.draws(),0,full*64,UINT32_MAX,false,false,scene.materials());
    };
    const auto fit=reserve();
    verify(fit.requested==full && fit.capacity==full &&
           cards::surfaceCount(ranges,draws[0])==2*range.count,
           "Opaque front faces consumed both chart sides or incomplete material data lost a cutout");
    scene.setMaterial(first,0,1);
    const auto cutout=reserve();
    verify(cutout.requested==full+range.count && cutout.capacity==full,
           "A cutout edit ignored the hard budget or retained its previous receiver count");
    scene.setMaterial(first,0,0);
    verify(reserve().requested==full,"A front-only edit retained unnecessary cutout receivers");
    scene.setMaterial(first,0,7);
    verify(reserve().requested==full+range.count,"A two-sided solid lost its reverse lighting");
}

void reservations() {
    SurfaceAtlas::Range range{{4,30},32,0,0,5000};
    std::array ranges{range};
    std::vector<Draw> draws(7,Draw{range.mesh});
    draws[1].thinSheet = true;
    draws[2].masked = true;
    draws[2].thinSheet = true;
    draws[3].emissive = true;
    draws[4].castShadow = false;
    draws[5].alphaBlend = true;
    draws[6].primitiveIndex = 42;
    constexpr uint64_t budget = 32ull*1024*1024;
    auto first = cards::reserve(ranges,draws,0,budget,UINT32_MAX,true);
    verify(first.requested==25000 && first.capacity>=25000 &&
           first.linkOffset==32*first.capacity,"Ignored a copy or double-counted a sheet");
    // The replay word is optional even on a device with room for links.
    // Test both byte limits independently, including alignment slack.
    const auto bytes = uint64_t(first.capacity)*72;
    const auto storageBytes = first.capacity*40;
    verify(first.replayOffset(bytes,storageBytes)==36*first.capacity &&
           !first.replayOffset(bytes-1,storageBytes) && !first.replayOffset(bytes,storageBytes-1),
           "Shadow replay displaced a receiver or exceeded the device range");
    auto smaller = cards::reserve(ranges,std::span(draws).first(1),first.capacity,budget,UINT32_MAX,true);
    verify(smaller.capacity==first.capacity && smaller.requested==5000,"Thrashing surface residency");
    draws.push_back(draws[1]);
    auto more = cards::reserve(ranges,draws,first.capacity,budget,UINT32_MAX,true);
    verify(more.capacity>=35000 && more.requested==35000,"Could not grow surface allocation");
    auto dense = cards::reserve(ranges,draws,0,35000*64,UINT32_MAX,true);
    verify(dense.capacity==35000 && !dense.linkOffset,"Optional mask displaced resident records");
    auto split = cards::reserve(ranges,draws,0,budget,35000*32,true);
    verify(split.capacity==35000 && !split.linkOffset,"Mask exceeded storage range");
    auto limited = cards::reserve(ranges,draws,0,12500*64,UINT32_MAX,false);
    verify(limited.requested==35000 && limited.capacity==12500 && !limited.linkOffset,
           "Resident memory limit ignored");
    auto fixed = cards::reserve(ranges,draws,0,35000*80,UINT32_MAX,false,true);
    verify(fixed.capacity==35000 && fixed.stationaryOffset==35000*32 && !fixed.linkOffset,
           "Stationary light storage not available at the exact limit");
    auto tight = cards::reserve(ranges,draws,0,35000*80-1,UINT32_MAX,false,true);
    auto narrow = cards::reserve(ranges,draws,0,budget,35000*48-1,false,true);
    auto posed = cards::reserve(ranges,draws,0,35000*80,UINT32_MAX,true,true);
    auto shared = cards::reserve(ranges,draws,0,budget,UINT32_MAX,true,true);
    const auto both = shared.capacity*84u;
    const auto rangeLimit = shared.capacity*52u;
    verify(shared.linkOffset==32*shared.capacity && shared.stationaryOffset==36*shared.capacity &&
           cards::reserve(ranges,draws,0,both,rangeLimit,true,true).stationaryOffset==shared.stationaryOffset &&
           !cards::reserve(ranges,draws,0,both-1,rangeLimit,true,true).stationaryOffset &&
           !cards::reserve(ranges,draws,0,both,rangeLimit-1,true,true).stationaryOffset,
           "Stationary light prefix overlapped visibility links or exceeded the allocation");
    verify(tight.capacity>=35000 && narrow.capacity>=35000 && !tight.stationaryOffset &&
           !narrow.stationaryOffset && posed.linkOffset && !posed.stationaryOffset,
           "Stationary light storage displaced a receiver or a visibility link");
    verify(!fixed.replayOffset(budget,UINT32_MAX) && !dense.replayOffset(budget,UINT32_MAX) &&
           !cards::Reservation{0,UINT32_MAX/36,UINT32_MAX/36*32}.replayOffset(UINT64_MAX,UINT32_MAX),
           "Shadow replay requires real links and addressable storage");
    auto empty = cards::reserve(ranges,{},0,budget,UINT32_MAX,true);
    verify(!empty.requested && empty.capacity,"Empty scene requires a legal binding");
    draws.resize(600);
    std::ranges::fill(draws,Draw{range.mesh});
    ranges[0].count = SurfaceAtlas::maxTexels;
    auto large = cards::reserve(ranges,draws,0,UINT64_MAX,UINT32_MAX,true);
    verify(large.requested==uint64_t(draws.size())*SurfaceAtlas::maxTexels && !large.linkOffset &&
           large.capacity==UINT32_MAX/32,"Overflow in large-scene cache budget");
}

// Sample arbitrary points on the emitter and at its outer cone. The
// direct solver must never omit a receiver reachable from that source.
void movingLamps() {
    std::mt19937 engine(81359);
    auto random = [&] { return std::uniform_real_distribution<float>(0,1)(engine); };
    auto direction = [&] {
        vec3 p;
        do { p = vec3(random(),random(),random())*2.f-1.f; } while (glm::dot(p,p) < 0.0001f);
        return glm::normalize(p);
    };
    for (unsigned i = 0; i < 32000; ++i) {
        const auto axis = direction();
        const auto other = glm::normalize(glm::cross(axis,direction()));
        const auto center = direction()*random()*100.f;
        const auto radius = .001f + .7f*random();
        const auto half = glm::radians(90.f);
        const auto outer = (i%7 ? .0001f + 1.57f*random() : half) + (i>=16000 ? half : 0.f);
        const auto angle = i%3 ? outer : outer*random();
        const auto ray = std::cos(angle)*axis+std::sin(angle)*other;
        const auto p = center + direction()*radius + ray*(random()*70.f);
        const auto reach = std::max(radius,glm::length(p-center)+.002f);
        PointLight lamp{center,reach,vec3(1),radius};
        if (i%9) lamp.spot = {axis*3.f,0.f,outer};
        cards::LightVolume footprint(lamp);
        const float extent = i%3 == 0 ? 0.f : random();
        verify(footprint.affects({p-vec3(extent),p+vec3(extent*random())}),
               "Finite lamp footprint missed a lit point");
    }
    PointLight source{{0,0,0},5,vec3(1),.2f};
    source.spot = {{0,0,3},.1f,.2f};
    const cards::LightVolume spot(source);
    verify(!spot.affects({{-1,-1,-5},{1,1,-3}}) && !spot.affects({{4,0,0},{5,1,1}}) &&
           !spot.affects({{0,0,5.01f},{1,1,6}}) && spot.affects({{.19f,0,0},{.19f,0,0}}),
           "Spotlight support, apex or range is incorrect");
    source.spot.outer=glm::radians(135.f);
    const cards::LightVolume wide(source);
    verify(wide.affects({{3,0,-1},{3,0,-1}}) && wide.affects({{2,0,-2.1f},{2,0,-2.1f}}) &&
           !wide.affects({{1,0,-3},{1,0,-3}}),"Wide spotlight discarded a reachable rear receiver");
}

bool sunMask(const cards::SunCells& table, vec3 point, vec3 axis = vec3(1,0,0)) {
    auto cell = [&](unsigned i) { return glm::dot(glm::uintBitsToFloat(table[i]),vec4(point,1)); };
    const glm::vec2 p(cell(0),cell(1));
    if (glm::any(glm::lessThan(p,glm::vec2(0))) || glm::any(glm::greaterThanEqual(p,glm::vec2(64)))) return false;
    const auto at = glm::uvec2(p);
    return glm::dot(point,axis) <= glm::uintBitsToFloat(table[2+16*at.y+at.x/4][at.x&3]);
}

void beamEnvelopes() {
    // Every constructed blocker lies on one sampled, physically possible
    // shadow ray. Subpixel boxes stress the finite source and origin margin.
    std::mt19937 engine(34987);
    auto random = [&] { return std::uniform_real_distribution<float>(0,1)(engine); };
    auto direction = [&] {
        vec3 p;
        do { p = vec3(random(),random(),random())*2.f-1.f; } while (glm::dot(p,p) < 0.0001f);
        return glm::normalize(p);
    };
    for (unsigned i = 0; i < 16000; ++i) {
        Lighting light;
        light.sunLux = 0;
        const auto p = direction()*random()*100.f;
        const auto axis = direction();
        const auto normal = glm::normalize(glm::cross(axis,direction()));
        const auto offset = vec3(0.0001f);
        Bounds receiver{p-vec3(3*random()),p+vec3(3*random())};
        PointLight lamp{};
        vec3 hit;
        LightTriangle emitter{};
        if (i%2) {
            light.sunLux = 85000;
            light.daylight.direction = axis;
            light.daylight.angularRadius = 0.001f+random()*0.19f;
            float a = light.daylight.angularRadius*random();
            hit = p+random()*150.f*(axis*std::cos(a)+normal*std::sin(a));
        } else {
            const float distance = 0.3f+random()*50;
            const float radius = std::min(distance*0.8f,0.01f+random()*2);
            lamp.position = p+axis*distance;
            lamp.range = distance+0.001f;
            lamp.intensity = vec3(1);
            lamp.sourceRadius = radius;
            light.points = {&lamp,1};
            if (i%4 == 0) {
                // Pick any true triangle endpoint, including off-center
                // sources with a deliberately loose bounding sphere.
                emitter.a = lamp.position + normal*(.65f*radius);
                emitter.u = direction()*(.2f*radius);
                emitter.v = direction()*(.3f*radius);
                lamp.mesh.count = 1;
                light.triangles = {&emitter,1};
                float a = random(), b = random()*(1-a);
                const auto point = emitter.a + a*emitter.u + b*emitter.v;
                hit = p+random()*(point-p);
            } else {
                const float sine = radius*random()/distance;
                hit = p+random()*(distance-radius)*(axis*std::sqrt(1-sine*sine)+normal*sine);
            }
        }
        hit += direction()*0.00075f;
        const Bounds occluder{hit-offset,hit+offset};
        if (light.sunLux > 0) {
            const std::array<Bounds,2> both{{occluder, {vec3(-2),vec3(2)}}};
            const auto cells = cards::sunCells(both,light.daylight);
            verify(sunMask(cells,p,axis) && sunMask(cells,vec3(0),axis), "Sun cells discarded a moving shadow");
        }
        const auto beams = cards::influences({&occluder,1},light);
        verify(beams.size() == 1 && beams.front().affects(receiver),"Beam envelope rejected a possible shadow");
        // Decode the exact packed representation consumed by needsRelight.
        const auto data = beams.front().planes();
        const auto lo = glm::uintBitsToFloat(data[0]), hi = glm::uintBitsToFloat(data[1]);
        const auto a = glm::uintBitsToFloat(data[2]), b = glm::uintBitsToFloat(data[3]);
        float entry = 0, exit = lo.w;
        for (int j = 0; j < 3; ++j) {
            auto clip = [&](float coefficient, float distance) {
                if (coefficient>0) entry = std::max(entry,distance*coefficient);
                else exit = std::min(exit,distance*coefficient);
            };
            clip(a[j],p[j]-hi[j]);
            clip(b[j],lo[j]-p[j]);
        }
        verify(entry <= exit*(1+1e-5f)+1e-6f,"GPU clip rejected a possible shadow");
    }
    const Bounds box{vec3(-0.15f),vec3(0.15f)};
    Lighting sun;
    sun.daylight.direction = vec3(1,0,0);
    // Old and current poses must not bridge a teleport.
    const std::array<Bounds,2> poses{{box,{vec3(-1,9,0),vec3(1,10,1)}}};
    const auto cells = cards::sunCells(poses,sun.daylight);
    verify(sunMask(cells,vec3(-40,0,0)) && sunMask(cells,vec3(-40,10,1)) &&
           !sunMask(cells,vec3(-40,5,0)) && !sunMask(cells,vec3(-40,35,0)),
           "Sun cells merged two disjoint poses or wrapped a row");
    verify(!sunMask(cells,vec3(2,0,0)) && !sunMask(cells,vec3(-2,0,.65f)) &&
           sunMask(cells,vec3(-145,0,.65f)),"Sun cells lost the finite shadow cone");
    const auto beam = cards::influences({&box,1},sun).at(0);
    verify(beam.affects({{-3,0,0},{-2,0,0}}) && !beam.affects({{1,0,0},{2,0,0}}) &&
           !beam.affects({{-12,1,1},{-5,1.1f,1.1f}}), "Directional receiver pruning is incorrect");
    Lighting local;
    PointLight point{{1,0,0},2,vec3(1),0.05f};
    local.sunLux = 0;
    local.points = {&point,1};
    const auto cone = cards::influences({&box,1},local).at(0);
    verify(cone.affects({{-1,0,0},{0,0,0}}) && !cone.affects({{-3,0,0},{-2,0,0}}),
           "Local influence reaches beyond the lamp");
}

// The depth order deliberately jumps between opposite sides of a
// chart. Decode the coarse table like an earlier shader and the fine
// table like the current one. Both must include all possible hits.
void checkLayerMasks(unsigned axis, unsigned count, std::span<const Vertex> vertices,
                     std::span<const uint32_t> indices) {
    using Index = cards::LayerIndex;
    const SurfaceAtlas::Request request{{0,uint32_t(indices.size())},1};
    const auto atlas=SurfaceAtlas::bake(vertices,indices,{&request,1});
    const auto& range=atlas.ranges[0];
    const auto page=atlas.words[atlas.words[range.projection+5*axis+4]];
    Index index;
    const auto upload=index.build(atlas,vertices,indices,UINT32_MAX);
    verify(index.cells()==1 && (atlas.words[page]>>24)==count,"Missing deep layer index");
    const auto table=upload[page]*4;
    verify(upload.at(table)==atlas.words[page],"Masks changed unfiltered chart lookup");
    const int base=std::bit_cast<int32_t>(upload.at(table+1))>>10;
    const auto bins=upload[table+1]&1023u;
    const auto first=table+2+(bins+1)/2;
    const auto stride=(count+31)/32;
    const auto rows=2*(bins-1);
    verify(bins>=3 && base<0 && (upload.at(table+2)&65535u)==0 &&
           first+rows*stride==upload.size(),"Invalid extended depth table");
    for (unsigned j=0;j<rows;++j) {
        const auto coarse=1+j/2;
        const auto span=upload[table+2+coarse/2]>>(16*(coarse&1));
        const auto lo=span&255u, end=lo+((span>>8)&255u);
        verify(end<=count,"Coarse span outside cell");
        const int row=2*(base+1)+int(j);
        for (unsigned i=0;i<stride*32;++i) {
            const auto word=upload[first+j*stride+i/32];
            const bool set=(word & (1u<<(i&31)))!=0;
            if (i>=count) {
                verify(!set,"Unused mask bit set");
                continue;
            }
            const auto triangle=atlas.words[range.samples+2*i];
            const auto z=vertices[indices[3*triangle]].position[axis];
            // The quantized barycentric sum can round either way at
            // exactly three texels. Check the original plane against
            // the entire two-texel bin independently of that rounding.
            const float distance=std::abs(z-(2*row+1.f))-1.f;
            if (distance<2.999f) verify(set,"Mask excluded a possible layer");
            if (distance>3.001f) verify(!set,"Mask included a remote layer");
            if (set) verify(lo<=i && i<end,"Legacy span lost a masked layer");
        }
    }
    const auto bytes=uint32_t(upload.size()*4);
    verify(index.build(atlas,vertices,indices,bytes-4).empty() &&
           index.build(atlas,vertices,indices,bytes)==upload &&
           index.build(atlas,vertices,indices,bytes+4)==upload,"Partial mask table admitted");

    if (axis || count!=33) return;
    std::array<SurfaceAtlas::Request,96> requests;
    requests.fill(request);
    const auto many=SurfaceAtlas::bake(vertices,indices,requests);
    const auto scalar=index.build(many,vertices,indices,UINT32_MAX);
    Index::Batch reverse;
    verify(reverse.begin(many,vertices,indices,UINT32_MAX,8ull<<20,{}) && reverse.tasks()>1,
           "Missing parallel mask tasks");
    for (auto task=reverse.tasks();task;--task) reverse.run(task-1,{});
    Index parallel;
    std::vector<uint32_t> batched;
    verify(reverse.finish(parallel,batched,{}) && index.cells()>0 && parallel.cells()==index.cells() &&
           batched==scalar,"Page order changed masked tables");
}

void layerIntervals() {
    using Index = cards::LayerIndex;
    std::mt19937 random(9873);
    for (unsigned axis = 0; axis < 3; ++axis) {
        std::vector<Vertex> vertices;
        std::vector<uint32_t> indices;
        auto triangle = [&](float uv, float depth) {
            for (auto corner : {glm::vec2(.1f,.1f),glm::vec2(.8f,.1f),glm::vec2(.1f,.8f)}) {
                vec3 p;
                p[axis] = depth;
                p[(axis+1)%3] = uv+corner.x;
                p[(axis+2)%3] = corner.y;
                indices.push_back(uint32_t(vertices.size()));
                vertices.push_back({p,vec3(1)});
            }
        };
        // One maximally deep cell, an empty cell with a nonzero payload
        // offset, then an ordinary cell. Vary order within groups of four.
        for (int j = 0; j < 255; ++j) {
            const int layer = j < 252 ? j^3 : j;
            triangle(0,(layer-127)*7.f + float(random()%5)*.25f);
        }
        triangle(2,0);
        const SurfaceAtlas::Request request{{0,uint32_t(indices.size())},1};
        const auto atlas = SurfaceAtlas::bake(vertices,indices,{&request,1});
        const auto& range = atlas.ranges[0];
        const auto page = atlas.words[atlas.words[range.projection+5*axis+4]];
        verify((atlas.words[page] >> 24) == 255 && atlas.words[page+1] == 255,"Bad deep cell fixture");
        Index index;
        auto upload = index.build(atlas,vertices,indices,UINT32_MAX);
        Geometry source{vertices,indices};
        source.library=std::make_shared<const GeometryIdentity>();
        source.surfaces=&atlas;
        const SurfacePlan plan{UINT32_MAX,true,true};
        const auto limit=cards::PreparedSurface::requiredBytes(source,plan);
        for (auto n : {1u,2u,4u}) {
            JobScheduler jobs(n);
            verify(limit>0 && !cards::PreparedSurface::build(source,plan,jobs,limit-1) &&
                   !jobs.stats().accepted,"Admitted oversized surface work");
            auto prepared=cards::PreparedSurface::build(source,plan,jobs,limit);
            verify(prepared && prepared->matches(source,plan) && prepared->bytes()<=limit &&
                   prepared->upload()==upload && prepared->lookup()->layers.cells()==index.cells() &&
                   prepared->lookup()->coverage.bytes()>0,"Different prepared surface");
            auto other=source;
            other.library=std::make_shared<const GeometryIdentity>();
            verify(!prepared->matches(other,plan) && !prepared->matches(source,{1024,true,true}) &&
                   !prepared->matches(source,{UINT32_MAX,false,true}),"Stale geometry accepted");
            other=source;
            other.indices=other.indices.subspan(1);
            verify(!prepared->matches(other,plan),"Different stream accepted");
            std::stop_source cancel;
            cancel.request_stop();
            bool stopped=false;
            try { (void)cards::PreparedSurface::build(source,plan,jobs,limit,cancel.get_token()); }
            catch (const std::runtime_error&) { stopped=true; }
            verify(stopped && jobs.stats().accepted==1 && !jobs.stats().active,"Surface cancellation failed");
        }
        verify(index.cells() == 1 && upload.size() > atlas.words.size(),"Missing depth index");
        verify(!upload[page+1] && upload[page+2] == atlas.words[page+2],"Empty or single layer was corrupted");
        const auto table = upload[page]*4;
        verify(table >= atlas.words.size() && table+2 < upload.size() &&
               upload[table] == atlas.words[page],"Lost full cell on the fallback path");
        const auto bins = upload[table+1] & 1023u;
        const int base = std::bit_cast<int32_t>(upload[table+1]) >> 10;
        verify(base < 0 && bins > 255 && table+2+(bins+1)/2 <= upload.size(),"Signed depth range corrupted");
        for (int j = -1; j <= int(bins); ++j) {
            for (float f : {0.f,1.f,2.f,3.9999f}) {
                const auto hit = float(base+j)*4+f;
                unsigned span = 0;
                if (j >= 0 && j < int(bins)) span = upload[table+2+j/2] >> (16*(j&1));
                const auto first = span & 255u, end = first+((span>>8)&255u);
                verify(end <= 255 && end-first < 12,"Invalid or ineffective depth interval");
                for (unsigned i = 0; i < 255; ++i) {
                    const auto t = atlas.words[range.samples+2*i];
                    const float z = vertices[indices[3*t]].position[axis];
                    if (std::abs(hit-z) <= 2.5f)
                        verify(first <= i && i < end,"Depth interval excluded a possible receiver");
                }
            }
        }
        InstanceData instance{};
        instance.world = glm::scale(mat4(1),vec3(-2,1.5f,1));
        instance.world[1].x = .2f;
        instance.normal = glm::transpose(glm::inverse(instance.world));
        instance.lower = vec4(-2000);
        instance.upper = vec4(2000);
        auto flags = [&](bool rigid) { return index.projection(range,0,instance,rigid); };
        verify(flags(true) == (Index::indexed | Index::narrow) && flags(false) == Index::indexed,
               "Rigid and deforming instances used the same depth policy");
        instance.world[3].x = 1e7f;
        verify(flags(true) == Index::indexed,"Distant instance did not preserve full cell");
        instance.world[3].x = 0;
        instance.normal[1].y += .1f;
        verify(flags(true) == Index::indexed,"Unstable inverse did not preserve full cell");
        upload = index.build(atlas,vertices,indices,uint32_t(atlas.words.size()*4));
        verify(upload.empty() && !index.cells() && flags(true) == 0,"Storage limit broke raw fallback");
        auto aliased = atlas;
        aliased.words[range.projection+5*axis+4] += 1;
        verify(index.build(aliased,vertices,indices,UINT32_MAX).empty(),"Noncanonical chart was rewritten");
        auto invalid = atlas;
        invalid.words[range.samples] = 256;
        bool rejected = false;
        try {
            index.build(invalid,vertices,indices,UINT32_MAX);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        verify(rejected,"Invalid layer triangle was accepted");
        if (axis==0) {
            for (auto& vertex : vertices) vertex.position[axis]*=.4f;
            std::array<SurfaceAtlas::Request,160> requests;
            requests.fill(request);
            const auto many=SurfaceAtlas::bake(vertices,indices,requests);
            source.surfaces=&many;
            constexpr uint64_t allowance=8ull<<20;
            Index::Batch reverse;
            verify(reverse.begin(many,vertices,indices,UINT32_MAX,allowance,{}) &&
                   reverse.tasks()>1 && reverse.scratchBytes()<=allowance,"Page split did not fit");
            auto scalar=index.build(many,vertices,indices,UINT32_MAX);
            for (auto i=reverse.tasks();i;--i) reverse.run(i-1,{});
            Index parallel;
            std::vector<uint32_t> batched;
            verify(reverse.finish(parallel,batched,{}) && parallel.cells()==requests.size() &&
                   batched==scalar,"Reordered page jobs changed packed offsets");
            // Tight output capacity forces deterministic scalar prefix selection.
            const SurfacePlan tight{uint32_t(many.words.size()*4+512),false,true};
            auto prefix=index.build(many,vertices,indices,tight.storageRange);
            verify(!prefix.empty() && prefix!=scalar,"Bad tight chart fixture");
            const auto midway=uint32_t((many.words.size()+scalar.size())*2);
            Index::Batch partial;
            verify(partial.begin(many,vertices,indices,midway,allowance,{}),"Missing partial page trial");
            for (auto i=partial.tasks();i;--i) partial.run(i-1,{});
            auto clipped=index.build(many,vertices,indices,midway);
            verify(partial.finish(parallel,batched,{}) && parallel.cells()==index.cells() &&
                   batched==clipped && clipped!=scalar,"Partial page selection changed with order");
            for (auto n : {2u,4u,8u}) {
                JobScheduler jobs(n);
                for (auto selected : {SurfacePlan{UINT32_MAX,false,true},tight}) {
                    const auto baseline=cards::PreparedSurface::requiredBytes(source,selected);
                    for (auto extra : {uint64_t(0),allowance}) {
                        auto prepared=cards::PreparedSurface::build(source,selected,jobs,baseline+extra);
                        verify(prepared && prepared->upload()==(selected==tight ? prefix : scalar) &&
                               prepared->bytes()<=baseline,"Worker order or scratch budget changed surface tables");
                    }
                }
            }
        }
        // Exercise bit 31, partial words and the maximum layer count.
        for (unsigned count : {16u,31u,32u,33u,63u,64u,65u,127u,128u,255u}) {
            vertices.clear();
            indices.clear();
            for (unsigned j=0; j<count; ++j) triangle(0,float(int(j*37%count)-int(count/2))+axis*.25f);
            checkLayerMasks(axis,count,vertices,indices);
        }
    }
    std::cout << "Surface layer intervals, 255 layers, all axes and fallback transforms passed\n";
}

void refreshGroups() {
    // Two full opaque groups and a short tail. Put separated strips of
    // samples across a negative scale and shear, then test both sidednesses.
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    SurfaceAtlas atlas;
    for (uint32_t j = 0; j < 131; ++j) {
        vec3 p{0,0,10.f*float(j/32)};
        for (auto v : {p,p+vec3(1,0,0),p+vec3(0,1,0)}) {
            indices.push_back(uint32_t(vertices.size()));
            vertices.push_back({v,vec3(0,0,1)});
        }
        atlas.words.push_back(j);
        atlas.words.push_back(glm::packUnorm2x16({0.25f,0.25f}));
    }
    atlas.texels = 131;
    atlas.ranges.push_back({{0,393},4,0,0,131});
    atlas.ranges.push_back({{0,393},4,0,0,32});
    cards::Coverage coverage;
    coverage.build(atlas,vertices,indices);
    auto transform = glm::scale(mat4(1),vec3(-2,1.5f,0.7f));
    transform[2].x = 0.22f;
    std::vector<uint32_t> selected;
    Lighting lighting;
    lighting.daylight.direction = {0,1,0};
    for (uint32_t k = 0; k < 5; ++k) {
        const auto origin = vec3(transform*vec4(0.25f,0.25f,10.f*float(k),1));
        const auto shadow = origin+vec3(0,1,0);
        const Bounds blocker{shadow-0.01f,shadow+0.01f};
        const auto beams = cards::influences({&blocker,1},lighting);
        for (bool paired : {false,true}) {
            coverage.select(selected,0,transform,paired,false,beams);
            verify(selected.size() == 1 && selected.front() == (paired ? k : k/2),
                   "Incorrect refresh group or tail handling");
            PointLight lamp{shadow,1.5f,vec3(1),.05f};
            lamp.spot = {{0,-1,0},.2f,.4f};
            const std::array lamps{cards::LightVolume(lamp),cards::LightVolume(lamp)};
            coverage.selectLights(selected,0,transform,paired,false,lamps);
            verify(selected.size() == 1 && selected.front() == (paired ? k : k/2),
                   "Incorrect moving-light group selection or duplicate task");
        }
        const auto hole = shadow+vec3(0,0,0.16f);
        const Bounds lace{hole-0.01f,hole+0.01f};
        coverage.select(selected,0,transform,true,true,cards::influences({&lace,1},lighting));
        verify(std::ranges::find(selected,k) != selected.end(),"Masked cell expansion missed a refined texel");
    }
    const std::array<Bounds,2> occluders{{{{-1,2,-1},{10,3,41}},{{-2,1,2},{10,4,36}}}};
    coverage.select(selected,0,transform,true,false,cards::influences(occluders,lighting));
    verify(selected == std::vector<uint32_t>({0,1,2,3,4}),"Overlapping influences duplicated tasks");
    // Many instances share one tiny chart and a short list of movers.
    // A one-task query or a rejected root should need no candidate buffer.
    cards::Coverage::Scratch scratch;
    const auto beams = cards::influences(occluders,lighting);
    auto farWorld = transform;
    farWorld[3].x = 100.f;
    for (int i = 0; i < 4096; ++i) {
        coverage.select(selected,i&1,farWorld,i&2,i&4,beams,&scratch);
        verify(selected.empty(),"Rejected root retained a task");
    }
    coverage.select(selected,1,transform,true,true,beams,&scratch);
    verify(selected == std::vector<uint32_t>{0} && !scratch.candidates.capacity(),
           "Tiny or rejected chart allocated candidate storage");
    coverage.select(selected,0,transform,false,true,beams,&scratch);
    verify(selected == std::vector<uint32_t>({0,1,2}),"Scratch lost overlapping beam groups");
    // A broad query can encompass the unused power-of-two tail.
    // Neither single nor double-sided work may spill to the next draw.
    for (bool paired : {false,true}) {
        coverage.select(selected,0,transform,paired,true,beams,&scratch,true);
        const auto tasks = paired ? 5u : 3u;
        verify(selected.size()==tasks && selected.front()==0 && selected.back()==tasks-1 &&
               std::ranges::is_sorted(selected),"Coarse shadow search crossed the chart boundary");
    }
    const auto capacity = scratch.candidates.capacity();
    const PointLight testLamp{vec3(-.5f,.375f,0),1.5f,vec3(1),.05f};
    const cards::LightVolume lampRegion(testLamp);
    coverage.selectLights(selected,0,transform,true,false,{&lampRegion,1},&scratch);
    verify(selected == std::vector<uint32_t>{0} && scratch.candidates.capacity() == capacity,
           "Lamp query failed to reuse storage or inherited a beam");
    coverage.select(selected,0,transform,true,true,{},&scratch);
    verify(selected.empty(),"Empty query inherited a lamp");

    atlas.words[0] = 131;
    try {
        coverage.build(atlas,vertices,indices);
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Coverage accepted an invalid triangle");
}
} // namespace

void checkSurfaceRefresh() {
    animatedCapture();
    sourceReplay();
    emitterQuadrature();
    sheetQuadrature();
    lampPacking();
    faceReservations();
    reservations();
    beamEnvelopes();
    crowdShadows();
    motionCells();
    movingLamps();
    layerIntervals();
    refreshGroups();
    std::vector<cards::Pose> previous(9,{mat4(1),{vec3(-1),vec3(1)}});
    std::vector<InstanceData> live(9);
    for (auto& i : live) {
        i.world = mat4(1);
        i.lower = vec4(-1);
        i.upper = vec4(1);
        i.identity = {0,0,0,1};
    }
    Lighting lights;
    const auto clear = cards::compare(previous,live,lights);
    verify(clear.local && clear.beams.empty(),"Unchanged scene triggered shadow work");
    {
        auto flat=previous;
        flat[0].world[2]=vec4(0);
        flat[0].box.lower.z=flat[0].box.upper.z=0;
        const auto restored=cards::compare(flat,live,lights);
        verify(restored.local && restored.moved[0]==1 && !restored.beams.empty(),
               "A restored flat instance reused stale surface history");
    }
    live[0].identity.w=2;
    const auto hide=cards::compare(previous,live,lights);
    verify(hide.local && !hide.shapeOnly && hide.moved[0]==1 && hide.beams.size()==1,
           "Hiding did not invalidate the original shadow");
    previous[0].hidden=true;
    live[0].world[3].x=700;
    const auto parked=cards::compare(previous,live,lights);
    verify(parked.local && !parked.moved[0] && parked.beams.empty(),"Unseen motion cast a shadow");
    live[0].identity.w=1;
    const auto show=cards::compare(previous,live,lights);
    verify(show.local && !show.shapeOnly && show.moved[0]==1 && show.beams.size()==1,
           "Unhiding retained history or included both ends of a teleport");
    previous[0].hidden=false;
    live[0].world=mat4(1);
    live[5].identity.z = 1;
    live[7].identity.z = 1;
    std::array<MeshChange,2> poses{{{},{8,0.12}}};
    {
        auto shading=poses;
        shading[1].travel=0;
        shading[1].appearanceRevision=8;
        const auto recolored=cards::compare(previous,live,lights,shading);
        verify(recolored.local && recolored.moved[5]==1 && recolored.moved[7]==1 && !recolored.moved[0],
               "Morphing UV or color without moving vertices retained surface history");
    }
    // Identical world motion must limit history identically, even when
    // the local displacement and the placement use reciprocal scales.
    for (float unit:{0x1p-100f,0x1p-55f,1.f,0x1p40f}) {
        auto before=previous;
        auto after=live;
        auto motion=poses;
        before[5].world=after[5].world=glm::scale(mat4(1),vec3(unit));
        motion[1].travel=.05/double(unit);
        const auto moved=cards::compare(before,after,lights,motion);
        verify(moved.moved[5]==4,"Placement units changed the world travel history limit");
    }
    const auto cloth = cards::compare(previous,live,lights,poses);
    verify(cloth.local && cloth.shapeOnly && cloth.beams.empty() && cloth.deformation.size() == 2 &&
           cloth.moved[5] == 1 && cloth.moved[7] == 1 &&
           !cloth.moved[0],"Missed a change inside fixed outer bounds");
    verify(cloth.projections.size() == 40 && cloth.projections[31] == glm::uvec4(32,2,0,0),
           "Missing solar clip ranges");
    // A cloth panel can share a mesh with a much larger rigid support.
    // Clip solar and lamp replay to both moving endpoints only. Preserve
    // the full bounds for transport and for any rigid transform change.
    {
        auto baseline = previous;
        auto update = poses;
        baseline[5].shape.deformable = baseline[7].shape.deformable = Bounds{vec3(-.2f),vec3(.1f)};
        update[1].deformable = Bounds{vec3(.15f),vec3(.3f)};
        const auto narrow = cards::compare(baseline,live,lights,update);
        const auto first = narrow.projections.at(31).x;
        auto lo = glm::uintBitsToFloat(narrow.projections.at(first)).x;
        auto hi = glm::uintBitsToFloat(narrow.projections.at(first+1)).x;
        verify(lo < -.2f && lo > -.25f && hi > .3f && hi < .35f &&
               narrow.deformation.at(0).lower.x <= -1.f,"Moving parts lost coverage or included rigid mounts");
        auto translated = live;
        translated[5].world[3].x = .01f;
        const auto rigid = cards::compare(baseline,translated,lights,update);
        verify(!rigid.shapeOnly && !rigid.beams.empty() &&
               glm::uintBitsToFloat(rigid.beams.front().planes()[0]).x <= -1.f,"Rigid transform clipped a fixed part");
    }
    std::array<PointLight,64> lamps;
    for (auto& lamp : lamps) lamp = {vec3(3,0,0),10.f,vec3(1),0.15f};
    Lighting manyLights = lights;
    manyLights.points = lamps;
    const auto lit = cards::compare(previous,live,manyLights,poses);
    verify(lit.projections.size() == 32+2*65*4 && lit.projections[0].y == 6 &&
           lit.projections[1].y == 6 && lit.projections[30].y == 4 && lit.projections[31].y == 2,
           "High source bits lost an aliased emitter");
    previous[5].shape = previous[7].shape = poses[1];
    verify(cards::compare(previous,live,lights,poses).beams.empty(),"Stationary pose triggered refresh");
    poses[1] = {9,0.121};
    verify(cards::compare(previous,live,lights,poses).moved[5] == 12,"Travel must be relative to accepted pose");
    previous[5].shape = previous[7].shape = {};
    poses[0] = {10,0.008};
    const auto many = cards::compare(previous,live,lights,poses);
    verify(many.local && many.shapeOnly && many.moved[8] && many.beams.empty(),"Many shapes lost lighting history");
    live[5].world[3].x = 0.02f;
    const auto combined=cards::compare(previous,live,lights,poses);
    verify(combined.local && combined.mixed && !combined.shapeOnly && combined.beams.size()==1 &&
           combined.deformation.size()==9 && combined.projections.at(31).y==8,
           "Pose changes exhausted the rigid occluder allowance");
    for (unsigned index : {0u,8u}) {
        auto shifted=live;
        shifted[5].world=mat4(1);
        shifted[index].world[3].x=0.01f;
        const auto reordered=cards::compare(previous,shifted,lights,poses);
        verify(reordered.mixed && reordered.beams.size()==1 && reordered.projections.at(31).y==8,
               "Mixed motion depended on slot order");
        shifted[index].identity.w=2;
        const auto hidden=cards::compare(previous,shifted,lights,poses);
        verify(hidden.mixed && hidden.moved[index]==1 && hidden.beams.size()==1 &&
               hidden.deformation.size()==9,"Hiding one rigid caster reset a crowd");
    }
    live[5].lower.x += 0.02f;
    live[5].upper.x += 0.02f;
    poses[1].fullyDeformable=true;
    const auto actor=cards::compare(previous,live,lights,poses);
    verify(actor.local && actor.shapeOnly && actor.moved[5] && actor.projections[31].y==9 &&
           actor.deformation.size()==9,"Animated root forced a crowd-wide invalidation");
    auto quiet=previous;
    for (const auto i : {5u,7u}) quiet[i].shape=poses[1];
    const auto rigidActor=cards::compare(quiet,live,lights,poses);
    verify(rigidActor.local && rigidActor.shapeOnly && rigidActor.moved[5]==12 &&
           !rigidActor.moved[7],"Moving a held pose lost root motion");
    const auto smooth = cards::compare(previous,live,lights);
    verify(smooth.local && smooth.moved[5] == 12 && smooth.beams.size() == 1,
           "Small motion should preserve short history and combine shadow bounds");
    live[5].world[3].x = 2;
    live[5].lower.x = 1;
    live[5].upper.x = 3;
    const auto update = cards::compare(previous,live,lights);
    verify(update.local && update.moved[5] == 1 && !update.moved[4] && update.beams.size() == 2,
           "Missing previous or current occluder envelope");
    for (auto& i : live) i.world[3].x = 5;
    const auto widespread=cards::compare(previous,live,lights);
    verify(widespread.local && widespread.beams.size()==10 &&
           std::ranges::all_of(widespread.moved,[](uint8_t cap) { return cap==1; }),
           "Moving nine rigid instances discarded history or lost an endpoint");
    previous[0].affectsTransport=false;
    const auto sparse=cards::compare(previous,live,lights);
    verify(sparse.local && !sparse.moved[0] && sparse.moved[1] && sparse.beams.size()==9,"Non-caster cast a shadow");
    live[0].identity.w=2;
    verify(cards::compare(previous,live,lights).beams.size()==9,"Hiding a non-caster changed shadow bounds");
    std::cout << "Surface changes, 16000 finite rays, 16000 light volumes and paired task pruning passed\n";
}

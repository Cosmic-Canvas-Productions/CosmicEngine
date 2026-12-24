#include <Assets/Environment.hpp>
#include "PipelineInspection.hpp"
#include <Renderer/StandardModel.hpp>
#include <Renderer/Emitters.hpp>
#include <Renderer/EmitterProjection.hpp>
#include <Renderer/Vulkan/ShaderFeatures.hpp>
#include <glm/gtc/packing.hpp>
#include <spirv_reflect.h>

#include <algorithm>
#include <cmath>
#include <chrono>
#include <fstream>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class F> void reject(F&& operation, const char* message) {
    try { operation(); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error(message);
}

void embeddedPrograms() {
    const auto pack = cosmic::standard::shaders({});
    require(pack.rays.pairedSheetGather && !pack.software.pairedSheetGather &&
            !cosmic::RayShaders{}.pairedSheetGather,"Unexpected sheet queue specialization");
    auto code = [](std::span<const uint32_t> words) {
        require(words.size() > 5 && words.front() == 0x07230203u,"Invalid built-in shader module");
    };
    for (auto program : {pack.vertex,pack.fragment,pack.shadowVertex,pack.deferred.resolve,
                         pack.deferred.gbufferVertex,pack.deferred.gbufferFragment,pack.deferred.lighting,
                         pack.skyFragment,pack.cutoutShadowVertex,pack.cutoutShadowFragment,pack.cacheOverlayVertex,
                         pack.rays.classify,pack.rays.grouped,pack.rays.groupedBroad,pack.rays.groupedSheet,
                         pack.rays.groupedSharpSheet,pack.rays.groupedSharp,pack.rays.groupedFilm,pack.rays.groupedCoat,
                         pack.rays.selectMotion,pack.voxels.clear,
                         pack.voxels.voxelize,pack.voxels.integrate,pack.voxels.forward,pack.voxels.lighting}) code(program);
    auto reads = [](std::span<const uint32_t> words, uint32_t set, uint32_t binding) {
        const spv_reflect::ShaderModule reflection(words.size_bytes(),words.data());
        require(reflection.GetResult() == SPV_REFLECT_RESULT_SUCCESS,"Cannot reflect a standard program");
        const auto& module = reflection.GetShaderModule();
        uint32_t expected = 0;
        for (uint32_t i = 0; i < module.spec_constant_count; ++i) {
            const auto bit = module.spec_constants[i].constant_id - cosmic::vk::features::first;
            if (bit < cosmic::vk::features::count) expected |= 1u<<bit;
        }
        require(cosmic::vk::features::declared(words) == expected,
                "Pipeline specialization disagrees with reflected shader constants");
        for (uint32_t i = 0; i < module.descriptor_binding_count; ++i) {
            const auto& b = module.descriptor_bindings[i];
            if (b.set == set && b.binding == binding && b.accessed) return true;
        }
        return false;
    };
    auto readsDepth = [&](std::span<const uint32_t> words) { return reads(words,0,2); };
    require(readsDepth(pack.deferred.lighting) && readsDepth(pack.fragment),"Raster sun visibility needs depth");
    require(!readsDepth(pack.voxels.voxelize) && readsDepth(pack.voxels.integrate) &&
            readsDepth(pack.voxels.forward) && readsDepth(pack.voxels.lighting),
            "Voxel material capture must stay independent of the current sun shadow");
    for (auto program : {pack.deferred.resolve,pack.deferred.gbufferFragment,pack.rays.classify,
                         pack.rays.grouped,pack.rays.groupedBroad,pack.rays.groupedSheet,
                         pack.rays.groupedSharpSheet,pack.rays.groupedSharp,pack.rays.groupedFilm,pack.rays.groupedCoat,
                         pack.rays.selectMotion,pack.software.selectReceivers})
        require(!readsDepth(program),"A shared or grouped stage reads the raster shadow");
    const auto lighting = pack.software.filteredLighting;
    const spv_reflect::ShaderModule composite(lighting.size_bytes(),lighting.data());
    require(composite.GetResult() == SPV_REFLECT_RESULT_SUCCESS,"Cannot reflect lighting composition");
    const auto& module = composite.GetShaderModule();
    for (uint32_t i = 0; i < module.capability_count; ++i)
        require(module.capabilities[i].value != SpvCapabilityRayQueryKHR,"Shared composition requires hardware ray queries");
    require(pack.rays.gatherDirectFilm.empty() && pack.software.gatherDirectFilm.empty(),
            "Standard direct lighting should handle every material in one draw");
    for (const auto* rays : {&pack.rays,&pack.software}) {
        require(rays->tracedSun,"Standard ray pipelines should release the raster shadow");
        require(rays->stationaryIrradiance && rays->stationaryWithLinks,"Missing stationary lamp checkpoint");
        require(reads(rays->gather,3,0) && !reads(rays->filteredLighting,3,0) && !reads(rays->filteredLighting,2,10),
                "Filtered composition must consume the reconstructed light without tracing or reading AO again");
        for (auto program : {rays->lighting,rays->overlay,rays->voxelLighting,rays->voxelOverlay,
                             rays->reference,rays->surfaceCapture,
                             rays->surfaceUpdate,rays->cacheLighting,rays->gather,rays->cacheOverlay,
                             rays->filteredLighting,rays->mediumUpdate,rays->gatherFilm,rays->gatherDirect,
                             rays->rawCacheOverlay,rays->cacheInspector}) {
            code(program);
            require(!readsDepth(program),"A traced lighting stage reads the raster shadow");
        }
    }
}

void materials() {
    using namespace cosmic::standard;
    const auto validate = shaders({}).validateMaterials;
    require(validate != nullptr,"Missing standard material validator");
    const std::array table{opaque(0),opaque(1,{.wettable = 1,.cutoff = .3f}),
                           textile(1,{.2f,.5f}),foliage(1),glass(2),meshEmitter(2),decal(1)};
    validate(table,3);
    require(table[1].castShadow && table[1].alphaCutoff == .3f && table[2].thinSheet &&
            table[3].thinSheet && table[4].pane && !table[4].castShadow && table[5].emissive &&
            table[6].decal && table[6].alphaBlend,"Material routes changed");
    reject([&]{ validate(table,2); },"Accepted a missing texture layer");
    for (float value : {-1.f,1.1f,std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity()}) {
        reject([&]{ opaque(0,{.wettable = value}); },"Accepted bad film response");
        reject([&]{ textile(0,{.cutoff = value}); },"Accepted bad coverage");
        reject([&]{ foliage(0,{.transmission = value}); },"Accepted bad transmission");
        reject([&]{ decal(0,value); },"Accepted bad decal opacity");
    }
    reject([&]{ glass(1u << 24); },"Accepted an imprecise layer number");
    auto copy = table;
    copy[0].parameters.x = .5f;
    reject([&]{ validate(copy,3); },"Accepted a fractional texture layer");
    copy[0] = table[0];
    copy[1].parameters.w = 0;
    reject([&]{ validate(copy,3); },"Accepted different visibility in ray and raster shaders");
    for (size_t i = 0; i < table.size(); ++i) {
        auto wrong = table[i];
        wrong.thinSheet = !wrong.thinSheet;
        reject([&]{ validate({&wrong,1},3); },"Accepted inconsistent sheet metadata");
    }
}

void models() {
    using namespace cosmic;
    using namespace cosmic::standard;
    std::array<Vertex,4> points{{{{0,0,0},{0,0,1}},{{1,0,0},{0,0,1}},
                                  {{1,1,0},{0,0,1}},{{0,1,0},{0,0,1}}}};
    std::array<uint32_t,6> indices{0,1,2,0,2,3};
    std::array<MeshRange,2> parts{{{0,3},{3,3}}};
    const std::array sources{MeshSource{points,indices},MeshSource{points,indices,parts}};
    const std::array<uint8_t,4> pixel{128,128,255,255};
    const std::array layers{TextureLayer{{1,pixel},{1,pixel}}};
    const std::array materials{opaque(0),textile(0,{.2f,.5f})};
    Model model(sources,layers,materials);
    auto render = model.geometry();
    const auto& panel = model.mesh(1);
    require(model.primitive(2).range.firstIndex == 9 && model.primitive(2).materialSlot == 1 &&
            panel.firstPrimitive == 1 && panel.primitiveCount == 2 && panel.bounds.upper == glm::vec3(1,1,0),
            "Failed to preserve local sections and bounds");
    require(render.vertices.size() == 8 && render.indices[11] == 7 &&
            render.surfaces && render.surfaces->ranges.size() == 3 && !render.opaqueQueries && render.thinSheets,
            "Incorrect geometry or material specialization");
    auto trees = render.softwareGeometry();
    trees.validate(render.vertices,render.indices);
    require(trees.roots.size() == 3,"Software traversal lost a section");
    using Request = SurfaceAtlas::Request;
    auto whole = SurfaceAtlas::bake(points,indices,std::array{Request{{0,6},16}});
    auto split = SurfaceAtlas::bake(points,indices,std::array{Request{parts[0],16},Request{parts[1],16}});
    auto cooked = sources;
    cooked[0].charts = &whole;
    reject([&] { Model(cooked,layers,materials); },"Accepted incomplete model lighting charts");
    cooked[1].charts = &split;
    reject([&] { Model(cooked,layers,materials,8); },"Accepted incorrect chart density");
    std::stop_source cancellation;
    cancellation.request_stop();
    bool cancelled = false;
    try { Model(cooked,layers,materials,16,cancellation.get_token()); }
    catch (const std::runtime_error&) { cancelled = true; }
    require(cancelled,"Prepared a cancelled upload");
    const Model assembled(cooked,layers,materials);
    const auto& relocated = *assembled.geometry().surfaces;
    const std::array layout{MeshRange{0,6},MeshRange{6,3},MeshRange{9,3}};
    relocated.validate(layout,16);
    require(relocated.words == render.surfaces->words && relocated.pages == render.surfaces->pages &&
            relocated.texels == render.surfaces->texels,"Relocated charts differ from whole-model charts");
    ++split.ranges[0].mesh.firstIndex;
    reject([&] { Model(cooked,layers,materials); },"Accepted incorrect chart offset");

    auto first = model.createScene(), second = model.createScene();
    require(render.library && render.library == first->geometryKey() && render.library == second->geometryKey(),
            "Model lost the resource identity of a new scene");
    const auto id = first->add(1,glm::mat4(1),std::array{1u,0u});
    require(!second->contains(id) && first->draws().size() == 2,"Scene resources shared a live instance");
    const Model raster(sources,layers,std::span(materials).first(1),0);
    require(raster.geometry().library != render.library,"Different models shared a resource identity");
    require(!raster.geometry().surfaces && raster.geometry().opaqueQueries && !raster.geometry().thinSheets,
            "Opaque specialization, optional GI or sheet state incorrect");
    auto make = [&] { Model(sources,layers,materials,0); };
    parts[1].firstIndex = 0;
    reject(make,"Accepted overlapping mesh sections");
    parts[1].firstIndex = 3;
    indices[5] = 4;
    reject(make,"Local mesh indices escaped across streams");
    indices[5] = 3;
    points[2].normal = glm::vec3(0);
    reject(make,"Accepted zero normal");
    points[2].normal = glm::vec3(1,0,0);
    auto invalid = layers;
    invalid[0].color.size = 2;
    reject([&]{ Model(sources,invalid,materials); },"Accepted a short texture array");
    require(render.vertices[2].normal == glm::vec3(0,0,1) && render.indices[5] == 3,
            "Model kept dangling source data");
}

void authoredEmitters() {
    using namespace cosmic;
    using namespace cosmic::standard;
    const std::array<Vertex,4> vertices{{{{0,0,0},{0,0,1}},{{1,0,0},{0,0,1}},
                                         {{1,1,0},{0,0,1}},{{0,1,0},{0,0,1}}}};
    const std::array<uint32_t,6> indices{0,1,2,0,2,3};
    const std::array<MeshRange,2> parts{{{0,3},{3,3}}};
    const std::array sources{MeshSource{vertices,indices,parts}};
    const std::array<uint8_t,4> pixel{128,128,255,255};
    const std::array layers{TextureLayer{{1,pixel},{1,pixel}}};
    const std::array materials{opaque(0),meshEmitter(0),meshEmitter(0)};
    Model model(sources,layers,materials,0);
    auto scene=model.createScene();
    int reads=0;
    auto lookup=[&](uint32_t mesh,uint32_t section) {
        ++reads;
        require(mesh==0 && section<2,"Bad emissive section");
        return EmittingSection{vertices,std::span(indices).subspan(section*3,3)};
    };
    const std::vector<glm::vec3> colors{{0,0,0},{8,4,0},{0,4,8}};
    scene->setMaterialLights(std::make_unique<MaterialLights>(colors,lookup));
    auto panel=scene->add(0,glm::mat4(1),std::array{1u,2u});
    std::array room{PointLight{{0,3,0},10,{1,2,3},.02f}};
    auto render=[&](float scale=1.f) {
        Lighting lights;
        lights.points=room;
        lights.emissionScale=scale;
        scene->materialLights()->bind(*scene,lights);
        require(lights.points.front()==room.front(),"Lost the original point light");
        if (lights.points.size()>1) {
            require(lights.emitterScene==scene->id() && lights.emitterRevision==scene->emissionRevision(),
                    "Wrong emission revision");
            validateEmitter(lights.points[1],lights.triangles);
        }
        return lights;
    };
    auto lights=render();
    require(lights.points.size()==2 && lights.triangles.size()==2 &&
            lights.points[1].intensity==glm::vec3(1) && lights.points[1].mesh.area==1 && reads==2,
            "Area-weighted emission did not conserve flux");
    require(render(.5f).points[1].intensity==glm::vec3(.5f) && reads==2,"Power change rebuilt geometry");
    auto scale=glm::mat4(1);
    scale[1][1]=3;
    scale[3]=glm::vec4(7,-3,1,1);
    scene->setTransform(panel,scale);
    const auto moved=render();
    require(moved.points[1].intensity==glm::vec3(3) && moved.points[1].position==glm::vec3(7.5f,-1.5f,1) &&
            reads==4,"Source transform changed radiance or lost the light");
    scene->setMaterial(panel,1,0);
    require(render().points[1].intensity==glm::vec3(3,1.5f,0) && reads==5,"Emitting slot edit was ignored");
    scene->setVisible(panel,false);
    require(render().points.size()==1 && reads==5,"Hidden emitter still lights the room");
    scene->setVisible(panel,true);
    require(render().points.size()==2 && reads==6,"Visible emitter did not return");
    auto stale=render();
    reject([&]{scene->materialLights()->bind(*scene,stale);},"Rebound an active mesh light list");
    std::array<PointLight,64> full{};
    Lighting over;
    over.points=full;
    try {
        scene->materialLights()->bind(*scene,over);
        throw std::runtime_error("Light budget overflow accepted");
    } catch (const std::length_error&) {}
    require(over.points.data()==full.data() && over.triangles.empty(),"Rejected light list was overwritten");
    scene->remove(panel);
    require(render().points.size()==1 && reads==6,"Removed light survived");
}

void projections() {
    using namespace cosmic;
    const auto normal = glm::normalize(glm::vec3(3,4,0));
    const auto u = glm::vec3(0,0,1), v = glm::cross(normal,u);
    PointLight light{{2,3,4},20,{1,1,1},1.7f,{0,1,0,.5f}};
    LightTriangle t{light.position+.25f*normal,1,u,0,v,0};
    std::array faces{t,t};
    auto plane = EmitterProjection::fit(light,faces);
    const auto expected = .25f*normal+(u+v)/3.f;
    require(plane.valid() && glm::length(glm::vec3(plane.tail)-expected) < 1e-5f &&
            std::abs(plane.residualArea(normal)-.5f) < 1e-6f && plane.residualArea(-normal) == 0,
            "An isolated emitter lost sidedness or its position");
    light.mesh.guide.end = glm::uvec4(1);
    light.mesh.guide.x.x = normal.x*.5f;
    light.mesh.guide.y.x = normal.y*.5f;
    light.mesh.guide.offset.x = -.125f;
    auto front = EmitterProjection::fit(light,faces);
    require(front.valid() && glm::length(glm::vec3(front.x.x,front.y.x,front.z.x)-expected) < 1e-5f &&
            front.residualArea(normal) == 0,"Bad centroid in the directional group");
    light.sourceRadius = .1f;
    require(!EmitterProjection::fit(light,faces).valid(),"Accepted triangles outside the light bound");
    light.sourceRadius = 1.7f;
    light.mesh = {0,2,0,1};
    faces[1].v = -v;
    require(!EmitterProjection::fit(light,faces).valid(),"Anisotropic two-sided residual was approximated");
    light.mesh.count = 3;
    require(!EmitterProjection::fit(light,faces).valid(),"Projection read beyond the source array");

    // Smooth but non-uniform normal density. Its first and cross moments
    // are both nonzero, so a scalar fallback or flipped direction fails.
    std::vector<LightTriangle> sphere;
    light.mesh = {};
    constexpr int samples = 4096;
    auto direction = [](int i, int count) {
        const double y = 1.-2.*(i+.5)/count;
        const double f = i*2.399963229728653;
        const double r = std::sqrt(1-y*y);
        return glm::vec3(r*std::cos(f),y,r*std::sin(f));
    };
    double area = 0;
    for (int i = 0; i < samples; ++i) {
        auto n = direction(i,samples);
        const auto scale = .012f*(1+.35f*n.y+.57f*n.x*n.z);
        const auto tangent = glm::normalize(glm::cross(glm::vec3(0,1,0),n));
        sphere.push_back({light.position+n,1,.012f*tangent,0,scale*glm::cross(n,tangent),0});
        area += .006*scale;
    }
    light.mesh.count = samples;
    light.mesh.area = float(area);
    const auto fit = EmitterProjection::fit(light,sphere);
    require(fit.valid(),"Rejected a smooth distribution of normals");
    // The compressed light tree addresses original triangles followed by
    // nodes in depth-first order. Every face must appear exactly once.
    std::vector<EmitterNode> tree;
    auto projected = fit;
    projected.accelerate(light.mesh,sphere,tree);
    const auto firstEnd = projected.endNode;
    projected.accelerate(light.mesh,sphere,tree);
    require(projected.firstNode == firstEnd && projected.endNode == tree.size()+sphere.size(),
            "Consecutive emitter ranges overlap");
    std::vector<bool> visited(sphere.size(),false);
    auto contains = [](const EmitterNode& n, glm::vec3 p) {
        return glm::all(glm::lessThanEqual(n.lower,p)) && glm::all(glm::lessThanEqual(p,n.upper));
    };
    auto walk = [&](auto& self, uint32_t i) -> uint32_t {
        const auto& node = tree.at(i-sphere.size());
        require(node.escape > i && node.escape <= projected.endNode,"Broken emitter escape link");
        if (node.count) {
            require(node.escape == i+1 && node.count <= 4,"Invalid emitter leaf");
            for (uint32_t j = 0; j < node.count; ++j) {
                const auto f = node.faces[j];
                const auto& tri = sphere.at(f);
                require(!visited.at(f) && contains(node,tri.a) && contains(node,tri.a+tri.u) &&
                        contains(node,tri.a+tri.v),"Missing, duplicated or misplaced emitter");
                visited[f] = true;
            }
        } else {
            auto child = i+1;
            for (int j = 0; j < 2; ++j) {
                const auto& sub = tree.at(child-sphere.size());
                require(contains(node,sub.lower) && contains(node,sub.upper),"Emitter parent bounds");
                child = self(self,child);
            }
            require(child == node.escape,"Emitter traversal skipped a sibling");
        }
        return node.escape;
    };
    require(walk(walk,projected.firstNode) == projected.endNode &&
            std::all_of(visited.begin(), visited.end(),[](bool v) { return v; }),"Incomplete emitter tree");
    reject([&] { projected.accelerate({1,samples},sphere,tree); },"Emitter tree accepted out-of-range data");

    double peak = 0;
    for (int i = 0; i < 128; ++i) {
        const auto d = direction(i,128);
        double value = 0;
        for (auto& sample : sphere) value += .5*std::max(0.f,glm::dot(d,glm::cross(sample.u,sample.v)));
        peak = std::max(peak,std::abs(fit.residualArea(d)-value)/value);
    }
    require(peak < .001,"Directional fit lost projected emitter flux");
    std::cout << "Projected-area peak relative error " << peak << '\n';
}

void environment() {
    using cosmic::Environment;
    const auto sky = Environment::uniform();
    require(sky.radiance.size() == Environment::cubeWords && sky.brdf.size() == Environment::brdfWords,
            "Incorrect size of the standard environment");
    constexpr auto pi = std::numbers::pi_v<float>;
    for (size_t i = 0; i < sky.radiance.size(); i += 2) {
        const auto rg = glm::unpackHalf2x16(sky.radiance[i]);
        const auto ba = glm::unpackHalf2x16(sky.radiance[i+1]);
        require(rg.x == rg.y && rg.x == ba.x && std::abs(rg.x*pi-1) < .001f,"Uncalibrated cube");
    }
    require(std::abs(sky.header.diffuse[0].x*pi-1) < 1e-6f,"Uncalibrated diffuse sky");
    for (size_t i = 1; i < sky.header.diffuse.size(); ++i)
        require(sky.header.diffuse[i] == glm::vec4(0),"Unexpected directional sky coefficient");
    for (auto word : sky.brdf) {
        const auto v = glm::unpackHalf2x16(word);
        require(std::isfinite(v.x) && std::isfinite(v.y),"Non-finite material response");
    }
    // A real file also exercises the byte layout used by BakeEnvironment.
    const auto directory = std::filesystem::temp_directory_path() /
        ("cosmic-sky-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!std::filesystem::create_directory(directory)) throw std::runtime_error("Cannot create sky test directory");
    const auto path = directory / "standard-test.cibl";
    auto write = [&](const Environment::Header& head, bool damaged) {
        std::ofstream out(path,std::ios::binary);
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out.write(reinterpret_cast<const char*>(&head),sizeof(head));
        out.write(reinterpret_cast<const char*>(sky.radiance.data()),4*Environment::cubeWords);
        out.write(reinterpret_cast<const char*>(sky.brdf.data()),4*Environment::brdfWords);
        if (damaged) {
            uint32_t inf = 0x7c000000;
            out.seekp(sizeof(head));
            out.write(reinterpret_cast<const char*>(&inf),sizeof(inf));
        }
    };
    auto shouldFail = [&] {
        try { Environment::load(path); }
        catch (const std::runtime_error&) { return; }
        throw std::runtime_error("Accepted a corrupt lighting cache");
    };
    write(sky.header,false);
    const auto loaded = Environment::load(path);
    require(sky.radiance == loaded.radiance && sky.brdf == loaded.brdf,"Changed environment data on load");
    auto stale = sky.header;
    stale.version[6] = 0;
    write(stale,false);
    shouldFail();
    write(sky.header,true);
    shouldFail();
    std::filesystem::remove(path);
    std::filesystem::remove(directory);
}
} // namespace

void checkLightwell(const std::filesystem::path& directory);
void checkLibrary(const std::filesystem::path& directory);
void checkPicking();
void checkPressure(unsigned workers=0, bool persist=true);
void checkSunMap();
void checkViewports();
void checkPresentation();
void checkHeadless();
void checkDeviceRestart();
void checkTextureQueue();
void checkStreaming();
void checkSpotlights(unsigned workers=0, bool persist=true);
void checkStationaryLights();
void checkNearEmitters();
void checkNormalFrames();
void checkTraversal();
void traceTestFailures();

int main(int argc, char** argv) {
    traceTestFailures();
    try {
        if (argc==5 && std::string_view(argv[1])=="--inspect-pipelines") {
            cosmic::tests::exercisePipelines(argv[2],argv[3],argv[4],checkPressure,checkSpotlights);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--check-lightwell") {
            checkLightwell(argv[2]);
            return 0;
        }
        if (argc == 3 && std::string_view(argv[1]) == "--check-library") {
            checkLibrary(argv[2]);
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--check-picking") {
            checkPicking();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--check-sun-map") {
            checkSunMap();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--check-pressure") {
            checkPressure();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--check-traversal") {
            checkTraversal();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--check-normals") {
            checkNormalFrames();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--check-near-emitters") {
            checkNearEmitters();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--check-stationary") {
            checkStationaryLights();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--check-spotlights") {
            checkSpotlights();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--check-streaming") {
            checkStreaming();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--check-restart") {
            checkDeviceRestart();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--check-headless") {
            checkHeadless();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--check-presentation") {
            checkPresentation();
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--check-viewports") {
            checkViewports();
            return 0;
        }
        if (argc != 1) throw std::invalid_argument("Unknown standard test option");
        checkTextureQueue();
        embeddedPrograms();
        materials();
        models();
        authoredEmitters();
        environment();
        projections();
        std::cout << "Standard shader variants, typed materials, unit sky and damaged caches passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

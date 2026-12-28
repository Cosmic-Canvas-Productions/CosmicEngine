#include <Assets/Environment.hpp>
#include "PipelineInspection.hpp"
#include <Renderer/Standard/Programs.hpp>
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
#include <vector>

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
    require(pack.rays.surfaceMaterialMask && pack.software.surfaceMaterialMask &&
            !cosmic::RayShaders{}.surfaceMaterialMask,"Unexpected transport material mask");
    require(pack.rays.gatherMaterialMask && pack.software.gatherMaterialMask &&
            !cosmic::RayShaders{}.gatherMaterialMask,"Unexpected gather material mask");
    require(cosmic::RayShaders{}.surfaceLookup.empty(),"Custom packs must opt into pending receiver updates");
    require(cosmic::RayShaders{}.surfaceTrace.empty() && cosmic::RayShaders{}.surfaceResolve.empty() &&
            cosmic::RayShaders{}.surfaceResidentResolve.empty(),
            "Custom packs must opt into split path traversal");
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
        // Keep every user varying within 16 full FP32 locations.
        // An array consumes a location per element, including the last
        // entry when no later field would otherwise expose an overflow.
        auto checkVaryings=[](auto fields,uint32_t count) {
            for (uint32_t i=0;i<count;++i) {
                const auto& field=*fields[i];
                if (field.decoration_flags&SPV_REFLECT_DECORATION_BUILT_IN) continue;
                uint64_t extent=std::max(1u,field.numeric.matrix.column_count);
                for (uint32_t d=0;d<field.array.dims_count;++d) extent*=field.array.dims[d];
                require(field.location+extent<=16,"Exceeded the 64-component raster interface");
            }
        };
        if (module.shader_stage==SPV_REFLECT_SHADER_STAGE_VERTEX_BIT)
            checkVaryings(module.output_variables,module.output_variable_count);
        if (module.shader_stage==SPV_REFLECT_SHADER_STAGE_FRAGMENT_BIT)
            checkVaryings(module.input_variables,module.input_variable_count);
        for (uint32_t i=0;i<module.capability_count;++i) {
            const auto capability=module.capabilities[i].value;
            require(capability!=SpvCapabilityInt16 && capability!=SpvCapabilityFloat16,
                    "Material storage introduced optional 16-bit arithmetic");
        }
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
    using cosmic::standard::detail::materialProgram;
    using cosmic::vk::features::declared;
    auto overlay=pack;
    overlay.vertex=pack.cacheOverlayVertex;
    overlay.fragment=pack.rays.cacheOverlay;
    const auto dual=cosmic::standard::detail::dualTransmissionShader(overlay);
    for (auto program:{pack.rays.grouped,pack.rays.groupedBroad,pack.rays.groupedSharp,overlay.fragment,dual}) {
        const auto basic=materialProgram(program,0,0,0);
        code(basic);
        constexpr auto additional=1u<<(2712-cosmic::vk::features::first);
        constexpr auto pulledUV=1u<<(2711-cosmic::vk::features::first);
        require(basic.data()!=program.data() && (declared(program)&additional) &&
                (declared(basic)&~pulledUV)==(declared(program)&~(additional|pulledUV)),
                "Base-map specialization changed unrelated material switches");
        reads(basic,0,0); // Also check reflection and the full-precision interface.
        constexpr auto maps=((1u<<cosmic::baseMapCount)-1u) | (1u<<23);
        constexpr auto attributes=16u|64u|128u;
        require(materialProgram(program,maps,attributes,0).data()==basic.data(),
                "Base maps, adjustment, tangent or coverage flags lost their specialized path");
        // Check each field independently, including future bits. Any extra
        // UVs, transforms, optical lobes, wide samples, float textures,
        // retroreflection or expressions must restore the general module.
        for (unsigned bit=0;bit<32;++bit) {
            const auto mask=1u<<bit;
            require(materialProgram(program,maps,attributes,mask).data()==program.data(),
                    "Lost additional material feature");
            if (!(maps&mask))
                require(materialProgram(program,maps|mask,attributes,0).data()==program.data(),
                        "Lost optical or transformed map");
            if (!(attributes&mask))
                require(materialProgram(program,maps,attributes|mask,0).data()==program.data(),
                        "Lost extra UV or wide sample");
        }
        const auto shortened=program.first(program.size()-1);
        require(materialProgram(shortened,0,0,0).size()==shortened.size(),"Replaced a nonstandard program span");
        std::vector<uint32_t> copy(program.begin(),program.end());
        require(materialProgram(copy,0,0,0).data()==basic.data(),"Deferred program lost its cache identity");
        copy.back()^=1;
        require(materialProgram(copy,0,0,0).data()==copy.data(),"Replaced a custom shader of equal length");
    }
    for (auto program:{pack.software.cacheOverlay,pack.rays.groupedFilm,pack.rays.groupedSharpSheet,
                       pack.rays.groupedCoat,pack.fragment})
        require(materialProgram(program,0,0,0).data()==program.data(),"Replaced an unrelated material program");
    for (auto program:{pack.vertex,pack.cacheOverlayVertex,pack.deferred.gbufferVertex,
                      pack.cutoutShadowVertex,pack.cutoutShadowFragment})
        require(!reads(program,1,6),"Indexed raster path pulls a redundant geometry stream");
    const std::array ranges{cosmic::VertexUVRange{0,3,13}};
    cosmic::Geometry manyUVs;
    manyUVs.uvRanges=ranges;
    const auto pulled=cosmic::standard::shaders(manyUVs);
    require(!pack.pullRasterUVs && pulled.pullRasterUVs,"Incorrect raster UV layout selection");
    for (auto program:{pulled.vertex,pulled.cacheOverlayVertex,pulled.deferred.gbufferVertex})
        require(reads(program,1,5) && reads(program,1,6),"Missing wide UV geometry inputs");
    const std::array coordinates{glm::vec2{}};
    manyUVs.additionalUV=coordinates;
    auto layers=std::make_shared<cosmic::NativeTextures>();
    auto& layer=layers->layers.emplace_back();
    manyUVs.nativeTextures=layers;
    layer.active=true;
    layer.factors.transforms.resize(12);
    layer.factors.transforms.back().source=14;
    require(!cosmic::standard::shaders(manyUVs).pullRasterUVs,"Material-local UV mapping should fit the indexed path");
    layer.factors.transforms.emplace_back().source=2;
    require(cosmic::standard::shaders(manyUVs).pullRasterUVs,"High material-local UV mapping was lost");
    layer.factors.transforms.clear();
    layer.factors.physical.mask=cosmic::MaterialOptics::specularBit;
    require(cosmic::standard::shaders(manyUVs).pullRasterUVs,"High untransformed optical UVs were lost");
    auto readsDepth = [&](std::span<const uint32_t> words) { return reads(words,0,2); };
    auto verifyTargets = [&](const cosmic::Geometry& geometry,uint32_t count) {
        const auto deferred=cosmic::standard::shaders(geometry).deferred;
        for (auto program:{deferred.resolve,deferred.gbufferFragment}) {
            code(program);
            require(!readsDepth(program),"A deferred material pass reads the raster shadow");
            const spv_reflect::ShaderModule shader(program.size_bytes(),program.data());
            const auto& module=shader.GetShaderModule();
            uint32_t locations{};
            for (uint32_t i=0;i<module.output_variable_count;++i) {
                const auto location=module.output_variables[i]->location;
                require(location<count,"A material pass writes an unbound color attachment");
                if (location>=5) {
                    const auto format=count==8 ? SPV_REFLECT_FORMAT_R32G32B32A32_UINT : SPV_REFLECT_FORMAT_R32G32_UINT;
                    require(module.output_variables[i]->format==format,"Material output disagrees with optical storage");
                }
                locations|=1u<<location;
            }
            require(locations==(1u<<count)-1,"A material pass leaves a color attachment undefined");
        }
    };
    verifyTargets({},6);
    auto native=std::make_shared<cosmic::NativeTextures>();
    native->layers.resize(1);
    native->layers[0].factors.film.coat=.5f;
    cosmic::Geometry geometry;
    geometry.nativeTextures=native;
    verifyTargets(geometry,6);
    native->layers[0].active=true;
    verifyTargets(geometry,7);
    native->layers[0].factors.film.coat=0;
    verifyTargets(geometry,6);
    native->layers[0].factors.physical.mask=cosmic::MaterialOptics::specularBit;
    verifyTargets(geometry,6);
    auto& surfaceLayer=native->layers[0];
    auto& physical=surfaceLayer.factors.physical;
    // A black static tint contributes nothing. The same rest pose must
    // retain its storage when an animation can turn the layer on.
    for (auto mask:{cosmic::MaterialOptics::sheenBit,cosmic::MaterialOptics::anisotropyBit,
                    cosmic::MaterialOptics::iridescenceBit}) {
        physical.mask=mask;
        verifyTargets(geometry,6);
        surfaceLayer.motion.active=true;
        verifyTargets(geometry,8);
        surfaceLayer.motion.active=false;
        verifyTargets(geometry,6);
    }
    physical.iridescence[3]=.75f;
    verifyTargets(geometry,8);
    physical.mask=cosmic::MaterialOptics::anisotropyBit;
    physical.surface[0]=.5f;
    verifyTargets(geometry,8);
    physical.mask=cosmic::MaterialOptics::sheenBit;
    physical.sheen[0]=.25f;
    verifyTargets(geometry,8);
    native->layers[0].factors.film.coat=.5f;
    verifyTargets(geometry,8);
    require(reads(pack.deferred.lighting,2,18),"Deferred lighting cannot reconstruct optical layers");
    require(readsDepth(pack.deferred.lighting) && readsDepth(pack.fragment),"Raster sun visibility needs depth");
    require(!readsDepth(pack.voxels.voxelize) && readsDepth(pack.voxels.integrate) &&
            readsDepth(pack.voxels.forward) && readsDepth(pack.voxels.lighting),
            "Voxel material capture must stay independent of the current sun shadow");
    for (auto program : {pack.rays.classify,
                         pack.rays.grouped,pack.rays.groupedBroad,pack.rays.groupedSheet,
                         pack.rays.groupedSharpSheet,pack.rays.groupedSharp,pack.rays.groupedFilm,pack.rays.groupedCoat,
                         pack.rays.selectMotion,pack.software.selectReceivers})
        require(!readsDepth(program),"A shared or grouped stage reads the raster shadow");
    // Coverage rejection must keep early depth testing and must never
    // leave a texture lookup relying on a discarded neighbor's gradients.
    const auto checkCoverage=[&](std::span<const uint32_t> words) {
        code(words);
        bool mask=false,early=false;
        for (size_t i=5;i<words.size();) {
            const auto length=words[i]>>16;
            const auto op=words[i]&0xffffu;
            require(length && length<=words.size()-i,"Invalid overlay instruction");
            if (op==SpvOpDecorate && length==4 && words[i+2]==SpvDecorationBuiltIn &&
                words[i+3]==SpvBuiltInSampleMask) mask=true;
            if (op==SpvOpExecutionMode && length==3 && words[i+2]==SpvExecutionModeEarlyFragmentTests)
                early=true;
            require(op!=SpvOpImageSampleImplicitLod && op!=SpvOpImageSampleDrefImplicitLod &&
                    op!=SpvOpImageSampleProjImplicitLod && op!=SpvOpImageSampleProjDrefImplicitLod &&
                    op!=SpvOpImageQueryLod,"Overlay texture filtering needs explicit gradients or levels");
            i+=length;
        }
        require(mask && early,"Overlay lost raster coverage or early depth testing");
    };
    for (auto program:{pack.rays.cacheOverlay,pack.rays.rawCacheOverlay,
                       pack.software.cacheOverlay,pack.software.rawCacheOverlay}) {
        auto pair=pack;
        pair.vertex=pack.cacheOverlayVertex;
        pair.fragment=program;
        checkCoverage(program);
        checkCoverage(cosmic::standard::detail::dualTransmissionShader(pair));
    }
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
                             rays->surfaceLookup,rays->surfaceTrace,rays->surfaceResolve,rays->surfaceResidentResolve,
                             rays->surfaceUpdate,
                             rays->cacheLighting,rays->gather,rays->cacheOverlay,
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
                           textile(1,{.2f,.5f}),foliage(1),glass(2),meshEmitter(2),decal(1),unlit(1,{80,10,5}),
                           unlitColor(1,.4f),unlitColor(2,0,true),
                           unlitColor(1,0,false,cosmic::UnlitTexture::FrontColor)};
    validate(table,3);
    // Closed catalogs can omit unused features even with cutouts,
    // lights, sheets and transparent layers in the same scene.
    cosmic::Geometry binding{};
    binding.configureMaterials(std::span(table).first(7));
    require(binding.alphaTests && binding.thinSheets && binding.prewarmOverlays &&
            !binding.extendedMaterials && !binding.singleSided && !binding.opaqueQueries,
            "The renderer selected unused features or lost masked sheets");
    binding.configureMaterials(table);
    require(binding.extendedMaterials && !binding.singleSided,
            "Unlit radiance needs extended materials without a native texture directory");
    auto alternative=opaque(1);
    alternative.frontOnly=alternative.animatedCutoff=true;
    binding.configureMaterials(std::array{opaque(0),alternative});
    require(binding.extendedMaterials && binding.alphaTests && binding.singleSided &&
            !binding.opaqueQueries && !binding.thinSheets && !binding.prewarmOverlays,
            "An unassigned alternative lost winding or animated opacity");
    auto native=std::make_shared<cosmic::NativeTextures>();
    native->layers.resize(3);
    binding.nativeTextures=native;
    binding.configureMaterials(std::array{opaque(0),blend(1),transmission(2)});
    require(binding.extendedMaterials && binding.transmissiveMaterials &&
            binding.surfaceMaterials.sources.size()==3 && binding.surfaceMaterials.sources[0] &&
            !binding.surfaceMaterials.sources[1] && binding.surfaceMaterials.sources[2],
            "A camera overlay displaced a material visible to rays");
    binding.nativeTextures.reset();
    binding.configureMaterials(std::array{opaque(0)});
    require(binding.opaqueQueries && !binding.extendedMaterials && !binding.singleSided &&
            !binding.alphaTests && !binding.transmissiveMaterials && binding.surfaceMaterials.sources.empty(),
            "The previous catalog leaked into a replacement binding");
    require(table[1].castShadow && table[1].alphaCutoff == .3f && table[2].thinSheet &&
            table[3].thinSheet && table[4].pane && !table[4].castShadow && table[5].emissive &&
            table[6].decal && table[6].alphaBlend,"Material routes changed");
    require(!table[7].emissive && !table[7].castShadow && table[7].emission==glm::vec3(80,10,5) &&
            table[7].parameters.z==float(cosmic::UnlitTexture::Disabled),
            "An unlit lamp created a second light or changed its color");
    require(table[8].parameters.z==float(cosmic::UnlitTexture::BaseColor) && table[8].alphaCutoff==.4f &&
            !table[8].alphaBlend && !table[8].castShadow && !table[8].emissive &&
            table[9].parameters.z==float(cosmic::UnlitTexture::BaseColor) && table[9].sourceAlpha &&
            table[9].alphaBlend && !table[9].castShadow && !table[9].emissive,"Unlit alpha route changed");
    reject([&]{ unlitColor(0,.1f,true); },"Accepted conflicting unlit coverage");
    require(table[10].needsCoverageTest() && !table[9].needsCoverageTest() && !table[7].needsCoverageTest(),
            "Single-sided unlit geometry omitted the face coverage test");
    reject([&]{ unlitColor(0,0,false,cosmic::UnlitTexture::Disabled); },"Accepted an untextured color mode");
    auto invalid=table;
    invalid[8].parameters.z=.5f;
    reject([&]{ validate(invalid,3); },"Accepted a fractional texture mode");
    invalid=table;
    invalid[9].emission={0,1,0};
    reject([&]{ validate(invalid,3); },"Accepted extra emission on an unlit blend");
    reject([&]{ unlit(0,{-1,0,0}); },"Accepted negative unlit luminance");
    const std::array windows{transmission(0),transmission(1,.36f),transmission(2,0,true)};
    validate(windows,3);
    require(windows[0].transmission && windows[0].alphaBlend && !windows[0].sourceAlpha &&
            !windows[0].castShadow && !windows[0].pane && windows[1].needsCoverageTest() &&
            windows[1].parameters.w==.36f && windows[2].parameters.z==1,
            "Transmission, mask or opacity routes changed");
    reject([&]{ transmission(0,.1f,true); },"Accepted simultaneous blend and cutout for transmission");
    auto invalidWindow=windows;
    invalidWindow[0].reflectanceLayer=1;
    validate(invalidWindow,3);
    invalidWindow[0].transmission=false;
    reject([&]{ validate(invalidWindow,3); },"Accepted transmission without ordered RGB composition");
    invalidWindow=windows;
    invalidWindow[0].parameters.z=.5f;
    reject([&]{ validate(invalidWindow,3); },"Accepted an invalid transmission coverage mode");
    reject([&]{ validate(table,2); },"Accepted a missing texture layer");
    for (float value : {-1.f,1.1f,std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity()}) {
        reject([&]{ opaque(0,{.wettable = value}); },"Accepted bad film response");
        reject([&]{ foliage(0,{.transmission = value}); },"Accepted bad transmission");
        reject([&]{ decal(0,value); },"Accepted bad decal opacity");
    }
    for (float value : {-1.f,std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity()}) {
        reject([&]{ textile(0,{.cutoff = value}); },"Accepted bad coverage");
        reject([&]{ transmission(0,value); },"Accepted bad transmission cutout");
    }
    const std::array hidden{textile(0,{.cutoff=1.1f}),transmission(0,1.1f)};
    validate(hidden,1);
    for (const auto& layer:hidden)
        require(layer.needsCoverageTest() && layer.alphaCutoff==1.1f && layer.parameters.w==1.1f,
                "A fully masked surface was clamped or changed to opaque");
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
    scene->setMaterialLights(std::make_unique<MaterialLights>(colors,lookup,std::vector<float>{0,8,0}));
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
            for (const auto& source:lights.points.subspan(1)) validateEmitter(source,lights.triangles);
        }
        return lights;
    };
    auto lights=render();
    require(lights.points.size()==3 && lights.triangles.size()==2 &&
            lights.points[1].intensity==glm::vec3(1,.5f,0) && lights.points[2].intensity==glm::vec3(0,.5f,1) &&
            lights.points[1].mesh.area==.5f && lights.points[1].emitterMaterial==1 &&
            lights.points[2].emitterMaterial==2 && lights.emitterPaint.size()==1 &&
            lights.triangles[0].paint==1 && !lights.triangles[1].paint && reads==2,
            "Emitting material color, texture or flux was lost across sections");
    const auto dim=render(.5f);
    require(dim.points[1].intensity==glm::vec3(.5f,.25f,0) && dim.points[1].textureScale==4 && reads==2,
            "Power change rebuilt geometry or missed a texture");
    auto scale=glm::mat4(1);
    scale[1][1]=3;
    scale[3]=glm::vec4(7,-3,1,1);
    scene->setTransform(panel,scale);
    const auto moved=render();
    require(moved.points[1].intensity==glm::vec3(3,1.5f,0) && moved.points[2].intensity==glm::vec3(0,1.5f,3) &&
            moved.points[1].position==glm::vec3(7.5f,-1.5f,1) &&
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
    scene->materialLights()->bind(*scene,over);
    require(over.points.size()==65 && std::ranges::equal(over.points.first(64),full) &&
            over.points.back().mesh.count==1 && over.triangles.size()==1,
            "Material light did not cross a full light page");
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
        out.write(reinterpret_cast<const char*>(&head),Environment::legacyBytes);
        out.write(reinterpret_cast<const char*>(sky.radiance.data()),4*Environment::cubeWords);
        out.write(reinterpret_cast<const char*>(sky.brdf.data()),4*Environment::brdfWords);
        if (damaged) {
            uint32_t inf = 0x7c000000;
            out.seekp(Environment::legacyBytes);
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
void checkSurfaceBounces();
void checkPressure(unsigned workers=0, bool persist=true);
void checkSunMap(std::string_view group);
void checkViewports();
void checkPresentation();
void checkHeadless();
void checkDeviceRestart();
void checkTextureQueue();
void checkStreaming();
void checkSpotlights(unsigned workers=0, bool persist=true);
void checkStationaryLights();
void checkExtendedLights(std::string_view mode);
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
        if ((argc==2 || argc==3) && std::string_view(argv[1])=="--check-sun-map") {
            checkSunMap(argc==3 ? argv[2] : "all");
            return 0;
        }
        if (argc == 2 && std::string_view(argv[1]) == "--check-surface-bounces") {
            checkSurfaceBounces();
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
        if (argc == 3 && std::string_view(argv[1]) == "--check-extended-lights") {
            checkExtendedLights(argv[2]);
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

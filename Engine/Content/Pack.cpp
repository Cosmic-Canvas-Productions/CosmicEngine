#include "PackIO.h"

#include <Platform/PublishFile.hpp>
#include <Platform/FilePath.h>

namespace cosmic::content::detail {
using namespace pack;
namespace {

// Compiled from the source, dependencies, flags and build configuration.
// Kept outside the pack ABI so player files remain byte-for-byte identical.
Digest recipeVersion() { return Digest::compute(COSMIC_COOK_SIGNATURE); }

uint64_t save(const Library& library, std::ostream& out, const std::stop_token& stop,
              bool derived=false, PackLayout* layout=nullptr, Digest* identity=nullptr) {
    Writer w{out,stop};
    if (derived) {
        w.raw(cacheHeader.data(),cacheHeader.size());
        w.digest(recipeVersion());
        w.u32(uint32_t(library.models().size()));
        for (const auto& model : library.models()) {
            w.u32(model.file);
            w.u32(model.objects);
        }
    }
    const auto& stats = library.stats();
    const ImageIndex images(library.materials());
    const bool separate=!images.pages.empty();
    const bool lights=!library.imageLights().empty();
    const bool retro=lights || std::ranges::any_of(library.materials(),[](const auto& layer) {
        return layer.data->native.requiresExtendedSlots();
    });
    const bool scatter=retro || std::ranges::any_of(library.materials(),[](const auto& layer) {
        return (layer.data->native.factors.physical.mask&MaterialOptics::scatterBit)!=0;
    });
    const bool expressions=scatter || std::ranges::any_of(library.materials(),[](const auto& layer) {
        return !layer.data->native.expressions.empty();
    });
    const bool channels=expressions || std::ranges::any_of(library.meshes(),[](const auto& mesh) {
        return !mesh.data->channels.empty();
    });
    const bool mappings=channels || std::ranges::any_of(library.materials(),[](const auto& layer) {
        return layer.data->native.factors.mapped();
    });
    const bool typed=mappings || std::ranges::any_of(library.meshes(),[](const auto& mesh) {
        return !mesh.data->topologies.empty();
    });
    const bool optics=typed || std::ranges::any_of(library.materials(),[](const auto& layer) {
        return layer.data->native.factors.physical.mask!=0;
    });
    const bool attributes = optics || separate || std::ranges::any_of(library.meshes(),[](const auto& mesh) {
        return !mesh.data->tangents.empty() || !mesh.data->additionalUV.empty();
    }) || std::ranges::any_of(library.materials(),[](const auto& layer) { return layer.data->frontOnly; });
    const bool native = attributes || std::ranges::any_of(library.materials(),[](const auto& layer) {
        return layer.data->native.present();
    });
    const bool scaled = native || (library.chartDensity() && std::ranges::any_of(library.meshes(),[&](const auto& mesh) {
        return mesh.chartDensity != library.chartDensity();
    }));
    const bool independent = scaled || std::ranges::any_of(library.materials(),[](const auto& material) {
        return !material.data->reflectance.empty();
    });
    const bool colored = independent || std::ranges::any_of(library.meshes(),[](const auto& mesh) {
        return !mesh.data->colors.empty();
    });
    const bool extended = colored || std::ranges::any_of(library.materials(),[](const auto& layer) {
        return layer.data->extended();
    });
    const bool profiled = extended || std::ranges::any_of(library.materials(),[](const auto& layer) {
        return layer.data->profile != SurfaceProfile{};
    });
    const bool aliases = profiled || stats.geometryStreams != library.meshes().size() ||
                         stats.pixelStreams != library.materials().size();
    auto header = magic;
    const MaterialLayout materialLayout{optics,mappings,scatter,retro};
    if (lights) header.back()=separate ? lightImageFormat : lightFormat;
    else if (retro) header.back()=separate ? retroImageFormat : retroFormat;
    else if (scatter) header.back()=separate ? scatterImageFormat : scatterFormat;
    else if (expressions) header.back()=separate ? expressionImageFormat : expressionFormat;
    else if (channels) header.back()=separate ? channelImageFormat : channelFormat;
    else if (mappings) header.back()=separate ? mappingImageFormat : mappingFormat;
    else if (typed) header.back()=separate ? topologyImageFormat : topologyFormat;
    else if (optics) header.back()=separate ? opticalImageFormat : opticalFormat;
    else if (aliases) header.back() = separate ? imageFormat : attributes ? attributeFormat : native ? nativeFormat :
                                 scaled ? chartScaleFormat : independent ? reflectanceFormat :
                                 colored ? vertexColorFormat : extended ? lightingFormat :
                                 profiled ? surfaceFormat : sharedFormat;
    w.raw(header.data(),header.size());
    w.u32(library.textureSize());
    w.f32(library.chartDensity());
    w.text(library.catalog().encode());
    if (expressions) writeExpressions(w,library.materials(),retro);
    if (lights) writeLights(w,library.imageLights());
    if (separate) images.writeDirectory(w,materialLayout);
    if (layout) {
        layout->prefix=w.h.finish();
        layout->channelRows=channels;
    }
    for (const auto* image:images.pages) w.raw(image->data(),image->size());
    for (const auto& light:library.imageLights())
        for (const auto& face:light.faces) w.raw(face.encoded.data(),face.encoded.size());
    w.u32(uint32_t(library.files().size()));
    for (const auto& file : library.files()) {
        w.text(file.path);
        w.u64(file.size);
        w.digest(file.digest);
    }
    w.u32(uint32_t(library.warnings().size()));
    for (const auto& message : library.warnings()) w.text(message);
    w.u32(uint32_t(library.meshes().size()));
    uint32_t index = 0;
    for (const auto& mesh : library.meshes()) {
        w.u64(mesh.id);
        w.origin(mesh.origin);
        w.array(mesh.materials);
        if (aliases) {
            w.u32(mesh.storage.owner);
            if (mesh.storage.owner != index++) continue;
        }
        if (layout) w.beginPage();
        w.array(mesh.data->vertices);
        w.array(mesh.data->indices);
        w.array(mesh.data->sections);
        if (colored) w.array(mesh.data->colors);
        if (attributes) {
            w.array(mesh.data->tangents);
            w.array(mesh.data->additionalUV);
            if (typed) w.array(mesh.data->topologies);
            if (channels) w.array(mesh.data->channels.storage);
        }
        if (library.chartDensity()) {
            if (scaled) w.f32(mesh.chartDensity);
            w.u32(mesh.charts->pages);
            w.u32(mesh.charts->texels);
            w.array(mesh.charts->ranges);
            w.array(mesh.charts->words);
        }
        if (layout) w.endPage(layout->shapes);
    }
    w.u32(uint32_t(library.materials().size()));
    index = 0;
    for (const auto& layer : library.materials()) {
        w.u64(layer.id);
        w.origin(layer.origin);
        for (const auto& key : layer.channels) w.digest(key);
        if (aliases) {
            w.u32(layer.storage.owner);
            if (layer.storage.owner != index++) continue;
        }
        if (layout) w.beginPage();
        w.f32(layer.data->cutoff);
        w.u32((layer.data->blend ? 2u : uint32_t(layer.data->decal)) | (uint32_t(layer.data->frontOnly)<<2));
        if (profiled) {
            const auto& profile = layer.data->profile;
            w.u32(uint32_t(profile.model));
            w.f32(profile.weight);
            w.f32(profile.ior);
            w.f32(profile.opticalDepth);
        }
        if (extended) {
            for (int i=0; i<3; ++i) w.f32(layer.data->emission[i]);
            const auto& sampling=layer.data->sampling;
            w.u32(sampling.color.bits);
            w.u32(sampling.surface.bits);
            w.u32(sampling.normal.bits);
            w.u32(sampling.emission.bits);
            w.u32(sampling.occlusion.bits);
        }
        w.array(layer.data->color);
        w.array(layer.data->surface);
        if (extended) w.array(layer.data->lighting);
        if (independent) w.array(layer.data->reflectance);
        if (native) writeNative(w,layer.data->native,materialLayout,separate ? &images.bindings.at(layer.storage.slot) : nullptr);
        if (layout) w.endPage(layout->layers);
    }
    checkStop(stop);
    const auto footer = w.h.finish();
    out.write(reinterpret_cast<const char*>(footer.bytes.data()),32);
    if (identity) *identity=footer;
    if (layout) {
        layout->digest=footer;
        layout->bytes=w.length+32;
    }
    return w.length+32;
}
} // namespace

void saveIndexed(const Library& library, std::ostream& out, std::stop_token cancel, PackLayout& ranges) {
    save(library,out,cancel,false,&ranges);
}

uint64_t writeDerived(const Library& library, std::ostream& out, std::stop_token stop) {
    return save(library,out,stop,true);
}
} // namespace cosmic::content::detail

namespace cosmic::content {
using namespace detail;

LibraryPtr Loader::loadPack(const fs::path& sourcePath, const LibraryPtr& previous, std::stop_token stop,
                            CacheIndex* derived) {
    const auto path=platform::fileIoPath(sourcePath);
    const auto length = fs::file_size(path);
    require(length >= 40 && length <= maxPack,"Invalid content pack size");
    Reader read(path,length,stop);
    // The footer is a hint, never a proof. Verify every byte against
    // the previously accepted checksum and recheck the footer at EOF.
    // A changed file takes the ordinary parser and structural validation.
    const bool probe = !derived && previous && previous->stats().packed && previous->data->packBytes == length;
    const auto bytesRead = length + (probe ? 32 : 0);
    if (probe && read.probe() == previous->data->packHash) {
        read.verifyPrevious(previous->data->packHash);
        checkStop(stop);
        auto result = std::make_shared<Library>(*previous);
        auto& stats = result->metrics;
        stats.bytesRead = bytesRead;
        stats.meshesReused = uint32_t(previous->meshes().size());
        stats.materialsReused = uint32_t(previous->materials().size());
        stats.chartsBaked = 0;
        stats.chartScratchPeak = 0;
        return result;
    }
    std::array<uint8_t,8> header;
    if (derived) {
        read.raw(header.data(),header.size());
        require(header == cacheHeader && read.digest() == recipeVersion(),"Incompatible content cache");
        const auto count = read.u32();
        require(count < maxFiles,"Invalid cache placement count");
        derived->placements.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            const auto file = read.u32(), objects = read.u32();
            require(file && file < maxFiles && objects && objects <= scene::Document::maxObjects,
                    "Invalid cache placement metadata");
            derived->placements.push_back({file,objects});
        }
    }
    read.raw(header.data(),header.size());
    const bool legacy = header.back() == 1;
    const bool lights = header.back()==lightFormat || header.back()==lightImageFormat;
    const bool retro = lights || header.back()==retroImageFormat || header.back()==retroFormat;
    const bool scatter = retro || header.back()==scatterImageFormat || header.back()==scatterFormat;
    const bool compound = scatter || header.back()==expressionImageFormat || header.back()==expressionFormat;
    const bool channels = compound || header.back()==channelImageFormat || header.back()==channelFormat;
    const bool mappings = channels || header.back()==mappingImageFormat || header.back()==mappingFormat;
    const bool typed = mappings || header.back()==topologyImageFormat || header.back()==topologyFormat;
    const bool optics = typed || header.back()==opticalImageFormat || header.back()==opticalFormat;
    const MaterialLayout materialLayout{optics,mappings,scatter,retro};
    const bool separate = header.back()==lightImageFormat || header.back()==retroImageFormat || header.back()==scatterImageFormat || header.back()==expressionImageFormat || header.back()==imageFormat || header.back()==opticalImageFormat ||
                          header.back()==topologyImageFormat || header.back()==mappingImageFormat || header.back()==channelImageFormat;
    const bool attributes = optics || separate || header.back() == attributeFormat;
    const bool native = attributes || header.back() == nativeFormat;
    const bool scaled = native || header.back() == chartScaleFormat;
    const bool independent = scaled || header.back() == reflectanceFormat;
    const bool colored = independent || header.back() == vertexColorFormat;
    const bool extended = colored || header.back() == lightingFormat;
    const bool profiled = extended || header.back() == surfaceFormat;
    const bool aliases = profiled || header.back() == sharedFormat;
    require(!derived || !legacy,"Invalid content cache version");
    if (legacy || aliases) header.back() = magic.back(); // v1 needs charts rebuilt from geometry.
    require(header == magic,"Unsupported content pack format");
    Builder builder(stop,*this);
    if (aliases) builder.shared = std::make_unique<Builder::SharedData>();
    builder.size = read.u32();
    builder.density = read.f32();
    validateOptions(builder.size,builder.density);
    auto catalog = scene::AssetCatalog::decode(read.text(32*MiB));
    auto expressions=compound ? readExpressions(read,!scatter,retro,lights && !separate && catalog.entries().empty()) : std::vector<TextureExpressions>{};
    const auto lightPages=lights ? readLights(read,builder.imageLights) : LightPages{};
    ImageDirectory directory;
    std::vector<NativeImage> images;
    if (separate) {
        directory=readDirectory(read,length,materialLayout,expressions);
        images.reserve(directory.pages.size());
        for (const auto& page:directory.pages) {
            chargeImage(builder.encodedBytes,page.size);
            images.push_back(readImage(read,page.size,allocateImage,&page.digest));
        }
    }
    for (size_t i=0;i<lightPages.size();++i) {
        auto& light=builder.imageLights[i];
        for (const auto& page:lightPages[i]) {
            chargeImage(builder.encodedBytes,page.size);
            light.faces.push_back(readImage(read,page.size,allocateImage,&page.digest));
        }
        require(light.digest==light.identity(),"Image light identity mismatch");
        light.validate(stop);
    }
    const auto files = read.u32();
    require(files <= maxFiles,"Too many packed dependencies");
    for (uint32_t i = 0; i < files; ++i)
        builder.sources.push_back({read.text(2048),read.u64(),read.digest()});
    const auto messages = read.u32();
    require(messages <= maxMessages,"Too many packed warnings");
    for (uint32_t i = 0; i < messages; ++i) builder.warnings.push_back(read.text(2048));
    const auto meshes = read.u32();
    // Mesh rows precede materials. A light-only pack can have filter
    // materials, a separate environment table, or neither.
    require(meshes ? meshes<=maxMeshes && meshes<catalog.entries().size() :
                     catalog.entries().empty() || catalog.entries().front().kind==scene::AssetKind::Material,
            "Invalid packed mesh count");
    builder.meshes.reserve(meshes);
    size_t slots = maxEdges;
    for (uint32_t i = 0; i < meshes; ++i) {
        auto& mesh = builder.meshes.emplace_back();
        mesh.id = read.u64();
        read.origin(mesh.origin,files);
        read.array(mesh.materials,std::min<size_t>(maxSections,slots));
        slots -= mesh.materials.size();
        if (aliases) {
            // Only direct references to already materialized entries.
            // The mapping is rebuilt from the pointers after ID sorting.
            const auto owner = mesh.storage.owner = read.u32();
            require(owner <= i,"Invalid packed geometry owner");
            if (owner != i) {
                const auto& source = builder.meshes[owner];
                require(source.storage.owner == owner && mesh.origin.inputs == source.origin.inputs &&
                        mesh.materials.size() == source.materials.size(),"Inconsistent packed mesh alias");
                mesh.data = source.data;
                mesh.charts = source.charts;
                mesh.chartDensity = source.chartDensity;
                continue;
            }
        }
        auto data = std::make_shared<Geometry>();
        read.array(data->vertices,UINT32_MAX,&builder.used);
        read.array(data->indices,UINT32_MAX,&builder.used);
        read.array(data->sections,maxSections,&builder.used);
        if (colored) read.array(data->colors,data->vertices.size(),&builder.used,true);
        if (attributes) readAttributes(read,*data,optics,mappings,&builder.used);
        if (typed) read.array(data->topologies,data->sections.size(),&builder.used,true);
        if (channels) read.array(data->channels.storage,maxCooked,&builder.used,true);
        mesh.data = std::move(data);
        mesh.chartDensity = scaled && builder.density ? read.chartRate() : builder.density;
        if (builder.density && !legacy) {
            auto atlas = std::make_shared<SurfaceAtlas>();
            read.charts(*atlas,mesh.data->sections.size());
            mesh.charts = std::move(atlas);
        }
    }
    const auto layers = read.u32();
    require(layers <= maxMaterials && layers+meshes == catalog.entries().size(),"Invalid packed material count");
    builder.materials.reserve(layers);
    size_t physical{};
    const auto size = size_t(builder.size)*builder.size*4;
    for (uint32_t i = 0; i < layers; ++i) {
        auto& material = builder.materials.emplace_back();
        material.id = read.u64();
        read.origin(material.origin,files);
        for (auto& key : material.channels) key = read.digest();
        if (aliases) {
            const auto owner = material.storage.owner = read.u32();
            require(owner <= i,"Invalid packed material owner");
            if (owner != i) {
                const auto& source = builder.materials[owner];
                require(source.storage.owner == owner && material.origin.inputs == source.origin.inputs &&
                        material.channels == source.channels,"Inconsistent packed material alias");
                material.data = source.data;
                continue;
            }
        }
        auto data = std::make_shared<Pixels>();
        readSurface(read,*data,profiled,extended,attributes);
        read.array(data->color,size,&builder.used);
        read.array(data->surface,size,&builder.used);
        if (extended) read.array(data->lighting,size,&builder.used,true);
        if (independent) read.array(data->reflectance,size,&builder.used,true);
        if (compound) {
            require(physical<expressions.size(),"Missing material texture expression row");
            data->native.expressions=std::move(expressions[physical]);
        }
        if (separate) {
            require(physical<directory.bindings.size(),"Missing native material bindings");
            readNative(read,*data,materialLayout,&builder.encodedBytes,&directory.bindings[physical],images);
        } else if (native) readNative(read,*data,materialLayout,&builder.encodedBytes);
        ++physical;
        material.data = std::move(data);
    }
    require(!separate || physical==directory.bindings.size(),"Extra native material bindings");
    require(!compound || physical==expressions.size(),"Extra material texture expressions");
    builder.packHash = read.verify();
    builder.packBytes = length;
    builder.stats.packed = true;
    builder.stats.bytesRead = bytesRead;
    return builder.finish(std::move(catalog));
}

void Library::saveNew(const std::filesystem::path& output) const {
    saveNew(output,{});
}
void Library::saveNew(const std::filesystem::path& output, std::stop_token stop) const {
    (void)writePack(output,stop);
}
Digest Library::writePack(const std::filesystem::path& output, std::stop_token stop) const {
    detail::checkStop(stop);
    detail::require(output.extension() == ".cpack","Use a .cpack filename");
    Digest digest;
    platform::writeNew(output,[&](std::ostream& stream) {
        detail::save(*this,stream,stop,false,nullptr,&digest);
    });
    return digest;
}
} // namespace cosmic::content

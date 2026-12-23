#include "PackIO.h"

#include <Platform/PublishFile.hpp>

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
    const bool profiled = std::ranges::any_of(library.materials(),[](const auto& layer) {
        return layer.data->profile != SurfaceProfile{};
    });
    const bool aliases = profiled || stats.geometryStreams != library.meshes().size() ||
                         stats.pixelStreams != library.materials().size();
    auto header = magic;
    if (aliases) header.back() = profiled ? surfaceFormat : sharedFormat;
    w.raw(header.data(),header.size());
    w.u32(library.textureSize());
    w.f32(library.chartDensity());
    w.text(library.catalog().encode());
    if (layout) layout->prefix=w.h.finish();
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
        if (library.chartDensity()) {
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
        w.u32(uint32_t(layer.data->decal));
        if (profiled) {
            const auto& profile = layer.data->profile;
            w.u32(uint32_t(profile.model));
            w.f32(profile.weight);
            w.f32(profile.ior);
            w.f32(profile.opticalDepth);
        }
        w.array(layer.data->color);
        w.array(layer.data->surface);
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

LibraryPtr Loader::loadPack(const fs::path& path, const LibraryPtr& previous, std::stop_token stop,
                            CacheIndex* derived) {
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
            require(file && file < maxFiles && objects >= 2 && objects <= scene::Document::maxObjects,
                    "Invalid cache placement metadata");
            derived->placements.push_back({file,objects});
        }
    }
    read.raw(header.data(),header.size());
    const bool legacy = header.back() == 1;
    const bool profiled = header.back() == surfaceFormat;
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
    const auto files = read.u32();
    require(files <= maxFiles,"Too many packed dependencies");
    for (uint32_t i = 0; i < files; ++i)
        builder.sources.push_back({read.text(2048),read.u64(),read.digest()});
    const auto messages = read.u32();
    require(messages <= maxMessages,"Too many packed warnings");
    for (uint32_t i = 0; i < messages; ++i) builder.warnings.push_back(read.text(2048));
    const auto meshes = read.u32();
    require(meshes && meshes <= maxMeshes && meshes < catalog.entries().size(),"Invalid packed mesh count");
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
                checkSize(builder.used,source.data->bytes());
                mesh.data = source.data;
                mesh.charts = source.charts;
                if (mesh.charts) {
                    require(mesh.charts->bytes() <= read.chartBytesLeft,"Excessive logical chart bytes");
                    read.chartBytesLeft -= mesh.charts->bytes();
                }
                continue;
            }
        }
        auto data = std::make_shared<Geometry>();
        read.array(data->vertices,UINT32_MAX,&builder.used);
        read.array(data->indices,UINT32_MAX,&builder.used);
        read.array(data->sections,maxSections,&builder.used);
        mesh.data = std::move(data);
        if (builder.density && !legacy) {
            auto atlas = std::make_shared<SurfaceAtlas>();
            read.charts(*atlas,mesh.data->sections.size());
            mesh.charts = std::move(atlas);
        }
    }
    const auto layers = read.u32();
    require(layers <= maxMaterials && layers+meshes == catalog.entries().size(),"Invalid packed material count");
    builder.materials.reserve(layers);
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
                checkSize(builder.used,source.data->bytes());
                material.data = source.data;
                continue;
            }
        }
        auto data = std::make_shared<Pixels>();
        readSurface(read,*data,profiled);
        read.array(data->color,size,&builder.used);
        read.array(data->surface,size,&builder.used);
        material.data = std::move(data);
    }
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

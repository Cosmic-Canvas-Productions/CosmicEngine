#include "Detail.h"
#include "Images.h"

#include <Core/Diagnostics.hpp>
#include <cstring>
#include <map>
#include <memory_resource>
#include <tuple>

namespace cosmic::content {
namespace {
const auto linearChannel = [] {
    std::array<float,256> table;
    for (unsigned i = 0; i < table.size(); ++i) {
        const auto v = float(i)/255;
        table[i] = v <= .04045f ? v/12.92f : std::pow((v+.055f)/1.055f,2.4f);
    }
    return table;
}();
}

// The renderer samples a uniform area light per object. Integrate the
// unpremultiplied emitter tint in linear space, once at publication.
glm::vec3 SurfaceProfile::radiance(std::span<const uint8_t> srgb) const {
    if (model != SurfaceModel::Emitter) return glm::vec3(0);
    if (srgb.empty() || srgb.size()%4) throw std::invalid_argument("Missing emitter tint");
    glm::dvec3 sum(0);
    for (size_t i = 0; i < srgb.size(); i += 4) {
        sum.x += linearChannel[srgb[i]];
        sum.y += linearChannel[srgb[i+1]];
        sum.z += linearChannel[srgb[i+2]];
    }
    return glm::vec3(sum*(double(weight)/double(srgb.size()/4)));
}
} // namespace cosmic::content

namespace cosmic::content::detail {
namespace {
constexpr auto crcTable = [] {
    std::array<std::array<uint32_t,256>,8> tables{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t v = i;
        for (auto& row : tables) {
            for (int bit = 0; bit < 8; ++bit) v = (v>>1)^((v&1) ? 0xedb88320u : 0u);
            row[i] = v;
        }
    }
    return tables;
}();

uint32_t crc32(Bytes input) {
    uint32_t crc = UINT32_MAX;
    while (input.size() >= 8) {
        uint32_t first;
        std::memcpy(&first,input.data(),4);
        first ^= crc;
        crc = crcTable[7][first&255]^crcTable[6][(first>>8)&255]^crcTable[5][(first>>16)&255]^
              crcTable[4][first>>24]^crcTable[3][input[4]]^crcTable[2][input[5]]^
              crcTable[1][input[6]]^crcTable[0][input[7]];
        input = input.subspan(8);
    }
    for (auto x : input) crc = (crc>>8)^crcTable[0][(crc^x)&255];
    return ~crc;
}

uint32_t bigEndian(Bytes data) {
    uint32_t value{};
    std::memcpy(&value,data.data(),4);
    return std::byteswap(value);
}

void checkImage(Bytes data, std::string_view mime) {
    constexpr std::array<uint8_t,8> png{137,80,78,71,13,10,26,10};
    if (std::ranges::starts_with(data,png)) {
        require(mime.empty() || mime == "image/png","Expected a JPEG texture");
        data = data.subspan(8);
        // stb_image skips PNG CRCs. Reject a partial save or a corrupt
        // chunk before it can become the renderer's next material.
        while (data.size() >= 12) {
            const auto length = bigEndian(data);
            require(length <= data.size()-12,"Truncated PNG chunk");
            const auto chunk = data.subspan(4,4+length);
            require(crc32(chunk) == bigEndian(data.subspan(8+length)),"PNG checksum mismatch");
            data = data.subspan(12+length);
            if (bigEndian(chunk) == 0x49454e44) {
                require(length == 0 && data.empty(),"Invalid PNG end marker");
                return;
            }
        }
        throw std::invalid_argument("Incomplete PNG image");
    }
    require((mime.empty() || mime == "image/jpeg") && data.size() >= 4 &&
            data[0] == 255 && data[1] == 216 && data[data.size()-2] == 255 && data.back() == 217,
            "Expected a complete PNG or JPEG image");
}

// Jobs share only the filtered, unmodified pixels of identical image
// references with the same filtering semantics. Material factors and
// normal conversion are applied independently. Keep the extra memory
// bounded even on projects with many multi-use 4K textures.
enum class Filter { Linear, Color, Coverage };
struct SharedImage {
    std::once_flag hashed, filtered;
    Digest digest;
    std::vector<uint8_t> pixels;
    unsigned references{};
    bool cached{};
};
struct DecodePlan {
    using Key = std::tuple<Filter,Image::Storage,uint32_t,uintptr_t,size_t,std::string_view>;
    std::map<Key,SharedImage> sources;
    std::vector<std::array<SharedImage*,3>> layers;
    std::atomic_uint32_t decoded{};
    TrackingResource scratch{1536*MiB};

    DecodePlan(std::span<const Paint> paints, uint32_t side) {
        size_t available = 64*MiB/(size_t(side)*side*4);
        auto use = [&](const Image& image, Filter mode) -> SharedImage* {
            if (image.storage == Image::Storage::None) return nullptr;
            // Pointers are valid only inside this document and never
            // participate in serialized identities or content hashes.
            const auto view = image.storage == Image::Storage::Base64 ? bytes(image.uri) : image.embedded;
            auto& entry = sources[{mode,image.storage,image.file,reinterpret_cast<uintptr_t>(view.data()),
                                   view.size(),image.mime}];
            if (++entry.references == 2 && available) {
                entry.cached = true;
                --available;
            }
            return &entry;
        };
        layers.reserve(paints.size());
        for (const auto& paint : paints)
            layers.push_back({use(paint.base,paint.cutoff > 0 || paint.decal ? Filter::Coverage : Filter::Color),
                              use(paint.surface,Filter::Linear), use(paint.normal,Filter::Linear)});
    }
};

struct Input {
    Blob owner;
    Bytes data;
    Digest digest;
    std::string_view mime;
    Builder& output;
    Files& files;
    const Image& source;
    SharedImage* shared;
    DecodePlan& plan;

    Input(Builder& builder, Files& inputs, const Image& image, SharedImage* entry, DecodePlan& batch)
        : mime(image.mime), output(builder), files(inputs), source(image),
          shared(entry && entry->cached ? entry : nullptr), plan(batch) {
        if (shared) {
            std::call_once(shared->hashed,[&] { read(); shared->digest = digest; });
            digest = shared->digest;
        } else read();
    }

    void read(Files::Need need = Files::Need::Digest) {
        switch (source.storage) {
        case Image::Storage::None: return;
        case Image::Storage::External:
            owner = files.read(source.file,need);
            if (owner) data = bytes(*owner);
            digest = output.sources[source.file].digest;
            return;
        case Image::Storage::Embedded: data = source.embedded; break;
        case Image::Storage::Base64: owner = base64(source.uri,true); data = bytes(*owner); break;
        }
        digest = hash(data);
    }

    Digest key(uint32_t size, std::initializer_list<float> factors, bool padded = false) const {
        Hasher h;
        h.field(padded ? "PBR masked RGB 2" : "PBR layer 1");
        h.scalar(size);
        h.field(mime);
        h.field(digest);
        for (auto f : factors) h.scalar(f);
        return h.finish();
    }

    void decode(uint32_t side, std::vector<uint8_t>& out, bool color, bool coverage) {
        if (shared) {
            std::call_once(shared->filtered,[&] {
                filter(side,shared->pixels,color,coverage);
            });
            out = shared->pixels;
        } else filter(side,out,color,coverage);
    }

    void filter(uint32_t side, std::vector<uint8_t>& out, bool color, bool coverage) {
        checkStop(output.stop);
        if (data.empty()) read(Files::Need::Bytes);
        checkImage(data,mime);
        out.resize(size_t(side)*side*4);
        decodeTexture(data,out,side,color,coverage,plan.scratch,output.stop);
        ++plan.decoded;
    }
};

uint8_t unit(float x) { return uint8_t(255*std::clamp(x,0.f,1.f)+.5f); }
uint8_t srgb(float x) {
    return unit(x <= .0031308f ? 12.92f*x : 1.055f*std::pow(x,1/2.4f)-.055f);
}

// The GPU filters straight sRGB independently of the coverage test.
// Extend pigment under zero alpha before building mips. The two
// separable passes minimize Manhattan distance on a repeating texture.
// A cheapest point on a line is a valid seam: no shorter route to a
// pixel can pass through that point from another source.
void padCutout(Input& image, std::span<uint8_t> pixels, size_t side) {
    std::pmr::vector<uint16_t> distance(&image.plan.scratch);
    distance.resize(side*side);
    for (size_t i=0;i<distance.size();++i)
        distance[i] = pixels[4*i+3] ? 0 : UINT16_MAX;

    const auto extend = [&](size_t first, size_t stride) {
        const auto last = first+(side-1)*stride;
        auto seam = first;
        for (auto i=first;i<=last && distance[seam];i+=stride)
            if (distance[i]<distance[seam]) seam = i;
        if (distance[seam]==UINT16_MAX) return;
        for (bool reverse : {false,true}) {
            auto from = seam;
            for (size_t k=1;k<side;++k) {
                const auto to = reverse ? (from==first ? last : from-stride) :
                                          (from==last ? first : from+stride);
                if (distance[to]>distance[from]+1) {
                    distance[to] = uint16_t(distance[from]+1);
                    std::memcpy(&pixels[4*to],&pixels[4*from],3);
                }
                from = to;
            }
        }
    };
    for (size_t row=0;row<side;++row) {
        checkStop(image.output.stop);
        extend(row*side,1);
    }
    for (size_t column=0;column<side;++column) {
        checkStop(image.output.stop);
        extend(column,side);
    }
}

void baseColor(Input& image, const Paint& paint, uint32_t side, Pixels& result) {
    const bool coverage = paint.decal || paint.cutoff > 0;
    auto& out = result.color;
    if (image.source.storage == Image::Storage::None) out.resize(size_t(side)*side*4,255);
    else image.decode(side,out,true,coverage);
    std::array<std::array<uint8_t,256>,4> lut;
    for (unsigned i = 0; i < 256; ++i) {
        const auto v = float(i)/255;
        const float linear = linearChannel[i];
        for (int c = 0; c < 3; ++c) lut[c][i] = srgb(linear*paint.color[c]);
        const float alpha = v*paint.color[3];
        lut[3][i] = coverage ? unit(paint.decal ? 1-alpha : alpha) : 255;
    }
    size_t empty = 0;
    for (size_t i = 0; i < out.size(); i += 4) {
        for (int c = 0; c < 4; ++c) out[i+c] = lut[c][out[i+c]];
        empty += out[i+3] == 0;
    }
    if (paint.cutoff > 0 && !paint.decal && empty && empty < out.size()/4)
        padCutout(image,out,side);
}

void finish(Input& image, const Paint& paint, uint32_t side, Pixels& result) {
    std::vector<uint8_t> pixels;
    if (image.source.storage != Image::Storage::None) image.decode(side,pixels,false,false);
    for (size_t i = 0; i < result.surface.size(); i += 4) {
        result.surface[i+2] = unit(paint.roughness*(pixels.empty() ? 1.f : pixels[i+1]/255.f));
        result.surface[i+3] = unit(paint.metallic*(pixels.empty() ? 1.f : pixels[i+2]/255.f));
    }
}

void normals(Input& image, const Paint& paint, uint32_t side, Pixels& result) {
    std::vector<uint8_t> pixels;
    if (image.source.storage != Image::Storage::None) image.decode(side,pixels,false,false);
    for (size_t i = 0; i < result.surface.size(); i += 4) {
        if (pixels.empty()) {
            result.surface[i] = result.surface[i+1] = 128;
            continue;
        }
        const float x = (2.f*pixels[i]-255.f)*paint.normalScale;
        const float y = (2.f*pixels[i+1]-255.f)*paint.normalScale;
        const float z = std::max(0.f,2.f*pixels[i+2]-255.f);
        const float scale = .5f/std::sqrt(std::max(1e-20f,x*x+y*y+z*z));
        // The standard shader stores tilt towards decreasing V.
        result.surface[i] = unit(.5f+x*scale);
        result.surface[i+1] = unit(.5f-y*scale);
    }
}
} // namespace

void bake(Builder& output, Files& files, std::span<const Paint> paints, size_t first) {
    DecodePlan plan(paints,output.size);
    std::atomic_uint32_t reused{};
    auto material = [&](size_t i) {
        checkStop(output.stop);
        auto& layer = output.materials[first+i];
        if (layer.data) return;
        const auto& paint = paints[i];
        const auto size = output.size;
        const auto& refs = plan.layers[i];
        Input base(output,files,paint.base,refs[0],plan);
        Input mr(output,files,paint.surface,refs[1],plan);
        Input normal(output,files,paint.normal,refs[2],plan);
        layer.channels[0] = base.key(size,{paint.color[0],paint.color[1],paint.color[2],paint.color[3],
                                          float(paint.decal),float(paint.cutoff > 0)},paint.cutoff > 0 && !paint.decal);
        layer.channels[1] = mr.key(size,{paint.roughness,paint.metallic});
        layer.channels[2] = normal.key(size,{paint.normalScale});
        Hasher hash;
        for (const auto& channel : layer.channels) hash.field(channel);
        hash.scalar(paint.cutoff);
        // Keep default material keys unchanged. Two otherwise identical
        // layers with different optical properties must never alias.
        if (paint.profile != SurfaceProfile{}) {
            hash.scalar(uint32_t(paint.profile.model));
            hash.scalar(paint.profile.weight);
            hash.scalar(paint.profile.ior);
            hash.scalar(paint.profile.opticalDepth);
        }
        layer.origin.inputs = hash.finish();
        const auto* old = output.previous ? output.previous->material(layer.id) : nullptr;
        if (old && layer.origin.inputs == old->origin.inputs) {
            layer.data = old->data;
            ++reused;
            return;
        }
        if (output.shared) {
            const auto& known = output.shared->pixels;
            if (auto match = known.find(layer.origin.inputs.bytes); match != known.end()) {
                layer.data = match->second;
                return;
            }
        }
        auto data = std::make_shared<Pixels>();
        data->cutoff = paint.cutoff;
        data->decal = paint.decal;
        data->profile = paint.profile;
        auto same = [&](size_t n) { return old && old->channels[n] == layer.channels[n]; };
        if (same(0)) data->color = old->data->color;
        else baseColor(base,paint,size,*data);
        checkStop(output.stop);
        if (same(1) || same(2)) data->surface = old->data->surface;
        else data->surface.resize(size_t(size)*size*4);
        if (!same(1)) finish(mr,paint,size,*data);
        checkStop(output.stop);
        if (!same(2)) normals(normal,paint,size,*data);
        layer.data = std::move(data);
    };
    try {
        output.run(paints.size(),material);
    } catch (const std::bad_alloc&) {
        if (paints.size() < 2 || !plan.scratch.stats().failures) throw;
        // A shared ceiling limits parallelism, never individual asset size.
        // The batch is quiescent and successfully filtered layers survive.
        for (size_t i = 0; i < paints.size(); ++i) material(i);
    }
    // Keep this table read-only during a worker batch.
    if (output.shared) {
        for (auto& layer : std::span(output.materials).subspan(first,paints.size())) {
            const auto owner = output.shared->pixels.try_emplace(layer.origin.inputs.bytes,layer.data).first;
            layer.data = owner->second;
        }
    }
    output.stats.imageScratchPeak = std::max<uint64_t>(output.stats.imageScratchPeak,plan.scratch.stats().peakBytes);
    output.stats.materialsReused += reused.load();
    output.stats.imagesDecoded += plan.decoded.load();
}

} // namespace cosmic::content::detail

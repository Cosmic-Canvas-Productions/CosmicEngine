#include "GltfReader.h"

#include <Core/Utf8.h>
#include <glm/gtc/type_ptr.hpp>
#include <cstring>
#include <numbers>

namespace cosmic::content::detail {
namespace {
thread_local bool invalidNumber{};

double number(std::string_view value) {
    double n{};
    const auto end = value.data()+value.size();
    const auto parsed = std::from_chars(value.data(),end,n);
    if (parsed.ec == std::errc{} && parsed.ptr == end && std::isfinite(n)) return n;
    invalidNumber = true;
    return 0;
}

uint32_t word(Bytes data, size_t offset) {
    require(offset <= data.size() && data.size()-offset >= 4,"Truncated GLB header");
    uint32_t result{};
    std::memcpy(&result,data.data()+offset,4);
    return result;
}

void decode(char* value, size_t limit = 1024) {
    if (!value) return;
    const auto length = cgltf_decode_string(value);
    require(length <= limit && validUtf8({value,length}),"Invalid glTF string");
}

void validate(cgltf_data& data) {
    require(data.asset.version && std::string_view(data.asset.version) == "2.0" &&
            (!data.asset.min_version || std::string_view(data.asset.min_version) == "2.0"),
            "Expected glTF 2.0");
    for (auto* name : std::span(data.extensions_required,data.extensions_required_count)) {
        if (std::string_view(name)!="KHR_lights_punctual")
            throw std::invalid_argument("Unsupported required glTF extension: "+std::string(name));
        require(data.lights_count,"Missing required glTF lighting extension");
    }
    require(data.nodes_count < scene::Document::maxObjects && data.meshes_count <= maxMeshes &&
            data.materials_count <= maxMeshes && data.buffers_count <= maxFiles &&
            data.images_count <= maxFiles,"Excessive glTF resource count");
    for (auto& lamp : std::span(data.lights,data.lights_count)) {
        decode(lamp.name);
        require(std::ranges::all_of(lamp.color,[](float c){ return c>=0 && c<=1; }) &&
                lamp.intensity>=0 && std::isfinite(lamp.intensity) && std::isfinite(lamp.range),
                "Invalid glTF light color or intensity");
        if (lamp.type==cgltf_light_type_spot)
            require(lamp.spot_inner_cone_angle>=0 && lamp.spot_inner_cone_angle<lamp.spot_outer_cone_angle &&
                    lamp.spot_outer_cone_angle<=std::numbers::pi_v<float>/2,"Invalid glTF spotlight cone");
    }
    for (auto& m : std::span(data.meshes,data.meshes_count)) decode(m.name);
    for (auto& m : std::span(data.materials,data.materials_count)) decode(m.name);
    for (auto& clip : std::span(data.animations,data.animations_count)) decode(clip.name);
    for (auto& i : std::span(data.images,data.images_count)) decode(i.uri,128*MiB);
    for (auto& b : std::span(data.buffers,data.buffers_count)) {
        decode(b.uri,128*MiB);
        require(b.size && b.size <= maxSource,"Invalid glTF buffer length");
    }
    for (auto& view : std::span(data.buffer_views,data.buffer_views_count)) {
        require(view.buffer && view.size && view.offset <= view.buffer->size &&
                view.size <= view.buffer->size-view.offset,"Invalid glTF buffer view");
        require(!view.stride || (view.stride%4 == 0 && view.stride >= 4 && view.stride <= 252),
                "Invalid glTF buffer stride");
    }
    for (const auto& a : std::span(data.accessors,data.accessors_count)) {
        require(a.count && a.count <= maxSource && a.offset <= maxSource,"Invalid glTF accessor dimensions");
        if (a.is_sparse) {
            const auto& s = a.sparse;
            require(s.count && s.count <= a.count && s.indices_buffer_view && s.values_buffer_view &&
                    s.indices_byte_offset <= maxSource && s.values_byte_offset <= maxSource,
                    "Invalid glTF sparse accessor dimensions");
        }
    }
    for (auto& n : std::span(data.nodes,data.nodes_count)) {
        decode(n.name);
        require(!n.has_matrix || !(n.has_translation || n.has_rotation || n.has_scale),
                "A glTF node cannot contain a matrix and TRS");
        if (n.has_rotation) {
            double length{};
            for (float v : n.rotation) length += double(v)*v;
            require(std::abs(length-1.0) <= 1e-4,"Expected a unit glTF quaternion");
        }
        unsigned depth{};
        for (auto* parent = n.parent; parent; parent = parent->parent)
            require(++depth < 1024,"Cyclic or excessively deep glTF node hierarchy");
    }
    // No external buffers have been opened. Element bounds, actual
    // indices and finite attributes are checked again at conversion.
    require(cgltf_validate(&data) == cgltf_result_success,"Invalid glTF structure");
}

void depend(Provenance& origin, uint32_t index) {
    if (index && !std::ranges::contains(origin.files,index)) origin.files.push_back(index);
}
} // namespace

extern "C" int cosmic_gltf_int(const char* value) {
    const auto n = number(value);
    if (n >= 0 && n < INT32_MAX && std::trunc(n) == n) return int(n);
    invalidNumber = true;
    return 0;
}

extern "C" long long cosmic_gltf_size(const char* value) {
    const auto n = number(value);
    if (n >= 0 && n <= maxSource && std::trunc(n) == n) return static_cast<long long>(n);
    invalidNumber = true;
    return 0;
}

extern "C" float cosmic_gltf_float(const char* value) {
    const auto n = number(value);
    if (std::abs(n) <= std::numeric_limits<float>::max()) return float(n);
    invalidNumber = true;
    return 0;
}

Gltf::Gltf(Files& inputs, const std::string& location)
    : files(inputs), path(location), file(files.add(path,maxSource)), source(files.read(file)) {
    auto raw = bytes(*source);
    if (raw.size() >= 4 && word(raw,0) == 0x46546c67) {
        require(word(raw,4) == 2 && word(raw,8) == raw.size(),"Invalid GLB version or length");
        const auto size = word(raw,12);
        require(word(raw,16) == 0x4e4f534a && size%4 == 0 && size <= raw.size()-20,"Invalid GLB JSON chunk");
        const auto tail = raw.subspan(20+size);
        if (!tail.empty()) {
            require(tail.size() >= 8 && word(tail,4) == 0x004e4942 && word(tail,0)%4 == 0 &&
                    word(tail,0) == tail.size()-8,"Invalid GLB binary chunk");
            bin = tail.subspan(8);
        }
        raw = raw.subspan(20,size);
    }
    json = checkedJson(raw);
    cgltf_options options{};
    options.type = cgltf_file_type_gltf;
    options.memory.user_data = &parserBytes;
    options.memory.alloc_func = [](void* context, size_t size) -> void* {
        auto& total = *static_cast<size_t*>(context);
        if (size > 384*MiB-total) return nullptr;
        total += size;
        return std::malloc(size);
    };
    options.memory.free_func = [](void*,void* allocation) { std::free(allocation); };
    cgltf_data* parsed{};
    invalidNumber = false;
    const auto result = cgltf_parse(&options,json.data(),json.size(),&parsed);
    model.reset(parsed);
    require(result == cgltf_result_success && !invalidNumber,"Cannot parse glTF or invalid numeric field");
    validate(*model);
    buffers.resize(model->buffers_count);
}

Bytes Gltf::view(const cgltf_buffer_view& v, Provenance& origin) {
    require(!v.has_meshopt_compression,"Compressed glTF buffer views require decompression");
    const auto index = size_t(v.buffer-model->buffers);
    auto& input = buffers.at(index);
    if (input.data.empty()) {
        const auto length = v.buffer->size;
        if (!v.buffer->uri) {
            require(!index && length <= bin.size() && bin.size()-length <= 3,"Missing or invalid GLB binary data");
            input.data = bin.first(length);
        } else {
            const std::string_view uri(v.buffer->uri);
            if (uri.starts_with("data:")) input.owner = base64(uri,false);
            else {
                input.file = files.add(localUri(path,uri),maxSource);
                input.owner = files.read(input.file);
            }
            require(input.owner->size() == length,"glTF buffer does not match byteLength");
            input.data = bytes(*input.owner);
        }
    }
    depend(origin,input.file);
    return input.data.subspan(v.offset,v.size);
}

Image Gltf::image(const cgltf_texture_view& texture, Provenance& origin) {
    if (!texture.texture) return {};
    require(texture.texcoord == 0 && !texture.has_transform,"Texture transforms and alternate UV sets are unsupported");
    auto* image = texture.texture->image;
    require(image && bool(image->uri) != bool(image->buffer_view),"Invalid glTF image source");
    if (const auto* sampler = texture.texture->sampler) {
        require(sampler->wrap_s == cgltf_wrap_mode_repeat && sampler->wrap_t == cgltf_wrap_mode_repeat,
                "This material requires a repeating UV sampler");
        require((!sampler->mag_filter || sampler->mag_filter == cgltf_filter_type_linear) &&
                (!sampler->min_filter || sampler->min_filter == cgltf_filter_type_linear_mipmap_linear),
                "This material requires linear mipmapped sampling");
    }
    Image result;
    if (image->mime_type) result.mime = image->mime_type;
    if (image->buffer_view) {
        require(!result.mime.empty() && !image->buffer_view->stride &&
                image->buffer_view->size <= maxImage,"Invalid glTF image view");
        result.storage = Image::Storage::Embedded;
        result.embedded = view(*image->buffer_view,origin);
    } else if (std::string_view(image->uri).starts_with("data:")) {
        result.storage = Image::Storage::Base64;
        result.uri = image->uri;
        const auto type = result.uri.substr(5,result.uri.find(';')-5);
        require(result.mime.empty() || result.mime == type,"Inconsistent image MIME type");
        result.mime = type;
    } else {
        result.storage = Image::Storage::External;
        result.file = files.add(localUri(path,image->uri),maxImage);
        depend(origin,result.file);
    }
    require(result.mime.empty() || result.mime == "image/png" || result.mime == "image/jpeg",
            "Expected a PNG or JPEG texture");
    return result;
}

} // namespace cosmic::content::detail

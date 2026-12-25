#pragma once

#include "GltfReader.h"
#include "VertexChannels.hpp"

#include <cstring>

namespace cosmic::content::detail::accessor {
enum class Use { Mesh, Position, Normal, Color, Joints, Weights, Key, MorphWeight, Rotation, Bind, InstanceRotation,
                 ColorDelta, UvDelta, Parameter, Custom };

inline ChannelScalar channelScalar(cgltf_component_type type) {
    switch (type) {
    case cgltf_component_type_r_8: return ChannelScalar::Int8;
    case cgltf_component_type_r_8u: return ChannelScalar::UInt8;
    case cgltf_component_type_r_16: return ChannelScalar::Int16;
    case cgltf_component_type_r_16u: return ChannelScalar::UInt16;
    case cgltf_component_type_r_32u: return ChannelScalar::UInt32;
    case cgltf_component_type_r_32f: return ChannelScalar::Float32;
    default: throw std::invalid_argument("Invalid vertex channel component");
    }
}

inline uint32_t channelColumns(cgltf_type shape) {
    return shape==cgltf_type_mat2 ? 2u : shape==cgltf_type_mat3 ? 3u : shape==cgltf_type_mat4 ? 4u : 1u;
}

template<class T> T load(const uint8_t* src) {
    T value;
    std::memcpy(&value,src,sizeof(value));
    return value;
}

inline uint32_t integer(const uint8_t* src, uint32_t width) {
    if (width == 1) return *src;
    if (width == 2) return load<uint16_t>(src);
    return load<uint32_t>(src);
}

inline bool unsignedIndex(cgltf_component_type type) {
    return type == cgltf_component_type_r_8u || type == cgltf_component_type_r_16u ||
           type == cgltf_component_type_r_32u;
}

// The same bounds-checked ranges feed the digest and the decoder. A change
// elsewhere in a shared binary buffer need not invalidate the entire model.
struct Stream {
    uint32_t count{}, stride{}, width{};
    Bytes base, overrides, keys;
    uint32_t keyWidth{}, element{};
    bool signedValue{}, normalized{},unsigned32{};

    const uint8_t* get(uint32_t row) const {
        if (!keys.empty()) {
            size_t lo{}, hi = keys.size()/keyWidth;
            while (lo < hi) {
                const auto mid = (lo+hi)/2;
                const auto key = integer(keys.data()+mid*keyWidth,keyWidth);
                if (key == row) return overrides.data()+mid*element;
                if (key < row) lo = mid+1;
                else hi = mid;
            }
        }
        static constexpr std::array<uint8_t,64> zeros{};
        return base.empty() ? zeros.data() : base.data()+size_t(row)*stride;
    }

    void copy(uint32_t row,uint32_t rows,uint32_t columns,uint8_t* out) const {
        const auto* in=get(row);
        const auto bytes=rows*width, columnStride=element/columns;
        require(columnStride>=bytes && columnStride*columns==element,"Invalid matrix column pitch");
        for (uint32_t col=0;col<columns;++col)
            std::memcpy(out+col*bytes,in+col*columnStride,bytes);
    }

    float component(const uint8_t* p) const {
        if (width==4) return unsigned32 ? float(load<uint32_t>(p)) : load<float>(p);
        if (signedValue) {
            const auto code=width==1 ? float(load<int8_t>(p)) : float(load<int16_t>(p));
            return normalized ? std::max(-1.f,code/(width==1 ? 127.f : 32767.f)) : code;
        }
        const auto code=float(integer(p,width));
        return normalized ? code/(width==1 ? 255.f : 65535.f) : code;
    }

    glm::vec3 xyz(uint32_t row) const {
        const auto* p=get(row);
        if (width==4 && !unsigned32) return load<glm::vec3>(p);
        return {component(p),component(p+width),component(p+2*width)};
    }

    glm::vec2 uv(uint32_t row) const {
        if (!count) return {};
        const auto* p = get(row);
        if (width == 4) return load<glm::vec2>(p);
        return {component(p),component(p+width)};
    }

    glm::vec4 color(uint32_t row,float implicitAlpha=1.f) const {
        if (!count) return glm::vec4(1);
        const auto* p=get(row);
        return glm::vec4(xyz(row),element==4*width ? component(p+3*width) : implicitAlpha);
    }
};

struct Reader {
    Gltf& scene;
    Provenance& origin;
    Hasher& hash;
    const DecodedPrimitive* decoded{};

    Bytes range(const cgltf_buffer_view& view, size_t offset, size_t size, size_t alignment) {
        const auto data = scene.view(view,origin);
        require(offset <= data.size() && size <= data.size()-offset && offset%alignment == 0 &&
                (view.offset+offset)%alignment == 0,"Invalid glTF accessor bounds or alignment");
        const auto result = data.subspan(offset,size);
        hash.field(result);
        return result;
    }

    Stream read(const cgltf_accessor* a, cgltf_type shape, Use use = Use::Mesh) {
        Stream s;
        hash.scalar(a != nullptr);
        if (!a) return s;
        require(a->type == shape && a->count && a->count <= maxSource,"Mismatched glTF attribute format");
        const bool scalar = shape == cgltf_type_scalar;
        const auto type = a->component_type;
        const bool real = type == cgltf_component_type_r_32f && !a->normalized;
        const bool small = type == cgltf_component_type_r_8u || type == cgltf_component_type_r_16u;
        s.signedValue = type == cgltf_component_type_r_8 || type == cgltf_component_type_r_16;
        s.normalized = a->normalized!=0;
        s.unsigned32 = type==cgltf_component_type_r_32u;
        const bool integerAttribute = small || s.signedValue;
        const bool quantized = scene.quantized && integerAttribute;
        const bool valid = [&] {
            switch (use) {
            case Use::Mesh: return scalar ? unsignedIndex(type) && !a->normalized :
                real || (shape == cgltf_type_vec2 && ((small && a->normalized) || quantized));
            case Use::Position: return real || quantized;
            case Use::Normal: return real || (quantized && s.signedValue && s.normalized);
            case Use::Joints: return small && !a->normalized;
            case Use::Parameter:
            case Use::Custom: return real || integerAttribute || (type==cgltf_component_type_r_32u && !a->normalized);
            case Use::ColorDelta: return real || (integerAttribute && s.normalized);
            case Use::UvDelta: return real || (integerAttribute && s.normalized) || (s.signedValue && quantized);
            case Use::Color:
            case Use::Weights: return real || (small && a->normalized);
            case Use::Key:
            case Use::Bind: return real;
            case Use::MorphWeight:
            case Use::Rotation: return real || (integerAttribute && s.normalized);
            case Use::InstanceRotation: return real || (s.signedValue && s.normalized);
            default: return false;
            }
        }();
        require(valid,"Unsupported glTF attribute component type");
        const auto compressed=decoded ? decoded->stream(*a) : Bytes{};
        if (use==Use::Mesh || use==Use::Position || use==Use::Normal) {
            if (!scalar && !real && !(shape==cgltf_type_vec2 && small && s.normalized)) {
                hash.field("Quantized vertex 1");
                hash.scalar(uint32_t(type));
                hash.scalar(s.normalized);
                require(!compressed.empty() || !a->buffer_view || (a->stride%4==0 && a->offset%4==0),
                        "Quantized mesh attributes require four-byte alignment");
            }
        } else {
            hash.scalar(uint32_t(type));
            if (use==Use::UvDelta || use==Use::Custom || use==Use::Parameter) hash.scalar(s.normalized);
        }
        s.width = uint32_t(cgltf_component_size(a->component_type));
        s.element = s.width*uint32_t(cgltf_num_components(a->type));
        // MAT2 and MAT3 may pad each column to a four-byte boundary.
        if (use==Use::Custom && compressed.empty()) s.element=uint32_t(cgltf_calc_size(a->type,type));
        s.stride = compressed.empty() ? uint32_t(a->stride) : s.element;
        s.count = uint32_t(a->count);
        require(s.stride >= s.element && s.stride <= 252 && s.stride%s.width == 0 &&
                (!scalar || use==Use::Custom || s.stride == s.width),"Invalid glTF attribute stride");
        hash.scalar(s.count);
        hash.scalar(s.stride);
        hash.scalar(s.width);
        if (!compressed.empty()) {
            require(compressed.size()==size_t(s.count)*s.element,"Incorrect Draco stream size");
            hash.field("Draco attribute 1");
            hash.field(compressed);
            s.base=compressed;
            return s;
        }
        hash.scalar(a->buffer_view != nullptr);
        if (a->buffer_view) {
            const bool motion=use==Use::Key || use==Use::Parameter || use==Use::Rotation || use==Use::MorphWeight || use==Use::Bind;
            if (((scalar && use!=Use::Custom) || motion) && a->buffer_view->stride) {
                // Older exporters sometimes repeat the element width on
                // animation and bind views. The bytes are tightly packed.
                // Report this once per source. Padded and typed views stay invalid.
                require(motion && s.stride==s.element && !a->buffer_view->type,
                        "Non-vertex data must be tightly packed without a byteStride");
                scene.redundantStride=true;
            }
            const auto used = size_t(s.count-1)*s.stride+s.element;
            s.base = range(*a->buffer_view,a->offset,used,s.width);
        } else require(!a->offset,"Unexpected offset without a buffer view");
        hash.scalar(bool(a->is_sparse));
        if (a->is_sparse) {
            const auto& sparse = a->sparse;
            require(unsignedIndex(sparse.indices_component_type) && !sparse.indices_buffer_view->stride &&
                    !sparse.values_buffer_view->stride,"Invalid sparse glTF storage");
            s.keyWidth = uint32_t(cgltf_component_size(sparse.indices_component_type));
            hash.scalar(s.keyWidth);
            s.keys = range(*sparse.indices_buffer_view,sparse.indices_byte_offset,sparse.count*s.keyWidth,s.keyWidth);
            s.overrides = range(*sparse.values_buffer_view,sparse.values_byte_offset,sparse.count*s.element,s.width);
            uint32_t last{};
            for (size_t i = 0; i < sparse.count; ++i) {
                const auto key = integer(s.keys.data()+i*s.keyWidth,s.keyWidth);
                require(key < s.count && (!i || key > last),"Invalid sparse glTF index order");
                last = key;
            }
        }
        return s;
    }
};

} // namespace cosmic::content::detail::accessor

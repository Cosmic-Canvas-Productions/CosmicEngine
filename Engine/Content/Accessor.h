#pragma once

#include "GltfReader.h"

#include <cstring>

namespace cosmic::content::detail::accessor {
enum class Use { Mesh, Joints, Weights, Key, Rotation, Bind };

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

    glm::vec2 uv(uint32_t row) const {
        if (!count) return {};
        const auto* p = get(row);
        if (width == 4) return load<glm::vec2>(p);
        if (width == 2) return glm::vec2(load<uint16_t>(p),load<uint16_t>(p+2))/65535.f;
        return glm::vec2(p[0],p[1])/255.f;
    }
};

struct Reader {
    Gltf& scene;
    Provenance& origin;
    Hasher& hash;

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
        const bool integerRotation = small || type == cgltf_component_type_r_8 || type == cgltf_component_type_r_16;
        const bool valid = [&] {
            switch (use) {
            case Use::Mesh: return scalar ? unsignedIndex(type) && !a->normalized :
                real || (shape == cgltf_type_vec2 && small && a->normalized);
            case Use::Joints: return small && !a->normalized;
            case Use::Weights: return real || (small && a->normalized);
            case Use::Key:
            case Use::Bind: return real;
            case Use::Rotation: return real || (integerRotation && a->normalized);
            default: return false;
            }
        }();
        require(valid,"Unsupported glTF attribute component type");
        if (use!=Use::Mesh) hash.scalar(uint32_t(type));
        s.width = uint32_t(cgltf_component_size(a->component_type));
        s.element = s.width*uint32_t(cgltf_num_components(a->type));
        s.stride = uint32_t(a->stride);
        s.count = uint32_t(a->count);
        require(s.stride >= s.element && s.stride <= 252 && s.stride%s.width == 0 &&
                (!scalar || s.stride == s.width),"Invalid glTF attribute stride");
        hash.scalar(s.count);
        hash.scalar(s.stride);
        hash.scalar(s.width);
        hash.scalar(a->buffer_view != nullptr);
        if (a->buffer_view) {
            const bool packed=scalar || use==Use::Key || use==Use::Rotation || use==Use::Bind;
            require(!packed || !a->buffer_view->stride,"Non-vertex data must be tightly packed");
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

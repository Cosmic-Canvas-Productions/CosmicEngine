#pragma once

#include "ScriptABI.h"
#include <Scene/Document.hpp>
#include <stdexcept>
#include <type_traits>

namespace cosmic::managed {
static_assert(sizeof(CosmicField) == 32 && offsetof(CosmicField,value) == 16);

// Borrowed text points into the immutable scene block. Its lifetime is
// the same as the authored object during inspection and the start call.
inline CosmicField writeField(const scene::ScriptField& field) {
    CosmicField out{};
    out.script = field.script;
    out.id = field.id;
    std::visit([&]<typename T>(const T& value) {
        if constexpr (std::is_same_v<T,bool>) {
            out.kind = COSMIC_BOOL;
            out.value.integer = value ? 1 : 0;
        } else if constexpr (std::is_same_v<T,int32_t>) {
            out.kind = COSMIC_INT;
            out.value.integer = value;
        } else if constexpr (std::is_same_v<T,float>) {
            out.kind = COSMIC_FLOAT;
            out.value.numbers[0] = value;
        } else if constexpr (std::is_same_v<T,glm::vec3>) {
            out.kind = COSMIC_VECTOR3;
            for (int i = 0; i < 3; ++i) out.value.numbers[i] = value[i];
        } else if constexpr (std::is_same_v<T,scene::ObjectReference>) {
            out.kind = COSMIC_REFERENCE;
            out.value.reference.id = value.id;
            out.value.reference.row = UINT32_MAX;
        } else {
            out.kind = COSMIC_TEXT;
            out.value.text.data = value.data();
            out.value.text.size = uint32_t(value.size());
        }
    },field.value);
    return out;
}

inline scene::ScriptField readField(const CosmicField& field) {
    scene::ScriptField out{field.script,field.id};
    const auto& value = field.value;
    switch (field.kind) {
    case COSMIC_BOOL:
        if (value.integer != 0 && value.integer != 1) throw std::invalid_argument("Invalid script boolean");
        out.value = value.integer != 0;
        break;
    case COSMIC_INT: out.value = value.integer; break;
    case COSMIC_FLOAT: out.value = value.numbers[0]; break;
    case COSMIC_VECTOR3: out.value = glm::vec3{value.numbers[0],value.numbers[1],value.numbers[2]}; break;
    case COSMIC_REFERENCE: out.value = scene::ObjectReference{value.reference.id}; break;
    case COSMIC_TEXT:
        if (value.text.size > scene::ScriptFields::maxTextBytes || (value.text.size && !value.text.data))
            throw std::invalid_argument("Invalid script text");
        out.value = value.text.size ? std::string(value.text.data,value.text.size) : std::string{};
        break;
    default: throw std::invalid_argument("Unknown script field type");
    }
    return out;
}
} // namespace cosmic::managed


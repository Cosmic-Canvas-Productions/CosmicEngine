#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>

namespace cosmic::attributes {

// Numeric scalar codes match glTF accessor componentType. The scene
// and content layers preserve integer data even when a shader reads
// it as normalized floating point.
enum class ChannelScalar : uint32_t {
    Int8=5120, UInt8=5121, Int16=5122, UInt16=5123, UInt32=5125, Float32=5126
};

template<class T>
T load(const uint8_t* src) {
    T value;
    std::memcpy(&value,src,sizeof(value));
    return value;
}

inline uint32_t scalarBytes(ChannelScalar code) {
    switch (code) {
        case ChannelScalar::Int8:
        case ChannelScalar::UInt8: return 1;
        case ChannelScalar::Int16:
        case ChannelScalar::UInt16: return 2;
        case ChannelScalar::UInt32:
        case ChannelScalar::Float32: return 4;
    }
    throw std::invalid_argument("Invalid vertex channel scalar");
}

inline uint32_t width(ChannelScalar scalar,uint32_t rows,uint32_t columns,bool normalized) {
    if (!rows || rows>4 || (columns!=1 && columns!=rows) ||
        (normalized && (scalar==ChannelScalar::Float32 || scalar==ChannelScalar::UInt32)))
        throw std::invalid_argument("Invalid channel format");
    return scalarBytes(scalar)*rows*columns;
}

inline double component(std::span<const uint8_t> value,ChannelScalar scalar,bool normalized,uint32_t index) {
    if (index>=value.size()/scalarBytes(scalar)) throw std::out_of_range("Component outside this channel");
    const auto* src=value.data()+index*scalarBytes(scalar);
    switch (scalar) {
        case ChannelScalar::Int8: {
            const auto v=load<int8_t>(src);
            return normalized ? std::max(-1.,v/127.) : v;
        }
        case ChannelScalar::Int16: {
            const auto v=load<int16_t>(src);
            return normalized ? std::max(-1.,v/32767.) : v;
        }
        case ChannelScalar::UInt8: return normalized ? *src/255. : *src;
        case ChannelScalar::UInt16: {
            const auto v=load<uint16_t>(src);
            return normalized ? v/65535. : v;
        }
        case ChannelScalar::UInt32: return load<uint32_t>(src);
        case ChannelScalar::Float32: return load<float>(src);
    }
    throw std::invalid_argument("Invalid vertex channel scalar");
}

} // namespace cosmic::attributes

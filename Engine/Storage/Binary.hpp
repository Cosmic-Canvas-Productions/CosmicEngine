#pragma once

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <stdexcept>
#include <string_view>
#include <type_traits>

namespace cosmic::storage {

using Bytes = std::span<const std::byte>;
using Buffer = std::span<std::byte>;

// The wire format uses fixed-width little-endian scalars. No implicit
// padding, object layouts, pointers, compiler enums or native bools.
template<class T>
concept Scalar = std::same_as<T,uint8_t> || std::same_as<T,int8_t> ||
                 std::same_as<T,uint16_t> || std::same_as<T,int16_t> ||
                 std::same_as<T,uint32_t> || std::same_as<T,int32_t> ||
                 std::same_as<T,uint64_t> || std::same_as<T,int64_t> ||
                 std::same_as<T,float> || std::same_as<T,double>;

namespace detail {
static_assert(sizeof(float)==4 && sizeof(double)==8 &&
              std::numeric_limits<float>::is_iec559 && std::numeric_limits<double>::is_iec559);
static_assert(std::endian::native==std::endian::little || std::endian::native==std::endian::big);
template<Scalar T> using Bits = std::conditional_t<sizeof(T)==8,uint64_t,
                               std::conditional_t<sizeof(T)==4,uint32_t,
                               std::conditional_t<sizeof(T)==2,uint16_t,uint8_t>>>;

template<Scalar T>
T load(const std::byte* source) noexcept {
    Bits<T> n;
    std::memcpy(&n,source,sizeof(n));
    if constexpr (std::endian::native==std::endian::big) n=std::byteswap(n);
    return std::bit_cast<T>(n);
}

template<Scalar T>
void store(std::byte* destination,T value) noexcept {
    auto n=std::bit_cast<Bits<T>>(value);
    if constexpr (std::endian::native==std::endian::big) n=std::byteswap(n);
    std::memcpy(destination,&n,sizeof(n));
}
} // namespace detail

class BinaryInput final {
public:
    explicit BinaryInput(Bytes data) noexcept : rest(data) {}
    size_t remaining() const noexcept { return rest.size(); }
    Bytes take(size_t count) {
        if (count>rest.size()) throw std::invalid_argument("Truncated binary value");
        const auto result=rest.first(count);
        rest=rest.subspan(count);
        return result;
    }
    template<Scalar T> T get() { return detail::load<T>(take(sizeof(T)).data()); }
    // A byte count followed by UTF-8, excluding embedded nulls. The
    // returned view is valid only for the lifetime of the input bytes.
    std::string_view text(uint32_t maxBytes);
    void requireEnd() const {
        if (!rest.empty()) throw std::invalid_argument("Unexpected trailing binary data");
    }
private:
    Bytes rest;
};

class BinaryOutput final {
public:
    explicit BinaryOutput(Buffer data) noexcept : rest(data) {}
    BinaryOutput(const BinaryOutput&) = delete;
    BinaryOutput& operator=(const BinaryOutput&) = delete;
    size_t remaining() const noexcept { return rest.size(); }
    void write(Bytes source) {
        if (source.size()>rest.size()) throw std::length_error("Binary output is too small");
        if (!source.empty()) std::memmove(rest.data(),source.data(),source.size());
        rest=rest.subspan(source.size());
    }
    template<Scalar T> void put(T value) {
        if (sizeof(T)>rest.size()) throw std::length_error("Binary output is too small");
        detail::store(rest.data(),value);
        rest=rest.subspan(sizeof(T));
    }
    void text(std::string_view value,uint32_t maxBytes);
    void requireEnd() const {
        if (!rest.empty()) throw std::length_error("Incomplete binary output");
    }
private:
    Buffer rest;
};

} // namespace cosmic::storage

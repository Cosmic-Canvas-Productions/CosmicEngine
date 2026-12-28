#pragma once

#include <cstdint>
#include <functional>
#include <memory_resource>
#include <span>

namespace cosmic {

// Only immutable, independent decoders that can be retried after a
// scratch allocation failure may opt in. Keep the marker on the callable
// itself so replacing Image::decode always restores ordered serial use.
struct IndependentDecode {
    std::function<void(std::span<uint8_t>,std::pmr::memory_resource&)> read;

    void operator()(std::span<uint8_t> pixels) const {
        read(pixels,*std::pmr::new_delete_resource());
    }
};

} // namespace cosmic

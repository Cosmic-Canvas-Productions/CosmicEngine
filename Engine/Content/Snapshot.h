#pragma once

#include "Library.hpp"
#include <cstddef>
#include <functional>
#include <memory>
#include <stop_token>
#include <string_view>

namespace cosmic::content::detail {

// An immutable snapshot of the bytes we hashed. Never map the artist's
// original directly. It can change or disappear while a revision is live.
// Small snapshots share a process-wide heap allowance. Larger ones can be
// paged from private storage without keeping every image in committed RAM.
class Snapshot final {
    std::shared_ptr<const char> value;
    Digest identity;
    size_t length{};
    bool onDisk{};
public:
    using Read=std::function<void(char*,size_t)>;
    // Nothing becomes observable until the completed view matches the
    // bytes supplied by the reader. A failed capture can be retried.
    void capture(size_t size,const Read& read,std::stop_token stop={});
    operator std::string_view() const noexcept { return {value.get(),length}; }
    const Digest& digest() const noexcept { return identity; }
    size_t size() const noexcept { return length; }
    const char* data() const noexcept { return value.get(); }
    bool mapped() const noexcept { return onDisk; }
};
using Blob=std::shared_ptr<const Snapshot>;

} // namespace cosmic::content::detail

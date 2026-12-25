#pragma once

#include <filesystem>
#include <stdexcept>

namespace cosmic::content::detail {
// A dormant map may be absent from an otherwise usable source. Keep
// missing data distinct from blocked paths, links and resource limits.
struct MissingSourceFile final : std::invalid_argument {
    using std::invalid_argument::invalid_argument;
};

// Reject symbolic links and Windows reparse points, including junctions.
bool regularEntry(const std::filesystem::path& path);
} // namespace cosmic::content::detail

#pragma once

#include <Content/Library.hpp>

namespace cosmic::content {

// Compile an unpublished recipe against the same asset root as the active
// library. Every source follows the normal importer and path validation.
LibraryPtr prepareRevision(const std::filesystem::path& path, std::string_view encoded,
                           LibraryPtr previous, unsigned workers, std::stop_token stop,
                           uint64_t motionLimitBytes=Loader::defaultMotionLimit);
void verifyRevision(const std::filesystem::path& path, LibraryPtr candidate,
                    unsigned workers, std::stop_token stop);
} // namespace cosmic::content

#pragma once

#include <filesystem>
#include <string>

namespace cosmic::platform {

// Private file boundary. A .NET host can create a deep recovery snapshot
// even when its manifest leaves native file APIs subject to MAX_PATH.
// Keep display paths, project identities and serialized names unchanged.
inline std::filesystem::path fileIoPath(const std::filesystem::path& path) {
#if defined(_WIN32)
    const auto& original = path.native();
    if (original.empty() || original.starts_with(LR"(\\?\)") || original.starts_with(LR"(\\.\)"))
        return path;
    if (path.is_absolute() && original.size() < 260) return path;
    // The extended namespace expects an absolute path, backslashes and
    // resolved dot segments. Preserve a UNC share as a UNC share.
    auto full = std::filesystem::absolute(path).lexically_normal();
    const auto& name = full.make_preferred().native();
    if (name.size() < 260) return path;
    if (name.starts_with(LR"(\\)")) return LR"(\\?\UNC\)" + name.substr(2);
    if (name.size() >= 3 && name[1] == L':' && name[2] == L'\\')
        return LR"(\\?\)" + name;
#endif
    return path;
}

} // namespace cosmic::platform

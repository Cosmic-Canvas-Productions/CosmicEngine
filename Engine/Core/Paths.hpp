#pragma once

#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>

namespace cosmic {

// SDL and the managed ABI exchange UTF-8 bytes. The narrow path constructor
// interprets these as the active Windows code page on many systems.
inline std::filesystem::path pathFromUtf8(std::string_view text) {
    if (text.find('\0') != text.npos) throw std::invalid_argument("Embedded null in path");
    return std::filesystem::path(std::u8string(text.begin(),text.end()));
}

inline std::string pathToUtf8(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return {text.begin(),text.end()};
}

} // namespace cosmic

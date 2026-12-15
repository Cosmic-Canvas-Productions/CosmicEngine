#include "Detail.h"

#include <Core/Utf8.h>
#include <Platform/PublishFile.hpp>

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace cosmic::content::detail {
namespace {
bool deviceName(std::string_view part) {
    auto stem = part.substr(0,part.find('.'));
    while (!stem.empty() && stem.back() == ' ') stem.remove_suffix(1);
    std::string name(stem);
    for (auto& ch : name) if (ch >= 'a' && ch <= 'z') ch = char(ch-'a'+'A');
    if (name == "CON" || name == "PRN" || name == "AUX" || name == "NUL" ||
        name == "CONIN$" || name == "CONOUT$") return true;
    if (!name.starts_with("COM") && !name.starts_with("LPT")) return false;
    auto digit = std::string_view(name).substr(3);
    return (digit.size() == 1 && digit[0] >= '0' && digit[0] <= '9') ||
           digit == "¹" || digit == "²" || digit == "³";
}

int hex(char c) {
    if (c >= '0' && c <= '9') return c-'0';
    if (c >= 'a' && c <= 'f') return c-'a'+10;
    if (c >= 'A' && c <= 'F') return c-'A'+10;
    throw std::invalid_argument("Invalid percent escape in glTF URI");
}

int sextet(char c) {
    if (c >= 'A' && c <= 'Z') return c-'A';
    if (c >= 'a' && c <= 'z') return c-'a'+26;
    if (c >= '0' && c <= '9') return c-'0'+52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    throw std::invalid_argument("Invalid base64 character in glTF URI");
}

void unchanged(const fs::path& path, const File& expected, fs::file_time_type modified) {
    if (fs::last_write_time(path) != modified || fs::file_size(path) != expected.size)
        throw std::runtime_error("Source changed during import: "+expected.path);
}
} // namespace

void validatePath(std::string_view relative) {
    require(!relative.empty() && relative.size() <= 2048 && validUtf8(relative) &&
            relative.find_first_of("\\:*?\"<>|") == relative.npos,"Expected a local UTF-8 project path");
    while (true) {
        const auto split = relative.find('/');
        const auto part = relative.substr(0,split);
        require(!part.empty() && part.back() != '.' && part.back() != ' ' && !deviceName(part) &&
                std::ranges::none_of(part,[](unsigned char c) { return c < 32 || c == 127; }),
                "Unsafe or ambiguous project path");
        if (split == relative.npos) break;
        relative.remove_prefix(split+1);
    }
}

std::string localUri(std::string_view file, std::string_view uri) {
    require(!uri.empty() && uri.size() <= 6144 && uri.find_first_of("?#") == uri.npos,"Invalid glTF file URI");
    std::string decoded;
    for (size_t i = 0; i < uri.size(); ++i) {
        char c = uri[i];
        if (c == '%') {
            require(i+2 < uri.size(),"Truncated percent escape in glTF URI");
            c = char(hex(uri[i+1])*16+hex(uri[i+2]));
            require(c != '/' && c != '\\',"Escaped path separator in glTF URI");
            i += 2;
        }
        decoded += c;
    }
    while (decoded.starts_with("./")) decoded.erase(0,2);
    validatePath(decoded);
    const auto base = file.substr(0,file.rfind('/')+1);
    return std::string(base)+decoded;
}

Blob base64(std::string_view uri, bool image) {
    const auto comma = uri.find(',');
    const auto type = uri.substr(0,comma);
    require(comma != uri.npos && (image ?
        type == "data:image/png;base64" || type == "data:image/jpeg;base64" :
        type == "data:application/octet-stream;base64" || type == "data:application/gltf-buffer;base64"),
        "Expected a supported base64 glTF data URI");
    uri.remove_prefix(comma+1);
    require(!uri.empty() && uri.size()%4 == 0,"Invalid base64 length");
    const auto pad = uri.ends_with("==") ? 2 : uri.ends_with("=") ? 1 : 0;
    const auto count = uri.size()/4*3-pad;
    require(count <= (image ? maxImage : maxSource),"Oversized embedded glTF resource");
    auto data = std::make_shared<std::string>(count,'\0');
    uint32_t bits{}, available{};
    size_t index{};
    for (auto c : uri.substr(0,uri.size()-pad)) {
        bits = (bits<<6) | uint32_t(sextet(c));
        available += 6;
        if (available >= 8) {
            available -= 8;
            (*data)[index++] = char((bits>>available)&255);
        }
    }
    require(index == count && !(bits & ((1u<<available)-1)),"Incorrect base64 padding");
    return data;
}

Files::Files(Builder& output, fs::path folder, fs::path mirror, std::string mount)
    : builder(output), root(fs::canonical(folder)), staging(std::move(mirror)),
      prefix(staging.empty() ? "" : std::move(mount)), entries(output.sources.size()) {
    // When preparing an addition, the input budget spans both mounts.
    for (const auto& file : output.sources) {
        require(file.size <= maxInput-total,"Source file budget exceeded");
        total += file.size;
    }
}

// An existing path component must be a plain file or directory. In
// particular, NTFS junctions need more than a symlink status check.
bool regularEntry(const fs::path& path) {
#if defined(_WIN32)
    const auto attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    const auto kind = fs::symlink_status(path);
    return fs::is_regular_file(kind) || fs::is_directory(kind);
#endif
}

fs::path Files::resolve(std::string_view relative) const {
    // Callers opt into a project directory. A recipe cannot name a
    // different drive, a parent, a network URI or a link into another tree.
    require(relative.starts_with(prefix),"Invalid source mount");
    relative.remove_prefix(prefix.size());
    validatePath(relative);
    auto path = root;
    for (const auto& part : pathFromUtf8(relative)) {
        path /= part;
        if (!regularEntry(path))
            throw std::invalid_argument("Missing file or link in project path: "+std::string(relative));
    }
    if (!fs::is_regular_file(path)) throw std::invalid_argument("Expected a file: "+std::string(relative));
    return path;
}

uint32_t Files::add(std::string_view relative, uint64_t limit) {
    checkStop(builder.stop);
    validatePath(relative);
    const std::string name(relative);
    if (const auto it = byName.find(name); it != byName.end()) {
        require(builder.sources[it->second].size <= limit,"Source exceeds resource size limit");
        return it->second;
    }
    const auto path = resolve(relative);
    const auto length = fs::file_size(path);
    require(entries.size() < maxFiles && length && length <= limit && length <= maxInput-total,
            "Missing data or source file budget exceeded");
    const auto index = uint32_t(entries.size());
    auto entry = std::make_unique<Entry>();
    entry->modified = fs::last_write_time(path);
    entries.push_back(std::move(entry));
    builder.sources.push_back({name,length,{}});
    byName.emplace(name,index);
    total += length;
    return index;
}

Blob Files::read(uint32_t index, Need need) {
    checkStop(builder.stop);
    auto& file = builder.sources.at(index);
    auto& entry = *entries.at(index);
    std::lock_guard lock(entry.gate);
    if (auto held = entry.loading.lock()) return held;
    if (need == Need::Digest && entry.read) return {};
    const auto path = resolve(file.path);
    unchanged(path,file,entry.modified);
    std::ifstream input(path,std::ios::binary);
    if (!input) throw std::runtime_error("Cannot open source: "+file.path);
    // A material can depend on three large compressed files. During
    // reload, hash matching external images one chunk at a time. If the
    // decoder actually needs one, read the bytes and check this digest
    // again. The prior index and size are only a memory-use hint.
    const auto old = builder.previous ? builder.previous->files() : std::span<const File>{};
    const bool hashOnly = need == Need::Digest && staging.empty() && file.size > MiB &&
                          index < old.size() && old[index].path == file.path && old[index].size == file.size;
    Hasher h;
    auto result = std::make_shared<std::string>();
    size_t used{};
    result->resize_and_overwrite(hashOnly ? MiB : size_t(file.size),[&](char* out, size_t) noexcept {
        while (used < file.size && !builder.stop.stop_requested()) {
            const auto part = std::min<size_t>(MiB,file.size-used);
            auto* next = hashOnly ? out : out+used;
            if (!input.read(next,std::streamsize(part))) break;
            h.raw(next,part);
            used += part;
        }
        return hashOnly ? size_t{} : used;
    });
    checkStop(builder.stop);
    if (used != file.size || input.peek() != std::char_traits<char>::eof() || input.bad())
        throw std::runtime_error("Incomplete or changing source: "+file.path);
    unchanged(path,file,entry.modified);
    const auto digest = h.finish();
    if (entry.read && file.digest != digest) throw std::runtime_error("Inconsistent source data: "+file.path);
    if (!entry.read) {
        file.digest = digest;
        // The caller owns the unpublished mount below the staging directory.
        // Keep the exact immutable input, including a large GLB or shared
        // texture, without a second file read and hash during publication.
        if (!staging.empty()) {
            const auto destination = staging/pathFromUtf8(file.path);
            fs::create_directories(destination.parent_path());
            platform::writeNew(destination,*result);
        }
    }
    entry.read = true;
    readBytes.fetch_add(file.size,std::memory_order_relaxed);
    if (hashOnly) {
        probedBytes.fetch_add(file.size,std::memory_order_relaxed);
        return {};
    }
    entry.loading = result;
    // Several models often refer to the same external binary streams.
    // Retain a bounded FIFO only for multi-source recipes. Old entries
    // remain accessible through their weak reference while a job uses them.
    constexpr uint64_t capacity = 64*MiB;
    if (builder.shared && file.size <= capacity) {
        std::lock_guard cache(cacheGate);
        while (retained > capacity-file.size) {
            retained -= recent.front()->size();
            recent.pop_front();
        }
        recent.push_back(result);
        retained += file.size;
    }
    return result;
}

void Files::verify(std::span<const File> sources) const {
    checkStop(builder.stop);
    require(sources.size() == entries.size(),"Incomplete dependency table");
    for (size_t i = 0; i < entries.size(); ++i) {
        if (!entries[i]) continue; // Generated recipe
        checkStop(builder.stop);
        const auto& file = sources[i];
        require(entries[i]->read,"Registered dependency was never consumed");
        unchanged(resolve(file.path),file,entries[i]->modified);
    }
}

} // namespace cosmic::content::detail

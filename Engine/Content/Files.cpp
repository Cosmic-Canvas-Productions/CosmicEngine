#include "Detail.h"
#include "RegularEntry.hpp"

#include <Core/Utf8.h>
#include <Platform/FilePath.h>
#include <Platform/PublishFile.hpp>

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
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

// Studio checks this stamp before using the dependency list. Hash the
// original bytes (including GLB chunks) while they're still in memory.
std::string dependencyDigest(Bytes source) {
#if defined(_WIN32)
    BCRYPT_ALG_HANDLE algorithm{};
    if (BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0) < 0) return {};
    Digest digest;
    const auto status = BCryptHash(algorithm,nullptr,0,const_cast<PUCHAR>(source.data()),ULONG(source.size()),
                                   digest.bytes.data(),ULONG(digest.bytes.size()));
    BCryptCloseAlgorithmProvider(algorithm,0);
    if (status >= 0) return digest.hex();
#else
    (void)source;
#endif
    // A missing stamp asks Studio to rescan. Do not write a false stamp.
    return {};
}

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

Blob base64(std::string_view uri, bool image,std::stop_token stop) {
    const auto comma = uri.find(',');
    const auto type = uri.substr(0,comma);
    require(comma != uri.npos && (image ?
        type == "data:image/png;base64" || type == "data:image/jpeg;base64" ||
        type == "data:image/webp;base64" || type == "data:image/ktx2;base64" ||
        type == "data:image/vnd-ms.dds;base64" :
        type == "data:application/octet-stream;base64" || type == "data:application/gltf-buffer;base64"),
        "Expected a supported base64 glTF data URI");
    uri.remove_prefix(comma+1);
    require(!uri.empty() && uri.size()%4 == 0,"Invalid base64 length");
    const auto pad = uri.ends_with("==") ? 2 : uri.ends_with("=") ? 1 : 0;
    const auto count = uri.size()/4*3-pad;
    require(count <= (image ? maxImage : maxSource),"Oversized embedded glTF resource");
    auto data=std::make_shared<Snapshot>();
    uint32_t bits{}, available{};
    size_t index{};
    data->capture(count,[&](char* next,size_t length) {
        while (length--) {
            while (available<8) {
                require(index<uri.size()-pad,"Incorrect base64 padding");
                bits=(bits<<6) | uint32_t(sextet(uri[index++]));
                available+=6;
            }
            available-=8;
            *next++=char((bits>>available)&255);
        }
    },stop);
    require(index==uri.size()-pad && !(bits & ((1u<<available)-1)),"Incorrect base64 padding");
    return data;
}

Files::Files(Builder& output, fs::path folder, fs::path mirror, std::string mount)
    // MSVC canonical() can strip the extended prefix. Reapply it before
    // resolving nested entries and checking every component for links.
    : builder(output), root(platform::fileIoPath(fs::canonical(platform::fileIoPath(folder,true)),true)),
      staging(platform::fileIoPath(mirror,true)),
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
        if (!regularEntry(path)) {
            std::error_code error;
            if (fs::symlink_status(path,error).type()==fs::file_type::not_found)
                throw MissingSourceFile("Missing file in project path: "+std::string(relative));
            throw std::invalid_argument("Missing file or link in project path: "+std::string(relative));
        }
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
    auto result=std::make_shared<Snapshot>();
    size_t used{};
    auto read=[&](char* next,size_t count) {
        checkStop(builder.stop);
        if (!input.read(next,std::streamsize(count)))
            throw std::runtime_error("Incomplete or changing source: "+file.path);
        if (hashOnly) h.raw(next,count);
        used+=count;
    };
    if (hashOnly) {
        auto buffer=std::make_unique_for_overwrite<char[]>(MiB);
        while (used<file.size) read(buffer.get(),std::min<size_t>(MiB,file.size-used));
    } else result->capture(size_t(file.size),read,builder.stop);
    checkStop(builder.stop);
    if (used != file.size || input.peek() != std::char_traits<char>::eof() || input.bad())
        throw std::runtime_error("Incomplete or changing source: "+file.path);
    unchanged(path,file,entry.modified);
    const auto digest = hashOnly ? h.finish() : result->digest();
    if (entry.read && file.digest != digest) throw std::runtime_error("Inconsistent source data: "+file.path);
    if (!entry.read) {
        file.digest = digest;
        // The caller owns the unpublished mount below the staging directory.
        // Keep the exact immutable input, including a large GLB or shared
        // texture, without a second file read and hash during publication.
        if (!staging.empty()) {
            const auto destination = staging/pathFromUtf8(file.path).make_preferred();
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

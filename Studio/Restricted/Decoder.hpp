#pragma once
#include "Job.hpp"
#include <array>
#include <string_view>

// cosmic.model.v1, little endian. The broker supplies the source extension
// and normalized options only. It never sends filenames or filesystem paths.
namespace decoder {
using Bytes=std::span<const std::uint8_t>;
using Buffer=std::span<std::uint8_t>;
constexpr std::uint32_t requestMagic=0x31494443, replyMagic=0x314f4443;
constexpr std::size_t maxDiagnostic=4096, headerSize=16;
struct Option { std::string_view name,value; };
struct Request {
    std::string_view extension;
    std::array<Option,32> options{};
    std::uint32_t count{};
    Bytes source;
    std::string_view get(std::string_view key) const {
        for (std::uint32_t i=0;i<count;++i) if (options[i].name==key) return options[i].value;
        return {};
    }
};

inline bool decode(Bytes bytes,Request& request) {
    auto word=[&](std::uint32_t& value) {
        if (bytes.size()<sizeof value) return false;
        std::memcpy(&value,bytes.data(),sizeof value);
        bytes=bytes.subspan(sizeof value);
        return true;
    };
    auto text=[&](std::string_view& value,std::uint32_t limit) {
        std::uint32_t length{};
        if (!word(length) || !length || length>limit || length>bytes.size()) return false;
        value={reinterpret_cast<const char*>(bytes.data()),length};
        bytes=bytes.subspan(length);
        return true;
    };
    std::uint32_t magic{},size{};
    if (!word(magic) || magic!=requestMagic || !word(size) || !size ||
        !text(request.extension,17) || !word(request.count) || request.count>request.options.size()) return false;
    for (std::uint32_t i=0;i<request.count;++i)
        if (!text(request.options[i].name,32) || !text(request.options[i].value,96)) return false;
    if (bytes.size()!=size) return false;
    request.source=bytes;
    return true;
}

enum class Outcome : std::uint32_t { success, warning, failure };
// Write a single embedded GLB. A failed conversion is a valid response with
// a reason and no asset. A nonzero process/job status is a protocol failure.
inline DWORD reply(Buffer output,job::Result& result,Outcome outcome,std::string_view diagnostic,Bytes glb={}) {
    const auto offset=headerSize+diagnostic.size();
    if (diagnostic.size()>maxDiagnostic || offset>output.size() || glb.size()>output.size()-offset ||
        glb.empty()!=(outcome==Outcome::failure) || (outcome!=Outcome::success && diagnostic.empty())) return 1;
    std::uint32_t header[]{replyMagic,static_cast<std::uint32_t>(outcome),
        static_cast<std::uint32_t>(diagnostic.size()),static_cast<std::uint32_t>(glb.size())};
    if (!glb.empty()) std::memmove(output.data()+offset,glb.data(),glb.size());
    std::memcpy(output.data(),header,sizeof header);
    if (!diagnostic.empty()) std::memcpy(output.data()+headerSize,diagnostic.data(),diagnostic.size());
    result.bytes=static_cast<std::uint32_t>(offset+glb.size());
    return 0;
}
}

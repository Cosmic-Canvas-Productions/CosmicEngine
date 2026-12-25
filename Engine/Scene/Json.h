#pragma once

// Private implementation shared by scene, prefab and content codecs.
#include <yyjson.h>
#include <Platform/FilePath.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <charconv>
#include <cmath>
#include <limits>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace cosmic::scene::json {

inline void require(bool valid, const char* message) {
    if (!valid) throw std::invalid_argument(message);
}

// Reject unknown and duplicate fields. Silently dropping them on a round
// trip could discard a human edit or a component from a newer engine.
inline std::string_view text(const yyjson_val* value) {
    require(yyjson_is_str(value),"Expected a JSON string");
    return {yyjson_get_str(value),yyjson_get_len(value)};
}

inline void fields(yyjson_val* object, std::initializer_list<std::string_view> names) {
    require(names.size() <= 32,"Too many JSON fields");
    require(yyjson_is_obj(object),"Expected a JSON object");
    size_t i{}, count{};
    yyjson_val *key{}, *value{};
    uint32_t seen{};
    yyjson_obj_foreach(object,i,count,key,value) {
        const auto field = std::ranges::find(names,text(key));
        require(field != names.end(),"Unknown JSON field");
        const auto bit = 1u << (field-names.begin());
        require(!(seen & bit),"Duplicate JSON field");
        seen |= bit;
    }
}

inline double number(const yyjson_val* value) {
    require(yyjson_is_num(value),"Expected a scene number");
    const auto n=yyjson_get_num(value);
    require(std::isfinite(n),"Scene number out of range");
    return n;
}

inline float scalar(const yyjson_val* value) {
    const auto n=number(value);
    constexpr float maximum=std::numeric_limits<float>::max();
    if (std::abs(n) > maximum) {
        // The shortest decimal for FLT_MAX (3.4028235e38) is slightly
        // larger in double. Accept only the half-ULP that rounds back to
        // max. Never narrow an out-of-range double directly.
        const double spacing = double(maximum)-std::nextafter(maximum,0.f);
        require(std::abs(n) < double(maximum)+spacing/2,"Scene number out of range");
        return n < 0 ? -maximum : maximum;
    }
    const float result = float(n);
    require(n == 0 || result != 0,"Scene number underflow");
    return result;
}

inline uint64_t readId(const yyjson_val* value) {
    // Decimal strings also preserve all bits for JavaScript and MCP clients.
    const auto number = text(value);
    require(!number.empty() && (number.size() == 1 || number.front() != '0'),"Invalid decimal ID");
    uint64_t id{};
    auto end = number.data()+number.size();
    const auto parsed = std::from_chars(number.data(),end,id);
    require(parsed.ec == std::errc{} && parsed.ptr == end,"Invalid decimal ID");
    return id;
}

inline std::string readFile(const std::filesystem::path& path, size_t maxBytes, size_t padding = 0) {
    std::ifstream input(platform::fileIoPath(path),std::ios::binary | std::ios::ate);
    if (!input) throw std::runtime_error("Cannot open JSON file");
    const auto size = std::streamoff(input.tellg());
    require(size > 0 && uint64_t(size) <= maxBytes,"Invalid JSON file size");
    std::string bytes(size_t(size)+padding,'\0');
    input.seekg(0);
    if (!input.read(bytes.data(),size) || input.peek() != std::char_traits<char>::eof())
        throw std::runtime_error("Incomplete or changing JSON file");
    return bytes;
}

template<class T>
T allocated(T value) {
    if (!value) throw std::bad_alloc();
    return value;
}

inline void addId(yyjson_mut_doc* doc, yyjson_mut_val* object, const char* field, uint64_t id) {
    char buffer[20];
    const auto end = std::to_chars(buffer,buffer+sizeof(buffer),id).ptr;
    const auto length = size_t(end-buffer);
    if (field) allocated(yyjson_mut_obj_add_strncpy(doc,object,field,buffer,length));
    else allocated(yyjson_mut_arr_add_strncpy(doc,object,buffer,length));
}

inline std::string encode(yyjson_mut_doc* doc, size_t count, size_t maxBytes) {
    size_t length{};
    yyjson_write_err error{};
    // Keep small scenes easy to review. Whitespace alone must never make
    // a valid compact input too large to save.
    const auto flags = count > 65'536 ? YYJSON_WRITE_NOFLAG : YYJSON_WRITE_PRETTY_TWO_SPACES;
    std::unique_ptr<char,decltype(&std::free)> data(yyjson_mut_write_opts(doc,flags,nullptr,&length,&error),std::free);
    if (data && length > maxBytes && flags != YYJSON_WRITE_NOFLAG) {
        data.reset();
        data.reset(yyjson_mut_write_opts(doc,YYJSON_WRITE_NOFLAG,nullptr,&length,&error));
    }
    if (!data) throw std::runtime_error(error.msg ? error.msg : "Cannot encode JSON");
    require(length <= maxBytes,"JSON exceeds file size limit");
    return {data.get(),length};
}

// Canonical lowercase hex keeps UUIDs independent of platform layout.
inline void addUuid(yyjson_mut_doc* doc, yyjson_mut_val* root, const char* field, const std::array<std::byte,16>& id) {
    constexpr char digits[]="0123456789abcdef";
    char chars[32];
    for (size_t i=0; i<id.size(); ++i) {
        const auto v=std::to_integer<uint8_t>(id[i]);
        chars[2*i]=digits[v>>4u];
        chars[2*i+1]=digits[v & 15u];
    }
    allocated(yyjson_mut_obj_add_strncpy(doc,root,field,chars,sizeof(chars)));
}

} // namespace cosmic::scene::json

#pragma once

#include "Detail.h"
#include "StreamDetail.h"
#include <Core/Utf8.h>

namespace cosmic::content::detail::pack {
// Little endian. The only arrays copied directly are explicitly sized
// scalar streams and the tightly packed vertex, section and chart formats.
inline constexpr std::array<uint8_t,8> magic{'C','O','S','P','A','C','K',2};
inline constexpr uint8_t sharedFormat = 3;
inline constexpr uint8_t surfaceFormat = 4;
inline constexpr uint64_t maxPack = maxCooked+maxCharts+128*MiB;
static_assert(std::is_trivially_copyable_v<Vertex> && sizeof(float) == 4 &&
              offsetof(Vertex,normal) == 12 && offsetof(Vertex,uv) == 24 && offsetof(Vertex,uv1) == 32);
static_assert(std::is_trivially_copyable_v<SurfaceAtlas::Range> && sizeof(SurfaceAtlas::Range) == 24 &&
              offsetof(SurfaceAtlas::Range,density) == 8 && offsetof(SurfaceAtlas::Range,projection) == 12 &&
              offsetof(SurfaceAtlas::Range,samples) == 16 && offsetof(SurfaceAtlas::Range,count) == 20);

struct Writer {
    std::ostream& out;
    const std::stop_token& stop;
    Hasher h;
    uint64_t length{};
    // Only indexed exports compute page checksums. Existing cache and
    // shipping pack bytes and their global checksum are unchanged.
    std::optional<Hasher> page;
    uint64_t offset{};
    void beginPage() {
        page.emplace();
        offset=length;
    }
    void endPage(std::vector<StreamRange>& ranges) {
        ranges.push_back({offset,length-offset,page->finish()});
        page.reset();
    }

    void raw(const void* data, size_t count) {
        require(count <= maxPack-length-32,"Content pack exceeds size limit");
        if (!count) return;
        length += count;
        auto* next = static_cast<const char*>(data);
        while (count) {
            checkStop(stop);
            const auto part = std::min<size_t>(MiB,count);
            out.write(next,std::streamsize(part));
            if (!out) throw std::runtime_error("Cannot write content pack");
            h.raw(next,part);
            if (page) page->raw(next,part);
            count -= part;
            next += part;
        }
    }
    void u32(uint32_t n) { raw(&n,4); }
    void u64(uint64_t n) { raw(&n,8); }
    void f32(float value) { raw(&value,4); }
    void digest(const Digest& id) { raw(id.bytes.data(),32); }
    void text(std::string_view value) {
        u32(uint32_t(value.size()));
        raw(value.data(),value.size());
    }
    template<class T> void array(const std::vector<T>& values) {
        u32(uint32_t(values.size()));
        raw(values.data(),values.size()*sizeof(T));
    }
    void origin(const Provenance& value) {
        array(value.files);
        digest(value.inputs);
    }
};

struct Reader {
    std::ifstream in;
    size_t left;
    Hasher hash;
    std::stop_token stop;
    size_t edgesLeft = maxEdges;
    size_t chartBytesLeft = maxCharts;
    uint64_t arrayAllowance=UINT64_MAX;

    Reader(const fs::path& path, size_t length, std::stop_token cancel)
        : in(path,std::ios::binary), left(length-32), stop(cancel) {
        if (!in) throw std::runtime_error("Cannot open content pack");
    }
    void raw(void* destination, size_t count) {
        require(count <= left,"Truncated content pack");
        auto* next = static_cast<char*>(destination);
        while (count) {
            checkStop(stop);
            const auto part = std::min<size_t>(MiB,count);
            if (!in.read(next,std::streamsize(part))) throw std::runtime_error("Incomplete content pack");
            hash.raw(next,part);
            count -= part;
            left -= part;
            next += part;
        }
    }
    uint32_t u32() { uint32_t v{}; raw(&v,4); return v; }
    uint64_t u64() { uint64_t v{}; raw(&v,8); return v; }
    float f32() { float v{}; raw(&v,4); return v; }
    Digest digest() { Digest id{}; raw(id.bytes.data(),32); return id; }
    std::string text(size_t maximum) {
        const auto size = u32();
        require(size && size <= maximum && size <= left,"Invalid content string length");
        std::string value(size,'\0');
        raw(value.data(),size);
        require(validUtf8(value),"Invalid content string");
        return value;
    }
    template<class T> void array(std::vector<T>& values, size_t maximum, uint64_t* budget = nullptr) {
        const auto count = u32();
        const auto size = count*sizeof(T);
        require(count && count <= maximum && size <= left,"Invalid content array size");
        if (budget) checkSize(*budget,size);
        require(size<=arrayAllowance,"Content array exceeds the reserved payload");
        arrayAllowance-=size;
        values.resize(count);
        raw(values.data(),size);
    }
    void origin(Provenance& value, size_t files) {
        require(edgesLeft > 1,"Excessive packed dependencies");
        array(value.files,std::min(files,edgesLeft-1));
        edgesLeft -= value.files.size()+1; // One implicit edge to the recipe.
        value.inputs = digest();
    }
    void charts(SurfaceAtlas& value, size_t sections) {
        value.pages = u32();
        value.texels = u32();
        array(value.ranges,std::min(sections,chartBytesLeft/sizeof(SurfaceAtlas::Range)));
        chartBytesLeft -= value.ranges.size()*sizeof(SurfaceAtlas::Range);
        array(value.words,chartBytesLeft/sizeof(uint32_t));
        chartBytesLeft -= value.words.size()*sizeof(uint32_t);
    }
    // A verified directory has already bounded the interval. Reset the
    // reader's counter to contain malformed array lengths within one page.
    void select(const StreamRange& range,uint64_t payload) {
        checkStop(stop);
        require(bool(in.seekg(std::streamoff(range.offset))),"Cannot seek to content page");
        left=range.size;
        arrayAllowance=payload;
        chartBytesLeft=maxCharts;
        hash=Hasher{};
    }
    void finishPage(const StreamRange& range) {
        require(left==0 && hash.finish()==range.digest,"Content page checksum or length mismatch");
    }
    Digest probe() {
        Digest footer{};
        require(in.seekg(std::streamoff(left)) && in.read(reinterpret_cast<char*>(footer.bytes.data()),32) &&
                in.seekg(0),"Incomplete content pack");
        return footer;
    }
    Digest verify() {
        Digest footer{};
        require(!left && in.read(reinterpret_cast<char*>(footer.bytes.data()),32) &&
                in.peek() == std::char_traits<char>::eof() && !in.bad() && footer == hash.finish(),
                "Content pack checksum or length mismatch");
        return footer;
    }
    void verifyPrevious(const Digest& expected) {
        const auto capacity = std::min<size_t>(left,MiB);
        auto buffer = std::make_unique_for_overwrite<char[]>(capacity);
        while (left) raw(buffer.get(),std::min(left,capacity));
        require(verify() == expected,"Content pack changed while reading");
    }
};

// Version 4 retains owner indices and adds the optical profile to each
// physical layer. Both the full reader and the indexed reader validate
// it before loading either texture.
inline void readSurface(Reader& reader, Pixels& image, bool profiled) {
    image.cutoff = reader.f32();
    const auto flags = reader.u32();
    require(flags <= 1,"Unknown packed material mode");
    image.decal = flags != 0;
    if (profiled) {
        image.profile.model = SurfaceModel(reader.u32());
        image.profile.weight = reader.f32();
        image.profile.ior = reader.f32();
        image.profile.opticalDepth = reader.f32();
    }
    require(image.profile.valid(image.cutoff,image.decal),"Invalid packed material parameters");
}
} // namespace cosmic::content::detail::pack

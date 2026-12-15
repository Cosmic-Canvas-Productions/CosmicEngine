#include <Assets/BlockLayout.hpp>
#include <Assets/TextureBlocks.hpp>
#include <Assets/TextureMips.hpp>
#include <BlockEncoder.hpp>
#include <bc7decomp.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace cosmic;
namespace fs = std::filesystem;
using Library = cache::TextureBlocks;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
template<class E> void reject(auto test) {
    try { test(); }
    catch (const E&) { return; }
    throw std::runtime_error("Invalid BC7 data accepted");
}

void verifyChain(std::span<const uint8_t> chain, std::vector<uint8_t> source, uint32_t side, bool srgb) {
    size_t cursor = 0;
    while (side) {
        double square = 0, variance = 0;
        for (uint32_t by = 0; by < side; by += 4) {
            for (uint32_t bx = 0; bx < side; bx += 4) {
                bc7decomp::color_rgba decoded[16];
                std::array<double,4> sum{}, squared{};
                int pixels = 0;
                require(bc7decomp::unpack_bc7(chain.data()+cursor,decoded),"Undecodable BC7 block");
                for (uint32_t y = 0; y < 4; ++y) {
                    for (uint32_t x = 0; x < 4; ++x) {
                        if (bx+x >= side || by+y >= side) continue;
                        const auto i = 4*((by+y)*side+bx+x);
                        ++pixels;
                        for (unsigned c = 0; c < 4; ++c) {
                            const int error = int(source[i+c])-int(decoded[4*y+x].m_comps[c]);
                            square += error*error;
                            sum[c] += source[i+c];
                            squared[c] += source[i+c]*source[i+c];
                        }
                    }
                }
                for (unsigned c = 0; c < 4; ++c)
                    variance += squared[c] - sum[c]*sum[c]/pixels;
                cursor += 16;
            }
        }
        auto rms = std::sqrt(square/double(source.size()));
        // A 4x4 block spans the entire two-axis gradient at the 4x4 mip.
        // Compare against a constant per block, plus one code of endpoint error.
        const auto flat = std::sqrt(variance/double(source.size()));
        std::cout << (srgb ? "Color" : "Data") << " side " << side << " RMS codes " << rms
                  << " vs block mean " << flat << '\n';
        require(rms <= 1 + .35*flat,"BC7 quantization error outside expected range");
        if (side == 1) break;
        std::vector<uint8_t> smaller(size_t(mips::rgbaBytes(side/2)));
        mips::reduce(source,side,smaller,side/2,srgb);
        source.swap(smaller);
        side >>= 1;
    }
    require(cursor == chain.size(),"Bad BC7 mip offsets");
}

struct TestFile {
    fs::path name = fs::temp_directory_path()/("cosmic-blocks-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".cbc7");
    ~TestFile() { std::error_code ec; fs::remove(name,ec); }
};

void test() {
    bake::BlockEncoder parallel(4), single(1);
    std::vector<uint8_t> rgba(64*64*4), data(32*32*4);
    for (unsigned i = 0; i < 64*64; ++i) {
        const auto x = i%64, y = i/64;
        rgba[4*i] = uint8_t(4*x);
        rgba[4*i+1] = uint8_t(4*y);
        rgba[4*i+2] = uint8_t(2*(x+y));
        rgba[4*i+3] = 255;
    }
    for (unsigned i = 0; i < 32*32; ++i) {
        const auto x = i%32, y = i/32;
        data[4*i] = uint8_t(64+3*x);
        data[4*i+1] = uint8_t(80+3*y);
        data[4*i+2] = uint8_t(2*x+2*y);
        data[4*i+3] = uint8_t(8*y);
    }
    reject<std::invalid_argument>([&] { (void)parallel.encode(data,31,false); });
    Library::Pair original{{mips::fingerprint(rgba),mips::fingerprint(data)},
                           parallel.encode(rgba,64,true),parallel.encode(data,32,false)};
    require(original.color == single.encode(rgba,64,true) && original.surface == single.encode(data,32,false),
            "Encoder output depends on thread count");
    verifyChain(original.color,rgba,64,true);
    verifyChain(original.surface,data,32,false);
    const std::array<uint8_t,16> contrast{0,0,0,255,255,255,255,255,0,0,0,255,255,255,255,255};
    for (bool srgb : {false,true}) {
        auto reduced = parallel.encode(contrast,2,srgb);
        bc7decomp::color_rgba tile[16];
        require(reduced.size() == 32 && bc7decomp::unpack_bc7(reduced.data()+16,tile) &&
                std::abs(int(tile[0].r)-(srgb ? 188 : 128)) <= 2,"BC7 mip uses the wrong transfer function");
    }

    // Independent horizontal and vertical ramps are exactly the case
    // where a separate scalar selector can improve on a single line.
    for (unsigned c = 0; c < 3; ++c) {
        std::array<uint8_t,64> ramps{};
        for (unsigned i = 0; i < 16; ++i) {
            ramps[4*i+c] = uint8_t(63*(i%4));
            ramps[4*i+(c+1)%3] = uint8_t(63*(i/4));
            ramps[4*i+3] = 255;
        }
        auto bytes = single.encode(ramps,4,false);
        bc7decomp::color_rgba tile[16];
        require(bc7decomp::unpack_bc7(bytes.data(),tile),"Rotated BC7 ramp is undecodable");
        for (unsigned k = 0; k < 64; ++k)
            require(std::abs(int(tile[k/4].m_comps[k%4])-ramps[k]) <= 4,"BC7 axis reconstruction failed");
    }

    TestFile file;
    Library::bake(file.name,64,32,2,[&](uint32_t i) {
        auto copy = original;
        if (!i) copy.source = {3,8};
        return copy;
    });
    const auto archive = Library::load(file.name,64,32);
    require(!archive.find({8,3}) && archive.find(original.source) == 1 && archive.find({3,8}) == 0,
            "BC7 source key mismatch");
    std::vector<uint8_t> paint(original.color.size()), maps(original.surface.size());
    archive.read(1,paint,maps);
    require(paint == original.color && maps == original.surface,"BC7 disk round trip changed bytes");
    require(archive.splitReads(),"New BC7 archive has no mip index");
    auto partial = [&](Library::Range part) {
        auto color = std::span(paint), surface = std::span(maps);
        const auto a = size_t(bc7::levelBytes(64)), b = size_t(bc7::levelBytes(32));
        if (part == Library::Range::Base) archive.read(1,color.first(a),surface.first(b),part);
        else archive.read(1,color.subspan(a),surface.subspan(b),part);
    };
    std::ranges::fill(paint,0);
    std::ranges::fill(maps,0);
    partial(Library::Range::Mips);
    require(!paint.front() && !maps.front() && paint.back() == original.color.back(),"Partial BC7 read changed the base");
    partial(Library::Range::Base);
    require(paint == original.color && maps == original.surface,"BC7 split reads changed bytes");
    reject<std::invalid_argument>([&] { archive.read(0,paint,maps,Library::Range::Mips); });
    reject<std::invalid_argument>([&] { archive.read(0,paint,maps,Library::Range::Base); });
    reject<std::invalid_argument>([&] { archive.read(2,paint,maps); });
    reject<std::invalid_argument>([&] { archive.read(0,paint,std::span(maps).subspan(1)); });
    reject<std::runtime_error>([&] { (void)Library::load(file.name,32,64); });
    auto flip = [&](size_t offset) {
        std::fstream f(file.name,std::ios::binary | std::ios::in | std::ios::out);
        f.exceptions(std::ios::failbit | std::ios::badbit);
        f.seekg(std::streamoff(offset));
        const int c = f.get();
        f.seekp(std::streamoff(offset));
        f.put(char(c^4));
    };
    const auto end = fs::file_size(file.name);
    const auto base = end-paint.size()-maps.size();
    flip(end-1);
    reject<std::runtime_error>([&] { archive.read(1,paint,maps); });
    reject<std::runtime_error>([&] { partial(Library::Range::Mips); });
    partial(Library::Range::Base);
    archive.read(0,paint,maps);
    flip(end-1);
    flip(base+5);
    reject<std::runtime_error>([&] { partial(Library::Range::Base); });
    reject<std::runtime_error>([&] { archive.read(1,paint,maps); });
    partial(Library::Range::Mips);
    flip(base+5);
    flip(33);
    reject<std::runtime_error>([&] { (void)Library::load(file.name,64,32); });
    fs::resize_file(file.name,48);
    reject<std::runtime_error>([&] { (void)Library::load(file.name,64,32); });
    // A previous cooker wrote one hash per complete image. Preserve the
    // old record layout independently of the current writer.
    struct LegacyHeader {
        std::array<char,8> magic{'C','B','C','7',1,0,0,0};
        uint32_t color = 64, surface = 32, count = 1, reserved{};
        uint64_t hash{};
    } h;
    const std::array<Library::Key,2> pair{{original.source,
        {mips::fingerprint(original.color),mips::fingerprint(original.surface)}}};
    static_assert(sizeof(h) == 32 && sizeof(pair) == 32);
    h.hash = mips::fingerprint({reinterpret_cast<const uint8_t*>(pair.data()),sizeof(pair)});
    {
        std::ofstream out(file.name,std::ios::binary);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out.write(reinterpret_cast<const char*>(&h),sizeof(h));
        out.write(reinterpret_cast<const char*>(pair.data()),sizeof(pair));
        out.write(reinterpret_cast<const char*>(original.color.data()),std::streamsize(paint.size()));
        out.write(reinterpret_cast<const char*>(original.surface.data()),std::streamsize(maps.size()));
    }
    const auto old = Library::load(file.name,64,32);
    require(!old.splitReads() && old.find(original.source) == 0,"Bad version-1 BC7 table");
    old.read(0,paint,maps);
    require(paint == original.color && maps == original.surface,"Legacy BC7 read changed image data");
    reject<std::invalid_argument>([&] { old.read(0,paint,maps,Library::Range::Base); });
    flip(fs::file_size(file.name)-3);
    reject<std::runtime_error>([&] { old.read(0,paint,maps); });
    std::cout << "BC7 encoding, mip filters, both archive versions and corruption isolation passed\n";
}
} // namespace

int main() {
    try { test(); }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}

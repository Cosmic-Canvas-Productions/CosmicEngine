#include "ContentFixture.hpp"
#include "Content/TextureFixture.hpp"
#include <Content/Images.h>
#include <Core/Diagnostics.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>

extern "C" void client_digest(const void* data, size_t size, uint8_t* output);

namespace {
using namespace content_test;

// A one-pixel baseline grayscale JPEG. Its DC and AC streams each
// contain one zero symbol, yielding the middle gray value 128.
constexpr std::array<uint8_t,137> grayJpeg{
    255,216,255,219,0,67,0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,255,192,0,11,8,0,1,0,1,1,1,17,0,255,196,0,38,0,1,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,16,1,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,255,218,0,8,1,1,0,0,63,0,63,255,217};

// A 3 by 2 RGBA16 source. The first row contains the exact half-step
// separating zero and one in the working layer, plus a transparent texel.
constexpr std::array<uint8_t,107> precise{
    137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,3,0,0,0,2,16,6,0,0,0,205,228,186,89,
    0,0,0,50,73,68,65,84,120,1,99,96,96,248,255,31,140,27,24,26,25,25,27,96,60,6,6,6,70,6,38,6,
    102,6,22,237,244,176,115,77,166,107,231,252,255,255,255,223,255,191,255,255,0,0,181,16,21,46,
    114,99,248,121,0,0,0,0,73,69,78,68,174,66,96,130};
constexpr std::array<uint16_t,24> source16{
    0,65535,0,65535, 128,129,257,32768, 65535,0,65535,0,
    1,2,3,4, 11111,22222,33333,44444, 65535,65534,65533,65532};

// The seven Adam7 passes have unequal row counts and widths.
constexpr std::array<uint8_t,164> interlaced{
    137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,9,0,0,0,7,16,6,0,0,1,253,12,139,
    181,0,0,0,107,73,68,65,84,120,1,99,96,96,248,255,159,137,161,129,1,65,195,5,224,12,116,21,13,12,141,12,
    77,12,205,64,93,16,26,206,192,16,128,25,1,151,128,26,5,231,195,25,232,18,104,252,255,255,25,24,25,26,26,24,
    62,233,47,112,213,14,93,124,24,157,143,83,2,166,16,232,18,106,153,0,243,46,204,45,176,160,131,217,64,80,158,108,
    141,208,208,130,235,39,218,70,116,141,208,120,129,233,7,0,113,2,179,37,250,207,4,19,0,0,0,0,73,69,78,68,
    174,66,96,130};
void interlacedSamples() {
    constexpr uint16_t colors[4][4]={{0,65535,512,32768},{65535,1,128,32768},
        {128,129,130,131},{61999,41029,11093,41923}};
    cosmic::TrackingResource scratch(4*1024*1024);
    std::array<uint16_t,9*7*4> result{};
    cc::detail::decodeTexture16(interlaced,result,9,7,true,true,scratch,{});
    for (size_t y=0;y<7;++y) for (size_t x=0;x<9;++x) for (size_t c=0;c<4;++c)
        check(result[(y*9+x)*4+c]==colors[(x+y)%4][c],"Lost or shifted an Adam7 sample");
    check(cc::detail::hasTransparentPixels(interlaced) && !scratch.stats().bytes,
          "Interlaced material lost transparency or retained scratch");
    cosmic::TrackingResource limited(scratch.stats().peakBytes-1);
    bool exhausted{};
    try { cc::detail::decodeTexture16(interlaced,result,9,7,true,true,limited,{}); }
    catch (const std::bad_alloc&) { exhausted=true; }
    check(exhausted && limited.stats().failures && !limited.stats().bytes,
          "Interlaced decoder exceeded a caller budget or leaked a partial image");
}

void textureFilters() {
    using namespace cc::detail;
    using Edge=cosmic::TextureSampler::Edge;
    using Min=cosmic::TextureSampler::Min;
    cosmic::TrackingResource scratch(4*1024*1024);
    constexpr cosmic::TextureSampler nearest{Edge::Clamp,Edge::Mirror,false,Min::Nearest};
    // UV centers fall on opposite sides of the short axis boundary.
    // The footprint minifies horizontally so both axes use minFilter.
    std::array<uint16_t,12> column;
    decodeTexture16(precise,column,1,3,true,true,scratch,{},nearest);
    check(column==std::array<uint16_t,12>{
        128,129,257,32768,11111,22222,33333,44444,11111,22222,33333,44444},
        "Nearest texture reduction mixed neighbors or discarded low bits");
    // Three horizontal taps span the first row. The transparent magenta
    // texel affects coverage alone. Weight the other two by their alpha.
    std::array<uint16_t,8> anisotropic;
    decodeTexture16(precise,anisotropic,1,2,false,true,scratch,{});
    check(anisotropic[0]==43 && anisotropic[1]==43733 && anisotropic[2]==86 && anisotropic[3]==32768,
          "Anisotropic filter lost coverage or mixed transparent pigment");
    std::array<uint16_t,16> trilinear;
    decodeTexture16(precise,trilinear,2,2,false,true,scratch,{},
                    {Edge::Clamp,Edge::Clamp,false,Min::NearestMipLinear});
    std::array<uint8_t,3*3*4> working;
    decodeTexture(precise,working,3,false,false,scratch,{},
                  {Edge::Repeat,Edge::Repeat,true,Min::Linear});
    check(working[4]==0 && working[5]==1 && working[6]==1 && working[7]==128,
          "16-bit conversion truncated low bytes before filtering");
    std::array<uint16_t,28> native;
    std::span<uint8_t> bytes{reinterpret_cast<uint8_t*>(native.data()),sizeof(native)};
    nativeMipChain(precise,3,2,false,false,nearest,bytes);
    check(std::equal(source16.begin(),source16.end(),native.begin()),"Native RGBA16 samples changed");
    for (size_t c=0;c<4;++c) {
        uint32_t sum{};
        for (size_t pixel=0;pixel<6;++pixel) sum+=source16[4*pixel+c];
        check(std::abs(int(sum)-6*int(native[24+c]))<=3,"Odd-size native box filter lost a sample");
    }
    reject([&]{nativeMipChain(precise,3,2,false,false,nearest,bytes.first(55));});
    reject([&]{nativeMipChain(precise,2,3,false,false,nearest,bytes);});
    nativeMipChain(precise,3,2,false,true,nearest,bytes);
    // At the transparent texel, only the next mip contributes color.
    // Its fractional contribution still attenuates the resulting alpha.
    for (size_t c=0;c<3;++c)
        check(std::abs(int(trilinear[4+c])-int(native[24+c]))<=1,"Mip blend sampled hidden pigment");
    check(std::abs(double(trilinear[7])-std::log2(1.5)*native[27])<=1,"Mip blend lost fractional alpha");
    check(!scratch.stats().bytes,"Working texture retained scratch");
}

void samplerReimport() {
    Fixture f;
    f.options.textureSize=8;
    write(f.root/f.texture,image(maskPink));
    const auto doc=change(model(),R"("textures":[{"source":0})",R"(
      "samplers":[{"magFilter":9729,"minFilter":9728}],
      "textures":[{"source":0,"sampler":0})");
    write(f.original,doc);
    const auto point=f.create();
    const auto& original=*point->material(1)->data;
    // The checker is 16 by 16. At 8 by 8 a nearest sample chooses the
    // opaque texel at (2x+1, 2y+1), while a linear sample spans four.
    for (size_t i=0;i<64;++i)
        check(original.color[4*i]==12 && original.color[4*i+2]==54 && original.color[4*i+3]==191,
              "Nearest reduction averaged a checkerboard");
    auto prior=point;
    for (int filter:{9729,9984,9985,9986,9987}) {
        write(f.source/"Panel.gltf",change(doc,"9728",std::to_string(filter)));
        const auto next=cc::Library::open(f.recipe,prior);
        const auto& layer=*next->material(1)->data;
        check(next->material(1)->channels[0]!=prior->material(1)->channels[0] &&
              next->material(2)->data==prior->material(2)->data && original.native==layer.native,
              "Sampler reimport recooked unrelated materials or changed source texels");
        for (size_t i=0;i<64;++i)
            check(layer.color[4*i]==12 && layer.color[4*i+2]==54 && layer.color[4*i+3]==96,
                  "Linear or mip reduction leaked pigment or changed coverage");
        prior=next;
    }
    write(f.source/"Panel.gltf",doc);
    const auto restored=cc::Library::open(f.recipe,prior);
    restored->saveNew(f.pack);
    const auto packed=cc::Library::open(f.pack);
    check(packed->material(1)->data->sampling==original.sampling &&
          packed->material(1)->data->native==original.native &&
          packed->material(1)->data->color==original.color,
          "Sampler round trip changed working or native source data");
}

void validateAliases(uint8_t version) {
    Fixture fixture;
    auto source=model();
    if (version==9) {
        source=change(source,R"("name":"Tile")",R"("name":"Tile","doubleSided":true)");
        source=change(source,R"("name":"Gold")",R"("name":"Gold","doubleSided":true)");
    }
    if (version==3) {
        // A shared legacy payload needs neither native texture storage
        // nor authored face culling. Keep the two owners distinguishable.
        const auto first=source.find(R"("materials":[)");
        const auto last=source.find(R"("textures":[)",first);
        check(first!=source.npos && last!=source.npos,"Missing material fixture");
        source.replace(first,last-first,R"("materials":[
            {"name":"Tile","doubleSided":true,"alphaMode":"MASK","alphaCutoff":0.2},
            {"name":"Gold","doubleSided":true}],)");
    }
    write(fixture.original,source);
    const auto base = fixture.create();
    const auto& folder = fixture.directory;
    write(fixture.source/"Second.gltf",source);
    cc::Loader loader;
    const auto extended = loader.addSource(fixture.recipe,"Source/Second.gltf",folder/"Both.json",{},base);
    extended->saveNew(fixture.pack);
    const auto packed = read(fixture.pack);
    check(packed.size()>8 && uint8_t(packed[7])==version &&
          extended->stats().geometryStreams==1 && extended->stats().pixelStreams==2,
          "Expected a shared payload");
    const auto restored=loader.open(fixture.pack);
    check(restored->mesh(1)->data==restored->mesh(2)->data &&
          restored->material(1)->data==restored->material(3)->data &&
          restored->material(2)->data==restored->material(4)->data,"Lost valid geometry or material aliases");
    const auto rejectChange = [&](size_t offset, uint32_t value, const char* message) {
        std::string changed = packed;
        const auto limit = changed.size()-32;
        check(offset < limit && sizeof(value) <= limit-offset,"Bad pack fixture");
        std::memcpy(changed.data()+offset,&value,sizeof(value));
        client_digest(changed.data(),limit,reinterpret_cast<uint8_t*>(changed.data()+limit));
        write(fixture.root/"Corrupt.cpack",changed);
        try { loader.open(fixture.root/"Corrupt.cpack"); }
        catch (const std::invalid_argument& error) {
            check(std::string_view(error.what()) == message,"Wrong cause for alias rejection");
            return;
        }
        throw std::runtime_error("Invalid alias accepted");
    };
    const auto record = [&](const cc::Digest& digest) {
        std::string_view key(reinterpret_cast<const char*>(digest.bytes.data()),32);
        const auto offset = packed.rfind(key);
        check(offset != packed.npos,"Missing packed digest");
        return offset+32;
    };
    const auto shape = record(extended->mesh(2)->origin.inputs);
    const auto paint = record(extended->material(4)->origin.inputs);
    // Two 64-bit material IDs follow the length after a mesh digest.
    // Three channel hashes precede a material owner.
    rejectChange(shape+4+16,2,"Invalid packed geometry owner");
    rejectChange(shape-4,17,"Inconsistent packed mesh alias");
    rejectChange(paint+3*32,4,"Invalid packed material owner");
    rejectChange(paint+3*32,2,"Inconsistent packed material alias");
    rejectChange(paint+3*32,0,"Inconsistent packed material alias");
}

template<class T,size_t N> void imageBudget(auto decodeImage) {
    // Fail every allocation in a real decode and optional resize, then
    // decode again on this thread. No allocation may cross either call.
    struct Fault final : std::pmr::memory_resource {
        size_t requests{}, failAt{};
        void* do_allocate(size_t size, size_t alignment) override {
            if (++requests == failAt) throw std::bad_alloc();
            return std::pmr::new_delete_resource()->allocate(size,alignment);
        }
        void do_deallocate(void* ptr, size_t size, size_t alignment) override {
            std::pmr::new_delete_resource()->deallocate(ptr,size,alignment);
        }
        bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
            return &other == this;
        }
    } fault;
    cosmic::TrackingResource scratch(4*1024*1024,&fault);
    std::array<T,N> result{};
    const auto decode = [&] {
        fault.requests = 0;
        decodeImage(scratch,result);
    };
    decode();
    const auto reference = result;
    const auto count = fault.requests;
    check(count && !scratch.stats().bytes,"Unaccounted codec memory");
    for (size_t i = 1; i <= count; ++i) {
        fault.failAt = i;
        try { decode(); throw std::runtime_error("Missed a codec allocation failure"); }
        catch (const std::bad_alloc&) {}
        check(!scratch.stats().bytes && scratch.stats().failures == i,"Leaked failed codec allocation");
        fault.failAt = 0;
        result.fill(0);
        decode();
        check(!scratch.stats().bytes && result == reference,"Cannot recover from codec allocation failure");
    }
}

void jpegSamples() {
    using namespace cc::detail;

    // The same midpoint in two scans. A missing AC sample or a fabricated
    // end marker must never be treated as a valid complete image.
    std::vector<uint8_t> progressive(grayJpeg.begin(),grayJpeg.end()-13);
    progressive[72]=194;
    progressive.insert(progressive.end(),{
        255,218,0,8,1,1,0,0,0,0,127,
        255,218,0,8,1,1,0,1,63,0,127,255,217});
    imageBudget<uint8_t,4>([&](auto& scratch,auto& pixels) {
        decodeTexture(progressive,pixels,1,true,false,scratch,{});
        check(pixels==std::array<uint8_t,4>{128,128,128,255},"JPEG progressive scan changed");
    });
    cosmic::TrackingResource scratch(4*1024*1024);
    std::array<uint8_t,4> gray{};
    for (size_t drop:{size_t(2),size_t(3),size_t(8)}) {
        auto damaged=progressive;
        damaged.resize(damaged.size()-drop);
        if (drop!=2) damaged.insert(damaged.end(),{255,217});
        bool caught=false;
        try { decodeTexture(damaged,gray,1,false,false,scratch,{}); }
        catch (const std::invalid_argument&) { caught=true; }
        check(caught && !scratch.stats().bytes,"Incomplete JPEG produced pixels or retained scratch");
    }

    // Replace the baseline tables and scan with arithmetic coding of
    // a black pixel. The DC coefficient is -128 with a quantizer of 8.
    std::vector<uint8_t> arithmetic(grayJpeg.begin(),grayJpeg.begin()+84);
    arithmetic[7]=8;
    arithmetic[72]=201;
    arithmetic.insert(arithmetic.end(),{
        255,204,0,6,0,16,16,5,255,218,0,8,1,1,0,0,63,0,255,0,192,255,217});
    imageBudget<uint8_t,4>([&](auto& memory,auto& pixels) {
        decodeTexture(arithmetic,pixels,1,false,false,memory,{});
        check(pixels==std::array<uint8_t,4>{0,0,0,255},"JPEG arithmetic scan changed");
    });

    // The initial lossless predictor is 2. A two-bit magnitude of +2
    // or -3 would reconstruct 4 or -1 outside the declared range 0..3.
    for (uint8_t code:std::array<uint8_t,2>{0x5f,0x1f}) {
        const std::vector<uint8_t> damaged{
            255,216,255,195,0,11,2,0,1,0,1,1,1,17,0,
            255,196,0,20,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,
            255,218,0,8,1,1,0,1,0,0,code,255,217};
        std::array<uint16_t,4> pixels{};
        bool caught=false;
        try { decodeTexture16(damaged,pixels,1,1,false,false,scratch,{}); }
        catch (const std::invalid_argument&) { caught=true; }
        check(caught && !scratch.stats().bytes,"Invalid lossless JPEG sample wrapped into a color");
    }

    // A one-pixel, two-bit lossless scan. Each difference is coded with
    // one magnitude bit. From a midpoint of 2 the values are 1,3,1[,1].
    // APP14 supplies the color transform and Adobe's CMYK polarity.
    // Fractional colors must survive until the final 16-bit conversion.
    const auto colorSample=[](uint8_t channels,int transform,std::array<uint16_t,4> expected) {
        std::vector<uint8_t> encoded{255,216};
        if (transform>=0)
            encoded.insert(encoded.end(),{255,238,0,14,'A','d','o','b','e',0,100,0,0,0,0,uint8_t(transform)});
        encoded.insert(encoded.end(),{255,195,0,uint8_t(8+3*channels),2,0,1,0,1,channels});
        for (uint8_t id=1;id<=channels;++id) encoded.insert(encoded.end(),{id,17,0});
        encoded.insert(encoded.end(),{
            255,196,0,20,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,
            255,218,0,uint8_t(6+2*channels),channels});
        for (uint8_t id=1;id<=channels;++id) encoded.insert(encoded.end(),{id,0});
        encoded.insert(encoded.end(),{1,0,0,uint8_t(channels==3 ? 0x13 : 0x10),255,217});
        imageBudget<uint16_t,4>([&](auto& memory,auto& pixels) {
            cc::detail::decodeTexture16(encoded,pixels,1,1,false,false,memory,{});
            check(pixels==expected,"JPEG color transform lost precision or inverted a channel");
        });
    };
    colorSample(3,0,{21845,65535,21845,65535}); // RGB
    colorSample(4,0,{7282,21845,7282,65535});   // Adobe CMYK
    colorSample(4,-1,{29127,0,29127,65535});    // CMYK
    colorSample(3,1,{0,29928,60554,65535});     // YCbCr
    colorSample(4,2,{21845,11869,1660,65535});  // YCCK

    // Two losslessly coded samples. The initial predictor is the midpoint
    // and both differences are +1 (code 0, magnitude bit 1).
    for (uint8_t precision:std::array<uint8_t,5>{7,9,12,13,16}) {
        const std::vector<uint8_t> encoded{
            255,216,255,195,0,11,precision,0,1,0,2,1,1,17,0,
            255,196,0,20,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,
            255,218,0,8,1,1,0,1,0,0,95,255,217};
        check(wideImage(encoded) && !hasTransparentPixels(encoded),"JPEG precision or opacity changed");
        imageBudget<uint16_t,8>([&](auto& memory,auto& pixels) {
            decodeTexture16(encoded,pixels,2,1,false,false,memory,{});
            const uint32_t range=(1u<<precision)-1;
            for (size_t i=0;i<2;++i) {
                const auto expected=(((1u<<(precision-1))+1+i)*65535+range/2)/range;
                for (size_t c=0;c<4;++c)
                    check(pixels[i*4+c]==(c==3 ? 65535 : expected),"Lossless JPEG lost sample precision");
            }
        });
    }
}

} // namespace

int main() {
    try {
        textureFilters();
        using namespace texture_fixture;
        const auto compressed=[&](auto& bytes) {
            imageBudget<uint8_t,4>([&](auto& scratch,auto& pixels) {
                cc::detail::decodeTexture(bytes,pixels,1,true,true,scratch,{});
            });
        };
        compressed(lossless);
        compressed(lossy);
        compressed(etc);
        compressed(uastc);
        compressed(zstd);
        interlacedSamples();
        jpegSamples();
        samplerReimport();
        imageBudget<uint8_t,4>([](auto& scratch,auto& pixels) {
            cc::detail::decodeTexture(grayJpeg,pixels,1,true,false,scratch,{});
            check(pixels==std::array<uint8_t,4>{128,128,128,255},"JPEG luminance changed");
        });
        imageBudget<uint8_t,7*7*4>([](auto& scratch,auto& pixels) {
            cc::detail::decodeTexture(maskPink,pixels,7,true,true,scratch,{});
        });
        imageBudget<uint16_t,4>([](auto& scratch,auto& pixels) {
            cc::detail::decodeTexture16(precise,pixels,1,1,true,true,scratch,{});
        });
        validateAliases(3);
        validateAliases(9);
        validateAliases(10);
        // Pull the complete importer into the same process as the client
        // codecs. Compare the client's hash of the input with our SIMD path.
        Fixture fixture;
        const auto library = fixture.create();
        const auto data = read(fixture.recipe);
        cc::Digest digest;
        client_digest(data.data(),data.size(),digest.bytes.data());
        check(digest == library->files()[0].digest,"Client and engine disagree on file contents");
        std::cout << "Codec allocation faults, independent client linkage and digest matched\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}


#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <Core/Paths.hpp>
#include <Platform/PublishFile.hpp>
#include "../Player/Recording/Film.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <fstream>
#include <iostream>
#include <random>
#include <source_location>
#include <stdexcept>
#include <vector>

namespace {
namespace fs=std::filesystem;
using namespace cosmic;
using namespace cosmic::player;
constexpr uint32_t width=67,height=43,count=48;

void require(bool ok,const char* why) {
    if (!ok) throw std::runtime_error(why);
}
struct Files {
    fs::path dir;
    Files() {
        auto name="Cosmic-Film-"+std::to_string(std::random_device{}());
        dir=fs::temp_directory_path()/pathFromUtf8(name+" Ω");
        require(fs::create_directory(dir),"Test output exists");
    }
    ~Files() {std::error_code error;fs::remove_all(dir,error);}
    std::string folder(const char* name) const {
        auto dest=dir/name;
        require(fs::create_directory(dest),"Test case exists");
        return pathToUtf8(dest);
    }
};
template<class Failure> void reject(auto&& f,std::source_location source=std::source_location::current()) {
    try {f();}
    catch(const Failure&) {return;}
    throw std::runtime_error(std::format("Expected a film rejection at {}:{}",source.file_name(),source.line()));
}
uint32_t pattern(unsigned i,unsigned frame) {
    return 0x80000000u | ((i*104729u)^(frame*5492411u));
}
void pixels(std::span<uint32_t> result,uint32_t frame) {
    require(result.size()==width*height,"Wrong pixel slot size");
    for (unsigned i=0;i<result.size();++i) result[i]=pattern(i,frame);
}
std::vector<char> read(const fs::path& path) {
    std::ifstream in(path,std::ios::binary);
    require(bool(in),"Missing image");
    return {std::istreambuf_iterator<char>(in),{}};
}
void check(const fs::path& file,unsigned frame) {
    using Surface=std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)>;
    Surface raw(SDL_LoadPNG(pathToUtf8(file).c_str()),SDL_DestroySurface);
    require(raw && raw->w==int(width) && raw->h==int(height),"Wrong PNG dimensions");
    Surface image(SDL_ConvertSurface(raw.get(),SDL_PIXELFORMAT_ARGB8888),SDL_DestroySurface);
    require(bool(image),"Failed PNG conversion");
    for (unsigned y=0;y<height;++y) {
        auto* row=static_cast<const unsigned char*>(image->pixels)+size_t(y)*image->pitch;
        for (unsigned x=0;x<width;++x) {
            uint32_t actual;
            std::memcpy(&actual,row+x*4,4);
            require(actual==pattern(y*width+x,frame),"Wrong pixel, alpha, row, channel or frame order");
        }
    }
}
uint64_t exportFrames(const std::string& path,unsigned workers,uint64_t limit) {
    FilmSettings s{path.c_str(),2,workers,limit,uint64_t(width)*height*4*(workers+1)};
    FilmWriter batch(s,width,height,count);
    reject<std::invalid_argument>([&]{batch.submit(0);});
    reject<std::invalid_argument>([&]{batch.submit(2);});
    for (unsigned i=1;i<=count;++i) {
        pixels(batch.pixels(),i);
        batch.submit(i);
    }
    reject<std::logic_error>([&]{(void)batch.pixels();});
    auto report=batch.finish();
    reject<std::logic_error>([&]{(void)batch.finish();});
    require(report.pixelBytes==s.pixelLimit && report.frames==count,"Wrong film accounting");
    return report.bytes;
}

void exercise() {
    Files files;
    auto first=files.folder("Serial"),second=files.folder("Parallel");
    auto exact=exportFrames(first,1,1ull<<30);
    require(exportFrames(second,4,exact)==exact,"Wrong compressed size");
    uint64_t measured=0;
    for (unsigned i=1;i<=count;++i) {
        auto name=std::format("Frame-{:06}.png",i);
        auto a=pathFromUtf8(first)/name,b=pathFromUtf8(second)/name;
        check(a,i);
        check(b,i);
        measured+=fs::file_size(a);
        require(read(a)==read(b),"Worker count changed the output");
    }
    require(measured==exact && exact>count*32,"Wrong quota usage");
    std::cout<<"Film matched "<<count<<" images on one and four workers, "<<exact<<" bytes, "
             <<2*count*width*height<<" decoded pixels\n";

    auto full=files.folder("Full");
    reject<std::length_error>([&]{(void)exportFrames(full,4,exact-1);});
    uint64_t actual=0;
    for (const auto& file:fs::directory_iterator(pathFromUtf8(full))) {
        require(file.path().extension()==".png","Unclosed PNG on error");
        actual+=file.file_size();
    }
    require(actual<exact,"Image quota exceeded");
    auto collision=files.folder("Existing");
    auto saved=pathFromUtf8(collision)/"Frame-000002.png";
    platform::writeNew(saved,"previous");
    auto before=read(saved);
    reject<std::exception>([&]{(void)exportFrames(collision,3,exact);});
    require(read(saved)==before,"Replaced a prior file");

    auto empty=files.folder("Interrupted");
    FilmSettings test{empty.c_str(),4,2,exact,width*height*4*3};
    reject<std::logic_error>([&]{FilmWriter writer(test,width,height,count);(void)writer.finish();});
    for (unsigned i=0;i<48;++i) {
        FilmWriter writer(test,width,height,count);
        if (!i) { pixels(writer.pixels(),1); writer.submit(1); }
    }
    // The recorder supports a day of 120 Hz ticks. Check each sample
    // interval through validation alone, without generating a day's PNGs.
    constexpr uint32_t day=24u*60*60*120;
    for (uint32_t step=1;step<=5;++step) {
        test.step=step;
        test.validate(width,height,65537);
        test.validate(width,height,day/step);
        reject<std::invalid_argument>([&]{test.validate(width,height,day/step+1);});
        reject<std::invalid_argument>([&]{test.validate(width,height,0);});
    }
    for (auto bad:{FilmSettings{nullptr,2,1,exact,1},FilmSettings{"",1,1,exact,1},
                   FilmSettings{empty.c_str(),0,1,exact,1},FilmSettings{empty.c_str(),6,1,exact,1},
                   FilmSettings{empty.c_str(),1,5,exact,1},FilmSettings{empty.c_str(),1,0,exact,1},
                   FilmSettings{empty.c_str(),1,1,0,1}}) {
        reject<std::invalid_argument>([&]{bad.validate(width,height,count);});
    }
    --test.pixelLimit;
    reject<std::length_error>([&]{FilmWriter writer(test,width,height,count);});
    auto retry=files.folder("Retry");
    require(exportFrames(retry,2,exact)==exact,"Recovery changed the frames");
    std::cout<<"Film passed exact and short limits, failed publication, 48 early exits, time bounds and retry\n";
}
}
int main() {
    SDL_SetMainReady();
    try {
        if (!SDL_Init(0)) throw std::runtime_error(SDL_GetError());
        exercise();
        SDL_Quit();
        return 0;
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        SDL_Quit();
        return 1;
    }
}

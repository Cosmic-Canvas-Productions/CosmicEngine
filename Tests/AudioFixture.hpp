#pragma once

#include <Audio/Clip.hpp>

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace audioTest {

inline void check(bool result,const char* why) {
    if (!result) throw std::runtime_error(why);
}

template<class F> void reject(F&& action) {
    try { action(); }
    catch (const std::invalid_argument&) { return; }
    catch (const std::length_error&) { return; }
    throw std::runtime_error("Expected audio input rejection");
}

struct Wave {
    std::vector<std::byte> file;
    size_t body{};
    uint32_t bits{};

    void put(size_t index,uint32_t value,unsigned n=4) {
        for (unsigned i=0;i<n;++i) file.at(index+i)=std::byte((value>>(8*i))&255);
    }

    void word(uint32_t value,unsigned n=4) {
        const auto start=file.size();
        file.resize(start+n);
        put(start,value,n);
    }

    void tag(const char (&four)[5]) {
        for (int i=0;i<4;++i) file.push_back(std::byte(four[i]));
    }

    Wave(uint32_t rate,uint32_t channels,uint32_t width,bool floating=false,bool extended=false,bool metadata=false)
        :bits(width) {
        uint32_t stride=channels*width/8;
        tag("RIFF");
        word(0);
        tag("WAVE");
        tag("fmt ");
        word(extended?40:16);
        word(extended ? 0xfffe : floating?3:1,2);
        word(channels,2);
        word(rate);
        word(rate*stride);
        word(stride,2);
        word(width,2);
        if (extended) {
            word(22,2);
            word(width,2);
            word(channels==1?4:3);
            word(floating?3:1);
            word(0x00100000);
            word(0xaa000080);
            word(0x719b3800);
        }
        if (metadata) {
            tag("JUNK");
            word(3);
            word(0x524946);
        }
        tag("data");
        word(0);
        body=file.size();
    }

    void push(uint32_t value) { word(value,bits/8); }
    void pushFloat(float value) { push(std::bit_cast<uint32_t>(value)); }

    std::span<const std::byte> finish() {
        put(body-4,uint32_t(file.size()-body));
        if (file.size()%2) file.push_back(std::byte{});
        put(4,uint32_t(file.size()-8));
        return file;
    }
};

inline double rms(std::span<const float> data) {
    double sum=0;
    for (auto v:data) sum+=double(v)*v;
    return std::sqrt(sum/double(data.size()));
}
} // namespace audioTest

#pragma once
#include <glm/glm.hpp>
#include <glm/gtc/packing.hpp>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

// Reader for the narrow RGB scanline subset emitted by the renderer. Only
// use with the locally generated regression frames.
struct LinearCapture {
    uint32_t width{}, height{}, samples{}, componentSize{};
    float gain{};
    double seed = -1, firstSample = -1;
    uint32_t subframes{};
    std::vector<glm::vec3> rgb;

    LinearCapture(const std::filesystem::path& path, uint32_t w, uint32_t h) : width(w), height(h) {
        auto check = [&](bool ok) {
            if (!ok) throw std::runtime_error("Invalid linear capture " + path.filename().string());
        };
        std::ifstream in(path, std::ios::binary);
        in.exceptions(std::ios::badbit | std::ios::failbit);
        auto read = [&]<class T>(T& value) { in.read(reinterpret_cast<char*>(&value), sizeof(T)); };
        auto word = [&]() { uint32_t value{}; read(value); return value; };
        auto name = [&]() { std::string value; std::getline(in, value, '\0'); return value; };
        check(word() == 20000630 && word() == 2);
        bool hasBounds = false;
        for (;;) {
            auto field = name();
            if (field.empty()) break;
            auto type = name();
            const uint32_t size = word();
            if (field == "channels") {
                check(type == "chlist" && size == 55);
                for (unsigned i = 0; i < 3; ++i) {
                    check(name() == std::string(1, "BGR"[i]));
                    const auto kind = word();
                    check(kind == 1 || kind == 2);
                    if (i == 0) componentSize = 2 * kind;
                    check(2 * kind == componentSize && word() == 0 && word() == 1 && word() == 1);
                }
                check(in.get() == 0);
            } else if (field == "dataWindow") {
                check(type == "box2i" && size == 16 && word() == 0 && word() == 0 && word() == w-1 && word() == h-1);
                hasBounds = true;
            } else if (field == "cosmicCameraGain") {
                check(type == "float" && size == 4);
                read(gain);
            } else if (field == "cosmicPathSamples") {
                check(type == "int" && size == 4);
                samples = word();
            } else if (field == "cosmicPathSeed" || field == "cosmicFirstSample") {
                check(type == "double" && size == 8);
                read(field == "cosmicPathSeed" ? seed : firstSample);
            } else if (field == "cosmicSubframes") {
                check(type == "int" && size == 4);
                subframes = word();
            } else in.seekg(size, std::ios::cur);
        }
        check(hasBounds && componentSize && gain > 0);
        std::vector<uint64_t> offsets(h);
        for (auto& off : offsets) read(off);
        rgb.resize(size_t(w) * h);
        for (unsigned y = 0; y < h; ++y) {
            check(offsets[y] == uint64_t(in.tellg()) && word() == y && word() == w * 3 * componentSize);
            for (int c : {2,1,0}) {
                for (unsigned x = 0; x < w; ++x) {
                    auto& channel = rgb[size_t(y) * w + x][c];
                    if (componentSize == 4) read(channel);
                    else {
                        uint16_t half{};
                        read(half);
                        channel = glm::unpackHalf1x16(half);
                    }
                    check(std::isfinite(channel));
                }
            }
        }
        check(in.peek() == std::char_traits<char>::eof());
    }
    static double luma(const glm::vec3& color) {
        return glm::dot(color, glm::vec3(0.2126f, 0.7152f, 0.0722f));
    }
};

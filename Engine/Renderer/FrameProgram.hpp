#pragma once

#include <glm/glm.hpp>

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>
#include <vector>

namespace cosmic {

// CFX v1 is a bounded acyclic expression program. Inputs always refer to
// earlier nodes. Loading an asset never loads native code or a shader module.
class FrameProgram {
public:
    enum class Op:uint32_t {
        Constant, Scene, Depth, History, UV, Texel, Seconds, Delta, HistoryValid, NearClip, FarClip,
        Sample, SampleHistory, Abs, Saturate, Sin, Cos,
        Add, Subtract, Multiply, Divide, Min, Max, Dot3, Pow, Step,
        Lerp, Smoothstep
    };
    struct Instruction {
        Op op{};
        uint32_t first{},second{},third{};
        glm::vec4 value{};
    };
    static_assert(sizeof(Instruction)==32 && offsetof(Instruction,value)==16);
    static constexpr uint32_t limit=64;
    static constexpr std::array<char,8> header{'C','O','S','F','X',1,0,0};

    explicit FrameProgram(std::span<const Instruction> source) {
        if (source.empty() || source.size()>limit)
            throw std::invalid_argument("A frame pass requires 1 to 64 operations");
        for (size_t i=0;i<source.size();++i) {
            const auto& node=source[i];
            if (node.op>Op::Smoothstep) throw std::invalid_argument("Unknown frame operation");
            const auto check=[&](uint32_t slot,Op required) {
                if (node.op>=required ? slot>=i : slot!=0)
                    throw std::invalid_argument("Frame operations must refer to earlier values");
            };
            check(node.first,Op::Sample);
            check(node.second,Op::Add);
            check(node.third,Op::Lerp);
            for (int c=0;c<4;++c)
                if (!std::isfinite(node.value[c]) || (node.op!=Op::Constant && node.value[c]!=0))
                    throw std::invalid_argument("Invalid frame operation constant");
        }
        code.assign(source.begin(),source.end());
    }

    static FrameProgram load(const std::filesystem::path& path) {
        static_assert(std::endian::native==std::endian::little);
        const auto bytes=std::filesystem::file_size(path);
        if (bytes<=header.size() || bytes>header.size()+limit*sizeof(Instruction) ||
            (bytes-header.size())%sizeof(Instruction))
            throw std::invalid_argument("Invalid frame pass size");
        std::ifstream file(path,std::ios::binary);
        std::array<char,header.size()> signature{};
        std::array<Instruction,limit> nodes;
        const auto payload=bytes-header.size();
        if (!file.read(signature.data(),signature.size()) || signature!=header ||
            !file.read(reinterpret_cast<char*>(nodes.data()),std::streamsize(payload)) ||
            file.peek()!=std::char_traits<char>::eof())
            throw std::invalid_argument("Expected a complete Cosmic frame pass v1");
        return FrameProgram(std::span(nodes).first(size_t(payload/sizeof(Instruction))));
    }

    std::span<const Instruction> instructions() const noexcept { return code; }

private:
    std::vector<Instruction> code;
};

} // namespace cosmic

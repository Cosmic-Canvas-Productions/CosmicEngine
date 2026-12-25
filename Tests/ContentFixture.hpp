#pragma once

#include <Content/Library.hpp>
#include <Core/Paths.hpp>

#include <array>
#include <fstream>
#include <random>
#include <stdexcept>

namespace content_test {
namespace fs = std::filesystem;
namespace cc = cosmic::content;

inline void check(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}
inline void reject(auto fn) {
    try { fn(); }
    catch (const std::invalid_argument&) { return; }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error("Invalid content accepted");
}
inline std::string change(std::string text, std::string_view from, std::string_view to) {
    const auto offset = text.find(from);
    check(offset != text.npos,"Bad fixture substitution");
    text.replace(offset,from.size(),to);
    return text;
}
inline void write(const fs::path& path, std::string_view bytes) {
    std::ofstream out(path,std::ios::binary);
    out.write(bytes.data(),std::streamsize(bytes.size()));
    out.close();
    check(bool(out),"Cannot create fixture");
}
inline std::string read(const fs::path& path) {
    std::ifstream in(path,std::ios::binary);
    check(bool(in),"Missing fixture");
    return {std::istreambuf_iterator<char>(in),{}};
}

template<class T> void append(std::string& data, T value) {
    data.append(reinterpret_cast<const char*>(&value),sizeof(value));
}

constexpr std::array<uint8_t,70> blue{
    137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,1,0,0,0,1,8,6,0,0,0,31,21,196,137,0,0,0,13,
    73,68,65,84,120,156,99,72,217,114,162,1,0,5,193,2,97,109,7,214,135,0,0,0,0,73,69,78,68,174,66,96,130};
constexpr std::array<uint8_t,70> red{
    137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,1,0,0,0,1,8,6,0,0,0,31,21,196,137,0,0,0,13,
    73,68,65,84,120,156,99,184,226,150,242,31,0,5,238,2,126,114,165,169,254,0,0,0,0,73,69,78,68,174,66,96,130};
// Same 16x16 green checker on fully transparent magenta or black.
constexpr std::array<uint8_t,92> maskPink{
    137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,16,0,0,0,16,8,6,0,0,
    0,31,243,255,97,0,0,0,35,73,68,65,84,120,218,99,224,217,103,246,255,63,195,127,6,114,105,6,
    74,52,131,104,134,81,23,140,186,96,212,5,131,196,5,0,32,19,254,144,34,170,209,138,0,0,0,0,
    73,69,78,68,174,66,96,130};
constexpr std::array<uint8_t,90> maskDark{
    137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,16,0,0,0,16,8,6,0,0,
    0,31,243,255,97,0,0,0,33,73,68,65,84,120,218,99,224,217,103,246,159,1,8,200,165,25,40,209,
    12,166,71,93,48,234,130,81,23,12,18,23,0,0,138,42,255,129,33,17,191,96,0,0,0,0,73,69,
    78,68,174,66,96,130};
inline std::string image(const auto& pixels) {
    return {reinterpret_cast<const char*>(pixels.data()),pixels.size()};
}

// A one-mebibyte PNG tEXt chunk with a valid CRC. Keep test images tiny
// after decoding while exercising the actual large encoded input paths.
inline std::string annotatedImage(const auto& pixels,unsigned chunks) {
    auto png=image(pixels);
    std::string text("\0\x10\0\0tEXtNote\0",13);
    text.append(1'048'571,' ');
    text.append("\x95\xab\x51\xec",4);
    png.reserve(png.size()+chunks*text.size());
    while (chunks--) png.insert(png.size()-12,text);
    return png;
}

inline std::string shape(float left = -1.f) {
    std::string bin;
    auto vertex = [&](float x, float y, uint16_t u, uint16_t v) {
        append(bin,x); append(bin,y); append(bin,0.f);
        append(bin,u); append(bin,v);
    };
    vertex(left,-1,0,65535);
    vertex(1,-1,65535,65535);
    vertex(1,1,65535,0);
    vertex(-1,1,0,0);
    for (auto v : {0,1,2,2,3,0}) append(bin,uint16_t(v));
    return bin;
}
constexpr auto firstPart = R"({"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":2,"material":0})";
constexpr auto secondPart = R"({"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":3,"material":1})";

inline std::string model() {
    return std::string(R"({
 "asset":{"version":"2.0"},
 "scene":0, "scenes":[{"nodes":[0]}],
 "nodes":[{"name":"Anchor","children":[1],"translation":[0.125,0,0]},
          {"name":"Child","mesh":0,"scale":[1,1,1]}],
 "meshes":[{"name":"Panel","primitives":[)") + firstPart + "," + secondPart + R"(]}],
 "materials":[
     {"name":"Tile","alphaMode":"MASK","alphaCutoff":0.2,"normalTexture":{"index":2},
      "pbrMetallicRoughness":{"baseColorTexture":{"index":0},"baseColorFactor":[1,0.5,1,0.75],
      "metallicRoughnessTexture":{"index":1},"metallicFactor":0.8,"roughnessFactor":0.5}},
     {"name":"Gold","pbrMetallicRoughness":{"baseColorFactor":[0.85,0.62,0.07,1],"roughnessFactor":0.45}}
 ],
 "textures":[{"source":0},{"source":1},{"source":2}],
 "images":[{"uri":"Tex%20%C3%A9.png"},
 {"uri":"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGPwOan7HwAE6QJCMnM4KwAAAABJRU5ErkJggg=="},
 {"uri":"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNYdenSfwAHxgNO+h/gvAAAAABJRU5ErkJggg=="}],
 "buffers":[{"uri":"Shape.bin","byteLength":76}],
 "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":64,"byteStride":16},
                {"buffer":0,"byteOffset":64,"byteLength":12}],
 "accessors":[{"bufferView":0,"count":4,"componentType":5126,"type":"VEC3","min":[-1,-1,0],"max":[1,1,0]},
              {"bufferView":0,"byteOffset":12,"count":4,"normalized":true,"componentType":5123,"type":"VEC2"},
              {"bufferView":1,"count":3,"componentType":5123,"type":"SCALAR"},
              {"bufferView":1,"byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"}]
})";
}

inline std::string glb(std::string json, std::string bin) {
    while (json.size()%4) json += ' ';
    while (bin.size()%4) bin += '\0';
    std::string data = "glTF";
    append(data,2u);
    append(data,uint32_t(28+json.size()+bin.size()));
    append(data,uint32_t(json.size()));
    append(data,0x4e4f534au);
    data += json;
    append(data,uint32_t(bin.size()));
    append(data,0x004e4942u);
    data += bin;
    return data;
}

inline std::string profiled(std::string recipe) {
    recipe=change(recipe,R"("select": "Tile")",
                  R"("select": "Tile", "surface":{"model":"textile","transmission":0.44})");
    return change(recipe,R"("select": "Gold")",
                  R"("select": "Gold", "surface":{"model":"glass","ior":1.41,"opticalDepth":0.18})");
}

struct Fixture {
    const fs::path root = fs::temp_directory_path()/cosmic::pathFromUtf8(
        "Cosmic Ω "+std::to_string(std::random_device{}()));
    const fs::path original = root/"Panel.gltf", directory = root/"Project";
    const fs::path recipe = directory/"Game.library.json", scene = directory/"Game.scene.json";
    const fs::path source = directory/"Source";
    const fs::path texture = cosmic::pathFromUtf8("Tex é.png");
    const fs::path pack = root/"Assets.cpack";
    cc::ImportOptions options{16,8,{},false,2};

    Fixture() {
        check(fs::create_directory(root),"Cannot create isolated test folder");
        write(original,model());
        write(root/texture,image(blue));
        write(root/"Shape.bin",shape());
    }
    Fixture(const Fixture&) = delete;
    ~Fixture() {
        std::error_code ignored;
        fs::remove_all(root,ignored);
    }
    cc::LibraryPtr create() const { return cc::createProject(original,directory,options); }
};

} // namespace content_test

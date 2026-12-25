#include "Decoder.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <string>

namespace {
using Point=std::array<float,3>;
using Face=std::array<Point,3>;
static_assert(sizeof(Face)==36);
using namespace decoder;

bool number(std::string_view token,float& x) {
    if (token.starts_with('+')) token.remove_prefix(1);
    if (token.empty()) return false;
    const auto end=token.data()+token.size();
    const auto parsed=std::from_chars(token.data(),end,x);
    return parsed.ec==std::errc{} && parsed.ptr==end && std::isfinite(x);
}
struct Text {
    std::string_view remaining;
    static constexpr std::string_view whitespace=" \r\n\t";
    std::string_view token() {
        remaining.remove_prefix(std::min(remaining.size(),remaining.find_first_not_of(whitespace)));
        const auto text=remaining.substr(0,remaining.find_first_of(whitespace));
        remaining.remove_prefix(text.size());
        return text;
    }
    void endLine() { remaining.remove_prefix(std::min(remaining.size(),remaining.find_first_of("\r\n"))); }
    bool point(Point& p) {
        for (auto& x:p) if (!number(token(),x)) return false;
        return true;
    }
};

struct Mesh {
    Buffer positions;
    float scale;
    bool flip,zUp;
    std::size_t bytes=0,skipped=0;
    Point low{},high{};
    std::string_view append(Face triangle) {
        if (flip) std::swap(triangle[0],triangle[1]);
        for (auto& p:triangle) {
            if (zUp) p={p[0],p[2],-p[1]};
            for (float& x:p) {
                x*=scale;
                if (!std::isfinite(x)) return "A vertex is non-finite at the selected scale.";
            }
        }
        auto component=[&](int i,int j) {
            return (static_cast<double>(triangle[1][i])-triangle[0][i])*
                   (static_cast<double>(triangle[2][j])-triangle[0][j]);
        };
        if (component(0,1)==component(1,0) && component(1,2)==component(2,1) && component(2,0)==component(0,2)) {
            ++skipped;
            return {};
        }
        if (positions.size()-bytes<sizeof triangle) return "Mesh exceeds the declared model output budget.";
        if (!bytes) low=high=triangle[0];
        for (const auto& p:triangle) for (int i=0;i<3;++i) {
            low[i]=std::min(low[i],p[i]);
            high[i]=std::max(high[i],p[i]);
        }
        std::memcpy(positions.data()+bytes,triangle.data(),sizeof triangle);
        bytes+=sizeof triangle;
        return {};
    }
    std::string_view read(Bytes input) {
        if (input.size()>=84) {
            std::uint32_t faces{};
            std::memcpy(&faces,input.data()+80,4);
            // Binary producers may start the free-form header with "solid".
            if (84ULL+50ULL*faces==input.size()) {
                for (std::size_t i=0;i<faces;++i) {
                    Face triangle{};
                    std::memcpy(&triangle,input.data()+96+50*i,sizeof triangle);
                    if (auto issue=append(triangle);!issue.empty()) return issue;
                }
                return {};
            }
        }
        Text text{{reinterpret_cast<const char*>(input.data()),input.size()}};
        auto kind=text.token();
        if (kind!="solid") return "Expected an ASCII STL solid or an exact binary STL triangle table.";
        do {
            text.endLine();
            while ((kind=text.token())=="facet") {
                Point normal{};
                Face triangle{};
                if (text.token()!="normal" || !text.point(normal) || text.token()!="outer" || text.token()!="loop")
                    return "Malformed ASCII STL facet.";
                for (auto& p:triangle)
                    if (text.token()!="vertex" || !text.point(p)) return "Invalid ASCII STL vertex.";
                if (text.token()!="endloop" || text.token()!="endfacet") return "Incomplete ASCII STL triangle.";
                if (auto issue=append(triangle);!issue.empty()) return issue;
            }
            if (kind!="endsolid") return "Missing ASCII STL endsolid.";
            text.endLine();
            kind=text.token();
        } while (kind=="solid");
        return kind.empty() ? "" : "Unexpected data after ASCII STL.";
    }
};

DWORD convert(Bytes bytes,Buffer output,job::Result& result) {
    Request request;
    constexpr std::size_t prefix=headerSize+maxDiagnostic;
    constexpr std::size_t reserved=1024;
    if (!decode(bytes,request) || request.extension!=".stl" || output.size()<prefix+reserved) return 1;
    auto fail=[&](std::string_view issue) {return reply(output,result,Outcome::failure,issue);};
    float scale{};
    const auto flip=request.get("flip"),up=request.get("up");
    if (!number(request.get("scale"),scale) || scale<=0 || (flip!="true" && flip!="false") || (up!="Y" && up!="Z"))
        return fail("Expected a positive scale, winding flag and Y or Z up axis.");
    auto glb=output.subspan(prefix);
    Mesh mesh{glb.subspan(reserved),scale,flip=="true",up=="Z"};
    if (auto issue=mesh.read(request.source);!issue.empty()) return fail(issue);
    if (!mesh.bytes) return fail("No non-degenerate triangles were found.");
    // Non-indexed faces preserve sharp edges. Cosmic generates geometric
    // normals from the winding, including when a file's normals are stale.
    auto vector=[](Point p) {return std::format("[{},{},{}]",p[0],p[1],p[2]);};
    auto json=std::format(
        R"({{"asset":{{"version":"2.0"}},"scene":0,"scenes":[{{"nodes":[0]}}],"nodes":[{{"mesh":0,"name":"Surface"}}],)"
        R"("buffers":[{{"byteLength":{0}}}],"bufferViews":[{{"buffer":0,"byteLength":{0}}}],)"
        R"("accessors":[{{"bufferView":0,"componentType":5126,"count":{1},"type":"VEC3","min":{2},"max":{3}}}],)"
        R"("materials":[{{"name":"Surface","pbrMetallicRoughness":{{"metallicFactor":0,"roughnessFactor":0.8}}}}],)"
        R"("meshes":[{{"name":"Surface","primitives":[{{"attributes":{{"POSITION":0}},"material":0}}]}}]}})",
        mesh.bytes,mesh.bytes/sizeof(Point),vector(mesh.low),vector(mesh.high));
    while (json.size()%4) json+=' ';
    if (json.size()+28>reserved) return fail("Model metadata exceeded its reserved space.");
    auto total=static_cast<std::uint32_t>(json.size()+28+mesh.bytes);
    const std::uint32_t header[]{0x46546c67,2,total,static_cast<std::uint32_t>(json.size()),0x4e4f534a};
    const std::uint32_t chunk[]{static_cast<std::uint32_t>(mesh.bytes),0x004e4942};
    std::memcpy(glb.data(),header,sizeof header);
    std::memcpy(glb.data()+sizeof header,json.data(),json.size());
    std::memcpy(glb.data()+sizeof header+json.size(),chunk,sizeof chunk);
    std::memmove(glb.data()+json.size()+28,mesh.positions.data(),mesh.bytes);
    auto note=std::format("{} STL triangles at {} m per unit, {} up.",mesh.bytes/sizeof(Face),scale,up);
    if (mesh.skipped) note+=std::format(" Skipped {} degenerate triangles.",mesh.skipped);
    return reply(output,result,mesh.skipped ? Outcome::warning : Outcome::success,note,glb.first(total));
}
}

int wmain(int argc,wchar_t** argv) { return job::invoke(argc,argv,convert); }

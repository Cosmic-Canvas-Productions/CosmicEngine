#include "SourceDocument.hpp"
#include "InterchangeBitmap.hpp"
#include "FbxAnimation.hpp"
#include "FbxSkin.hpp"
#include "FbxLayers.hpp"
#include "WavefrontNormals.hpp"
#include <Animation/Rig.hpp>
#include <Animation/WeightCurves.hpp>
#include <Content/Detail.h>
#include <Content/Images.h>
#include <Content/RegularEntry.hpp>
#include <Core/Diagnostics.hpp>
#include <Core/Paths.hpp>
#include <Scene/LightJson.h>
#include <ufbx.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <Platform/PublishFile.hpp>
#include <iostream>
#include <numbers>
#include <optional>
#include <set>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace cosmic::authoring {
namespace {
namespace fs=std::filesystem;
using namespace content::detail;
using Val=yyjson_mut_val;

// Bump when existing FBX/OBJ conversions need review. Studio embeds the
// same revision. Keep it out of Originals.json, which identifies inputs.
constexpr unsigned interchangeVersion =
#include "InterchangeVersion.inc"
;

std::string str(ufbx_string value) {return value.length ? std::string(value.data,value.length) : std::string{};}
std::string errorMessage(const ufbx_error& error) {
    char message[2048]{};
    ufbx_format_error(message,sizeof(message),&error);
    return message;
}
float real(double value) {
    require(std::isfinite(value) && std::abs(value)<=std::numeric_limits<float>::max(),"Nonfinite FBX value");
    return float(value);
}
glm::vec3 vector(ufbx_vec3 v) {return {real(v.x),real(v.y),real(v.z)};}
auto xyz(ufbx_vec3 value) {return std::array{real(value.x),real(value.y),real(value.z)};}
auto xyzw(ufbx_quat q) {return std::array{real(q.x),real(q.y),real(q.z),real(q.w)};}
std::array<float,16> matrix(ufbx_matrix m) {
    return {real(m.m00),real(m.m10),real(m.m20),0,real(m.m01),real(m.m11),real(m.m21),0,
            real(m.m02),real(m.m12),real(m.m22),0,real(m.m03),real(m.m13),real(m.m23),1};
}

// The reader's built-in OBJ loader accepts one MTL payload. Supply all
// declared libraries in order through Files so multiple libraries, Unicode
// names and subdirectories receive the same path and size checks as glTF.
std::string_view trim(std::string_view s) {
    constexpr auto blanks=" \t\r\n";
    const auto at=s.find_first_not_of(blanks);
    return at==s.npos ? std::string_view{} : s.substr(at,s.find_last_not_of(blanks)-at+1);
}
// File identity in the archived manifest must match the project host.
// Preserve the spelling first seen in the artist's material library.
struct LocalOrder {
    bool operator()(const fs::path& a,const fs::path& b) const noexcept {
#ifdef _WIN32
        return CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_LESS_THAN;
#else
        return a<b;
#endif
    }
};
struct WavefrontPaths {
    struct Map {
        std::string path,directive;
        std::string_view material; // points into the stable set below
        bool sampled{};
    };
    std::set<std::string> materials;
    std::set<std::string_view> halo;
    std::set<std::string_view> antialias;
    std::set<std::string_view> outsideGamut;
    std::map<std::string,Map> maps;
    WavefrontNormals normals;
    std::string geometry;
    std::map<std::string,std::string_view,std::less<>> labels;
    std::string label(ufbx_string raw) const {
        auto name=str(raw);
        if (const auto it=labels.find(name);it!=labels.end()) return std::string(it->second);
        return name;
    }
};

std::string_view unwrapped(std::string_view s) {
    if (s.size()>=2 && ((s.front()=='"' && s.back()=='"') || (s.front()=='\'' && s.back()=='\'')))
        return s.substr(1,s.size()-2);
    return s;
}
// ufbx treats a whitespace-delimited '#' as a comment even inside
// quotes. Use the same reversible spelling in usemtl and newmtl without
// touching ordinary material names or the archived source bytes.
std::string materialToken(std::string_view label) {
    const bool padded=trim(label)!=label;
    std::string value;
    for (char c:label) {
        if (c=='%') value+="%25";
        else if (c=='#') value+="%23";
        else if (padded && c==' ') value+="%20";
        else if (padded && c=='\t') value+="%09";
        else value+=c;
    }
    return value;
}
std::string unquote(std::string_view s) {
    s=unwrapped(s);
    std::string value;
    value.reserve(s.size());
    for (size_t i=0;i<s.size();++i) {
        if (s[i]!='\\') value+=s[i];
        else if (i+1<s.size() && s[i+1]==' ') {value+=' '; ++i;}
        else value+='/';
    }
    return value;
}
std::string localName(const fs::path& base,std::string_view name) {
    auto from=pathFromUtf8(unquote(name));
    require(!from.has_root_path(),"Expected a relative material library or texture path");
    auto result=pathToUtf8((base/from).lexically_normal());
    std::ranges::replace(result,'\\','/');
    validatePath(result);
    return result;
}

void eachLine(std::string_view input,auto handle) {
    if (input.starts_with("\xef\xbb\xbf")) input.remove_prefix(3);
    auto nextLine=[&] {
        const auto end=input.find_first_of("\r\n");
        auto line=trim(input.substr(0,end));
        if (end==input.npos) input={};
        else {
            const bool pair=input.substr(end).starts_with("\r\n");
            input.remove_prefix(end+(pair ? 2 : 1));
        }
        return line;
    };
    while (!input.empty()) {
        const auto start=input;
        auto text=nextLine();
        // Wavefront library lists and texture options can continue
        // across physical lines. Leave interior path separators alone.
        std::string joined;
        while (text.ends_with('\\') && !input.empty() && text.find('#')==text.npos) {
            joined+=text.substr(0,text.size()-1);
            joined+=' ';
            text=nextLine();
        }
        if (!joined.empty()) {
            joined+=text;
            text=trim(joined);
        }
        // A comment can follow a quoted file. Hash signs and apostrophes
        // inside filenames (including "Floor #2.png") remain part of the name.
        if (text.empty() || text.front()=='#') continue;
        const auto full=text;
        char quote{};
        for (size_t i=1;i<text.size();++i) {
            if (quote) {
                if (text[i]==quote) quote=0;
            } else if (text[i-1]==' ' || text[i-1]=='\t') {
                if (text[i]=='#') {text=trim(text.substr(0,i));break;}
                if (text[i]=='"' || text[i]=='\'') quote=text[i];
            }
        }
        auto key=text.substr(0,text.find_first_of(" \t"));
        handle(key,trim(text.substr(key.size())),trim(full.substr(key.size())),start.substr(0,start.size()-input.size()));
    }
}

// Exporters vary the case of Wavefront directives. Normalize
// recognized spellings only, leaving material names and paths intact.
std::string_view wavefrontKey(std::string_view key) {
    constexpr std::string_view names[]{"map_Kd","map_Ks","map_Ka","map_Ke","map_Ns","map_Ni","map_Tf",
        "map_Tr","map_d","map_Pr","map_Pm","map_Ps","map_Pc","map_Pcr","map_AO","map_aniso",
        "map_anisor","map_norm","map_disp","map_aat","bump","disp","decal","refl","norm","map_bump",
        "newmtl","Ka","Kd","Ks","Ke","Ns","Ni","Tf","Tr","d","illum","Pr","Pm","Ps","Pc","Pcr",
        "aniso","anisor","xyz","-s","-o","-t","-mm","-bm","-halo","-clamp","-imfchan","-blendu","-blendv",
        "-cc","-type","-texres","on","off"};
    const auto lower=[](char c){return c>='A' && c<='Z' ? char(c-'A'+'a') : c;};
    const auto equal=[&](std::string_view s) {
        return key.size()==s.size() && std::ranges::equal(key,s,{},lower,lower);
    };
    if (equal("map_normal")) return "map_norm";
    for (auto name:names) if (equal(name)) return name;
    return key;
}

std::string_view mapPath(std::string_view args,auto present) {
    const auto full=args;
    std::array<std::string_view,2> optional{};
    auto token=[](std::string_view& text) {
        auto word=text.substr(0,text.find_first_of(" \t"));
        text=trim(text.substr(word.size()));
        return word;
    };
    while (!args.empty() && args.front()=='-') {
        optional={};
        auto name=wavefrontKey(token(args));
        if (name=="-s" || name=="-o" || name=="-t") {
            for (int i=0;i<3 && !args.empty();++i) {
                auto tail=args;
                auto part=token(tail);
                if (part.starts_with('+')) part.remove_prefix(1);
                float number{};
                auto result=std::from_chars(part.data(),part.data()+part.size(),number);
                if (result.ec!=std::errc{} || result.ptr!=part.data()+part.size()) break;
                if (i) optional[i-1]=args;
                args=tail;
            }
        } else {
            if (name=="-mm") token(args);
            token(args);
        }
    }
    // The second and third components are optional. If greedy parsing
    // consumed part of a filename like "2 walls.png", prefer the longest
    // option list for which the rest names an actual local file.
    if (full.starts_with('-') && !present(args)) {
        for (auto it=optional.rbegin();it!=optional.rend();++it)
            if (present(*it)) return *it;
        if (present(full)) return full;
    }
    return args;
}

void mapOptions(std::string& library,std::string_view options) {
    // The pinned reader does not accept a leading plus on positive
    // transform components. Strip it only on numeric option arguments.
    while (!options.empty()) {
        auto word=options.substr(0,options.find_first_of(" \t"));
        options=trim(options.substr(word.size()));
        if (word.size()>1 && word.front()=='+' && (word[1]=='.' || (word[1]>='0' && word[1]<='9')))
            word.remove_prefix(1);
        // A map option never contains a path here. Its selector or
        // toggle is case insensitive, unlike the filename that follows.
        const auto token=wavefrontKey(word);
        if (token.size()==1 && token[0]>='A' && token[0]<='Z')
            library+=char(token[0]-'A'+'a');
        else library+=token;
        library+=' ';
    }
}

// The OBJ reader treats a non-numeric color prefix as an all-zero
// vector. Interpret the alternate Wavefront tristimulus syntax before
// parsing, with D65 linear sRGB primaries as used by the renderer.
void wavefrontTristimulus(std::string& library,std::string_view args,WavefrontPaths& paths,
                          std::string_view material) {
    auto component=[&] {
        auto token=args.substr(0,args.find_first_of(" \t"));
        args=trim(args.substr(token.size()));
        if (token.starts_with('+')) token.remove_prefix(1);
        const auto* end=token.data()+token.size();
        double value{};
        const auto parsed=std::from_chars(token.data(),end,value);
        require(parsed.ec==std::errc{} && parsed.ptr==end && std::isfinite(value),"Invalid Wavefront XYZ value");
        return value;
    };
    const auto x=component();
    const auto y=args.empty() ? x : component();
    const auto z=args.empty() ? x : component();
    require(args.empty(),"Unexpected Wavefront XYZ component");
    // Inverse linear sRGB primary matrix, expressed as exact ratios.
    const std::array rgb{
         (12831./3959.)*x - (329./214.)*y - (1974./3959.)*z,
        (-851781./878810.)*x + (1648619./878810.)*y + (36519./878810.)*z,
         (705./12673.)*x - (2585./12673.)*y + (705./667.)*z};
    for (double c:rgb) {
        const auto value=real(c);
        if (value<0) paths.outsideGamut.insert(material);
        char buffer[64];
        const auto encoded=std::to_chars(buffer,buffer+sizeof(buffer),std::max(0.f,value));
        require(encoded.ec==std::errc{},"Cannot encode Wavefront XYZ color");
        library.append(buffer,encoded.ptr);
        library+=' ';
    }
}

// Canonicalize only directives that the OBJ reader handles. Leave names,
// path components and extension records in their original case.
std::string_view objectKey(std::string_view key) {
    constexpr std::string_view names[]{"v","vt","vn","f","l","p","s","g","o","mtllib","usemtl"};
    if (key.size()>6 || std::ranges::none_of(key,[](char c){return c>='A' && c<='Z';})) return key;
    const auto lower=[](char c){return c>='A' && c<='Z' ? char(c-'A'+'a') : c;};
    for (auto name:names) if (std::ranges::equal(key,name,{},lower)) return name;
    return key;
}

std::string wavefrontLibraries(Files& files,const fs::path& path,std::string_view obj,WavefrontPaths& paths) {
    std::string libraries;
    std::set<fs::path,LocalOrder> loaded;
    std::set<std::string> used;
    // A speculative parse may include an inline comment or an option.
    // The selected path is always checked again by localName and Files.
    auto present=[&](const fs::path& folder,std::string_view candidate) {
        if (candidate.empty() || candidate.size()>2048) return false;
        try {
            auto relative=pathFromUtf8(localName(folder,candidate));
            std::error_code error;
            return fs::is_regular_file(path.parent_path()/relative.make_preferred(),error);
        } catch (const std::invalid_argument&) {return false;}
    };
    auto library=[&](const std::string& filename) {
        if (!loaded.insert(pathFromUtf8(filename)).second) return;
        const auto blob=files.read(files.add(filename,64*MiB));
        const auto folder=pathFromUtf8(filename).parent_path();
        std::string_view material;
        eachLine(*blob,[&](std::string_view key,std::string_view args,std::string_view full,auto) {
            const auto original=key;
            key=wavefrontKey(key);
            if (key=="newmtl") {
                args=unwrapped(args);
                require(!args.empty() && args.size()<=2048,"Invalid OBJ material name");
                const auto [it,inserted]=paths.materials.emplace(args);
                if (!inserted) throw std::invalid_argument("Ambiguous OBJ material definition "+std::string(args));
                material=*it;
            }
            // Wavefront map_aat is a material-wide oversampling hint.
            // Neither the value nor a nearby file named "on" or "off"
            // is an image dependency. Keep the directive in the source.
            if (key=="map_aat") {
                paths.antialias.insert(material);
                return;
            }
            // ufbx expects a numeric dissolve value. Preserve the angular
            // model separately and pass the authored number to the reader.
            if (key=="d") {
                if (wavefrontKey(args.substr(0,args.find_first_of(" \t")))=="-halo") {
                    paths.halo.insert(material);
                    args=trim(args.substr(5));
                } else paths.halo.erase(material);
            }
            // Distinguish an authored zero from an invalid token.
            if (key=="Ni" || key=="d") {
                if (args.starts_with('+')) args.remove_prefix(1);
                double value{};
                const auto* end=args.data()+args.size();
                const auto parsed=std::from_chars(args.data(),end,value);
                require(parsed.ec==std::errc{} && parsed.ptr==end && value>=0 &&
                        value<=(key=="d" ? 1. : std::numeric_limits<float>::max()),
                        key=="d" ? "Invalid OBJ dissolve" : "Invalid OBJ index of refraction");
            }
            const bool image=key.starts_with("map_") || key=="bump" || key=="disp" ||
                             key=="decal" || key=="refl" || key=="norm";
            libraries+=key;
            libraries+=' ';
            if (image) {
                auto nearby=[&](std::string_view candidate) {
                    return present(folder,candidate) || (!folder.empty() && present({},candidate));
                };
                auto name=mapPath(args,nearby);
                // Some exporters leave a literal " #" in a filename
                // unquoted. A working path before the comment still wins.
                if (args!=full && !nearby(name)) {
                    const auto literal=mapPath(full,nearby);
                    if (nearby(literal)) {args=full;name=literal;}
                }
                require(!name.empty(),"A Wavefront texture map is missing its filename");
                auto relative=localName(folder,name);
                // Some exporters anchor texture paths to the mesh instead
                // of the MTL. Prefer the MTL-relative file when both exist.
                if (!folder.empty() && !fs::exists(path.parent_path()/pathFromUtf8(relative).make_preferred()) &&
                    present({},name)) relative=localName({},name);
                mapOptions(libraries,trim(args.substr(0,args.size()-name.size())));
                // ufbx parses MTL options until the final token. Pass it
                // a single-token reference so a path with spaces or leading
                // digits cannot become part of the preceding option value.
                const auto ref="image"+std::to_string(paths.maps.size());
                require(paths.maps.size()<maxEdges,"Too many Wavefront texture references");
                paths.maps.emplace(ref,WavefrontPaths::Map{std::move(relative),std::string(original),material});
                libraries+=ref;
            } else if (key=="newmtl") {
                const auto token=materialToken(material);
                if (token!=material) paths.labels.emplace(token,material);
                libraries+=token;
            } else if ((key=="Kd" || key=="Ka" || key=="Ks" || key=="Ke" || key=="Tf") &&
                       wavefrontKey(args.substr(0,args.find_first_of(" \t")))=="xyz") {
                wavefrontTristimulus(libraries,trim(args.substr(3)),paths,material);
            } else libraries+=args;
            libraries+='\n';
            require(libraries.size()<=64*MiB,"Combined OBJ material libraries exceed 64 MiB");
        });
    };
    auto tail=obj;
    eachLine(obj,[&](std::string_view original,std::string_view args,std::string_view full,std::string_view record) {
        const auto key=objectKey(original);
        if (key=="s") paths.normals.select(wavefrontKey(args.substr(0,args.find_first_of(" \t"))));
        if (key=="f") paths.normals.polygon(args);
        std::string token;
        if (key=="usemtl" && !args.empty() && args!="off" && args!="(null)") {
            const auto label=unwrapped(args);
            require(!label.empty() && label.size()<=2048,"Invalid OBJ material name");
            used.emplace(label);
            require(used.size()<=maxMaterials,"Too many distinct OBJ materials");
            token=materialToken(label);
        } else if (key=="mtllib" && args.empty() && full.starts_with('#')) token=materialToken(full);
        // The OBJ reader requires both coordinates. Wavefront defaults an
        // omitted second component to zero. Leave vt u v [w] unchanged.
        const bool single=key=="vt" && !args.empty() && args.find_first_of(" \t")==args.npos;
        if (key!=original || single || (!token.empty() && (token!=args || record.find('\n')<record.size()-1))) {
            const auto before=size_t(record.data()-tail.data());
            paths.geometry+=tail.substr(0,before);
            paths.geometry+=key;
            paths.geometry+=' ';
            paths.geometry+=token.empty() ? args : std::string_view(token);
            if (single) paths.geometry+=" 0";
            paths.geometry+='\n';
            tail.remove_prefix(before+record.size());
        }
        if (key!="mtllib") return;
        if (args!=full && !present({},args) && present({},full)) return library(localName({},full));
        require(!args.empty() && args.size()<=65536,"Invalid OBJ material library declaration");
        // Preserve unquoted filenames containing spaces. Otherwise allow
        // a list of libraries, including individually quoted filenames.
        if (args.size()<=2048 && args.find('"')==args.npos && args.front()!='\'') {
            auto direct=localName({},args);
            if (fs::exists(path.parent_path()/pathFromUtf8(direct).make_preferred())) return library(direct);
        }
        while (!args.empty()) {
            size_t end;
            if (args.front()=='"' || args.front()=='\'') {
                end=args.find(args.front(),1);
                require(end!=args.npos,"Unclosed quote in OBJ material library name");
                ++end;
            } else {
                for (end=0;end<args.size();++end) {
                    if (args[end]=='\\' && end+1<args.size() && args[end+1]==' ') {++end;continue;}
                    if (args[end]==' ' || args[end]=='\t') break;
                }
            }
            library(localName({},args.substr(0,end)));
            args=trim(args.substr(end));
        }
    });
    if (!paths.geometry.empty()) paths.geometry+=tail;
    // The pinned reader only ends records at LF. Keep CRLF intact and
    // normalize bare carriage returns in the private parse buffer.
    const auto lines=paths.geometry.empty() ? obj : std::string_view(paths.geometry);
    for (auto i=lines.find('\r');i!=lines.npos;i=lines.find('\r',i+1)) {
        if (i+1<lines.size() && lines[i+1]=='\n') continue;
        if (paths.geometry.empty()) paths.geometry=obj;
        paths.geometry[i]='\n';
    }
    if (loaded.empty() && !used.empty()) {
        auto sibling=path.filename().replace_extension(".mtl");
        if (fs::exists(path.parent_path()/sibling)) library(pathToUtf8(sibling));
    }
    for (const auto& name:used)
        if (!paths.materials.contains(name))
            throw std::invalid_argument("OBJ refers to missing material '"+name+"'. Check its mtllib file.");
    return libraries;
}

// Preserve the exact input set for later reimport. This is emitted into
// the same unpublished folder as the interchange document.
void originals(const fs::path& folder,Files& files,const Builder& state) {
    using scene::json::allocated;
    std::unique_ptr<yyjson_mut_doc,decltype(&yyjson_mut_doc_free)> doc(
        allocated(yyjson_mut_doc_new(nullptr)),yyjson_mut_doc_free);
    auto* raw=doc.get();
    auto* root=allocated(yyjson_mut_obj(raw));
    yyjson_mut_doc_set_root(raw,root);
    allocated(yyjson_mut_obj_add_str(raw,root,"source",state.sources.at(0).path.c_str()));
    auto* array=allocated(yyjson_mut_obj_add_arr(raw,root,"files"));
    std::map<fs::path,uint32_t,LocalOrder> recorded;
    for (uint32_t i=0;i<state.sources.size();++i) {
        const auto& file=state.sources[i];
        const auto [it,unique]=recorded.emplace(pathFromUtf8(file.path),i);
        if (!unique) {
            require(state.sources[it->second].digest==file.digest,"Conflicting source files differ only by case");
            continue;
        }
        auto* entry=allocated(yyjson_mut_arr_add_obj(raw,array));
        allocated(yyjson_mut_obj_add_str(raw,entry,"path",file.path.c_str()));
        const auto digest=dependencyDigest(bytes(*files.read(i)));
#ifdef _WIN32
        require(digest.size()==64,"Cannot record the original model fingerprint");
#endif
        if (!digest.empty()) allocated(yyjson_mut_obj_add_strcpy(raw,entry,"sha256",digest.c_str()));
        else allocated(yyjson_mut_obj_add_strcpy(raw,entry,"blake3",file.digest.hex().c_str()));
    }
    files.verify(state.sources);
    platform::writeNew(folder/"Originals.json",scene::json::encode(raw,state.sources.size(),48u<<20));
}

// OBJ point clouds are commonly emitted as just v records. If the file
// declares no elements, give each sample a point reference in-place so
// ufbx still resolves its groups, material, colors and parallel UV/normal
// streams. A model with explicit elements keeps its exact index set.
std::string wavefrontPoints(std::string_view input) {
    size_t positions{},uvs{},normals{};
    bool elements{};
    eachLine(input,[&](std::string_view key,auto,auto,auto) {
        if (key=="v") ++positions;
        else if (key=="vt") ++uvs;
        else if (key=="vn") ++normals;
        else if (key=="f" || key=="l" || key=="p" || key=="curv" || key=="surf" || key=="curv2") elements=true;
    });
    if (elements || !positions) return {};
    std::string points;
    size_t index{};
    // Preserve the complete record, including comment-encoded color
    // streams. Insert a reference only after all continuation lines.
    if (input.starts_with("\xef\xbb\xbf")) input.remove_prefix(3);
    while (!input.empty()) {
        const auto first=trim(input.substr(0,input.find_first_of("\r\n")));
        const bool position=first.substr(0,first.find_first_of(" \t"))=="v";
        bool continued;
        do {
            const auto end=input.find_first_of("\r\n");
            const auto line=input.substr(0,end);
            const bool pair=end!=input.npos && input.substr(end).starts_with("\r\n");
            input.remove_prefix(end==input.npos ? input.size() : end+(pair ? 2 : 1));
            points.append(line);
            points+='\n';
            continued=line.ends_with('\\');
        } while (continued && !input.empty());
        if (!position) continue;
        const auto id=std::to_string(++index);
        points+="p "+id;
        if (uvs==positions) points+="/"+id;
        else if (normals==positions) points+='/';
        if (normals==positions) points+="/"+id;
        points+='\n';
    }
    return points;
}

// ufbx expands FBX layer indices into polygon-corner order. On a
// control-point cloud that order is empty, even when the FBX records
// indexed attributes. Keep the original lookup for those layers only.
struct PointLayers {
    struct Binding {
        ufbx_int32_list indices;
        bool shared;
    };
    size_t count;
    std::unordered_map<const void*,Binding> bindings;

    explicit PointLayers(const ufbx_mesh& mesh):count(mesh.num_vertices) {
        const auto* geometry=mesh.element.dom_node;
        if (!geometry) return;
        for (const auto* layer:geometry->children) {
            const auto* mapping=ufbx_dom_find(layer,"MappingInformationType");
            if (!mapping || !mapping->values.count) continue;
            const auto mode=str(mapping->values.data[0].value_str);
            const bool shared=mode=="AllSame";
            if (!shared && mode!="ByVertice" && mode!="ByVertex") continue;
            auto bind=[&](const auto& channel,const char* key) {
                if (!channel.exists) return;
                const auto* lookup=ufbx_dom_find(layer,key);
                const auto rows=lookup ? ufbx_dom_as_int32_list(lookup) : ufbx_int32_list{};
                if (!rows.count && !shared) return;
                if (rows.count) {
                    const auto used=shared ? size_t(1) : count;
                    require(rows.count>=used,"Incomplete FBX control-point attribute");
                    for (size_t i=0;i<used;++i)
                        require(rows.data[i]==-1 || uint32_t(rows.data[i])<channel.values.count,
                                "Invalid FBX control-point attribute index");
                }
                bindings.try_emplace(channel.values.data,Binding{rows,shared});
            };
            const auto name=str(layer->name);
            const auto slot=layer->values.count ? layer->values.data[0].value_int : 0;
            if (name=="LayerElementNormal") bind(mesh.vertex_normal,"NormalsIndex");
            if (name=="LayerElementColor")
                for (const auto& set:mesh.color_sets)
                    if (set.index==slot) bind(set.vertex_color,"ColorIndex");
            if (name=="LayerElementUV" || name=="LayerElementTangent" || name=="LayerElementBinormal")
                for (const auto& set:mesh.uv_sets) if (set.index==slot) {
                    if (name=="LayerElementUV") bind(set.vertex_uv,"UVIndex");
                    else if (name=="LayerElementTangent") bind(set.vertex_tangent,"TangentsIndex");
                    else bind(set.vertex_bitangent,"BinormalsIndex");
                }
        }
    }

    bool has(const auto& channel) const {
        return channel.values.count==count || bindings.contains(channel.values.data);
    }
    uint32_t row(const auto& channel,uint32_t point) const {
        const auto it=bindings.find(channel.values.data);
        if (it==bindings.end()) return channel.values.count==count ? point : UINT32_MAX;
        const auto& binding=it->second;
        if (!binding.indices.count) return 0;
        return uint32_t(binding.indices.data[binding.shared ? 0u : point]);
    }
    bool lit(const ufbx_mesh& mesh,uint32_t point) const {
        const auto& normals=mesh.vertex_normal;
        if (mesh.generated_normals || !normals.exists) return false;
        const auto index=row(normals,point);
        if (index>=normals.values.count) return false;
        const auto n=normals.values.data[index];
        return n.x!=0 || n.y!=0 || n.z!=0;
    }
};

// A mesh can be instanced, split into material sections and have several
// blend deformers. Keep one stable channel/target order through all three.
struct ShapeSet {
    const ufbx_mesh& mesh;
    std::vector<const ufbx_blend_channel*> channels;
    std::vector<uint32_t> instances;
    uint32_t width{};
    bool generateNormals{};

    explicit ShapeSet(const ufbx_mesh& input):mesh(input),generateNormals(input.generated_normals) {
        for (auto* blend:mesh.blend_deformers) for (auto* channel:blend->channels) {
            require(channel,"Missing FBX blend channel");
            // An empty blend channel is a controller without a shape, not
            // a missing target. Preserve full source metadata in the archive.
            if (!channel->keyframes.count) continue;
            require(channel->keyframes.count<=animation::Rig::maxWeights-width,"Excessive FBX blend targets");
            width+=uint32_t(channel->keyframes.count);
            channels.push_back(channel);
            double previous=-std::numeric_limits<double>::infinity();
            for (const auto& k:channel->keyframes) {
                require(k.shape && std::isfinite(k.target_weight) && k.target_weight>=previous,
                        "Invalid FBX in-between shape");
                previous=k.target_weight;
                const auto& shape=*k.shape;
                if (shape.normal_offsets.count) generateNormals=false;
                const auto n=shape.num_offsets;
                require(n<=UINT32_MAX && shape.offset_vertices.count==n && shape.position_offsets.count==n &&
                    (!shape.normal_offsets.count || shape.normal_offsets.count==n) &&
                    (!shape.offset_weights.count || shape.offset_weights.count==n),
                    "Inconsistent FBX blend offsets");
                for (size_t i=0;i<n;++i) {
                    const auto point=shape.offset_vertices.data[i];
                    require(point<input.num_vertices && (!i || point>=shape.offset_vertices.data[i-1]),
                            "Invalid FBX blend vertex");
                }
            }
        }
    }

    void defaults(SourceDocument& out,Val* entry) const {
        auto* names=out.array(out.object(entry,"extras"),"targetNames");
        std::vector<float> rest;
        rest.reserve(width);
        for (auto* channel:channels) for (const auto& key:channel->keyframes) {
            const auto name=channel->keyframes.count>1 && key.shape->name.length
                ? str(key.shape->name) : channel->name.length ? str(channel->name) : str(key.shape->name);
            scene::json::allocated(yyjson_mut_arr_add_strncpy(out.doc,names,name.data(),name.size()));
            rest.push_back(real(key.effective_weight));
        }
        out.floats(entry,"weights",rest);
    }

    // One control point can occur on either side of several UV seams and
    // material boundaries. Expand only its affected corners in each section.
    void targets(SourceDocument& out,Val* part,std::span<const uint32_t> corners,bool normals) const {
        using Pair=std::pair<uint32_t,uint32_t>;
        struct Delta {uint32_t row;glm::vec3 value;};
        std::vector<Pair> byPoint;
        byPoint.reserve(corners.size());
        for (uint32_t i=0;i<corners.size();++i)
            byPoint.emplace_back(mesh.num_indices ? mesh.vertex_indices.data[corners[i]] : corners[i],i);
        std::ranges::sort(byPoint);
        std::vector<Delta> affected;
        std::vector<uint32_t> rows;
        std::vector<glm::vec3> values;
        const auto count=uint32_t(corners.size());
        auto* targets=out.array(part,"targets");
        for (auto* channel:channels) for (const auto& key:channel->keyframes) {
            const auto& shape=*key.shape;
            auto* target=out.object(targets);
            const auto offsets=[&](const char* name,const ufbx_vec3_list& stream) {
                affected.clear();
                for (size_t i=0;i<shape.num_offsets;) {
                    // A point may have several additive offsets. Apply each
                    // vertex mask first, combine in source precision, then
                    // expand through seams to one sparse row per corner.
                    const auto point=shape.offset_vertices.data[i];
                    ufbx_vec3 sum{};
                    do {
                        const auto v=stream.data[i];
                        const auto weight=i<shape.offset_weights.count ? shape.offset_weights.data[i] : 1.;
                        sum.x+=v.x*weight;
                        sum.y+=v.y*weight;
                        sum.z+=v.z*weight;
                        ++i;
                    } while (i<shape.num_offsets && shape.offset_vertices.data[i]==point);
                    const auto delta=vector(sum);
                    if (delta==glm::vec3(0)) continue;
                    auto it=std::ranges::lower_bound(byPoint,Pair{point,0});
                    for (;it!=byPoint.end() && it->first==point;++it)
                        affected.push_back({it->second,delta});
                }
                std::ranges::sort(affected,{},&Delta::row);
                rows.clear();
                values.clear();
                for (const auto& delta:affected) {
                    rows.push_back(delta.row);
                    values.push_back(delta.value);
                }
                out.number(target,name,out.displacement(count,rows,values));
            };
            offsets("POSITION",shape.position_offsets);
            // Normal offsets are sparse, too. When any target carries
            // explicit offsets, missing rows mean no normal displacement.
            // All-geometric meshes use the live polygon reconstruction below.
            if (normals && shape.normal_offsets.count) offsets("NORMAL",shape.normal_offsets);
        }
    }
    // FBX smoothing can connect vertices through UV seams and material
    // boundaries. Preserve the original polygon corners so runtime normals
    // follow the fully posed surface, including non-planar n-gons.
    uint32_t normalGroups(SourceDocument& out,std::span<const uint32_t> vertices) const {
        std::vector<uint32_t> owners(mesh.vertex_normal.values.count,UINT32_MAX);
        std::vector<std::array<uint32_t,2>> topology;
        topology.reserve(vertices.size());
        for (const auto& face:mesh.faces) {
            if (!face.num_indices) continue;
            for (uint32_t i=0;i<face.num_indices;++i) {
                const auto corner=face.index_begin+i;
                require(corner<vertices.size() && vertices[corner]<(1u<<31),"Missing FBX polygon corner");
                const auto vertex=vertices[corner];
                if (face.num_indices<3) {
                    const uint32_t end=i+1==face.num_indices ? 1u<<31 : 0u;
                    topology.push_back({vertex|end,UINT32_MAX});
                    continue;
                }
                const auto normal=mesh.vertex_normal.indices.data[corner];
                require(normal<owners.size(),"Invalid FBX normal group");
                if (owners[normal]==UINT32_MAX) owners[normal]=vertex;
                const uint32_t end=i+1==face.num_indices ? 1u<<31 : 0u;
                topology.push_back({vertex|end,owners[normal]});
            }
        }
        return out.bufferView(std::as_bytes(std::span(topology)));
    }
};

struct Conversion {
    Files& files;
    const ufbx_scene& source;
    SourceDocument& out;
    bool obj;
    bool approximate;
    WavefrontPaths& wavefront;
    std::set<std::string> warnings;
    using Image=std::span<const uint8_t>;
    // Each MTL map directive can become a separate texture object, even
    // when several channels use the same file. Key storage by the actual
    // dependency. Different files remain independently replaceable even
    // when their current bytes match. Embedded spans live with the scene.
    struct SourceImage {
        uint32_t file{};
        Image embedded;
        std::string name;
        std::optional<uint32_t> normalized;
        std::array<std::optional<uint32_t>,4> views{};
        std::optional<bool> transparent;
        std::optional<uint32_t> projection;
        ImageComponent single{};
        bool counted{};
    };
    std::map<fs::path,SourceImage,LocalOrder> links;
    std::map<std::pair<uintptr_t,size_t>,SourceImage> media;
    std::unordered_map<const ufbx_texture*,SourceImage*> resolved;
    std::map<std::vector<uint32_t>,uint32_t> meshes;
    std::map<uint32_t,ShapeSet> blends;
    std::map<std::pair<uint64_t,uint32_t>,uint32_t> skins;
    std::unordered_map<const ufbx_mesh*,FbxSkin> skinSets;
    std::vector<FbxSkin::Link> clusterModes;
    std::vector<uint8_t> preciseNodes;
    Val *skinList{},*cameras{},*lights{},*extensions{};
    std::vector<FbxLightSource> lightNodes;
    std::vector<FbxMaterialSource> materialNodes;
    std::unordered_map<const ufbx_light*,double> lightScales;
    uint64_t imageBytes{};

    void note(std::string warning) {
        if (warnings.insert(warning).second) {
            require(warnings.size()<=maxMessages,"Too many FBX warnings");
            std::cout<<"Warning: "<<warning<<'\n';
        }
    }
    void loss(std::string warning) {
        if (!approximate) throw std::invalid_argument(warning+" (requires explicit approximation)");
        note(std::move(warning));
    }
    void extension(const char* name,bool required=false) { out.extension(name,required); }
    struct Coordinates {
        std::string set;
        // Apply the authored texture transform before converting the V axis.
        // Preserve the full FBX affine matrix, including pivots and rotation.
        std::array<double,6> transform{1,0,0,0,1,0};
        bool operator==(const Coordinates&) const = default;
        glm::vec2 map(ufbx_vec2 uv) const {
            const auto& m=transform;
            return {real(uv.x*m[0]+uv.y*m[1]+m[2]),1.f-real(uv.x*m[3]+uv.y*m[4]+m[5])};
        }
    };
    struct Wrap {
        ufbx_wrap_mode wrap_u{},wrap_v{};
        bool operator==(const Wrap&) const = default;
    };
    std::map<const ufbx_texture*,fbx::LayerPlan> stacks;
    Wrap samplerOf(const ufbx_texture& t) const {
        if (const auto* clamp=ufbx_find_prop(&t.props,"clamp");clamp && clamp->value_int!=0)
            return {UFBX_WRAP_CLAMP,UFBX_WRAP_CLAMP};
        return {t.wrap_u,t.wrap_v};
    }
    static bool animatedPlacement(const ufbx_texture& t) {
        for (const auto* key:{"Translation","Rotation","Scaling","TextureRotationPivot","TextureScalingPivot","UVSwap"})
            if (const auto* p=ufbx_find_prop(&t.props,key);
                p && (p->flags&(UFBX_PROP_FLAG_ANIMATED|UFBX_PROP_FLAG_CONNECTED))) return true;
        return false;
    }
    ufbx_texture* resolve(ufbx_texture* t,uint32_t depth) {
        if (t->type==UFBX_TEXTURE_FILE) return t;
        require(depth<=256,"FBX texture graph exceeds its nesting limit");
        auto [it,added]=stacks.try_emplace(t);
        auto& plan=it->second;
        if (!added) {
            require(!plan.visiting,"Cyclic FBX texture graph");
            return plan.result;
        }
        // ufbx only supplies main_texture when the selected shader
        // output is equivalent. Other procedural nodes require evaluation.
        if (t->type==UFBX_TEXTURE_SHADER && t->shader && t->shader->main_texture &&
            t->shader->main_texture_output_index==0) {
            plan.result=resolve(t->shader->main_texture,depth+1);
            if (plan.result && (t->has_uv_transform || t->uv_set.length || animatedPlacement(*t))) {
                plan.inputs.push_back({plan.result,UFBX_BLEND_REPLACE,1});
                plan.result=t;
            }
        } else if (t->type==UFBX_TEXTURE_LAYERED) {
            const auto layers=std::span(t->layers.data,t->layers.count);
            size_t first{};
            for (size_t i=0;i<layers.size();++i) {
                const auto& input=layers[i];
                require(input.texture && input.alpha>=0 && input.alpha<=1,"Invalid FBX texture layer");
                if (input.blend_mode==UFBX_BLEND_REPLACE && input.alpha==1) first=i;
            }
            // Zero-weight layers and layers hidden under a complete
            // replacement have no visual effect. Their files are still
            // retained below when present.
            for (auto input:layers.subspan(first)) {
                if (!input.alpha) continue;
                input.texture=resolve(input.texture,depth+1);
                if (!input.texture) continue;
                plan.inputs.push_back(input);
            }
            if (!plan.inputs.empty()) {
                const auto& firstInput=plan.inputs.front();
                plan.result=plan.inputs.size()==1 && firstInput.alpha==1 &&
                            firstInput.blend_mode!=UFBX_BLEND_DISSOLVE && !t->has_uv_transform &&
                            !t->uv_set.length && !animatedPlacement(*t) ? firstInput.texture : t;
            }
        } else {
            loss("Procedural FBX texture "+str(t->name)+" needs a shader implementation");
            if (t->file_textures.count) plan.result=t->file_textures.data[0];
        }
        plan.visiting=false;
        return plan.result;
    }
    const ufbx_texture* texture(const ufbx_material_map& map) {
        if (!map.texture || !map.texture_enabled || map.feature_disabled) return nullptr;
        return resolve(map.texture,0);
    }
    SourceImage& external(const std::string& name) {
        const auto file=files.add(name,maxImage);
        auto [it,added]=links.try_emplace(pathFromUtf8(name));
        auto& record=it->second;
        if (added) {
            record.file=file;
            record.name=name;
        } else if (file!=record.file) {
            // Validate every alternative spelling as a real source path.
            // The archive compares these digests and rejects conflicting
            // files before publishing on a case-insensitive host.
            (void)files.read(file,Files::Need::Digest);
        }
        return record;
    }
    // A projection may be a bare FileName, a linked Video or a Texture.
    // Normalize all three through the same bounded file and image path.
    struct MediaReference {
        ufbx_string name{},relative_filename{},filename{},absolute_filename{};
        ufbx_blob content{};
        uint32_t typed_id{};
    };
    static MediaReference referenceFor(const auto& item) {
        return {item.name,item.relative_filename,item.filename,item.absolute_filename,item.content,item.typed_id};
    }
    SourceImage& identify(const MediaReference& t,const ufbx_video* video=nullptr) {
        ufbx_blob embedded=t.content;
        if (!embedded.size && video) embedded=video->content;
        if (embedded.size) {
            require(embedded.data && embedded.size<=maxImage,"Invalid embedded FBX image");
            auto& record=media[{reinterpret_cast<uintptr_t>(embedded.data),embedded.size}];
            record.embedded={static_cast<const uint8_t*>(embedded.data),embedded.size};
            record.name=str(t.relative_filename);
            if (record.name.empty()) record.name=str(t.filename);
            if (record.name.empty()) record.name=t.name.length ? str(t.name) : "embedded image "+std::to_string(t.typed_id);
            return record;
        }
        if (obj) {
            const auto mapped=wavefront.maps.find(str(t.relative_filename));
            require(mapped!=wavefront.maps.end(),"Unrecognized Wavefront texture reference");
            mapped->second.sampled=true;
            const auto& name=mapped->second.path;
            try { return external(name); }
            catch (const MissingSourceFile& e) {throw MissingSourceFile("OBJ texture "+name+": "+e.what());}
            catch (const std::invalid_argument& e) {throw std::invalid_argument("OBJ texture "+name+": "+e.what());}
        }

        // A Texture and its connected Video can each retain a file name.
        // Resolve all explicit local references through Files, with exactly
        // the same traversal, link and size checks as a single reference.
        SourceImage* selected{};
        std::string first,missing;
        auto local=[&](std::string name) {
            if (first.empty()) first=name;
            if (selected && name==selected->name) return;
            SourceImage* record{};
            try {record=&external(name);}
            catch (const MissingSourceFile& e) {
                if (missing.empty()) missing=e.what();
                return;
            }
            catch (const std::invalid_argument& e) {throw std::invalid_argument("FBX texture "+name+": "+e.what());}
            if (selected && selected!=record)
                throw std::invalid_argument("Conflicting local files for FBX texture "+str(t.name)+": "+
                                            selected->name+" and "+name);
            selected=record;
        };
        std::vector<std::string> relocated;
        auto reference=[&](ufbx_string value) {
            if (!value.length) return;
            auto name=str(value);
            std::ranges::replace(name,'\\','/');
            if (name.starts_with('/') || (name.size()>=3 && name[1]==':' && name[2]=='/')) {
                relocated.push_back(std::move(name));
                return;
            }
            name=pathToUtf8(pathFromUtf8(name).lexically_normal());
            std::ranges::replace(name,'\\','/');
            local(std::move(name));
        };
        auto mediaPaths=[&](const auto& owner) {
            reference(owner.relative_filename.length ? owner.relative_filename : owner.filename);
            reference(owner.absolute_filename);
        };
        mediaPaths(t);
        if (video) mediaPaths(*video);
        if (selected) {
            if (selected->name!=first) note("Resolved linked FBX texture "+first+" as "+selected->name);
            return *selected;
        }

        // An exporter may store only the artist's old absolute path. Never
        // follow it. Try exact path suffixes rooted at the selected model,
        // accepting a match only when the local dependency is unambiguous.
        for (const auto& original:relocated) {
            std::string_view hint(original);
            if (hint.size()>=2 && hint[1]==':') hint.remove_prefix(2);
            require(!hint.contains("/../") && !hint.ends_with("/.."),"Unsafe FBX media path");
            for (auto at=hint.size();at;) {
                const auto slash=hint.rfind('/',at-1);
                if (slash==hint.npos || hint.size()-slash-1>2048) break;
                if (slash+1<at) {
                    auto suffix=hint.substr(slash+1);
                    if (!suffix.contains("//") && !suffix.starts_with("./")) local(std::string(suffix));
                }
                at=slash;
            }
        }
        if (selected) {
            note("Resolved an absolute FBX texture name locally as "+selected->name);
            return *selected;
        }
        if (!missing.empty()) throw MissingSourceFile("FBX texture "+first+": "+missing);
        throw MissingSourceFile("FBX texture "+str(t.name)+" has no image file or embedded data");
    }
    SourceImage& imageFor(const ufbx_texture& t) {
        if (auto found=resolved.find(&t);found!=resolved.end()) return *found->second;
        auto& record=identify(referenceFor(t),t.video);
        resolved.emplace(&t,&record);
        return record;
    }
    Image data(const SourceImage& record,Blob& storage) {
        if (!record.embedded.empty()) return record.embedded;
        storage=files.read(record.file);
        return bytes(*storage);
    }
    static const char* nativeExtension(TextureFormat format) {
        switch (format) {
        case TextureFormat::Png: return ".png";
        case TextureFormat::Jpeg: return ".jpg";
        case TextureFormat::WebP: return ".webp";
        case TextureFormat::Ktx2: return ".ktx2";
        case TextureFormat::Dds: return ".dds";
        default: return nullptr;
        }
    }
    void retainWavefrontMaps() {
        // A material can refer to an image that has no equivalent shader
        // input yet. Retain the exact source dependency for reimport without
        // treating it as a different type of map. Ignore unused MTL presets.
        std::set<std::string,std::less<>> active;
        for (const auto& entry:surfaces) if (entry.first) active.insert(wavefront.label(entry.first->name));
        for (const auto& entry:wavefront.maps) {
            const auto& linked=entry.second;
            if (linked.sampled || !active.contains(linked.material)) continue;
            const auto label="OBJ "+linked.directive+" on "+std::string(linked.material)+" ("+linked.path+")";
            try {
                // Archive an inactive dependency as authored, including
                // formats the current renderer cannot decode.
                const auto& record=external(linked.path);
                (void)files.read(record.file,Files::Need::Digest);
            } catch (const MissingSourceFile& error) {
                note(label+" has an unavailable inactive image. "+error.what());
                continue;
            } catch (const std::exception& e) {throw std::invalid_argument(label+": "+e.what());}
            note(label+" was retained with the original model. The converted material does not sample this map.");
        }
    }
    void retainFbxMaps() {
        // Preserve linked files even when their layers are hidden or a
        // shader disables a socket. A missing dormant file is diagnostic,
        // never a reason to block a different, fully populated material.
        std::set<const ufbx_texture*> inspected;
        for (const auto& entry:surfaces) if (const auto* material=entry.first) {
            for (const auto& socket:material->textures) {
                for (auto* file:socket.texture->file_textures) {
                    if (resolved.contains(file) || !inspected.insert(file).second) continue;
                    const auto name="FBX "+str(socket.material_prop)+" on "+str(material->name);
                    try {
                        const auto& record=imageFor(*file);
                        note(name+" ("+record.name+") is retained but not sampled.");
                    } catch (const MissingSourceFile& error) {
                        note(name+" has an unavailable inactive image. "+error.what());
                    }
                }
            }
        }
    }
    void track(SourceImage& record,Image src) {
        if (record.counted) return;
        require((imageBytes+=src.size())<=maxInput,"Combined texture source budget exceeded");
        record.counted=true;
    }
    uint32_t copy(const ufbx_texture& t,bool* coverage) {
        return copyImage(imageFor(t),samplerOf(t),coverage);
    }
    uint32_t copyImage(SourceImage& record,Wrap sampler,bool* coverage) {
        if (!record.normalized || (coverage && !record.transparent.has_value())) {
            try {
                Blob storage;
                const auto src=data(record,storage);
                if (!record.normalized) {
                    track(record,src);
                    const auto format=textureFormat(src);
                    if (format==TextureFormat::Dds) record.single=imageLayout(src).single;
                    if (const auto* extension=nativeExtension(format)) record.normalized=out.image(src,extension);
                    else {
                        auto image=readBitmap(src);
                        record.transparent=image.transparent;
                        record.normalized=image.wide.empty() ? out.png(image.rgba(),image.width,image.height)
                                                             : out.png(image.wide,image.width,image.height);
                    }
                }
                if (coverage && !record.transparent.has_value()) record.transparent=hasTransparentPixels(src);
            } catch (const std::invalid_argument& error) {
                throw std::invalid_argument(std::string(obj ? "OBJ texture " : "FBX texture ")+record.name+": "+error.what());
            }
        }
        if (coverage) *coverage=*record.transparent;
        const bool u=sampler.wrap_u==UFBX_WRAP_CLAMP, v=sampler.wrap_v==UFBX_WRAP_CLAMP;
        auto& view=record.views[unsigned(u)+2*unsigned(v)];
        if (!view) view=out.bindTexture(*record.normalized,u,v);
        return *view;
    }
    // At binding time the active file inputs have been copied. A group
    // can use the same scalar selector when all its inputs agree. Mixed
    // layers keep the ordinary post-blend channel for the material slot.
    ImageComponent singleComponent(const ufbx_texture& texture) {
        if (texture.type==UFBX_TEXTURE_FILE) return imageFor(texture).single;
        const auto& inputs=stacks.at(&texture).inputs;
        ImageComponent result{};
        for (const auto& layer:inputs) {
            const auto part=singleComponent(*layer.texture);
            if (part==ImageComponent::Unspecified || (result!=ImageComponent::Unspecified && part!=result))
                return ImageComponent::Unspecified;
            result=part;
        }
        return result;
    }
    std::string channel(const ufbx_texture& texture,std::string initial) {
        const auto* name=ufbx_find_prop(&texture.props,"imfchan");
        if (!name) {
            switch (singleComponent(texture)) {
                case ImageComponent::Red: return "r";
                case ImageComponent::Alpha: return "a";
                default: return initial;
            }
        }
        auto value=str(name->value_str);
        if (value=="m") return "a"; // Wavefront matte channel
        require(value.size()==1 && std::string_view("rgbal").contains(value),"Unsupported MTL -imfchan channel");
        return value;
    }
    void scalarMap(Val* binding,const ufbx_texture& t,float scale=1,bool invert=false,
                   const char* component="r",bool complement=false) {
        require(std::isfinite(scale) && std::abs(scale)<=65504,"Scalar texture scale is out of range");
        out.text(binding,"channel",channel(t,component));
        if (scale!=1) out.scalar(binding,"scale",scale);
        if (invert) scene::json::allocated(yyjson_mut_obj_add_bool(out.doc,binding,"invert",true));
        if (complement) scene::json::allocated(yyjson_mut_obj_add_bool(out.doc,binding,"complement",true));
    }
    static ufbx_matrix textureMapping(const ufbx_texture& t) {
        const auto* props=&t.props;
        const auto inverse=[](ufbx_transform placement) {
            // Some 2D textures have Scaling=(U,V,0). Complete the normal
            // axis after computing the pivot offset so a singular 3D
            // inverse cannot erase both UVs. Leave U and V untouched.
            if (placement.scale.z==0) placement.scale.z=1;
            const auto forward=ufbx_transform_to_matrix(&placement);
            return ufbx_matrix_invert(&forward);
        };
        if (!ufbx_find_int(props,"UVSwap",0))
            return t.uv_transform.scale.z==0 ? inverse(t.uv_transform) : t.uv_to_texture;
        // UVSwap exchanges the output axes of texture_to_uv. In ufbx
        // 0.23.0 this path scales Y and Z to zero, so its inverse has
        // already lost both coordinates. Reconstruct the placement from
        // the source values before applying the permutation. Inverse(S M)
        // is inverse(M) S, so exchange inputs and keep the offset intact.
        const auto pivot=ufbx_find_vec3(props,"TextureRotationPivot",{});
        const auto scalePivot=ufbx_find_vec3(props,"TextureScalingPivot",{});
        ufbx_transform placement{};
        placement.scale=ufbx_find_vec3(props,"Scaling",{1,1,1});
        placement.rotation=ufbx_euler_to_quat(ufbx_find_vec3(props,"Rotation",{}),UFBX_ROTATION_ORDER_XYZ);
        placement.translation=ufbx_find_vec3(props,"Translation",{});
        ufbx_vec3 local{};
        for (size_t i=0;i<3;++i)
            local.v[i]=scalePivot.v[i]*(1-placement.scale.v[i])-pivot.v[i];
        const auto rotated=ufbx_quat_rotate_vec3(placement.rotation,local);
        for (size_t i=0;i<3;++i)
            placement.translation.v[i]+=rotated.v[i]+pivot.v[i];
        auto mapping=inverse(placement);
        std::swap(mapping.cols[0],mapping.cols[1]);
        return mapping;
    }
    Coordinates coordinates(const ufbx_texture& t) const {
        Coordinates value;
        if (!obj) {
            value.set=str(t.uv_set);
            const auto m=textureMapping(t);
            value.transform={m.m00,m.m01,m.m03,m.m10,m.m11,m.m13};
        } else {
            // ufbx exposes the MTL -s/-o options as numeric properties.
            // Their omitted dimensions default to one and zero respectively.
            auto values=[&](const char* key,size_t u,size_t v) {
                if (const auto* p=ufbx_find_prop(&t.props,key)) {
                    const auto flags=p->flags;
                    const bool pair=(flags&(UFBX_PROP_FLAG_VALUE_VEC2|UFBX_PROP_FLAG_VALUE_VEC3|
                                             UFBX_PROP_FLAG_VALUE_VEC4))!=0;
                    require(pair || (flags&UFBX_PROP_FLAG_VALUE_REAL),"Invalid Wavefront texture transform");
                    value.transform[u]=p->value_real_arr[0];
                    if (pair) value.transform[v]=p->value_real_arr[1];
                }
            };
            values("s",0,4);
            values("o",2,5);
        }
        return value;
    }
    // Keep an animated primary map out of the baked vertex transform.
    // The rest matrix can have non-orthogonal columns (rotated, unequal
    // repeats). Factor just that case as R * signedScale * streamRotation
    // so the ordinary KHR rest binding is exact. The stream rotation is
    // orthogonal even for zero rest scales, and can always be undone by
    // the animated basis. In the common case the original UVs are used.
    Coordinates animatedMapping(Val* binding,const char* key,std::vector<const ufbx_texture*> layers,
                                const Coordinates& domain,FbxMaterialSource& motion) {
        const auto& m=domain.transform;
        const auto xx=m[0]*m[0]+m[3]*m[3],yy=m[1]*m[1]+m[4]*m[4],xy=-m[0]*m[1]-m[3]*m[4];
        const double angle=xy==0 ? 0 : .5*std::atan2(2*xy,xx-yy);
        const glm::dmat3 inverse({m[0],m[3],0.},{m[1],m[4],0.},{0.,0.,1.});
        const animation::TextureFrame mapping(inverse,{m[2],m[5],0.},angle);
        const auto& row=mapping.basis;
        const auto sx=std::hypot(row[0],row[2]);
        const auto rotation=sx ? std::atan2(row[2],row[0]) : std::atan2(-row[1],row[3]);
        const auto sy=std::cos(rotation)*row[3]-std::sin(rotation)*row[1];
        extension("KHR_texture_transform",true);
        extension("COSMIC_texture_basis",true);
        auto* fields=out.object(binding,"extensions");
        auto* transform=out.object(fields,"KHR_texture_transform");
        out.floats(transform,"offset",std::array{real(mapping.offset[0]),real(mapping.offset[1])});
        out.floats(transform,"scale",std::array{real(sx),real(sy)});
        out.scalar(transform,"rotation",real(rotation));
        out.floats(out.object(fields,"COSMIC_texture_basis"),"basis",
                   std::array{real(row[0]),real(row[1]),real(row[2]),real(row[3])});
        motion.textures.push_back({std::move(layers),key,angle});
        const auto c=std::cos(angle),s=std::sin(angle);
        return {domain.set,{c,-s,s,s,c,1-c}};
    }
    // Textures can be shared across meshes whose UV layers have been
    // renamed independently. Prefer the actual local name. To resolve a
    // missing name, accept evidence only from the same material binding
    // and only if every witness agrees on the authored FBX layer index.
    // These are layer IDs, not the array positions after ufbx sorting.
    struct UVUsers {
        std::vector<const ufbx_mesh*> meshes;
        std::map<std::string,std::optional<uint32_t>,std::less<>> resolved;
    };
    std::unordered_map<const ufbx_material*,UVUsers> uvUsers;
    bool indexedUVs{};
    std::optional<uint32_t> sharedLayer(const ufbx_material* material,const std::string& name) {
        if (!material) return {};
        if (!indexedUVs) {
            for (const auto* mesh:source.meshes) {
                for (const auto* node:mesh->instances) {
                    const auto& bindings=node->materials.count ? node->materials : mesh->materials;
                    // An instance can carry a palette with unused slots.
                    // Mirror geometry() so only material assignments that
                    // actually draw on this mesh can witness a shared UV.
                    auto witness=[&](uint32_t slot) {
                        if (slot>=bindings.count || !bindings.data[slot]) return;
                        auto& uses=uvUsers[bindings.data[slot]].meshes;
                        if (uses.empty() || uses.back()!=mesh) uses.push_back(mesh);
                    };
                    if (!mesh->num_indices) {
                        if (mesh->num_vertices) witness(0);
                    } else for (const auto& part:mesh->material_parts) {
                        if (part.num_faces) witness(part.index);
                    }
                }
            }
            indexedUVs=true;
        }
        auto& users=uvUsers[material];
        auto [key,created]=users.resolved.try_emplace(name);
        if (!created) return key->second;
        std::optional<uint32_t> layer;
        for (const auto* other:users.meshes)
            for (const auto& channel:other->uv_sets) {
                if (!channel.name.length || std::string_view(channel.name.data,channel.name.length)!=name) continue;
                if (layer && *layer!=channel.index) return {};
                layer=channel.index;
            }
        key->second=layer;
        return layer;
    }

    struct Surface {
        uint32_t index{};
        std::vector<Coordinates> domains;
        std::string normalSet;
        const ufbx_material* material{};
    };
    std::map<const ufbx_material*,Surface> surfaces;

    static const ufbx_prop* localProperty(const ufbx_material& material,const char* key) {
        auto props=material.props;
        props.defaults=nullptr;
        return ufbx_find_prop(&props,key);
    }

    // VALUE_INT can also be present on vectors. VALUE_REAL requires
    // exactly one numeric component, including integer scalars.
    static const ufbx_prop* staticProperty(const ufbx_material& material,const char* key,
                                           ufbx_prop_flags kind=UFBX_PROP_FLAG_VALUE_REAL) {
        const auto* p=localProperty(material,key);
        if (!p || !(p->flags&kind) || (p->flags&(UFBX_PROP_FLAG_SYNTHETIC|UFBX_PROP_FLAG_CONNECTED|
            UFBX_PROP_FLAG_ANIMATED|UFBX_PROP_FLAG_NO_VALUE)) || ufbx_find_prop_texture(&material,key)) return nullptr;
        return p;
    }

    // Some Phong exporters store the specular weight as ShininessFactor.
    // Accept that ambiguous name only when independent, material-local
    // legacy RGB confirms the product. A template's unit SpecularFactor
    // is a default, while an explicit one always wins.
    static std::optional<double> legacySpecularWeight(const ufbx_material& material) {
        if (localProperty(material,"SpecularFactor") || ufbx_find_prop_texture(&material,"SpecularFactor")) return {};
        const auto* factor=staticProperty(material,"ShininessFactor");
        if (!factor || !(factor->value_real>=0 && factor->value_real<=1)) return {};
        const auto* color=staticProperty(material,"SpecularColor",UFBX_PROP_FLAG_VALUE_VEC3);
        const auto* combined=staticProperty(material,"Specular",UFBX_PROP_FLAG_VALUE_VEC3);
        if (!color || !combined) return {};
        // The three properties can have been rounded to float separately.
        // Relative error keeps even a small conflicting channel significant.
        constexpr double tolerance=4.*std::numeric_limits<float>::epsilon();
        for (size_t i=0;i<3;++i) {
            const double expected=color->value_vec3.v[i]*factor->value_real;
            const double actual=combined->value_vec3.v[i];
            if (!std::isfinite(expected) || !std::isfinite(actual) || expected<0 || actual<0 ||
                std::abs(expected-actual)>tolerance*std::max(expected,actual)) return {};
        }
        return factor->value_real;
    }

    Surface surface(const ufbx_material* material) {
        if (auto it=surfaces.find(material);it!=surfaces.end()) return it->second;
        const auto index=uint32_t(yyjson_mut_arr_size(out.materials));
        require(index<maxMaterials,"Too many FBX materials");
        auto* target=out.object(out.materials);
        const auto label=material && material->name.length ? wavefront.label(material->name) : "Material "+std::to_string(index+1);
        out.text(target,"name",label);
        if (obj && wavefront.antialias.contains(label))
            note(label+" retains map_aat in the material library. Texture antialiasing follows the renderer settings.");
        if (obj && wavefront.outsideGamut.contains(label))
            note(label+" contains XYZ outside the linear sRGB gamut. Negative RGB components were set to zero. "
                 "The original XYZ values remain in the archived library.");
        auto* pbr=out.object(target,"pbrMetallicRoughness");
        Surface result{index};
        result.material=material;
        if (!material) {
            out.scalar(pbr,"metallicFactor",0);
            return surfaces[material]=result;
        }
        auto motion=!obj && source.anim_stacks.count ? fbxMaterialSource(*material,index) : FbxMaterialSource{};
        const auto& m=material->pbr;
        const auto& legacy=material->fbx;
        Val* materialExtensions{};
        auto feature=[&](const char* key,bool required=false) {
            extension(key,required);
            if (!materialExtensions) materialExtensions=out.object(target,"extensions");
            return out.object(materialExtensions,key);
        };
        auto flag=[&](Val* where,const char* key) {
            scene::json::allocated(yyjson_mut_obj_add_bool(out.doc,where,key,true));
        };
        Val *separate{},*channels{},*adjustments{};
        auto maps=[&] {
            if (!separate) separate=feature("COSMIC_material_maps",true);
            return separate;
        };
        Val* expressions{};
        bool baseNormals=false;
        struct DomainUse {
            Val* binding;
            uint32_t slot;
            bool sample;
        };
        std::vector<DomainUse> domains;
        auto coordinateSlot=[&](const Coordinates& domain) {
            auto& available=result.domains;
            const auto slot=uint32_t(std::ranges::find(available,domain)-available.begin());
            if (slot==available.size()) {
                require(slot<maxVertexTextureCoordinates,"Too many distinct material map coordinates");
                available.push_back(domain);
            }
            return slot;
        };
        auto finishSurface=[&]() {
            // Multiple layer images may all use the same source set with
            // different offsets, pivots, shear or repeat scales. Preserve
            // the normal/tangent domains and share the original stream
            // between the extra samples if baking every distinct mapping
            // into a vertex stream would exhaust the material UV slots.
            if (result.domains.size()>maxTextureCoordinates) {
                auto original=std::move(result.domains);
                result.domains.clear();
                for (auto& use:domains) {
                    const auto& domain=original[use.slot];
                    if (!use.sample) {
                        use.slot=coordinateSlot(domain);
                        continue;
                    }
                    use.slot=coordinateSlot(Coordinates{domain.set});
                    const auto& m=domain.transform;
                    if (m!=Coordinates{}.transform) {
                        // F M F, with F(u,v) = (u,1-v). Both mesh UV
                        // storage and the destination image are V-flipped.
                        out.floats(use.binding,"affine",std::array{
                            real(m[0]),real(-m[1]),real(m[1]+m[2]),
                            real(-m[3]),real(m[4]),real(1-m[4]-m[5])});
                    }
                }
            }
            for (const auto& use:domains) if (use.slot) out.number(use.binding,"texCoord",use.slot);
            if (motion.animated()) materialNodes.push_back(std::move(motion));
            return surfaces[material]=result;
        };
        auto bind=[&](Val* parent,const char* key,const ufbx_texture& t,bool* coverage=nullptr) {
            const std::string_view input=key;
            const auto* name=input=="specularGlossinessTexture" ? "surfaceTexture" : key;
            auto* binding=parent ? out.object(parent,key) : nullptr;
            auto program=fbx::compileLayers<Coordinates>(t,stacks,
                [&](const auto& source){return coordinates(source);},
                [&](const auto& source){return motion.material && animatedPlacement(source);});
            Val* list{};
            // Diffuse in the specular workflow aliases the same base
            // socket. Emit its primary reference, and its program once.
            if (!binding || (program.size()>1 && input!="diffuseTexture")) {
                if (!expressions) expressions=out.object(maps(),"expressions");
                list=out.array(expressions,name);
            }
            std::array<bool,TextureExpressions::maxStack> alpha{};
            uint32_t live{};
            for (auto& step:program) {
                auto* item=list ? out.object(list) : nullptr;
                if (step.texture) {
                    const bool primary=binding && step.primary;
                    if (primary && item) flag(item,"primary");
                    auto* destination=primary ? binding : item;
                    if (!destination) continue;
                    if (primary && (input=="normalTexture" || (input=="clearcoatNormalTexture" && !baseNormals))) {
                        result.normalSet=step.domain.set;
                        baseNormals=input=="normalTexture";
                    }
                    const bool moving=!step.placements.empty();
                    auto domain=step.domain;
                    if (moving) {
                        // Expression addresses refer to the final postfix
                        // order, including any reversed blend operands.
                        const auto path=primary ? std::string(key) :
                            std::string("extensions/COSMIC_material_maps/expressions/")+name+"/"+
                            std::to_string(yyjson_mut_arr_size(list)-1);
                        domain=animatedMapping(destination,path.c_str(),std::move(step.placements),domain,motion);
                    }
                    domains.push_back({destination,coordinateSlot(domain),!primary && !moving});
                    require(live<alpha.size(),"Invalid FBX layer stack");
                    const auto texture=copy(*step.texture,coverage ? &alpha[live] : nullptr);
                    ++live;
                    out.number(destination,"index",texture);
                } else if (item) {
                    const bool isolated=(step.op&TextureStep::isolated)!=0;
                    require(live>=(isolated ? 1u : 2u),"Invalid FBX layer stack");
                    bool over=alpha[--live],under=isolated ? false : alpha[--live];
                    if (step.op&TextureStep::reverse) {
                        flag(item,"reverse");
                        std::swap(under,over);
                    }
                    if (isolated) flag(item,"isolated");
                    alpha[live++]=fbx::transparent(step.op,step.opacity,under,over);
                    out.number(item,"blend",step.op&31u);
                    if (step.opacity!=1) out.scalar(item,"opacity",step.opacity);
                }
            }
            require(live==1,"Invalid FBX texture operation count");
            if (coverage) *coverage=alpha[0];
            // Wavefront -mm adjusts the sampled value before multiplying
            // by the material's own factor. One source file can have
            // different gains in different inputs. Never rewrite its pixels.
            if (obj && binding && input!="diffuseTexture") if (const auto* mm=ufbx_find_prop(&t.props,"mm")) {
                require(mm->flags&UFBX_PROP_FLAG_VALUE_VEC2,"Expected a Wavefront texture base and gain");
                const auto bias=real(mm->value_vec2.x),gain=real(mm->value_vec2.y);
                if (bias!=0 || gain!=1) {
                    if (!adjustments) adjustments=out.object(maps(),"adjustments");
                    auto* values=out.object(adjustments,name);
                    out.scalar(values,"bias",bias);
                    out.scalar(values,"gain",gain);
                }
            }
            return binding;
        };
        auto map=[&](const ufbx_material_map& field) {return texture(field);};
        auto property=[&](const char* key) {return ufbx_find_prop(&material->props,key);};
        auto mtlMap=[&](const char* key) {return ufbx_find_prop_texture(material,key);};
        auto factor=[](const ufbx_material_map& f,float fallback) {
            return f.has_value ? real(f.value_real) : fallback;
        };
        auto color=[](const ufbx_material_map& f,float fallback) {
            return f.has_value ? vector(f.value_vec3) : glm::vec3(fallback);
        };
        auto layerChannel=[&](const char* key,const ufbx_texture& t,bool complement=false) {
            // Independent scalar inputs have no packed texture contract.
            // Sample the selected component directly in every shader.
            if (!channels) channels=out.object(maps(),"channels");
            auto* control=out.object(channels,key);
            out.text(control,"channel",channel(t,"r"));
            if (complement) flag(control,"complement");
        };
        auto layer=[&](Val* parent,const char* key,const ufbx_texture& t,bool complement=false) {
            bind(parent,key,t);
            layerChannel(key,t,complement);
        };
        const auto& features=material->features;
        const auto active=[](const ufbx_material_feature_info& f){return !f.is_explicit || f.enabled;};
        // Disabled vendor lobes can retain dormant keyframes. Do not
        // recreate a disabled lobe when publishing animation targets.
        if (!active(features.coat)) motion.coat=motion.coatFinish=nullptr;
        if (!active(features.sheen)) motion.sheen=motion.sheenColor=motion.sheenFinish=nullptr;
        if (!active(features.transmission)) motion.transmission=nullptr;
        if (!active(features.ior)) motion.ior=nullptr;
        if (features.double_sided.enabled) flag(target,"doubleSided");
        // A connected Blender Principled socket replaces its UI default.
        // Multiplying by the exported fallback would darken albedo and
        // erase metallic maps whenever that socket's static value is zero.
        const bool blender=material->shader_type==UFBX_SHADER_BLENDER_PHONG;
        const auto* albedo=map(m.base_color);
        const auto* mask=map(m.opacity);
        bool inverted=false,complement=false,blackTransmission=false;
        float opacity=factor(m.opacity,1);
        float maskScale=1;
        if (obj) {
            const auto* tr=property("Tr");
            if (tr && !property("d")) opacity=1-real(tr->value_real);
            if (!mask) {
                mask=mtlMap("Tr");
                complement=mask && tr && !property("d");
                if (complement) maskScale=real(tr->value_real);
                else inverted=mask!=nullptr;
            }
        } else {
            if (!m.opacity.has_value && legacy.transparency_factor.has_value)
                opacity=1-factor(legacy.transparency_factor,0);
            if (!mask) {
                mask=map(legacy.transparency_color);
                if (!mask) mask=map(legacy.transparency_factor);
                // Blender exports its alpha input as a transparency connection.
                inverted=mask && !blender;
            }
            // Legacy FBX can author coverage independently of the RGB
            // transparency weight. ufbx exposes the weight as transmission,
            // but does not map the scalar Opacity on Lambert and Phong.
            // Never let an inherited default override a map or curve.
            if (!mask && !motion.opacity && !motion.transmission && !m.opacity.has_value &&
                (material->shader_type==UFBX_SHADER_FBX_LAMBERT || material->shader_type==UFBX_SHADER_FBX_PHONG)) {
                if (const auto* coverage=staticProperty(*material,"Opacity")) {
                    opacity=real(coverage->value_real);
                    // A black transparency color transmits no light,
                    // even with a unit weight. Emitting a glass layer
                    // here would remove the material's diffuse response.
                    blackTransmission=!map(m.transmission_color) && !map(m.transmission_factor) &&
                        color(m.transmission_color,1)==glm::vec3(0);
                }
            }
        }
        // A linked Blender socket overrides its static UI fallback. An
        // authored FBX driver is a separate multiplier. Keep it on the
        // material so the mask and its placement remain independent.
        if (blender && mask && !motion.opacity) opacity=1;
        require(opacity>=0 && opacity<=1,"Material opacity must be between zero and one");
        // View-dependent dissolve multiplies the independent opacity
        // map. At grazing angles even a zero centre value becomes opaque.
        const bool halo=obj && wavefront.halo.contains(label) && opacity<1;
        if (halo) out.scalar(maps(),"halo",opacity);
        if (!complement) maskScale=halo || motion.opacity ? 1.f : opacity;
        const auto baseColor=blender && albedo && !motion.color ? glm::vec3(1) : color(m.base_color,1);
        const auto& baseWeight=blender && (motion.color || motion.intensity) ?
            legacy.diffuse_factor : m.base_factor;
        motion.base={baseColor.x,baseColor.y,baseColor.z};
        motion.baseWeight=baseWeight.has_value ? baseWeight.value_real : 1.;
        const auto base=baseColor*real(motion.baseWeight);
        require(glm::all(glm::greaterThanEqual(base,glm::vec3(0))) &&
                glm::all(glm::lessThanEqual(base,glm::vec3(65504))),"Invalid material base color");
        // FBX tints and their weights may exceed one even when the
        // rest color does not. Choose one binding across all takes.
        // Only the fallback for ordinary glTF readers is normalized.
        const auto peak=std::max({1.f,base.x,base.y,base.z});
        const auto extendedTint=[&](const char* tint,const char* weight,glm::vec3 color,double gain) {
            return (tint && gain>1) || (weight && std::max({color.x,color.y,color.z})>1) ||
                   fbxExtendedTint(source,material->element,tint,3) ||
                   fbxExtendedTint(source,material->element,weight,1);
        };
        if (peak>1 || extendedTint(motion.color,motion.intensity,baseColor,motion.baseWeight)) {
            out.floats(maps(),"linearColorFactor",std::array{base.x,base.y,base.z});
            motion.linearFallback=std::array{base.x/peak,base.y/peak,base.z/peak};
        }
        bool hasAlpha=false;
        if (albedo) bind(pbr,"baseColorTexture",*albedo,&hasAlpha);
        // A Principled Base Color connection reads only RGB. Its alpha
        // socket can be a constant, an animated value or a separate map.
        // Reuse albedo alpha only for a proven equivalent socket below.
        // Keep the socket semantics even when the current image is
        // opaque. Replacing just that image must not change opacity.
        bool independentOpacity=blender && albedo;
        const char* maskChannel="l";
        if (mask && albedo && (blender || hasAlpha) && (mask==albedo || (mask->type==UFBX_TEXTURE_FILE &&
            albedo->type==UFBX_TEXTURE_FILE && &imageFor(*mask)==&imageFor(*albedo)))) {
            // Blender can connect one image's color and alpha separately.
            // An entirely opaque alpha channel still means alpha, even if
            // the image happens to contain dark or saturated colors.
            // Only a second use of the very same matte sample is redundant.
            // Equal rest coordinates do not imply equal animated placements.
            if (blender) maskChannel="a";
            const bool sameSample=mask==albedo ||
                (!animatedPlacement(*mask) && !animatedPlacement(*albedo) &&
                 coordinates(*mask)==coordinates(*albedo) && samplerOf(*mask)==samplerOf(*albedo));
            if (sameSample && !complement && !inverted && !ufbx_find_prop(&mask->props,"mm") &&
                channel(*mask,maskChannel)=="a") {
                mask=nullptr;
                independentOpacity=false;
            }
        }
        if (independentOpacity) flag(maps(),"baseColorRGBOnly");
        const std::array rgba{base.x/peak,base.y/peak,base.z/peak,(mask && !motion.opacity) || halo ? 1.f : opacity};
        // A static opacity multiplier on a mask is already in its
        // texture binding. Color animation must not apply it twice.
        motion.alpha=rgba[3];
        out.floats(pbr,"baseColorFactor",rgba);
        if (opacity<1 || mask || (hasAlpha && !independentOpacity) || motion.opacity)
            out.text(target,"alphaMode","BLEND");
        auto opacityMap=[&] {
            if (mask) scalarMap(bind(maps(),"opacityTexture",*mask),*mask,maskScale,inverted,maskChannel,complement);
        };
        const auto* illumination=obj ? property("illum") : nullptr;
        if (features.unlit.enabled || (illumination && (illumination->flags&UFBX_PROP_FLAG_VALUE_REAL) &&
                                      illumination->value_real==0)) {
            feature("KHR_materials_unlit",true);
            motion.unlit=true;
            out.scalar(pbr,"metallicFactor",0);
            opacityMap();
            return finishSurface();
        }

        const auto* normal=obj ? mtlMap("norm") : map(m.normal_map);
        const auto* height=obj ? mtlMap("bump") : map(legacy.bump);
        if (obj && !height) height=mtlMap("Bump");
        if (normal && normal!=height) {
            auto* binding=bind(target,"normalTexture",*normal);
            if (const auto* scale=ufbx_find_prop(&normal->props,"bm"))
                out.scalar(binding,"scale",real(scale->value_real));
        }
        const auto* metal=map(m.metalness);
        const bool specShader=material->shader_type==UFBX_SHADER_3DS_MAX_PBR_SPEC_GLOSS;
        const bool glossMode=features.roughness_as_glossiness.enabled ||
                             (specShader && !features.roughness_as_glossiness.is_explicit);
        motion.gloss=glossMode;
        const auto& finish=features.roughness_as_glossiness.enabled ? m.glossiness : m.roughness;
        const auto* rough=obj ? mtlMap("Pr") : map(finish);
        const bool phong=!obj && material->shader_type==UFBX_SHADER_FBX_PHONG;
        // Blender can carry explicit FBX reflection curves alongside its
        // Principled roughness and metallic inputs. Keep those inputs in
        // their native workflow and add absolute reflectance separately.
        const bool blenderReflectance=blender && (motion.specular || motion.reflectivity);
        const bool legacyReflectance=phong || blenderReflectance;
        const auto* shiny=obj ? mtlMap("Ns") : phong ? map(legacy.specular_exponent) : nullptr;
        const auto* spec=obj ? mtlMap("Ks") : legacyReflectance ? map(legacy.specular_color) :
                         specShader ? map(m.specular_color) : nullptr;
        const auto* reflectivity=legacyReflectance ? map(legacy.specular_factor) : nullptr;
        if (rough && rough==shiny) rough=nullptr;
        // Wavefront exporters can include both an old Phong fallback and
        // a PBR roughness. The latter is authoritative for a PBR reader.
        const bool perceptual=rough || (obj && property("Pr"));
        if (shiny && perceptual) {
            note(label+" supplies both Wavefront roughness and shininess. Using authored roughness.");
            shiny=nullptr;
        }
        const auto* ns=obj ? property("Ns") : nullptr;
        const bool exponent=ns || (phong && legacy.specular_exponent.has_value);
        const float power=ns ? real(ns->value_real) : phong ? factor(legacy.specular_exponent,1000) : 1000;
        require(power>=0,"Negative material shininess");
        // Convert a Phong exponent to microfacet slope roughness, then to
        // perceptual roughness. For map_Ns the shader does this per texel.
        const float amount=blender && rough ? 1.f : factor(finish,1);
        const float roughness=!perceptual && (exponent || shiny)
            ? std::sqrt(std::sqrt(2.f/(power+2.f))) : glossMode ? 1-amount : amount;
        const float metallic=blender && metal ? 1.f : factor(m.metalness,metal ? 1.f : 0.f);
        require(metallic>=0 && metallic<=1 && roughness>=0 && roughness<=1,
                "Invalid material metalness or roughness");
        out.scalar(pbr,"metallicFactor",metallic);
        out.scalar(pbr,"roughnessFactor",roughness);

        const bool sheen=active(features.sheen) && (m.sheen_factor.has_value || m.sheen_color.has_value ||
                         m.sheen_roughness.has_value || m.sheen_color.texture || m.sheen_roughness.texture);
        const bool anisotropic=m.specular_anisotropy.has_value || m.specular_rotation.has_value ||
                               m.specular_anisotropy.texture || m.specular_rotation.texture;
        const bool absolute=spec || reflectivity || blenderReflectance || specShader || (obj && property("Ks")) ||
                            (phong && (legacy.specular_color.has_value || motion.specular || motion.reflectivity));
        // The legacy specular-glossiness factor is limited to [0,1] and
        // excludes sheen and anisotropy. KHR_materials_specular accepts
        // nonnegative RGB multipliers. Keep the absolute F0 marker so
        // Ni does not scale the authored tint a second time. A dark map
        // may bring a factor above one back into the physical range.
        bool specGloss=false;
        if (absolute) {
            const auto raw=blender && spec && !motion.specular ? glm::vec3(1) :
                           color(legacyReflectance ? legacy.specular_color : m.specular_color,1);
            motion.reflection={raw.x,raw.y,raw.z};
            motion.absolute=true;
            if (legacyReflectance && legacy.specular_factor.has_value &&
                !(blender && reflectivity && !motion.reflectivity))
                motion.reflectionWeight=legacy.specular_factor.value_real;
            if (phong && !spec && !reflectivity && !motion.specular && !motion.reflectivity &&
                motion.reflectionWeight==1.)
                if (const auto weight=legacySpecularWeight(*material)) motion.reflectionWeight=*weight;
            const auto tint=raw*real(motion.reflectionWeight);
            require(glm::all(glm::greaterThanEqual(tint,glm::vec3(0))) &&
                    glm::all(glm::lessThanEqual(tint,glm::vec3(65504))),"Invalid material specular color");
            specGloss=!blenderReflectance && !reflectivity && !sheen && !anisotropic &&
                      !extendedTint(motion.specular,motion.reflectivity,raw,motion.reflectionWeight) &&
                      glm::all(glm::lessThanEqual(tint,glm::vec3(1)));
            motion.specGloss=specGloss;
            if (specGloss) {
                auto* workflow=feature("KHR_materials_pbrSpecularGlossiness",true);
                out.floats(workflow,"diffuseFactor",rgba);
                out.floats(workflow,"specularFactor",std::array{tint.r,tint.g,tint.b});
                out.scalar(workflow,"glossinessFactor",1.f-roughness);
                if (albedo) bind(workflow,"diffuseTexture",*albedo);
                if (spec) bind(workflow,"specularGlossinessTexture",*spec);
            } else {
                flag(maps(),"absoluteSpecular");
                auto* workflow=feature("KHR_materials_specular",true);
                out.floats(workflow,"specularColorFactor",std::array{tint.r,tint.g,tint.b});
                if (spec) bind(workflow,"specularColorTexture",*spec);
                if (reflectivity) layer(workflow,"specularTexture",*reflectivity);
            }
        } else if (features.pbr.enabled && active(features.specular) &&
                   (m.specular_factor.has_value || m.specular_color.has_value ||
                    m.specular_factor.texture || m.specular_color.texture)) {
            auto* reflection=feature("KHR_materials_specular",true);
            const auto tint=color(m.specular_color,1);
            out.scalar(reflection,"specularFactor",factor(m.specular_factor,1));
            out.floats(reflection,"specularColorFactor",std::array{tint.r,tint.g,tint.b});
            if (const auto* weight=map(m.specular_factor)) layer(reflection,"specularTexture",*weight);
            if (const auto* painted=map(m.specular_color)) bind(reflection,"specularColorTexture",*painted);
        } else motion.specular=motion.reflectivity=nullptr;
        // Keep separate scalar inputs separate. Combining them in RGB/A
        // would force unrelated dimensions and samplers onto one grid.
        if (specGloss && obj && !metal && property("Pm")) out.scalar(maps(),"metallicFactor",metallic);
        // A Wavefront/Phong specular file supplies RGB, not glossiness
        // in alpha. Keep the separately authored exponent or roughness.
        if (specGloss && !rough && !shiny && (spec || (obj && property("Pr"))))
            out.scalar(maps(),"roughnessFactor",roughness);
        if (rough) scalarMap(bind(maps(),"roughnessTexture",*rough),*rough,amount,false,blender ? "l" : "r",glossMode);
        if (metal) scalarMap(bind(maps(),"metallicTexture",*metal),*metal,metallic,false,blender ? "l" : "r");
        opacityMap();
        if (height) {
            const auto* bm=ufbx_find_prop(&height->props,"bm");
            const float amplitude=bm ? real(bm->value_real) : factor(legacy.bump_factor,1);
            scalarMap(bind(maps(),"heightTexture",*height),*height,amplitude,false,"l");
        }
        if (shiny) scalarMap(bind(maps(),"shininessTexture",*shiny),*shiny,power);
        const auto* ambient=map(m.ambient_occlusion);
        if (!ambient && obj) ambient=mtlMap("AO");
        if (ambient) {
            bind(target,"occlusionTexture",*ambient);
            if ((obj && ufbx_find_prop(&ambient->props,"imfchan")) ||
                singleComponent(*ambient)==ImageComponent::Alpha)
                layerChannel("occlusionTexture",*ambient);
        }
        if (active(features.coat)) {
            const bool gloss=features.coat_roughness_as_glossiness.enabled;
            const auto& coatFinish=gloss ? m.coat_glossiness : m.coat_roughness;
            const auto* coatMap=map(m.coat_factor);
            const auto* coatRoughness=map(coatFinish);
            const auto* coatNormal=map(m.coat_normal);
            const float coatFactor=coatMap && blender ? 1.f : factor(m.coat_factor,coatMap ? 1.f : 0.f);
            if (coatFactor>0 || coatMap || coatNormal || coatRoughness || coatFinish.has_value ||
                motion.coat || motion.coatFinish) {
                auto* coat=feature("KHR_materials_clearcoat",true);
                out.scalar(coat,"clearcoatFactor",coatFactor);
                const auto value=coatRoughness && blender ? 1.f : factor(coatFinish,coatRoughness || gloss ? 1.f : 0.f);
                motion.coatGloss=gloss && !coatRoughness;
                out.scalar(coat,"clearcoatRoughnessFactor",gloss && !coatRoughness ? 1-value : value);
                if (coatMap) layer(coat,"clearcoatTexture",*coatMap);
                if (coatRoughness) layer(coat,"clearcoatRoughnessTexture",*coatRoughness,gloss);
                if (coatNormal) {
                    bind(coat,"clearcoatNormalTexture",*coatNormal);
                }
            }
        }
        // A Wavefront filter alone does not turn an ordinary material
        // into glass. Only illumination models 6 and 7 include refracted
        // light. Their diffuse/specular colors are independent of Tf.
        const auto model=illumination && (illumination->flags&UFBX_PROP_FLAG_VALUE_REAL) ?
            illumination->value_real : -1.;
        const bool refracting=model==6 || model==7;
        Val* refraction{};
        auto controls=[&]() {
            if (!refraction) refraction=out.object(maps(),"refraction");
            return refraction;
        };
        auto opticalTexture=[&](const ufbx_texture& source,bool filter) {
            bind(nullptr,filter ? "transmissionFilterTexture" : "iorTexture",source);
            if (!filter || (obj && ufbx_find_prop(&source.props,"imfchan")))
                out.text(controls(),filter ? "filterChannel" : "iorChannel",channel(source,"r"));
            if (obj) if (const auto* mm=ufbx_find_prop(&source.props,"mm")) {
                require(mm->flags&UFBX_PROP_FLAG_VALUE_VEC2,"Expected a Wavefront texture base and gain");
                out.scalar(controls(),filter ? "filterBias" : "iorBias",real(mm->value_vec2.x));
                out.scalar(controls(),filter ? "filterGain" : "iorGain",real(mm->value_vec2.y));
            }
        };
        if (refracting || (!obj && !blackTransmission && active(features.transmission))) {
            const auto* through=map(m.transmission_factor);
            const auto transmission=refracting || (through && blender) ? 1.f :
                factor(m.transmission_factor,through ? 1.f : 0.f);
            if (transmission>0 || through || motion.transmission) {
                auto* sheet=feature("KHR_materials_transmission",true);
                out.scalar(sheet,"transmissionFactor",transmission);
                if (through) layer(sheet,"transmissionTexture",*through);
                const auto* painted=obj ? mtlMap("Tf") : map(m.transmission_color);
                if (refracting || painted || m.transmission_color.has_value) {
                    const auto dye=painted && blender ? glm::vec3(1) : color(m.transmission_color,1);
                    require(glm::all(glm::greaterThanEqual(dye,glm::vec3(0))) &&
                            glm::all(glm::lessThanEqual(dye,glm::vec3(65504))),"Invalid transmission filter");
                    out.number(controls(),"mode",model==6 ? RefractionInputs::constantLoss :
                        model==7 ? RefractionInputs::fresnelLoss : RefractionInputs::tinted);
                    out.floats(controls(),"filter",std::array{dye.r,dye.g,dye.b});
                    if (painted) opticalTexture(*painted,true);
                }
            }
        }
        const auto* density=obj ? mtlMap("Ni") : active(features.ior) ? map(m.specular_ior) : nullptr;
        if (density) opticalTexture(*density,false);
        if (density && (!m.specular_ior.has_value || blender)) {
            // Socket values are replaced by directly connected Blender
            // inputs. A map with no multiplier supplies the index itself.
            out.scalar(feature("KHR_materials_ior",true),"ior",1.);
        } else if (active(features.ior) && m.specular_ior.has_value) {
            const auto ior=m.specular_ior.value_real;
            require(ior>=0 && ior<=std::numeric_limits<float>::max() && (!ior || float(ior)>0),
                    "Invalid material index of refraction");
            // Wavefront Ni and FBX IOR have no zero sentinel. In glTF zero
            // instead means an infinitely refractive, perfectly reflective
            // material, so never synthesize that mode from an unset value.
            if (ior>0) out.scalar(feature("KHR_materials_ior",true),"ior",ior);
            else {
                if (motion.ior) feature("KHR_materials_ior",true);
                note(label+" has zero index of refraction. Treating it as unspecified.");
            }
        }
        if (sheen) {
            const auto* dye=map(m.sheen_color);
            const auto* finishMap=map(m.sheen_roughness);
            const auto tint=color(m.sheen_color,1)*factor(m.sheen_factor,1);
            auto* cloth=feature("KHR_materials_sheen",true);
            out.floats(cloth,"sheenColorFactor",std::array{tint.r,tint.g,tint.b});
            out.scalar(cloth,"sheenRoughnessFactor",factor(m.sheen_roughness,finishMap ? 1.f : 0.f));
            // Wavefront exporters use Ps for both a scalar amount and
            // an RGB sheen tint. An explicit selector identifies the
            // former, whose data channels must stay linear.
            if (dye) {
                if (obj && ufbx_find_prop(&dye->props,"imfchan")) layer(cloth,"sheenColorTexture",*dye);
                else bind(cloth,"sheenColorTexture",*dye);
            }
            if (finishMap) layer(cloth,"sheenRoughnessTexture",*finishMap);
        }
        if (anisotropic) {
            const auto* strength=map(m.specular_anisotropy);
            const auto weight=factor(m.specular_anisotropy,strength ? 1.f : 0.f);
            const auto* angle=map(m.specular_rotation);
            const auto turns=factor(m.specular_rotation,angle ? 1.f : 0.f);
            motion.rotationMap=angle!=nullptr;
            if (angle) motion.rotation=nullptr;
            auto* brushed=feature("KHR_materials_anisotropy",true);
            out.scalar(brushed,"anisotropyStrength",std::abs(weight));
            const auto offset=(angle ? 0.0 : turns)+(weight<0 ? 0.25 : 0.0);
            out.scalar(brushed,"anisotropyRotation",real(offset*2*std::numbers::pi));
            if (strength) layer(brushed,"anisotropyTexture",*strength);
            if (angle) {
                bind(nullptr,"anisotropyRotationTexture",*angle);
                auto* control=out.object(maps(),"rotation");
                out.text(control,"channel",channel(*angle,"r"));
                if (turns!=1) out.scalar(control,"scale",turns);
                if (obj) if (const auto* mm=ufbx_find_prop(&angle->props,"mm")) {
                    require(mm->flags&UFBX_PROP_FLAG_VALUE_VEC2,"Expected a Wavefront texture base and gain");
                    out.scalar(control,"bias",real(mm->value_vec2.x));
                    out.scalar(control,"gain",real(mm->value_vec2.y));
                }
            }
        }
        if (m.thin_film_factor.has_value || m.thin_film_thickness.has_value ||
            m.thin_film_factor.texture || m.thin_film_thickness.texture) {
            const auto* depth=map(m.thin_film_thickness);
            const auto* weight=map(m.thin_film_factor);
            motion.filmDepthMap=depth!=nullptr;
            const bool open=material->shader_type==UFBX_SHADER_OPENPBR_MATERIAL;
            // OpenPBR specifies micrometres. Standard Surface and glTF use nm.
            const auto nm=open ? 1000.0 : 1.0;
            const auto thickness=real(nm*factor(m.thin_film_thickness,open ? .5f : 0.f));
            auto* film=feature("KHR_materials_iridescence",true);
            out.scalar(film,"iridescenceFactor",factor(m.thin_film_factor,1));
            out.scalar(film,"iridescenceIor",factor(m.thin_film_ior,open ? 1.4f : 1.5f));
            out.scalar(film,"iridescenceThicknessMinimum",depth ? 0.f : thickness);
            out.scalar(film,"iridescenceThicknessMaximum",thickness);
            if (weight) layer(film,"iridescenceTexture",*weight);
            if (depth) layer(film,"iridescenceThicknessTexture",*depth);
        } else motion.filmIor=nullptr;
        const auto* emissive=map(m.emission_color);
        const auto emissionColor=blender && emissive ? glm::vec3(1) : color(m.emission_color,emissive ? 1.f : 0.f);
        if (blender && emissive) motion.emission=nullptr;
        if (motion.emission || motion.power || motion.luminance) {
            // Keep the color even at a zero-power key. A later key can
            // turn it back on without supplying another color value.
            const auto emissionPeak=std::max({1.f,emissionColor.x,emissionColor.y,emissionColor.z});
            const float scale=motion.emission ?
                real(fbxColorScale(source,material->element,motion.emission,emissionPeak)) : emissionPeak;
            motion.emissionScale=scale;
            out.scalar(feature("KHR_materials_emissive_strength"),"emissiveStrength",scale*factor(m.emission_factor,1));
            out.floats(target,"emissiveFactor",std::array{emissionColor.x/scale,emissionColor.y/scale,emissionColor.z/scale});
        } else {
            const auto emission=glm::max(emissionColor*factor(m.emission_factor,1),0.f);
            const float strength=std::max({1.f,emission.x,emission.y,emission.z});
            if (strength>1) out.scalar(feature("KHR_materials_emissive_strength"),"emissiveStrength",strength);
            out.floats(target,"emissiveFactor",std::array{emission.x/strength,emission.y/strength,emission.z/strength});
        }
        if (emissive) bind(target,"emissiveTexture",*emissive);
        return finishSurface();
    }
    static constexpr size_t maxNodes=1'048'576;
    std::vector<uint32_t> scaleNodes;
    std::vector<Val*> scaleTargets;
    std::pair<Val*,uint32_t> appendChild(Val* target) {
        const auto index=yyjson_mut_arr_size(out.nodes);
        require(index<maxNodes,"Too many FBX child nodes");
        auto* children=yyjson_mut_obj_get(target,"children");
        if (!children) children=out.array(target,"children");
        out.index(children,index);
        return std::pair{out.object(out.nodes),uint32_t(index)};
    }
    uint32_t skin(const FbxSkin& skin,uint32_t meshNode,Val* placement) {
        const auto key=std::pair{skin.id,skin.rigid ? meshNode : UINT32_MAX};
        if (auto it=skins.find(key);it!=skins.end()) return it->second;
        require(skin.clusters.count && skin.clusters.count<=65536,"Invalid FBX joint count");
        if (!skinList) skinList=out.array(out.root,"skins");
        const auto id=uint32_t(skins.size());
        auto* entry=out.object(skinList);
        auto* joints=out.array(entry,"joints");
        // Several clusters may link to one bone with distinct inverse
        // binds. glTF requires each joint index to occur once per skin.
        // An identity child preserves the complete inherited transform
        // and keeps the original cluster and influence order intact.
        std::set<uint32_t> seenNodes;
        const auto appendJoint=[&](uint32_t index,Val* target) {
            if (!seenNodes.insert(index).second) index=appendChild(target).second;
            out.index(joints,index);
        };
        std::vector<std::array<float,16>> inverse;
        for (auto* cluster:skin.clusters) {
            require(cluster->bone_node,"Missing FBX joint");
            const auto bone=cluster->bone_node->typed_id;
            appendJoint(scaleNodes.at(bone),scaleTargets.at(bone));
            inverse.push_back(matrix(cluster->geometry_to_bone));
        }
        if (skin.rigid) {
            // A point outside all deforming groups follows the mesh's
            // object transform. The mesh node already has that animation.
            require(inverse.size()<65536,"Too many FBX joints for rigid vertices");
            appendJoint(meshNode,placement);
            inverse.push_back({1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1});
        }
        // Each independently moving associate needs one extra, unweighted
        // palette slot. Append these after the mesh frame, so all source
        // influence and ordered operation indices keep their meaning.
        std::vector<content::AssociateFrame> references;
        if (!skin.ordered.empty()) {
            std::vector<bool> active(skin.clusters.count);
            for (const auto& weight:skin.weights)
                if (weight.weight && weight.cluster_index<active.size()) active[weight.cluster_index]=true;
            std::unordered_map<uint32_t,uint32_t> slots;
            for (uint32_t i=0;i<skin.clusters.count;++i) {
                const auto& cluster=*skin.clusters.data[i];
                if (!active[i] || !clusterModes.at(cluster.typed_id).associate) continue;
                const auto* node=FbxSkin::associate(cluster);
                require(node,"Missing FBX cluster associate model");
                const auto [slot,added]=slots.try_emplace(node->typed_id,uint32_t(inverse.size()));
                if (added) {
                    require(inverse.size()<65536,"Too many FBX joints for associate models");
                    appendJoint(scaleNodes.at(node->typed_id),scaleTargets.at(node->typed_id));
                    inverse.push_back({1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1});
                }
                references.push_back(FbxSkin::associateFrame(cluster,*node,i,slot->second));
            }
        }
        Val* bindings=nullptr;
        if (!references.empty()) {
            constexpr auto name="COSMIC_associate_skin";
            extension(name,true);
            bindings=out.object(entry,"extensions");
            auto* binding=out.object(bindings,name);
            out.number(binding,"bufferView",out.bufferView(std::as_bytes(std::span(references))));
        }
        out.number(entry,"inverseBindMatrices",out.accessor(
            std::as_bytes(std::span(inverse)),uint32_t(inverse.size()),"MAT4",5126));
        // Rounded inverse binds can change an exact half-turn or leave
        // a residual after two large translations should have cancelled.
        if (skin.precise()) {
            const auto narrowed=[](double x) { return double(float(x))!=x; };
            bool basis=false,origin=false;
            for (const auto* cluster:skin.clusters) {
                const auto& m=cluster->geometry_to_bone;
                for (int c=0;c<3;++c) for (double value:m.cols[c].v) basis|=narrowed(value);
                if (!skin.ordered.empty()) for (double value:m.cols[3].v) origin|=narrowed(value);
            }
            if (basis || origin) {
                const size_t width=origin ? 12 : 9;
                std::vector<double> exact(inverse.size()*width);
                for (size_t i=0;i<inverse.size();++i) {
                    auto* dest=exact.data()+width*i;
                    if (i<skin.clusters.count) {
                        const auto& m=skin.clusters.data[i]->geometry_to_bone;
                        for (size_t j=0;j<width;++j) dest[j]=m.cols[j/3].v[j%3];
                    } else dest[0]=dest[4]=dest[8]=1.;
                }
                constexpr auto name="COSMIC_dual_quaternion";
                extension(name,true);
                if (!bindings) bindings=out.object(entry,"extensions");
                auto* binding=out.object(bindings,name);
                out.number(binding,"bufferView",out.bufferView(std::as_bytes(std::span(exact))));
            }
        }
        return skins[key]=id;
    }

    void attribute(Val* attrs,const std::string& name,uint32_t accessor) {
        using scene::json::allocated;
        auto* key=allocated(yyjson_mut_strncpy(out.doc,name.data(),name.size()));
        allocated(yyjson_mut_obj_add(attrs,key,allocated(yyjson_mut_uint(out.doc,accessor))));
    }

    void skinAttributes(Val* primitive,Val* attrs,const FbxSkin& skin,const ufbx_mesh& mesh,
                        std::span<const uint32_t> corners) {
        struct Row {uint32_t first,count;double total;};
        std::vector<Row> rows;
        rows.reserve(corners.size());
        std::vector<float> dual;
        if (skin.dual)
            dual.reserve(corners.size());
        uint32_t maximum=1;
        std::vector<content::OrderedSkin> ordered;
        std::vector<double> rawWeights;
        if (!skin.ordered.empty()) ordered.reserve(corners.size());
        for (auto corner:corners) {
            const auto point=mesh.num_indices ? mesh.vertex_indices.data[corner] : corner;
            require(point<skin.vertices.count,"No weights for FBX vertex");
            const auto& v=skin.vertices.data[point];
            Row row{v.weight_begin,0,0};
            for (uint32_t i=0;i<v.num_weights;++i) {
                const auto& w=skin.weights.data[v.weight_begin+i];
                const bool additive=!skin.ordered.empty() &&
                    skin.ordered[point].mode==content::OrderedSkin::Mode::Additive;
                require(w.cluster_index<skin.clusters.count+skin.rigid && std::isfinite(w.weight) &&
                        (w.weight>=0 || additive),"Invalid FBX skin weight");
                if (w.weight) ++row.count;
                row.total+=std::abs(w.weight);
            }
            require(std::isfinite(row.total) && row.count<=skin.clusters.count+skin.rigid,"Invalid FBX skin weights");
            if (!skin.ordered.empty()) {
                auto operation=skin.ordered[point];
                if (operation.count) {
                    require(operation.count==row.count && operation.count<=UINT32_MAX-rawWeights.size(),
                            "Invalid ordered FBX skin row");
                    operation.first=uint32_t(rawWeights.size());
                    for (uint32_t i=0;i<row.count;++i)
                        rawWeights.push_back(skin.weights.data[row.first+i].weight);
                }
                ordered.push_back(operation);
            }
            if (skin.dual) {
                require(v.dq_weight>=0 && v.dq_weight<=1,"Invalid FBX dual quaternion weight");
                // Unweighted vertices use the original mesh matrix directly.
                dual.push_back(row.count ? real(v.dq_weight) : 0.f);
            }
            maximum=std::max(maximum,row.count);
            rows.push_back(row);
        }
        if (std::ranges::any_of(dual,[](float w){return w>0;})) {
            constexpr auto name="COSMIC_dual_quaternion";
            extension(name,true);
            auto* ext=yyjson_mut_obj_get(primitive,"extensions");
            if (!ext) ext=out.object(primitive,"extensions");
            auto* binding=out.object(ext,name);
            out.number(binding,"bufferView",out.bufferView(std::as_bytes(std::span(dual))));
        }
        if (!rawWeights.empty()) {
            const auto rowsBytes=ordered.size()*sizeof(content::OrderedSkin);
            const auto weightBytes=rawWeights.size()*sizeof(double);
            require(rowsBytes+weightBytes<=maxBinary,"Oversized ordered FBX skinning data");
            std::vector<std::byte> bytes(rowsBytes+weightBytes);
            std::memcpy(bytes.data(),ordered.data(),rowsBytes);
            std::memcpy(bytes.data()+rowsBytes,rawWeights.data(),weightBytes);
            constexpr auto name="COSMIC_ordered_skin";
            extension(name,true);
            auto* ext=yyjson_mut_obj_get(primitive,"extensions");
            if (!ext) ext=out.object(primitive,"extensions");
            auto* binding=out.object(ext,name);
            out.number(binding,"bufferView",out.bufferView(bytes));
        }
        // glTF permits consecutive JOINTS_n/WEIGHTS_n groups. Normalize
        // across the entire vertex, then write one group at a time.
        const auto count=uint32_t(rows.size());
        constexpr size_t groupBytes=4*(sizeof(uint16_t)+sizeof(float));
        const auto groups=(uint64_t(maximum)+3)/4;
        require(count<=maxBinary/groupBytes/groups,"Oversized FBX joint streams");
        std::vector<std::array<uint16_t,4>> joints(count);
        std::vector<std::array<float,4>> weights(count);
        for (uint32_t first=0;first<maximum;first+=4) {
            for (uint32_t i=0;i<count;++i) {
                const auto& row=rows[i];
                joints[i]={};
                weights[i]={};
                if (!row.count && !first) {
                    joints[i][0]=uint16_t(skin.clusters.count);
                    weights[i][0]=1;
                }
                for (uint32_t k=0;k<4 && first+k<row.count;++k) {
                    const auto& w=skin.weights.data[row.first+first+k];
                    joints[i][k]=uint16_t(w.cluster_index);
                    const auto magnitude=real(std::abs(w.weight)/row.total);
                    // The ordered row above retains the signed binary64
                    // weight. Its glTF projection must stay positive for
                    // each active link, including a sub-float final DQ
                    // influence which controls the entire rigid branch.
                    weights[i][k]=!ordered.empty() && ordered[i].count ?
                        std::max(magnitude,std::numeric_limits<float>::denorm_min()) : magnitude;
                }
            }
            const auto set=std::to_string(first/4);
            attribute(attrs,"JOINTS_"+set,out.accessor(std::as_bytes(std::span(joints)),count,"VEC4",5123));
            attribute(attrs,"WEIGHTS_"+set,out.accessor(std::as_bytes(std::span(weights)),count,"VEC4",5126));
        }
    }

    // Mesh faces may legally be points and segments. Only an authored
    // normal defines lighting on a zero-area primitive. ufbx's generated
    // normals belong to the polygon pass, even on a mixed mesh.
    static MeshTopology faceTopology(const ufbx_mesh& mesh,ufbx_face face) {
        if (face.num_indices>=3) return MeshTopology::Triangles;
        bool lit=false;
        if (!mesh.generated_normals && mesh.vertex_normal.exists) {
            for (uint32_t j=0;j<face.num_indices;++j) {
                auto n=ufbx_get_vertex_vec3(&mesh.vertex_normal,face.index_begin+j);
                lit|=n.x!=0 || n.y!=0 || n.z!=0;
            }
        }
        if (face.num_indices==1) return lit ? MeshTopology::Points : MeshTopology::UnlitPoints;
        return lit ? MeshTopology::Lines : MeshTopology::UnlitLines;
    }

    uint32_t section(Val* parts,const ufbx_mesh& mesh,const ufbx_mesh_part* part,const Surface& paint,
                     const FbxSkin* rig,const ShapeSet* shapes,const PointLayers* layers,
                     std::span<uint32_t> cornerMap,uint32_t firstVertex,MeshTopology topology) {
        const auto width=elementWidth(topology);
        const auto indexed=mesh.num_indices!=0;
        const auto exists=[&](const auto& attr) {
            return attr.exists && (indexed || layers->has(attr));
        };
        auto row=[&](const auto& attr,uint32_t corner) {
            if (!attr.exists) return UINT32_MAX;
            if (!indexed) return layers->row(attr,corner);
            return corner<attr.indices.count ? attr.indices.data[corner] : UINT32_MAX;
        };
        auto available=[&](const auto& attr,uint32_t corner) {
            return row(attr,corner)<attr.values.count;
        };
        auto sample=[&](const auto& attr,uint32_t corner) {
            using Value=std::remove_cvref_t<decltype(attr.values.data[0])>;
            const auto index=row(attr,corner);
            return index<attr.values.count ? attr.values.data[index] : Value{};
        };
        // Keep texture-bound UVs in material order, then retain any
        // original sets that no sampler uses. Multiple transformed samplers
        // may share a source set without replacing its source-space UVs.
        struct TextureSet {
            const ufbx_vertex_vec2* source;
            Coordinates domain;
        };
        const auto channelFor=[&](const std::string& name) -> const ufbx_uv_set* {
            if (name.empty()) return nullptr;
            const auto named=std::ranges::find_if(mesh.uv_sets,[&](const auto& channel){return str(channel.name)==name;});
            if (named!=mesh.uv_sets.end()) return named;
            if (mesh.uv_sets.count>1) {
                if (const auto layer=sharedLayer(paint.material,name)) {
                    const auto found=std::ranges::find(mesh.uv_sets,*layer,&ufbx_uv_set::index);
                    if (found!=mesh.uv_sets.end()) {
                        note("Resolved shared texture UV set "+name+" to local set "+str(found->name)+
                             " at FBX layer "+std::to_string(*layer));
                        return found;
                    }
                }
                loss("FBX texture references a missing UV set "+name);
            }
            return nullptr;
        };

        std::vector<TextureSet> uvs;
        for (const auto& domain:paint.domains) {
            const auto* channel=channelFor(domain.set);
            const auto* coordinates=channel ? &channel->vertex_uv : &mesh.vertex_uv;
            if (!exists(*coordinates)) note("A textured primitive has no UVs. Sampling its texture at the source UV origin.");
            uvs.push_back({coordinates,domain});
        }
        auto keepUV=[&](const ufbx_vertex_vec2& attr) {
            if (!exists(attr)) return;
            for (const auto& set:uvs) {
                if (set.source->values.data==attr.values.data && set.source->indices.data==attr.indices.data &&
                    set.domain.transform==Coordinates{}.transform) return;
            }
            uvs.push_back({&attr,{}});
        };
        keepUV(mesh.vertex_uv);
        for (const auto& set:mesh.uv_sets) keepUV(set.vertex_uv);

        std::vector<Vertex> vertices;
        std::vector<uint32_t> indices,scratch,sourceCorners,remap;
        std::vector<std::array<float,4>> tangents;
        const auto* tangent=&mesh.vertex_tangent;
        const auto* bitangent=&mesh.vertex_bitangent;
        const auto* tangentUV=&mesh.vertex_uv;
        if (const auto* channel=channelFor(paint.normalSet)) {
            tangent=&channel->vertex_tangent;
            bitangent=&channel->vertex_bitangent;
            tangentUV=&channel->vertex_uv;
        }

        const bool hasNormals=!unlitElements(topology);
        const bool hasTangents=hasNormals && exists(*tangent);
        auto emit=[&](uint32_t corner,glm::vec3 fallback) {
            require(vertices.size()<UINT32_MAX-firstVertex,"Excessive number of model vertices");
            const auto dst=uint32_t(vertices.size());
            if (!cornerMap.empty()) {
                require(corner<cornerMap.size() && cornerMap[corner]==UINT32_MAX && dst+firstVertex<(1u<<31),
                        "Repeated or excessive FBX polygon corners");
                cornerMap[corner]=firstVertex+dst;
            }
            const auto point=indexed ? mesh.vertex_indices.data[corner] : corner;
            require(point<mesh.vertices.count,"Model refers to a missing control point");
            auto& v=vertices.emplace_back();
            v.position=vector(mesh.vertices.data[point]);
            if (hasNormals) {
                v.normal=vector(sample(mesh.vertex_normal,corner));
                if (v.normal==glm::vec3(0)) v.normal=fallback;
            }
            if (!uvs.empty()) v.uv=uvs[0].domain.map(sample(*uvs[0].source,corner));
            sourceCorners.push_back(corner);
            if (hasTangents) {
                const auto t=vector(sample(*tangent,corner));
                auto orientation=glm::dot(glm::cross(v.normal,t),vector(sample(*bitangent,corner)));
                const auto index=row(*tangent,corner);
                if (!orientation && index<tangent->values_w.count)
                    orientation=real(tangent->values_w.data[index]);
                tangents.push_back({t.x,t.y,t.z,orientation});
            }
            return dst;
        };
        if (!part) {
            require(!indexed && layers,"Invalid FBX point cloud");
            for (uint32_t i=0;i<mesh.num_vertices;++i)
                if (layers->lit(mesh,i)==hasNormals) indices.push_back(emit(i,{}));
        } else for (auto faceId:part->face_indices) {
            const auto face=mesh.faces.data[faceId];
            if (!face.num_indices || faceTopology(mesh,face)!=topology) continue;
            const auto begin=face.index_begin;
            require(size_t(begin)+face.num_indices<=mesh.num_indices,"Invalid model face");
            if (width!=3) {
                glm::vec3 fallback{};
                if (hasNormals) for (uint32_t j=0;j<width;++j) {
                    const auto n=vector(sample(mesh.vertex_normal,begin+j));
                    if (n!=glm::vec3(0)) fallback=n;
                }
                for (uint32_t j=0;j<width;++j) indices.push_back(emit(begin+j,fallback));
                continue;
            }
            const size_t count=size_t(face.num_indices-2)*3;
            require(count<=3*part->num_triangles && count<=UINT32_MAX-indices.size(),"Invalid FBX polygon");
            scratch.resize(count);
            const auto triangles=ufbx_triangulate_face(scratch.data(),count,&mesh,face);
            require(size_t(triangles)*3==count,"Cannot triangulate FBX polygon");
            // A corner belongs to exactly one source face and may be
            // referenced by several triangles inside that same face.
            remap.assign(face.num_indices,UINT32_MAX);
            glm::vec3 fallback{};
            for (const auto corner:scratch) {
                require(corner>=begin && corner-begin<face.num_indices,"Invalid FBX polygon corner");
                auto& index=remap[corner-begin];
                if (index==UINT32_MAX) {
                    if (fallback==glm::vec3(0) && vector(sample(mesh.vertex_normal,corner))==glm::vec3(0)) {
                        const auto n=ufbx_get_weighted_face_normal(&mesh.vertex_position,face);
                        const glm::dvec3 d(n.x,n.y,n.z);
                        fallback=glm::dot(d,d)>0 ? glm::vec3(glm::normalize(d)) : glm::vec3(0,0,1);
                    }
                    index=emit(corner,obj ? wavefront.normals.get(mesh,faceId,corner,fallback) : fallback);
                }
                indices.push_back(index);
            }
        }
        // An OBJ group may contain UVs on just its faces. Keep a stroke
        // without assigned coordinates free of synthetic UV channels.
        if (paint.domains.empty() && !uvs.empty() &&
            std::ranges::none_of(uvs,[&](const auto& channel) {
                return std::ranges::any_of(sourceCorners,[&](auto corner){return available(*channel.source,corner);});
            })) uvs.clear();
        auto* attrs=out.primitive(parts,vertices,indices,paint.index,topology,!uvs.empty());
        const auto count=uint32_t(vertices.size());
        for (size_t i=1;i<uvs.size();++i) {
            std::vector<glm::vec2> coordinates;
            coordinates.reserve(count);
            for (auto corner:sourceCorners) coordinates.push_back(uvs[i].domain.map(sample(*uvs[i].source,corner)));
            attribute(attrs,"TEXCOORD_"+std::to_string(i),
                out.accessor(std::as_bytes(std::span(coordinates)),count,"VEC2",5126));
        }
        if (!tangents.empty()) {
            // Recover a missing handedness from the original UV basis,
            // before the image-addressing V flip. This keeps the meaning
            // of the normal map's encoded green channel unchanged.
            if (width==3 && exists(*tangentUV)) for (size_t i=0;i<indices.size();i+=3) {
                const auto a=indices[i],b=indices[i+1],c=indices[i+2];
                if (tangents[a][3] && tangents[b][3] && tangents[c][3]) continue;
                auto uvAt=[&](uint32_t j) {
                    const auto uv=sample(*tangentUV,sourceCorners[j]);
                    return glm::vec2(real(uv.x),real(uv.y));
                };
                const auto u=uvAt(b)-uvAt(a),v=uvAt(c)-uvAt(a);
                const auto determinant=u.x*v.y-u.y*v.x;
                if (!determinant) continue;
                const auto binormal=(u.x*(vertices[c].position-vertices[a].position)-
                                     v.x*(vertices[b].position-vertices[a].position))*(determinant<0 ? -1.f : 1.f);
                for (auto j:{a,b,c}) {
                    auto& t=tangents[j];
                    if (!t[3]) t[3]=glm::dot(glm::cross(vertices[j].normal,glm::vec3(t[0],t[1],t[2])),binormal);
                }
            }
            for (auto& t:tangents) t[3]=t[3]<0 ? -1.f : 1.f;
            out.number(attrs,"TANGENT",out.accessor(std::as_bytes(std::span(tangents)),count,"VEC4",5126));
        }
        if (rig) skinAttributes(yyjson_mut_arr_get_last(parts),attrs,*rig,mesh,sourceCorners);
        if (shapes) shapes->targets(out,yyjson_mut_arr_get_last(parts),sourceCorners,hasNormals);
        uint32_t colorIndex{};
        auto writeColors=[&](const ufbx_vertex_vec4& channel) {
            if (!exists(channel)) return;
            std::vector<glm::vec4> colors;
            colors.reserve(count);
            for (auto corner:sourceCorners) {
                if (!available(channel,corner)) colors.emplace_back(1.f);
                else {
                    const auto c=sample(channel,corner);
                    colors.emplace_back(real(c.x),real(c.y),real(c.z),real(c.w));
                }
            }
            attribute(attrs,"COLOR_"+std::to_string(colorIndex++),
                out.accessor(std::as_bytes(std::span(colors)),count,"VEC4",5126));
        };
        writeColors(mesh.vertex_color);
        for (size_t i=1;i<mesh.color_sets.count;++i) writeColors(mesh.color_sets.data[i].vertex_color);
        return count;
    }

    void geometry(Val* node,const ufbx_node& instance,const ufbx_mesh& mesh,uint32_t nodeIndex) {
        if (!mesh.num_vertices) return;
        require(mesh.vertices.count==mesh.num_vertices,"FBX mesh is missing positions");
        const auto* rig=mesh.skin_deformers.count ? &skinSets.try_emplace(&mesh,mesh,clusterModes).first->second : nullptr;
        if (rig) out.number(node,"skin",skin(*rig,nodeIndex,node));
        ShapeSet* shapes=nullptr;
        if (mesh.blend_deformers.count) {
            auto& shape=blends.try_emplace(mesh.typed_id,mesh).first->second;
            if (shape.width) {
                shapes=&shape;
                shapes->instances.push_back(nodeIndex);
            }
        }
        // A vertex-only mesh is a control-point cloud. Use its original
        // indices for skinning and shape targets, without creating faces.
        std::optional<PointLayers> layers;
        std::vector<uint32_t> key{mesh.typed_id};
        struct Batch {
            const ufbx_mesh_part* part;
            Surface paint;
            MeshTopology topology;
        };
        std::vector<Batch> batches;
        const auto& materials=instance.materials.count ? instance.materials : mesh.materials;
        if (!mesh.num_indices) {
            require(mesh.num_vertices<UINT32_MAX,"Invalid FBX point cloud");
            layers.emplace(mesh);
            const auto binding=surface(materials.count ? materials.data[0] : nullptr);
            const auto samples=mesh.generated_normals || !mesh.vertex_normal.exists ? 1u : uint32_t(mesh.num_vertices);
            std::array<bool,2> emitted{};
            for (uint32_t i=0;i<samples;++i) {
                const bool lit=layers->lit(mesh,i);
                if (emitted[lit]) continue;
                emitted[lit]=true;
                batches.push_back({nullptr,binding,lit ? MeshTopology::Points : MeshTopology::UnlitPoints});
                if (emitted[0] && emitted[1]) break;
            }
            key.push_back(binding.index);
        } else for (const auto& part:mesh.material_parts) {
            if (!part.num_faces) continue;
            const auto* material=part.index<materials.count ? materials.data[part.index] : nullptr;
            const auto binding=surface(material);
            key.push_back(binding.index);
            // Preserve first-use order within a material, including mixed
            // lit and unlit strokes. Each section retains its own topology.
            std::array<bool,size_t(MeshTopology::UnlitPoints)+1> emitted{};
            for (auto id:part.face_indices) {
                const auto face=mesh.faces.data[id];
                if (!face.num_indices) continue;
                const auto mode=faceTopology(mesh,face);
                if (emitted[size_t(mode)]) continue;
                emitted[size_t(mode)]=true;
                batches.push_back({&part,binding,mode});
            }
        }
        require(!batches.empty() && batches.size()<=maxSections,"Invalid number of FBX mesh sections");
        auto [it,inserted]=meshes.try_emplace(std::move(key),uint32_t(meshes.size()));
        out.number(node,"mesh",it->second);
        if (!inserted) return;
        require(meshes.size()<=maxMeshes,"Too many FBX meshes");
        auto* entry=out.object(out.meshes);
        out.text(entry,"name",mesh.name.length ? str(mesh.name) : str(instance.name));
        if (shapes) shapes->defaults(out,entry);
        auto* parts=out.array(entry,"primitives");
        std::vector<uint32_t> cornerMap;
        if (shapes && shapes->generateNormals && mesh.num_triangles) cornerMap.resize(mesh.num_indices,UINT32_MAX);
        uint32_t firstVertex=0;
        for (const auto& batch:batches)
            firstVertex+=section(parts,mesh,batch.part,batch.paint,rig,shapes,layers ? &*layers : nullptr,
                                 cornerMap,firstVertex,batch.topology);
        if (!cornerMap.empty()) {
            extension("COSMIC_morph_normals",true);
            auto* groups=out.object(out.object(entry,"extensions"),"COSMIC_morph_normals");
            out.number(groups,"bufferView",shapes->normalGroups(out,cornerMap));
        }
    }

    // Native FBX Line geometries are separate node attributes. A segment
    // endpoint is inclusive in FBX. The pinned ufbx reader exposes each
    // interior endpoint as the offset at which the next segment begins.
    void curve(Val* node,const ufbx_node& instance,const ufbx_line_curve& line) {
        if (!line.control_points.count) return;
        const auto paint=surface(instance.materials.count ? instance.materials.data[0] : nullptr);
        auto [it,inserted]=meshes.try_emplace(std::vector<uint32_t>{UINT32_MAX,line.typed_id,paint.index},
                                               uint32_t(meshes.size()));
        out.number(node,"mesh",it->second);
        if (!inserted) return;
        require(meshes.size()<=maxMeshes,"Too many FBX meshes");
        auto* entry=out.object(out.meshes);
        out.text(entry,"name",line.name.length ? str(line.name) : str(instance.name));
        auto* parts=out.array(entry,"primitives");
        std::vector<uint32_t> points,lines;
        const auto n=line.point_indices.count;
        if (!n) {
            require(line.control_points.count<=UINT32_MAX,"Too many FBX line control points");
            for (uint32_t i=0;i<line.control_points.count;++i) points.push_back(i);
        } else {
            size_t begin{};
            for (size_t s=0;s<line.segments.count;++s) {
                const auto end=s+1<line.segments.count ? size_t(line.segments.data[s+1].index_begin)+1 : n;
                require(begin<end && end<=n,"Invalid FBX line segment boundary");
                if (end-begin==1) points.push_back(line.point_indices.data[begin]);
                for (auto i=begin+1;i<end;++i) {
                    lines.push_back(line.point_indices.data[i-1]);
                    lines.push_back(line.point_indices.data[i]);
                }
                begin=end;
            }
            require(begin==n,"Incomplete FBX line indices");
        }
        auto emit=[&](std::span<const uint32_t> list,MeshTopology topology) {
            if (list.empty()) return;
            std::vector<Vertex> vertices;
            std::vector<uint32_t> indices;
            std::unordered_map<uint32_t,uint32_t> remap;
            indices.reserve(list.size());
            for (auto index:list) {
                require(index<line.control_points.count,"Invalid FBX line control point");
                auto [local,fresh]=remap.try_emplace(index,uint32_t(vertices.size()));
                if (fresh) {
                    auto& v=vertices.emplace_back();
                    v.position=vector(line.control_points.data[index]);
                    if (!paint.domains.empty()) v.uv=paint.domains.front().map({});
                }
                indices.push_back(local->second);
            }
            auto* attrs=out.primitive(parts,vertices,indices,paint.index,topology,!paint.domains.empty());
            const auto count=uint32_t(vertices.size());
            for (size_t i=1;i<paint.domains.size();++i) {
                std::vector<glm::vec2> coordinates(count,paint.domains[i].map({}));
                attribute(attrs,"TEXCOORD_"+std::to_string(i),
                    out.accessor(std::as_bytes(std::span(coordinates)),count,"VEC2",5126));
            }
            const auto tint=vector(line.color);
            if (tint!=glm::vec3(1)) {
                std::vector<glm::vec3> colors(count,tint);
                out.number(attrs,"COLOR_0",out.accessor(std::as_bytes(std::span(colors)),count,"VEC3",5126));
            }
        };
        emit(lines,MeshTopology::UnlitLines);
        emit(points,MeshTopology::UnlitPoints);
    }

    std::map<fs::path,const ufbx_video*,LocalOrder> embeddedVideo;
    bool indexedVideo{};

    const ufbx_video* embeddedProjection(ufbx_string path) {
        const auto key=[](ufbx_string name) {
            auto text=str(name);
            std::ranges::replace(text,'\\','/');
            return pathFromUtf8(text).lexically_normal();
        };
        // Some exporters retain an embedded Video keyed only by FileName.
        // Match entire names, never a basename guessed from unrelated media.
        if (!indexedVideo) {
            for (const auto* video:source.videos) if (video->content.size) {
                for (auto name:{video->relative_filename,video->absolute_filename,video->filename}) {
                    if (!name.length) continue;
                    auto [it,added]=embeddedVideo.emplace(key(name),video);
                    if (!added && it->second!=video) it->second=nullptr;
                }
            }
            indexedVideo=true;
        }
        const auto found=embeddedVideo.find(key(path));
        if (found==embeddedVideo.end()) return nullptr;
        require(found->second,"Ambiguous embedded light projection");
        return found->second;
    }

    std::optional<uint32_t> projection(const ufbx_light& light) {
        SourceImage* image{};
        const auto claim=[&](SourceImage& media) {
            require(!image || image==&media,"Conflicting media on an FBX light");
            image=&media;
        };
        for (const auto& link:light.element.connections_dst) {
            if (link.dst_prop.length && str(link.dst_prop)!="FileName") continue;
            if (const auto* video=ufbx_as_video(link.src)) claim(identify(referenceFor(*video)));
            if (const auto* texture=ufbx_as_texture(link.src)) claim(imageFor(*texture));
        }
        const auto filename=ufbx_find_string(&light.props,"FileName",{});
        if (!image && filename.length) {
            if (auto* video=embeddedProjection(filename)) claim(identify(referenceFor(*video)));
            else claim(identify({light.name,filename}));
        }
        if (!image) return {};
        if (image->projection) return image->projection;
        const auto index=uint32_t(yyjson_mut_arr_size(out.materials));
        require(index<maxMaterials,"Too many FBX materials");
        auto* material=out.object(out.materials);
        const auto leaf=pathToUtf8(pathFromUtf8(image->name).filename());
        out.text(material,"name","Projection "+leaf);
        auto* pbr=out.object(material,"pbrMetallicRoughness");
        out.scalar(pbr,"metallicFactor",0);
        bool alpha{};
        const auto map=copyImage(*image,{UFBX_WRAP_CLAMP,UFBX_WRAP_CLAMP},&alpha);
        if (alpha) out.text(material,"alphaMode","BLEND");
        out.number(out.object(pbr,"baseColorTexture"),"index",map);
        image->projection=index;
        return index;
    }

    void light(Val* node,const ufbx_light& sourceLight,uint32_t nodeIndex) {
        LightEmission emission;
        if (sourceLight.type==UFBX_LIGHT_AREA)
            emission.shape=sourceLight.area_shape==UFBX_LIGHT_AREA_SHAPE_RECTANGLE ?
                LightShape::Rectangle : LightShape::Sphere;
        if (sourceLight.type==UFBX_LIGHT_VOLUME) emission.shape=LightShape::Volume;
        switch (sourceLight.decay) {
            case UFBX_LIGHT_DECAY_NONE: emission.decay=LightDecay::Constant; break;
            case UFBX_LIGHT_DECAY_LINEAR: emission.decay=LightDecay::Linear; break;
            case UFBX_LIGHT_DECAY_CUBIC: emission.decay=LightDecay::Cubic; break;
            default: break;
        }
        emission.shadows=sourceLight.cast_shadows;
        emission.enabled=sourceLight.cast_light;
        const auto& props=sourceLight.props;
        // Normalize Fog on the same 100-unit scale as FBX intensity.
        // Convert shutter angles (degrees) to the engine's radians.
        // Keep the underlying settings when a switch is off at rest.
        auto& controls=emission.controls;
        controls.fogIntensity=real(ufbx_find_real(&props,"Fog",50.)*.01);
        controls.volumetric=ufbx_find_int(&props,"DrawVolumetricLight",1)!=0;
        controls.groundProjection=ufbx_find_int(&props,"DrawGroundProjection",1)!=0;
        controls.frontFacingVolumetric=ufbx_find_int(&props,"DrawFrontFacingVolumetricLight",0)!=0;
        controls.barnDoors=ufbx_find_int(&props,"EnableBarnDoor",0)!=0;
        for (size_t i=0;i<fbxBarnDoors.size();++i)
            controls.doorAngles[i]=real(ufbx_find_real(&props,fbxBarnDoors[i],20.)*(std::numbers::pi/180));
        const auto tint=ufbx_find_vec3(&props,"ShadowColor",ufbx_vec3{});
        controls.shadowColor={real(tint.x),real(tint.y),real(tint.z)};
        const auto distance=[&](const char* key) {
            // ufbx converts node transforms. FBX attribute properties remain in file units.
            return real(ufbx_find_real(&props,key,0)*source.settings.unit_meters);
        };
        auto& falloff=emission.falloff;
        falloff.decayStart=distance("DecayStart");
        falloff.nearStart=distance("NearAttenuationStart");
        falloff.nearEnd=distance("NearAttenuationEnd");
        falloff.farStart=distance("FarAttenuationStart");
        falloff.farEnd=distance("FarAttenuationEnd");
        falloff.nearEnabled=ufbx_find_int(&props,"EnableNearAttenuation",0)!=0;
        falloff.farEnabled=ufbx_find_int(&props,"EnableFarAttenuation",0)!=0;
        const auto animated=props.num_animated!=0 || std::ranges::any_of(props.props,[](const ufbx_prop& p) {
            return (p.flags&UFBX_PROP_FLAG_CONNECTED)!=0;
        });
        FbxLightSource track{sourceLight,nodeIndex,uint32_t(lights ? yyjson_mut_arr_size(lights) : 0)};
        const auto [scale,inserted]=lightScales.try_emplace(&sourceLight,1.);
        if (inserted) scale->second=fbxLightColorScale(source,sourceLight);
        track.colorScale=scale->second;
        const auto changing=[](const ufbx_prop* p) {
            return p && (p->flags&(UFBX_PROP_FLAG_ANIMATED|UFBX_PROP_FLAG_CONNECTED))!=0;
        };
        track.animatedKind=changing(ufbx_find_prop(&props,"LightType"));
        double inner{},outer{};
        if (sourceLight.type==UFBX_LIGHT_SPOT || track.animatedKind) {
            // Match ufbx's precedence for pre-7.x names. An explicit zero cone
            // is closed. An absent pair uses the FBX SDK default of 45 degrees.
            track.inner=ufbx_find_prop(&props,"InnerAngle") ? "InnerAngle" : "HotSpot";
            track.outer=ufbx_find_prop(&props,"OuterAngle") ? "OuterAngle" :
                        ufbx_find_prop(&props,"ConeAngle") ? "ConeAngle" : "Cone angle";
            constexpr double radians=std::numbers::pi/360;
            const auto* a=ufbx_find_prop(&props,track.inner);
            const auto* b=ufbx_find_prop(&props,track.outer);
            inner=(a || b ? sourceLight.inner_angle : 45.)*radians;
            outer=(b ? sourceLight.outer_angle : 45.)*radians;
            // KHR_lights_punctual excludes hard/closed cones and half angles
            // over 90 degrees. Animated FBX cones can cross those boundaries.
            emission.cone=track.profileCone=sourceLight.type==UFBX_LIGHT_SPOT &&
                (track.animatedKind || changing(a) || changing(b) || inner>=outer || outer>std::numbers::pi/2);
        }
        lightNodes.push_back(track);
        if (!lights) {
            extension("KHR_lights_punctual");
            if (!extensions) extensions=out.object(out.root,"extensions");
            lights=out.array(out.object(extensions,"KHR_lights_punctual"),"lights");
        }
        auto* ext=yyjson_mut_obj_get(node,"extensions");
        if (!ext) ext=out.object(node,"extensions");
        auto* binding=out.object(ext,"KHR_lights_punctual");
        const auto filter=projection(sourceLight);
        if (filter || animated || emission!=LightEmission{}) {
            extension("COSMIC_light",true);
            auto* profile=out.object(ext,"COSMIC_light");
            if (filter) out.number(profile,"projectionMaterial",*filter);
            scene::json::writeEmission(out.doc,out.object(profile,"emission"),emission,animated);
            if (track.animatedKind) {
                // Inactive settings become relevant when the source changes type.
                auto* kind=out.object(profile,"kind");
                out.number(kind,"value",uint32_t(sourceLight.type));
                out.number(kind,"areaShape",uint32_t(sourceLight.area_shape));
                out.scalar(kind,"innerRadians",inner);
                out.scalar(kind,"outerRadians",outer);
            }
            if (track.profileCone) {
                auto* beam=out.object(profile,"spot");
                out.scalar(beam,"innerRadians",inner);
                out.scalar(beam,"outerRadians",outer);
            }
            // FBX stores shape and node scale, with no standard width
            // property. Use a unit emitter before the node transform.
            if (emission.shape!=LightShape::Punctual) out.scalar(profile,"radius",.5);
        }
        out.number(binding,"light",track.index);
        auto* entry=out.object(lights);
        out.text(entry,"name",str(sourceLight.name));
        auto color=sourceLight.color;
        for (auto& channel:color.v) channel/=track.colorScale;
        out.floats(entry,"color",xyz(color));
        out.scalar(entry,"intensity",sourceLight.intensity*track.colorScale);
        note("FBX light intensity has no universal unit. Review the exported photometric values.");
        if (sourceLight.type==UFBX_LIGHT_SPOT && !track.profileCone) {
            out.text(entry,"type","spot");
            auto* beam=out.object(entry,"spot");
            out.scalar(beam,"innerConeAngle",inner);
            out.scalar(beam,"outerConeAngle",outer);
        } else out.text(entry,"type",sourceLight.type==UFBX_LIGHT_DIRECTIONAL ? "directional" : "point");
    }

    void camera(Val* node,const ufbx_camera& input) {
        if (!cameras) cameras=out.array(out.root,"cameras");
        out.number(node,"camera",yyjson_mut_arr_size(cameras));
        auto* entry=out.object(cameras);
        out.text(entry,"name",str(input.name));
        const bool ortho=input.projection_mode==UFBX_PROJECTION_MODE_ORTHOGRAPHIC;
        const auto* kind=ortho ? "orthographic" : "perspective";
        out.text(entry,"type",kind);
        auto* settings=out.object(entry,kind);
        out.scalar(settings,"znear",input.near_plane);
        out.scalar(settings,"zfar",input.far_plane);
        if (ortho) {
            out.scalar(settings,"xmag",input.orthographic_size.x*.5);
            out.scalar(settings,"ymag",input.orthographic_size.y*.5);
        } else {
            out.scalar(settings,"yfov",input.field_of_view_deg.y*std::numbers::pi/180);
            if (input.aspect_ratio>0) out.scalar(settings,"aspectRatio",input.aspect_ratio);
        }
    }

    std::vector<FbxGeometrySource> nodes() {
        require(source.nodes.count<=maxNodes,"Too many FBX nodes");
        // Compute once so static transforms and clip channels preserve
        // the same native precision, including a mesh's geometric helper.
        auto& precise=preciseNodes;
        precise.resize(source.nodes.count);
        const auto mark=[&](const ufbx_node* node,uint8_t precision) {
            for (;node;node=node->parent) {
                if (precise[node->typed_id]>=precision) break;
                precise[node->typed_id]=precision;
            }
        };
        for (const auto* mesh:source.meshes) {
            if (!mesh->num_vertices || !mesh->instances.count || !mesh->skin_deformers.count) continue;
            const auto& rig=skinSets.try_emplace(mesh,*mesh,clusterModes).first->second;
            if (!rig.precise()) continue;
            for (const auto* c:rig.clusters) {
                mark(c->bone_node,rig.ordered.empty() ? 1 : 2);
                if (clusterModes.at(c->typed_id).associate) mark(FbxSkin::associate(*c),2);
            }
            if (!rig.ordered.empty()) for (const auto* instance:mesh->instances) mark(instance,2);
        }
        const auto restBasis=[&](Val* target,ufbx_quat q,ufbx_vec3 scale,ufbx_vec3 t={}) {
            // Ordered products need exact rest origins as well as native
            // rotations and scales. Keep the 7-value format when possible.
            const auto exact=[](double x){return double(float(x))==x;};
            const bool origin=!exact(t.x) || !exact(t.y) || !exact(t.z);
            const std::array<double,10> values{q.x,q.y,q.z,q.w,scale.x,scale.y,scale.z,t.x,t.y,t.z};
            if (q.x==0 && q.y==0 && q.z==0 && std::ranges::all_of(values,exact)) return;
            constexpr auto name="COSMIC_dual_quaternion";
            extension(name,true);
            auto* binding=out.object(out.object(target,"extensions"),name);
            out.number(binding,"bufferView",out.bufferView(std::as_bytes(std::span(values).first(origin ? 10 : 7))));
        };
        const auto transform=[&](Val* target,const ufbx_transform& t) {
            out.floats(target,"translation",xyz(t.translation));
            out.floats(target,"rotation",xyzw(t.rotation));
            out.floats(target,"scale",xyz(t.scale));
        };
        // Keep original node indices for all local transforms. Additional
        // scale and geometry nodes are always appended after this range.
        std::vector<Val*> placements;
        placements.reserve(source.nodes.count);
        scaleNodes.reserve(source.nodes.count);
        for (auto* input:source.nodes) {
            require(input->typed_id==yyjson_mut_arr_size(out.nodes),"Invalid FBX node indexing");
            placements.push_back(out.object(out.nodes));
        }
        auto& targets=scaleTargets;
        targets=placements;
        for (auto* input:source.nodes) {
            auto* target=placements[input->typed_id];
            if (!input->parent) out.index(out.roots,input->typed_id);
            if (input->name.length) out.text(target,"name",str(input->name));
            auto local=input->local_transform;
            if (input->parent && input->inherit_mode!=UFBX_INHERIT_MODE_NORMAL) {
                for (int i=0;i<3;++i) {
                    local.translation.v[i]*=input->parent->inherit_scale.v[i];
                    local.scale.v[i]=input->inherit_scale.v[i];
                }
            }
            const auto id=input->typed_id;
            scaleNodes.push_back(id);
            if (!input->is_root && std::ranges::any_of(input->children,[](const auto* p) {
                    return p->inherit_mode!=UFBX_INHERIT_MODE_NORMAL;
                })) {
                // Inherit-mode children use the unscaled placement. Attach
                // ordinary children, attributes and joints below its scale.
                auto [scale,slot]=appendChild(target);
                scaleNodes[id]=slot;
                out.floats(scale,"scale",xyz(local.scale));
                if (precise[id]) restBasis(scale,{0,0,0,1},local.scale);
                local.scale={1,1,1};
                targets[id]=scale;
            }
            transform(target,local);
            if (precise[id]) restBasis(target,local.rotation,local.scale,
                                       precise[id]>1 ? local.translation : ufbx_vec3{});
        }
        for (auto* input:source.nodes) {
            const auto id=input->typed_id;
            const auto attach=[&](Val* base,uint32_t childId) {
                auto* children=yyjson_mut_obj_get(base,"children");
                if (!children) children=out.array(base,"children");
                out.index(children,childId);
            };
            for (const auto* c:input->children)
                attach(c->inherit_mode==UFBX_INHERIT_MODE_NORMAL ? targets[id] : placements[id],c->typed_id);
        }
        std::vector<FbxGeometrySource> geometryNodes;
        for (auto* input:source.nodes) {
            auto index=scaleNodes[input->typed_id];
            auto* target=targets[input->typed_id];
            // Geometric TRS affects attributes but never ordinary children.
            // A static helper generated by ufbx loses geometric animation,
            // including a curve whose rest transform is the identity.
            if (input->all_attribs.count && hasFbxGeometryTransform(*input)) {
                std::tie(target,index)=appendChild(target);
                const auto& local=input->geometry_transform;
                transform(target,local);
                if (precise[input->typed_id]) restBasis(target,local.rotation,local.scale,
                                                         precise[input->typed_id]>1 ? local.translation : ufbx_vec3{});
                geometryNodes.push_back({*input,index});
            }
            if (input->mesh) geometry(target,*input,*input->mesh,index);
            for (auto* attr:input->all_attribs) {
                const auto* mesh=ufbx_as_mesh(attr);
                const auto* line=ufbx_as_line_curve(attr);
                if (mesh ? mesh==input->mesh || !mesh->num_vertices : !line || !line->control_points.count)
                    continue;
                auto* binding=target;
                auto slot=index;
                if (yyjson_mut_obj_get(target,"mesh")) {
                    std::tie(binding,slot)=appendChild(target);
                    if (attr->name.length) out.text(binding,"name",str(attr->name));
                }
                if (mesh) geometry(binding,*input,*mesh,slot);
                else curve(binding,*input,*line);
            }
            // A glTF node binds one punctual definition. For multiple FBX
            // attributes keep the placement as their common transform and
            // preserve every attribute's own name and animation binding.
            if (input->all_attribs.count==1 && input->light) light(target,*input->light,index);
            else for (auto* attr:input->all_attribs) {
                const auto* attached=ufbx_as_light(attr);
                if (!attached) continue;
                auto [binding,slot]=appendChild(target);
                if (attr->name.length) out.text(binding,"name",str(attr->name));
                // ufbx adjusts the light axis only on single-attribute
                // nodes. Rotate the child's local -Z onto FBX's -Y
                // without rotating any siblings, geometry or descendants.
                constexpr float q=std::numbers::sqrt2_v<float>*.5f;
                out.floats(binding,"rotation",std::array{-q,0.f,0.f,q});
                light(binding,*attached,slot);
            }
            if (input->camera) camera(target,*input->camera);
        }
        return geometryNodes;
    }

    void animations(std::span<const FbxGeometrySource> geometryNodes) {
        std::vector<FbxMorphSource> shapes;
        for (const auto& [mesh,s]:blends)
            if (s.width) shapes.push_back({s.mesh,s.channels,s.instances,s.width});
        const auto features=writeFbxAnimation(source,out,shapes,geometryNodes,lightNodes,
                                               materialNodes,scaleNodes,preciseNodes,
                                               [&](std::string value){note(std::move(value));});
        if (features.morphCurves) extension("COSMIC_morph_curves",true);
        if (features.transformCurves) extension("COSMIC_transform_curves",true);
    }
};
} // namespace

void convertInterchange(ModelFormat format,const std::filesystem::path& input,const std::filesystem::path& destination,
                uint32_t textureSize,bool approximate) {
    require(textureSize>=4 && textureSize<=8192,"Model map resolution must be 4 to 8192 pixels");
    const bool obj=format==ModelFormat::Obj;
    const std::string kind=obj ? "OBJ" : "FBX";
    auto path=fs::absolute(input);
    content::Loader loader(1);
    Builder state({},loader);
    Files files(state,path.parent_path());
    const auto blob=files.read(files.add(pathToUtf8(path.filename()),maxSource));
    ufbx_load_opts options{};
    std::string libraries;
    WavefrontPaths paths;
    options.file_format=obj ? UFBX_FILE_FORMAT_OBJ : UFBX_FILE_FORMAT_FBX;
    if (obj) {
        libraries=wavefrontLibraries(files,path,*blob,paths);
        if (!libraries.empty()) options.obj_mtl_data={libraries.data(),libraries.size()};
        options.obj_unit_meters=1;
        options.obj_axes=ufbx_axes_right_handed_y_up;
        options.obj_split_groups=true;
    }
    // A stroke can omit a normal or UV authored only on faces in the same
    // group. Preserve that distinction and reject missing positions rather
    // than clamping them onto the last control point.
    options.index_error_handling=UFBX_INDEX_ERROR_HANDLING_NO_INDEX;
    options.temp_allocator.memory_limit=2048*MiB;
    options.result_allocator.memory_limit=2048*MiB;
    options.node_depth_limit=1024;
    options.load_external_files=false;
    options.generate_missing_normals=!obj;
    options.normalize_normals=true;
    options.retain_vertex_attrib_w=true;
    options.use_blender_pbr_material=true;
    options.target_axes=ufbx_axes_right_handed_y_up;
    options.target_camera_axes=ufbx_axes_right_handed_y_up;
    options.target_light_axes=ufbx_axes_right_handed_y_up;
    options.target_unit_meters=1;
    options.geometry_transform_handling=UFBX_GEOMETRY_TRANSFORM_HANDLING_PRESERVE;
    options.inherit_mode_handling=UFBX_INHERIT_MODE_HANDLING_PRESERVE;
    options.space_conversion=UFBX_SPACE_CONVERSION_ADJUST_TRANSFORMS;
    ufbx_error error{};
    std::string implicit;
    const std::string_view geometry=paths.geometry.empty() ? std::string_view(*blob) : std::string_view(paths.geometry);
    std::unique_ptr<ufbx_scene,decltype(&ufbx_free_scene)> source(
        ufbx_load_memory(geometry.data(),geometry.size(),&options,&error),ufbx_free_scene);
    if (obj && (!source || !source->meshes.count)) {
        implicit=wavefrontPoints(geometry);
        if (!implicit.empty()) {
            source.reset();
            error={};
            source.reset(ufbx_load_memory(implicit.data(),implicit.size(),&options,&error));
        }
    }
    std::vector<FbxSkin::Link> clusterModes;
    bool needDom=!obj && source && std::ranges::any_of(source->meshes,[](const auto* mesh) {
        return mesh->num_vertices && !mesh->num_indices &&
               (mesh->uv_sets.count || mesh->color_sets.count ||
                (!mesh->generated_normals && mesh->vertex_normal.exists));
    });
    if (!obj && source && !needDom && source->skin_clusters.count) {
        // ufbx exposes the cluster's link mode only in the source DOM.
        // Discard geometry, embedded images and animation in this pass.
        // If stripping changed cluster identities, use the complete DOM.
        auto meta=options;
        meta.retain_dom=true;
        meta.ignore_geometry=meta.ignore_embedded=meta.ignore_animation=true;
        meta.generate_missing_normals=false;
        decltype(source) headers(ufbx_load_memory(blob->data(),blob->size(),&meta,nullptr),ufbx_free_scene);
        needDom=!headers || headers->skin_clusters.count!=source->skin_clusters.count;
        if (!needDom) for (const auto* c:source->skin_clusters) {
            const auto* match=headers->skin_clusters.data[c->typed_id];
            if (str(c->name)!=str(match->name)) { needDom=true; break; }
        }
        if (!needDom) {
            clusterModes=FbxSkin::links(*headers);
            // Resolve linked models and bind poses only against the final
            // scene. Never retain node indices or pointers from a stripped
            // metadata read, whose relationship order may have changed.
            needDom=std::ranges::any_of(clusterModes,&FbxSkin::Link::associate);
        }
    }
    if (needDom) {
        // Point attribute layers require pre-expansion FBX indices.
        // Release the first scene before retaining the full document.
        source.reset();
        options.retain_dom=true;
        error={};
        source.reset(ufbx_load_memory(blob->data(),blob->size(),&options,&error));
    }
    if (!source) throw std::invalid_argument(kind+" read failed: "+errorMessage(error));
    if (obj) paths.normals.prepare(*source);
    SourceDocument out(destination,"Cosmic Interchange "+std::to_string(interchangeVersion));
    Conversion conversion{files,*source,out,obj,approximate,paths};
    conversion.clusterModes=needDom ? FbxSkin::links(*source) : std::move(clusterModes);
    const auto geometryNodes=conversion.nodes();
    if (obj) conversion.retainWavefrontMaps();
    else conversion.retainFbxMaps();
    conversion.animations(geometryNodes);
    require(!conversion.meshes.empty() || conversion.cameras || conversion.lights,
            "The selected model contains no drawable geometry, cameras or lights");
    out.publish([&](const fs::path& folder){originals(folder,files,state);});
    std::cout<<"Converted "<<kind<<" nodes="<<source->nodes.count<<" meshes="<<conversion.meshes.size()
             <<" materials="<<yyjson_mut_arr_size(out.materials)<<" skins="<<conversion.skins.size()
             <<" animationStacks="<<source->anim_stacks.count<<" files="<<state.sources.size()<<'\n';
}
} // namespace cosmic::authoring

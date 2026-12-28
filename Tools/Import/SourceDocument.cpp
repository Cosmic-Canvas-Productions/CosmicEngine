#include "SourceDocument.hpp"
#include <Core/Paths.hpp>
#include <Content/Detail.h>
#include <Platform/PublishFile.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <new>
#include <random>

namespace {
// stb's writer assumes its dynamically growing compression buffers never
// run out of memory. Unwind out of the C++ implementation on allocation
// failure, and reclaim every buffer before the caller rolls back staging.
struct PngStorage {
    struct alignas(std::max_align_t) Block { Block *before,*after; };
    static thread_local PngStorage* current;
    PngStorage* saved=current;
    Block* head{};
    PngStorage() { current=this; }
    PngStorage(const PngStorage&)=delete;
    ~PngStorage() {
        while (head) release(head+1);
        current=saved;
    }

    void* resize(void* data,size_t n) {
        if (n>std::numeric_limits<size_t>::max()-sizeof(Block)) throw std::bad_alloc();
        const bool fresh=data==nullptr;
        auto* block=static_cast<Block*>(std::realloc(data ? static_cast<Block*>(data)-1 : nullptr,n+sizeof(Block)));
        if (!block) throw std::bad_alloc();
        if (fresh) *block={nullptr,head};
        if (block->before) block->before->after=block;
        else head=block;
        if (block->after) block->after->before=block;
        return block+1;
    }

    void release(void* data) noexcept {
        if (!data) return;
        auto* block=static_cast<Block*>(data)-1;
        if (block->before) block->before->after=block->after;
        else head=block->after;
        if (block->after) block->after->before=block->before;
        std::free(block);
    }
};
thread_local PngStorage* PngStorage::current{};
}

#define STBIW_MALLOC(n) PngStorage::current->resize(nullptr,n)
#define STBIW_REALLOC(p,n) PngStorage::current->resize(p,n)
#define STBIW_FREE(p) PngStorage::current->release(p)
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace cosmic::authoring {
using scene::json::allocated;
using scene::json::require;
namespace fs=std::filesystem;
using Val=yyjson_mut_val;

SourceDocument::SourceDocument(const fs::path& destination,std::string_view generator)
    : storage(allocated(yyjson_mut_doc_new(nullptr)),yyjson_mut_doc_free),
      target(fs::absolute(destination)),doc(storage.get()) {
    if (fs::exists(target) || target.filename().empty())
        throw std::invalid_argument("Choose a new folder for the source conversion");
    root=allocated(yyjson_mut_obj(doc));
    yyjson_mut_doc_set_root(doc,root);
    auto* asset=object(root,"asset");
    text(asset,"version","2.0");
    text(asset,"generator",generator);
    buffers=array(root,"buffers");
    views=array(root,"bufferViews");
    accessors=array(root,"accessors");
    meshes=array(root,"meshes");
    materials=array(root,"materials");
    nodes=array(root,"nodes");
    roots=array(object(array(root,"scenes")),"nodes");
    number(root,"scene",0);
    folder=target.parent_path()/(".source-"+std::to_string(std::random_device{}()));
    if (!fs::create_directory(folder)) throw std::runtime_error("Cannot stage the source conversion");
    binary.exceptions(std::ios::badbit|std::ios::failbit);
}

SourceDocument::~SourceDocument() {
    if (!published) {
        binary.exceptions(std::ios::goodbit);
        if (binary.is_open()) binary.close();
        std::error_code ignored;
        fs::remove_all(folder,ignored);
    }
}

Val* SourceDocument::object(Val* parent,const char* key) const {
    return allocated(key ? yyjson_mut_obj_add_obj(doc,parent,key) : yyjson_mut_arr_add_obj(doc,parent));
}
Val* SourceDocument::array(Val* parent,const char* key) const {
    return allocated(yyjson_mut_obj_add_arr(doc,parent,key));
}
void SourceDocument::text(Val* parent,const char* key,std::string_view value) const {
    allocated(yyjson_mut_obj_add_strncpy(doc,parent,key,value.data(),value.size()));
}
void SourceDocument::number(Val* parent,const char* key,uint64_t value) const {
    allocated(yyjson_mut_obj_add_uint(doc,parent,key,value));
}
void SourceDocument::scalar(Val* parent,const char* key,double value) const {
    require(std::isfinite(value),"Nonfinite source property");
    allocated(yyjson_mut_obj_add_real(doc,parent,key,value));
}
void SourceDocument::floats(Val* parent,const char* key,std::span<const float> values) const {
    auto* list=array(parent,key);
    for (const auto value:values) {
        require(std::isfinite(value),"Nonfinite vector component");
        allocated(yyjson_mut_arr_add_real(doc,list,value));
    }
}
void SourceDocument::index(Val* list,uint64_t value) const {
    allocated(yyjson_mut_arr_add_uint(doc,list,value));
}
void SourceDocument::bind(Val* parent,const char* key,uint32_t texture) const {
    number(object(parent,key),"index",texture);
}
void SourceDocument::extension(const char* name,bool required) {
    if (!used) used=array(root,"extensionsUsed");
    if (usedNames.insert(name).second) allocated(yyjson_mut_arr_add_str(doc,used,name));
    if (required && requiredNames.insert(name).second) {
        if (!requiredList) requiredList=array(root,"extensionsRequired");
        allocated(yyjson_mut_arr_add_str(doc,requiredList,name));
    }
}
uint32_t SourceDocument::image(std::span<const uint8_t> data,std::string_view suffix) {
    const char* codec=suffix==".webp" ? "EXT_texture_webp" : suffix==".ktx2" ? "KHR_texture_basisu" :
                      suffix==".dds" ? "MSFT_texture_dds" : nullptr;
    require((codec || suffix==".png" || suffix==".jpg") && !data.empty(),
            "Expected a PNG, JPEG, WebP, Basis KTX2 or DDS texture");
    if (data.size()>content::detail::maxImage)
        throw std::invalid_argument("Texture exceeds "+std::to_string(content::detail::maxImageMiB)+" MiB");
    if (!images) images=array(root,"images");
    const auto id=uint32_t(yyjson_mut_arr_size(images));
    require(id<16381,"Too many external images");
    codecs.push_back(codec);
    const auto name="Texture-"+std::to_string(id)+std::string(suffix);
    platform::writeNew(folder/name,std::string_view(reinterpret_cast<const char*>(data.data()),data.size()));
    text(object(images),"uri",name);
    return id;
}

uint32_t SourceDocument::bindTexture(uint32_t imageIndex,bool clampU,bool clampV) {
    require(images && imageIndex<yyjson_mut_arr_size(images),"Missing source image");
    if (!textures) textures=array(root,"textures");
    const auto id=uint32_t(yyjson_mut_arr_size(textures));
    auto* texture=object(textures);
    if (const auto* codec=codecs.at(imageIndex)) {
        extension(codec,true);
        number(object(object(texture,"extensions"),codec),"source",imageIndex);
    } else number(texture,"source",imageIndex);
    if (clampU || clampV) {
        if (!samplers) samplers=array(root,"samplers");
        number(texture,"sampler",yyjson_mut_arr_size(samplers));
        auto* sampler=object(samplers);
        number(sampler,"wrapS",clampU ? 33071 : 10497);
        number(sampler,"wrapT",clampV ? 33071 : 10497);
    }
    return id;
}

namespace {
void requirePixels(size_t components,uint32_t width,uint32_t height) {
    require(width && height && width<=16384 && height<=16384 && uint64_t(width)*height<=64ull*1024*1024 &&
            components==size_t(width)*height*4,"Invalid source pixels");
}
}

uint32_t SourceDocument::png(std::span<const uint8_t> data,uint32_t width,uint32_t height) {
    requirePixels(data.size(),width,height);
    PngStorage buffersInUse;
    int count{};
    auto* encoded=stbi_write_png_to_mem(data.data(),int(width*4),int(width),int(height),4,&count);
    if (!encoded || count<=0) throw std::runtime_error("Failed to encode source pixels");
    return image({encoded,size_t(count)},".png");
}

uint32_t SourceDocument::png(std::span<const uint16_t> data,uint32_t width,uint32_t height) {
    requirePixels(data.size(),width,height);
    PngStorage buffersInUse;
    // The pinned PNG writer only accepts bytes. Reuse its deflater and
    // checksum code with 16-bit big-endian samples. The PNG Sub filter
    // predicts each byte separately from its counterpart one pixel back.
    int count{};
    auto* compressed=[&] {
        const size_t stride=1+size_t(width)*8;
        std::vector<uint8_t> filtered(stride*height);
        for (size_t y=0;y<height;++y) {
            auto* row=filtered.data()+stride*y;
            *row++=1;
            const auto* samples=data.data()+y*width*4;
            for (size_t j=0;j<size_t(width)*4;++j) {
                const auto a=samples[j];
                const uint16_t b=j>=4 ? samples[j-4] : 0;
                row[2*j]=uint8_t((a>>8)-(b>>8));
                row[2*j+1]=uint8_t(a-b);
            }
        }
        return stbi_zlib_compress(filtered.data(),int(filtered.size()),&count,stbi_write_png_compression_level);
    }();
    if (!compressed || count<=0) throw std::runtime_error("Failed to encode 16-bit source pixels");
    std::vector<uint8_t> encoded{137,80,78,71,13,10,26,10};
    encoded.reserve(size_t(count)+57);
    auto integer=[&](uint32_t value) {
        for (auto shift:{24,16,8,0}) encoded.push_back(uint8_t(value>>shift));
    };
    auto checksum=[&](size_t payload) {
        const auto n=4+payload;
        integer(stbiw__crc32(encoded.data()+encoded.size()-n,int(n)));
    };
    integer(13);
    encoded.insert(encoded.end(),{'I','H','D','R'});
    integer(width);
    integer(height);
    encoded.insert(encoded.end(),{16,6,0,0,0}); // RGBA16, non-interlaced
    checksum(13);
    integer(uint32_t(count));
    encoded.insert(encoded.end(),{'I','D','A','T'});
    encoded.insert(encoded.end(),compressed,compressed+count);
    checksum(size_t(count));
    integer(0);
    encoded.insert(encoded.end(),{'I','E','N','D'});
    checksum(0);
    return image(encoded,".png");
}

uint32_t SourceDocument::bufferView(std::span<const std::byte> data) {
    static_assert(std::endian::native==std::endian::little);
    require(!data.empty() && data.size()%4==0 && bytes<=content::detail::maxBinary &&
            data.size()<=content::detail::maxBinary-bytes,"Invalid or oversized geometry");
    const auto id=uint32_t(yyjson_mut_arr_size(views));
    auto* view=object(views);
    number(view,"buffer",0);
    number(view,"byteOffset",bytes);
    number(view,"byteLength",data.size());
    if (!binary.is_open())
        binary.open(platform::fileIoPath(folder/"Geometry.bin"),std::ios::binary|std::ios::noreplace);
    binary.write(reinterpret_cast<const char*>(data.data()),std::streamsize(data.size()));
    bytes+=data.size();
    return id;
}

uint32_t SourceDocument::accessor(std::span<const std::byte> data,uint32_t count,const char* type,uint32_t component,
                                  const glm::vec3* lower,const glm::vec3* upper) {
    require(count,"Invalid geometry count");
    const auto id=uint32_t(yyjson_mut_arr_size(accessors));
    auto* access=object(accessors);
    number(access,"bufferView",bufferView(data));
    number(access,"componentType",component);
    number(access,"count",count);
    text(access,"type",type);
    if (lower && upper) {
        floats(access,"min",{&lower->x,3});
        floats(access,"max",{&upper->x,3});
    }
    return id;
}

uint32_t SourceDocument::displacement(uint32_t count,std::span<const uint32_t> indices,
                                      std::span<const glm::vec3> values) {
    static_assert(sizeof(glm::vec3)==12);
    require(count && indices.size()==values.size() && values.size()<=count,"Invalid shape data");
    glm::vec3 low=values.size()==count ? values[0] : glm::vec3(0),high=low;
    for (size_t i=0;i<values.size();++i) {
        require(indices[i]<count && (!i || indices[i-1]<indices[i]),"Invalid shape index");
        low=glm::min(low,values[i]);
        high=glm::max(high,values[i]);
    }
    if (values.size()==count) return accessor(std::as_bytes(values),count,"VEC3",5126,&low,&high);
    if (values.size_bytes()+indices.size_bytes()>=size_t(count)*sizeof(glm::vec3)) {
        std::vector<glm::vec3> dense(count,glm::vec3(0));
        for (size_t i=0;i<values.size();++i) dense[indices[i]]=values[i];
        return accessor(std::as_bytes(std::span(dense)),count,"VEC3",5126,&low,&high);
    }
    const auto id=uint32_t(yyjson_mut_arr_size(accessors));
    auto* a=object(accessors);
    number(a,"componentType",5126);
    number(a,"count",count);
    text(a,"type","VEC3");
    floats(a,"min",{&low.x,3});
    floats(a,"max",{&high.x,3});
    if (!values.empty()) {
        auto* sparse=object(a,"sparse");
        number(sparse,"count",values.size());
        auto* rows=object(sparse,"indices");
        number(rows,"componentType",5125);
        number(rows,"bufferView",bufferView(std::as_bytes(indices)));
        number(object(sparse,"values"),"bufferView",bufferView(std::as_bytes(values)));
    }
    return id;
}

uint32_t SourceDocument::timeline(std::span<const float> times) {
    const auto id=accessor(std::as_bytes(times),uint32_t(times.size()),"SCALAR",5126);
    auto* entry=yyjson_mut_arr_get(accessors,id);
    floats(entry,"min",times.first(1));
    floats(entry,"max",times.last(1));
    return id;
}

Val* SourceDocument::primitive(Val* primitives,std::span<const Vertex> vertices,std::span<const uint32_t> indices,
                               uint32_t material,MeshTopology topology,bool hasUV) {
    require(!vertices.empty() && vertices.size()<=content::detail::maxBinary/sizeof(glm::vec3) &&
            indices.size()<=content::detail::maxBinary/sizeof(uint32_t) &&
            validElements(topology,uint32_t(indices.size())) &&
            std::ranges::all_of(indices,[&](auto index){ return index<vertices.size(); }),
            "Invalid source primitive or vertex index");
    static_assert(sizeof(glm::vec3)==12 && sizeof(glm::vec2)==8);
    const auto count=uint32_t(vertices.size());
    std::vector<glm::vec3> position(count),normal(unlitElements(topology) ? 0u : count);
    std::vector<glm::vec2> uv(hasUV ? count : 0u);
    glm::vec3 lower=vertices.front().position,upper=lower;
    for (uint32_t i=0;i<count;++i) {
        const auto& v=vertices[i];
        lower=glm::min(lower,v.position);
        upper=glm::max(upper,v.position);
        position[i]=v.position;
        if (!normal.empty()) normal[i]=v.normal;
        if (hasUV) uv[i]=v.uv;
    }
    auto* part=object(primitives);
    number(part,"material",material);
    if (topology!=MeshTopology::Triangles)
        number(part,"mode",elementWidth(topology)==1 ? 0u : 1u);
    auto* attributes=object(part,"attributes");
    number(attributes,"POSITION",accessor(std::as_bytes(std::span(position)),count,"VEC3",5126,&lower,&upper));
    if (!normal.empty()) number(attributes,"NORMAL",accessor(std::as_bytes(std::span(normal)),count,"VEC3",5126));
    if (hasUV) number(attributes,"TEXCOORD_0",accessor(std::as_bytes(std::span(uv)),count,"VEC2",5126));
    number(part,"indices",accessor(std::as_bytes(indices),uint32_t(indices.size()),"SCALAR",5125));
    return attributes;
}

SourceDocument::Maps SourceDocument::standardMaps(std::span<const uint8_t> color,uint32_t colorSide,
                                                  std::span<const uint8_t> surface,uint32_t surfaceSide) {
    require(surfaceSide && surfaceSide<=content::ImportOptions::maximumTextureSize && surface.size()==size_t(surfaceSide)*surfaceSide*4,
            "Invalid standard surface map");
    std::vector<uint8_t> normal(surface.begin(),surface.end()),packed(normal.size(),255);
    for (size_t p=0;p<normal.size();p+=4) {
        const auto x=normal[p]/127.5f-1.f,y=normal[p+1]/127.5f-1.f;
        normal[p+2]=uint8_t(128.f+127.f*std::sqrt(std::max(0.f,1.f-x*x-y*y)));
        normal[p+3]=255;
        packed[p+1]=surface[p+2];
        packed[p+2]=surface[p+3];
    }
    return {bindTexture(png(color,colorSide,colorSide)),bindTexture(png(packed,surfaceSide,surfaceSide)),
            bindTexture(png(normal,surfaceSide,surfaceSide))};
}

void SourceDocument::publish(const std::function<void(const std::filesystem::path&)>& finish) {
    auto* extensions=yyjson_mut_obj_get(root,"extensions");
    const bool components=yyjson_mut_obj_get(root,"cameras") ||
        (extensions && yyjson_mut_obj_get(extensions,"KHR_lights_punctual"));
    require(!published && (bytes || components) && yyjson_mut_arr_size(roots)>0,"An empty model cannot be published");
    if (bytes) {
        binary.close();
        auto* data=object(buffers);
        text(data,"uri","Geometry.bin");
        number(data,"byteLength",bytes);
    }
    // A static camera or light scene requires no buffer. glTF permits
    // omitted resource tables, but every present array must be nonempty.
    for (const auto* key:{"buffers","bufferViews","accessors","meshes","materials"})
        if (!yyjson_mut_arr_size(yyjson_mut_obj_get(root,key))) yyjson_mut_obj_remove_key(root,key);
    platform::writeNew(folder/"Source.gltf",scene::json::encode(doc,yyjson_mut_arr_size(nodes),96u<<20));
    if (finish) finish(folder);
    platform::publishNewDirectory(folder,target);
    published=true;
}

} // namespace cosmic::authoring

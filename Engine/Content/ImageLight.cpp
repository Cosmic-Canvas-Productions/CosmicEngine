#include "GltfReader.h"
#include "Images.h"
#include <yyjson.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <numbers>

namespace cosmic::content {
namespace {
using namespace detail;

// At import we verify each original face once, even when it is repeated
// at multiple positions. At playback expand the selected light only.
void unpack(const ImageLight& light,std::vector<uint32_t>* output,std::stop_token stop) {
    auto& header=light.header;
    require(header.authored() && light.id && light.faces.size()==size_t(header.mipCount)*6,
            "Incomplete image-based light");
    const auto words=header.radianceWords();
    if (output) output->resize(words);
    std::vector<float> row;
    std::set<std::array<uint8_t,32>> seen;
    size_t cursor{};
    for (size_t i=0;i<light.faces.size();++i) {
        checkStop(stop);
        const auto side=header.faceSize>>(i/6);
        const auto& face=light.faces[i];
        require(face.width==side && face.height==side && !face.encoded.empty(),
                "Invalid image-based light dimensions");
        if (!output && !seen.insert(face.encoded.digest().bytes).second) continue;
        row.resize(size_t(side)*side*3);
        decodeSkyFace({face.encoded.data(),face.encoded.size()},side,row,stop);
        for (size_t j=0;j<row.size();j+=3) {
            if (!(j%65536)) checkStop(stop);
            for (size_t c=0;c<3;++c) {
                const auto value=row[j+c];
                require(std::isfinite(value*header.intensity),"Image-based light exceeds the radiance range");
                if (output) (*output)[cursor++]=std::bit_cast<uint32_t>(value);
            }
            if (output) (*output)[cursor++]=std::bit_cast<uint32_t>(1.f);
        }
    }
}
} // namespace

void ImageLight::validate(std::stop_token stop) const { unpack(*this,nullptr,stop); }

void ImageLight::decode(std::vector<uint32_t>& rgba,std::stop_token stop) const {
    unpack(*this,&rgba,stop);
}

Digest ImageLight::identity() const {
    detail::Hasher hash;
    hash.field("Cosmic.ImageLight.v1");
    hash.scalar(id);
    hash.raw(&header,sizeof(header));
    for (const auto& face:faces) hash.field(face.encoded.digest());
    return hash.finish();
}

namespace detail {
namespace {
using Json=std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)>;

Json lighting(const cgltf_extension* extensions,size_t count) {
    Json result(nullptr,yyjson_doc_free);
    for (const auto& item:std::span(extensions,count)) {
        if (!item.name || std::string_view(item.name)!="EXT_lights_image_based") continue;
        require(!result && item.data,"Duplicate or invalid image-based light");
        result.reset(yyjson_read(item.data,std::strlen(item.data),0));
        require(result && yyjson_is_obj(yyjson_doc_get_root(result.get())),"Invalid image-based light record");
    }
    return result;
}

float scalar(yyjson_val* v) {
    const auto value=yyjson_get_num(v);
    require(yyjson_is_num(v) && std::isfinite(value) && std::abs(value)<=std::numeric_limits<float>::max(),
            "Invalid image-based light number");
    return float(value);
}

size_t indexOf(yyjson_val* v,size_t count) {
    // glTF permits zero fractional parts and exponent notation on integers.
    const auto n=yyjson_get_num(v);
    require(yyjson_is_num(v) && n>=0 && n<double(count) && n==std::trunc(n),
            "Missing or invalid image-based light reference");
    return size_t(n);
}

NativeImage faceImage(Gltf& gltf,size_t image,uint32_t side,Provenance& origin,std::stop_token stop) {
    auto src=gltf.image(gltf.data().images[image],origin);
    Blob storage;
    Bytes data;
    if (src.storage==Image::Storage::External) storage=gltf.files.read(src.file);
    else if (src.storage==Image::Storage::Base64) storage=base64(src.uri,true,stop);
    else {
        require(src.storage==Image::Storage::Embedded,"Missing environment image");
        storage=src.backing;
        data=src.embedded;
        if (!storage) {
            auto owner=std::make_shared<Snapshot>();
            auto part=data;
            owner->capture(data.size(),[&](char* out,size_t count) {
                std::memcpy(out,part.data(),count);
                part=part.subspan(count);
            },stop);
            storage=std::move(owner);
            data=bytes(*storage);
        }
    }
    require(bool(storage),"Missing image-based light face");
    if (data.empty()) data=bytes(*storage);
    const auto format=textureFormat(data);
    require((format==TextureFormat::Jpeg && (src.mime.empty() || src.mime=="image/jpeg")) ||
            (format==TextureFormat::Png && (src.mime.empty() || src.mime=="image/png")),
            "Incorrect image-based light format or MIME type");
    const auto [width,height]=textureExtent(data,stop);
    require(width==side && height==side,"Image-based light mip dimensions do not match");
    const auto key=storage->size()==data.size() ? storage->digest() : hash(data);
    return {side,side,{std::shared_ptr<const uint8_t>(storage,data.data()),data.size(),key}};
}

void coefficients(yyjson_val* values,Environment::Header& header) {
    require(yyjson_arr_size(values)==9,"Expected nine irradiance coefficients");
    // Real SH in increasing (l,m) order. The source already represents
    // irradiance. Convert to Lambertian radiance and the polynomial
    // evaluated by diffuseSky, without a second cosine convolution.
    constexpr double pi=std::numbers::pi_v<double>;
    const auto linear=std::sqrt(3/(4*pi))/pi;
    const auto mixed=std::sqrt(15/(4*pi))/pi;
    const double factor[]{.5/std::sqrt(pi)/pi,linear,linear,linear,
                          mixed,mixed,mixed,mixed/2,std::sqrt(5/(16*pi))/pi};
    // Shader order is 1, x, y, z, xy, yz, xz, x*x-y*y, 3*z*z-1.
    constexpr unsigned source[]{0,3,1,2,4,5,7,8,6};
    for (size_t i=0;i<9;++i) {
        auto* term=yyjson_arr_get(values,source[i]);
        require(yyjson_arr_size(term)==3,"Expected an RGB irradiance coefficient");
        for (int c=0;c<3;++c) {
            const auto v=float(scalar(yyjson_arr_get(term,c))*factor[i]);
            require(std::isfinite(v*header.intensity),"Irradiance is outside the lighting range");
            header.diffuse[i][c]=v;
        }
    }
}
} // namespace

namespace {
Json attachmentOf(const Gltf& gltf,std::optional<uint32_t> selection) {
    const auto& data=gltf.data();
    const auto* chosen=data.scene;
    if (selection) {
        require(*selection<data.scenes_count,"Selected lighting scene is missing");
        chosen=data.scenes+*selection;
    } else if (!chosen && data.scenes_count) chosen=data.scenes;
    return chosen ? lighting(chosen->extensions,chosen->extensions_count) : Json(nullptr,yyjson_doc_free);
}
} // namespace

bool hasImageLight(const Gltf& gltf,std::optional<uint32_t> selection) {
    return bool(attachmentOf(gltf,selection));
}

scene::AssetId readImageLight(Builder& output,Gltf& gltf,const Source& source) {
    const auto& data=gltf.data();
    auto attachment=attachmentOf(gltf,source.model ? source.model->sceneIndex : source.selectionScene);

    if (!attachment) {
        require(!source.imageLight,"The selected scene no longer supplies its image-based light");
        return 0;
    }
    auto document=lighting(data.data_extensions,data.data_extensions_count);
    require(bool(document),"Missing image-based light definitions");
    auto* lights=yyjson_obj_get(yyjson_doc_get_root(document.get()),"lights");
    const auto selected=indexOf(yyjson_obj_get(yyjson_doc_get_root(attachment.get()),"light"),yyjson_arr_size(lights));
    auto* light=yyjson_arr_get(lights,selected);
    ImageLight result;
    result.id=source.imageLight;
    if (!result.id) {
        // A persistent ID in the source recipe keeps placement settings
        // attached across changes in face bytes and scene names.
        for (const auto& entry:output.imageLights) result.id=std::max(result.id,entry.id);
        require(result.id!=UINT64_MAX,"Image light ID space exhausted");
        ++result.id;
    }
    auto& header=result.header;
    header.version=Environment::Header::authoredVersion;
    if (auto* intensity=yyjson_obj_get(light,"intensity")) {
        header.intensity=scalar(intensity);
        require(yyjson_get_num(intensity)>=0,"Negative image light intensity");
    }
    if (auto* rotation=yyjson_obj_get(light,"rotation")) {
        require(yyjson_arr_size(rotation)==4,"Expected an XYZW light rotation");
        for (int i=0;i<4;++i) header.rotation[i]=scalar(yyjson_arr_get(rotation,i));
        const auto magnitude=glm::length(glm::dvec4(header.rotation));
        require(std::abs(magnitude-1)<=gltfQuaternionTolerance,"Invalid light rotation");
        header.rotation=glm::vec4(glm::dvec4(header.rotation)/magnitude);
    }
    coefficients(yyjson_obj_get(light,"irradianceCoefficients"),header);
    auto* levels=yyjson_obj_get(light,"specularImages");
    header.mipCount=uint32_t(yyjson_arr_size(levels));
    header.faceSize=uint32_t(indexOf(yyjson_obj_get(light,"specularImageSize"),Environment::maxFaceSize+1));
    (void)header.radianceWords();
    Provenance origin;
    origin.files.push_back(gltf.file);
    for (uint32_t mip=0;mip<header.mipCount;++mip) {
        auto* faces=yyjson_arr_get(levels,mip);
        require(yyjson_arr_size(faces)==6,"Expected six faces in each prefiltered light mip");
        for (size_t face=0;face<6;++face) {
            checkStop(output.stop);
            const auto index=indexOf(yyjson_arr_get(faces,face),data.images_count);
            auto value=faceImage(gltf,index,header.faceSize>>mip,origin,output.stop);
            chargeImage(output.encodedBytes,value.encoded.size());
            result.faces.push_back(std::move(value));
        }
    }
    result.validate(output.stop);
    result.digest=result.identity();
    output.imageLights.push_back(std::move(result));
    return output.imageLights.back().id;
}

} // namespace detail
} // namespace cosmic::content

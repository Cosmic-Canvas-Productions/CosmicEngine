#pragma once

#include <ufbx.h>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace cosmic::authoring {
class SourceDocument;

struct FbxMorphSource {
    const ufbx_mesh& mesh;
    std::span<const ufbx_blend_channel* const> channels;
    std::span<const uint32_t> instances;
    uint32_t width{};
};
struct FbxGeometrySource {
    const ufbx_node& node;
    uint32_t target;
};
inline constexpr std::array fbxBarnDoors{"LeftBarnDoor","RightBarnDoor","TopBarnDoor","BottomBarnDoor"};
struct FbxLightSource {
    const ufbx_light& light;
    uint32_t target,index;
    const char* inner{};
    const char* outer{};
    bool profileCone{},animatedKind{};
    double colorScale=1;
};
double fbxColorScale(const ufbx_scene& source,const ufbx_element& element,const char* key,double peak);
bool fbxExtendedTint(const ufbx_scene& source,const ufbx_element& element,const char* key,uint32_t width);
double fbxLightColorScale(const ufbx_scene& source,const ufbx_light& lamp);
bool hasFbxGeometryTransform(const ufbx_node& node);
struct FbxTextureSource {
    std::vector<const ufbx_texture*> layers;
    std::string socket;
    double uvAngle{};
};
struct FbxMaterialSource {
    const ufbx_material* material{};
    uint32_t index{};
    const char* color{};
    const char* intensity{};
    const char* opacity{};
    const char* emission{};
    const char* power{};
    const char* luminance{};
    const char* specular{};
    const char* reflectivity{};
    const char* finish{};
    const char* metal{};
    const char* coat{};
    const char* coatFinish{};
    const char* transmission{};
    const char* ior{};
    const char* sheen{};
    const char* sheenColor{};
    const char* sheenFinish{};
    const char* film{};
    const char* filmDepth{};
    const char* filmIor{};
    const char* anisotropy{};
    const char* rotation{};
    std::array<double,3> base{},reflection{};
    double baseWeight{1},reflectionWeight{1};
    std::optional<std::array<float,3>> linearFallback;
    double alpha{1},emissionScale{1};
    double restPower{1},restLuminance{1};
    bool transparent{},phong{},gloss{},specGloss{},absolute{},unlit{};
    bool coatGloss{},filmDepthMap{},rotationMap{};
    std::vector<FbxTextureSource> textures;
    bool animated() const {
        return color || intensity || opacity || emission || power || luminance || specular || reflectivity ||
               finish || metal || coat || coatFinish || transmission || ior || sheen || sheenColor ||
               sheenFinish || film || filmDepth || filmIor || anisotropy || rotation || !textures.empty();
    }
};
FbxMaterialSource fbxMaterialSource(const ufbx_material& material,uint32_t index);
struct FbxAnimationFeatures {
    bool morphCurves{},transformCurves{};
};
FbxAnimationFeatures writeFbxAnimation(const ufbx_scene& source,SourceDocument& target,
    std::span<const FbxMorphSource> shapes,std::span<const FbxGeometrySource> geometryNodes,
    std::span<const FbxLightSource> lights,std::span<const FbxMaterialSource> surfaces,
    std::span<const uint32_t> scaleNodes,std::span<const uint8_t> precise,
    const std::function<void(std::string)>& warning);

} // namespace cosmic::authoring

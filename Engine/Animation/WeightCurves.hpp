#pragma once

#include <glm/mat3x3.hpp>
#include <array>
#include <cstdint>
#include <optional>
#include <memory>
#include <span>
#include <stop_token>
#include <utility>
#include <vector>

namespace cosmic::animation {

// Authoring-side scalar keys, including the time component of a weighted
// Bezier handle. Curves can share the stack's clock without sharing keys or
// interpolation modes. Handle offsets point toward the next key, so the
// left control point is (time-left.dx, value-left.dy).
enum class CurveMode : uint32_t { Hold, Next, Linear, Bezier };
enum class CurveOutside : uint32_t { Constant, Repeat, Mirror, Slope, Relative };
struct CurveEnd {
    CurveOutside mode{};
    int32_t repeats=-1;
};
struct CurveHandle { double dx{},dy{}; };
struct ScalarKey {
    double time{},value{};
    CurveMode mode=CurveMode::Linear;
    CurveHandle left{},right{};
};
struct ScalarCurve {
    double constant{};
    CurveEnd before{},after{};
    std::vector<ScalarKey> keys;
};
enum class CurveOperation : uint32_t { Replace, Add, Blend };
struct CurveLayer {
    CurveOperation op{};
    ScalarCurve value;
    ScalarCurve weight{1};
};
enum class TransformProperty : uint32_t {
    RotationOrder, Translation, Rotation, Scaling, ScalePivot, ScaleOffset,
    RotationPivot, RotationOffset, PreRotation, PostRotation,
    TranslationFactor, ScaleFactor, InheritedTranslation
};
struct TransformLayer {
    CurveOperation op{};
    bool compose{};
    std::array<ScalarCurve,3> axes;
    ScalarCurve weight{1};
};
// A connected driver may be composed in its own rotation order before
// its result is assigned to a different property on another FBX element.
enum class CurveComposition : uint32_t { AsProperty, Rotation, Scale };
struct TransformTrack {
    TransformProperty property{};
    std::array<double,3> rest{};
    std::vector<TransformLayer> layers;
    CurveComposition composition{};
    double order{};
    std::vector<CurveLayer> orderLayers;
};
struct WeightTransfer;
struct WeightDriver {
    double rest{};
    // Each entry is one target in source order. The undeformed pose
    // provides the implicit zero between negative and positive targets.
    std::vector<double> thresholds;
    std::vector<CurveLayer> layers;
    // A linked transform must be composed in full before extracting a
    // scalar lane. Deform percentages and visibility use X by default.
    std::optional<TransformTrack> connected;
    uint32_t axis{};
    std::shared_ptr<const WeightTransfer> transfer;
};

// Evaluate the source curves before applying the material conversion.
// An independent tint and gain can use different layer stacks, clocks
// and tangents. Multiplying their keys would lose the shape in between.
// A signed anisotropy changes the direction of the major axis at zero.
// Evaluate the sign after interpolation, then shift the angle in turns.
enum class CurveCombine : uint32_t { Single, Product, AnisotropyDirection };
enum class CurveResponse : uint32_t { Direct, PhongRoughness, InvertedRootPercent, Absolute };
struct WeightTransfer {
    CurveCombine combine{};
    CurveResponse response{};
    double gain{1},bias{};
    // Only the input and its layer stack are used. Nested transfers
    // are not allowed, keeping the per-lane operation count bounded.
    WeightDriver other;
};
struct WeightClip {
    double start{},end{},ticksPerSecond{};
    std::vector<WeightDriver> drivers;
};

// Compact little-endian data in Channel::curves. Validate once before
// sampling. Returns the actual number of scalar keys for the rig budget.
std::vector<uint8_t> encodeWeightCurves(const WeightClip& clip);
// Optional borrowed byte ranges for building an action identity, including
// each driver's complete threshold group and authored scalar curves.
struct WeightCurveLayout {
    struct Group {
        std::span<const uint8_t> bytes;
        uint32_t count;
    };
    std::span<const uint8_t> clock;
    std::vector<Group> groups;
};
uint32_t validateWeightCurves(std::span<const uint8_t> blob,uint32_t width,double duration,
                              WeightCurveLayout* layout=nullptr);
void sampleWeightCurves(std::span<const uint8_t> blob,double seconds,std::span<float> output);

// A transform uses the same scalar key format, with independent vector
// layers composed before applying pivots and coordinate system adjustments.
// Rotation angles are in degrees. RotationOrder uses XYZ, XZY, YZX, YXZ,
// ZXY, ZYX or the FBX spherical order. Quaternions store XYZW.
struct Local;
struct TransformClip {
    double start{},end{},ticksPerSecond{};
    bool rotationSpace=true;
    uint32_t mirrorAxis{}; // 0 is none, 1..3 is X..Z
    std::array<double,3> preTranslation{};
    std::array<double,4> preRotation{0,0,0,1},postRotation{0,0,0,1};
    double preScale=1,postScale=1,translationScale=1;
    std::vector<TransformTrack> tracks;
    // FBX scale compensation keeps the pivot offset on the placement
    // node and puts the final scale on a separate child.
    bool omitScale{};
};
// UV animation has the same source tracks as a local transform. Apply
// the inverse and the V conversions after evaluating all of the tracks,
// before projecting onto either the 2D origin or the two basis rows.
struct TextureFrame {
    std::array<double,4> basis;
    std::array<double,2> offset;
    TextureFrame(const glm::dmat3& inverse,const glm::dvec3& origin,double uvAngle);
};
bool textureCurves(std::span<const uint8_t> blob) noexcept;
// The optional raw scalar lane exchanges the input axes before mapping
// into the file texture. It shares the transform clock and layer semantics.
std::vector<uint8_t> encodeTextureCurves(const TransformClip& clip,double uvAngle,
                                        const WeightDriver* swapUV=nullptr);
// Texture groups map the incoming 2D coordinates before their child
// images. Project back to the UV plane after each individual transform.
struct TextureLayer {
    TransformClip placement;
    std::optional<WeightDriver> swapUV;
};
std::vector<uint8_t> encodeTextureLayers(std::span<const TextureLayer> outerToInner,double uvAngle);

std::vector<uint8_t> encodeTransformCurves(const TransformClip& clip);
uint32_t validateTransformCurves(std::span<const uint8_t> blob,double duration);
Local sampleTransformCurves(std::span<const uint8_t> blob,double seconds,glm::dmat3* basis=nullptr,
                            glm::dvec3* origin=nullptr);

// Signed scale extents for choosing the size of resources on nodes
// hidden by a zero rest scale. The input belongs to a validated rig.
// A layered track may return a conservative envelope of its drivers.
struct Channel;
glm::vec3 scaleReference(const Channel& channel,std::stop_token stop={});

// Scalar cubic range, optionally restricted to a subinterval in parameter space.
std::pair<double,double> rangeOfCubic(double a,double b,double c,double d,double first=0,double last=1);

} // namespace cosmic::animation

#include <Animation/WeightCurves.hpp>
#include <Animation/Rig.hpp>
#include "../AllocationProbe.hpp"

#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <utility>

namespace {
using namespace cosmic::animation;
void check(bool good,const char* why) {
    if (!good) throw std::runtime_error(why);
}
void reject(auto action) {
    try { action(); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("Invalid curve accepted");
}
WeightDriver& add(WeightClip& clip,std::vector<double> thresholds,std::vector<ScalarKey> keys) {
    auto& d=clip.drivers.emplace_back();
    d.thresholds=std::move(thresholds);
    d.layers.emplace_back().value.keys=std::move(keys);
    return d;
}
void mixed() {
    WeightClip clip{2,3,24000};
    add(clip,{1},{{2,-.25,CurveMode::Hold},{2.5,1.5,CurveMode::Next},{3,-1}});
    add(clip,{-1,-.25,.25,1},{{2,-1.75},{3,1.75}});
    auto& d=add(clip,{1},{{2,1},{3,2}});
    auto& addLayer=d.layers.emplace_back();
    addLayer.op=CurveOperation::Add;
    addLayer.value.constant=-1;
    addLayer.weight.keys={{2,0},{3,1}};
    auto& blend=d.layers.emplace_back();
    blend.op=CurveOperation::Blend;
    blend.value.constant=2;
    blend.weight.keys={{2,-1},{3,2}};
    const auto blob=encodeWeightCurves(clip);
    check(validateWeightCurves(blob,6,1)==11,"Incorrect curve budget");
    std::array<float,6> values{};
    const auto sample=[&](double t) {
        sampleWeightCurves(blob,t,values);
        return values;
    };
    check(sample(0)==std::array<float,6>{-.25f,2,-1,0,0,1},"Negative in-between extrapolation");
    check(sample(.5)==std::array<float,6>{1.5f,0,0,0,0,1.5f},"Exact edge and layer blend");
    check(sample(1)==std::array<float,6>{-1,0,0,-1,2,2},"Positive in-between extrapolation");
    check(sample(.5-1e-12)[0]==-.25f && sample(.5+1e-12)[0]==-1,"Lost hold boundary");
    check(sample(.46875)[2]==.4375f && sample(.53125)[3]==.4375f,"Implicit rest interval");
    for (size_t size=0;size<blob.size();++size)
        reject([&] { validateWeightCurves(std::span(blob).first(size),6,1); });
    reject([&] { validateWeightCurves(blob,5,1); });
    reject([&] { validateWeightCurves(blob,6,2); });
    reject([&] { sampleWeightCurves(blob,0,std::span(values).first(4)); });
    reject([&] { sample(std::numeric_limits<double>::quiet_NaN()); });
    auto extra=blob;
    extra.push_back(0);
    reject([&] { validateWeightCurves(extra,6,1); });
}

void cubic() {
    // The test chooses the Bezier parameter, computes both coordinates,
    // then samples by time. No reliance on a second root finder.
    WeightClip clip{0,1,24};
    add(clip,{1},{{0,-.5,CurveMode::Bezier,{},{.125,2.5}},
                 {1,.75,CurveMode::Linear,{.5,2.25},{}}});
    const auto blob=encodeWeightCurves(clip);
    std::array<float,1> value{};
    allocations=0;
    watching=true;
    for (unsigned i=0;i<=4096;++i) {
        const double t=double(i)/4096,s=1-t;
        const double time=3*s*t*(s*.125+t*.5)+t*t*t;
        const double weight=-.5*s*s*s+3*s*t*(2*s-1.5*t)+.75*t*t*t;
        sampleWeightCurves(blob,time,value);
        check(std::abs(value[0]-weight)<6e-8,"Weighted cubic timing changed");
    }
    watching=false;
    check(allocations==0,"Curve sampling allocated");
    auto& d=clip.drivers.front();
    d.thresholds={1,.5};
    reject([&] { encodeWeightCurves(clip); });
    d.thresholds={1};
    auto& a=d.layers[0].value.keys[0];
    a.right.dx=3;
    reject([&] { encodeWeightCurves(clip); });
    a.right.dx=0;
    a.value=std::numeric_limits<double>::infinity();
    reject([&] { encodeWeightCurves(clip); });
}

void coincident() {
    WeightClip clip{0,1,24};
    add(clip,{-1,-.5,-.5,.5,.5,1},{{0,-.5},{1,.5}});
    add(clip,{1,1},{{0,.5},{1,1.5}});
    const auto blob=encodeWeightCurves(clip);
    std::array<float,8> values{};
    sampleWeightCurves(blob,0,values);
    check(values==std::array<float,8>{0,1,0,0,0,0,.5f,0},"Wrong negative coincident threshold");
    sampleWeightCurves(blob,1,values);
    check(values==std::array<float,8>{0,0,0,0,1,0,0,0},"Wrong positive coincident threshold");
}

void connected() {
    // Ry(45) Rz(90) decomposes as XYZ(45,0,90) and ZYX(0,45,90).
    // Only the source object's changing rotation order distinguishes
    // these two deform percentages.
    WeightClip clip{0,1,24};
    auto& angle=clip.drivers.emplace_back();
    angle.thresholds={1};
    auto& rotation=angle.connected.emplace();
    rotation.property=TransformProperty::Rotation;
    rotation.composition=CurveComposition::Rotation;
    rotation.rest={0,45,0};
    rotation.orderLayers.emplace_back().value.keys={{0,0,CurveMode::Hold},{.5,5}};
    auto& spin=rotation.layers.emplace_back();
    spin.op=CurveOperation::Add;
    spin.compose=true;
    spin.axes[2].constant=90;
    auto& size=clip.drivers.emplace_back();
    size.thresholds={1};
    auto& scale=size.connected.emplace();
    scale.property=TransformProperty::Scaling;
    scale.rest={4,4,4};
    auto& factor=scale.layers.emplace_back();
    factor.op=CurveOperation::Add;
    factor.compose=true;
    factor.axes[0].constant=9;
    factor.weight.constant=.5;
    const auto blob=encodeWeightCurves(clip);
    WeightCurveLayout layout;
    check(validateWeightCurves(blob,2,1,&layout)==2 && layout.groups.size()==2 &&
          layout.clock.size()+layout.groups[0].bytes.size()+layout.groups[1].bytes.size()==blob.size(),
          "Connected property identity does not include every driver");
    for (size_t i=0;i<blob.size();++i)
        reject([&] { validateWeightCurves(std::span(blob).first(i),2,1); });
    std::array<float,2> values{};
    sampleWeightCurves(blob,0,values);
    check(values==std::array<float,2>{.45f,.12f},"Connected XYZ rotation or scale composition changed");
    sampleWeightCurves(blob,.5,values);
    check(std::abs(values[0])<1e-6f && values[1]==.12f,"Connected ZYX rotation changed");
    size.layers.emplace_back();
    reject([&] { encodeWeightCurves(clip); });
}

void textureExchange() {
    // Nonuniform scale and translation distinguish exchanging the input
    // axes from exchanging the result of the texture lookup.
    TransformClip clip{-2,-1,24000};
    clip.rotationSpace=false;
    clip.tracks.push_back({TransformProperty::Translation,{.25,-.5,0}});
    clip.tracks.push_back({TransformProperty::Scaling,{2,4,1}});
    const auto legacy=encodeTextureCurves(clip,0);
    check(textureCurves(legacy) && legacy[3]==1 && validateWeightCurves(legacy,2,1)==0,
          "Unexpected ordinary texture curve version");
    WeightDriver exchange;
    exchange.layers.emplace_back().value.keys={
        {-2,0,CurveMode::Hold},{-1.5,1,CurveMode::Hold},{-1,0}};
    const auto swapped=encodeTextureCurves(clip,0,&exchange);
    check(textureCurves(swapped) && swapped[3]==2 && validateWeightCurves(swapped,4,1)==3,
          "Texture swap keys omitted from budget");
    const auto at=[](const auto& data,double t,bool reverse) {
        std::array<float,2> offset{};
        std::array<float,4> basis{};
        sampleWeightCurves(data,t,offset);
        sampleWeightCurves(data,t,basis);
        // Input (U,V)=(.75,.125), stored as (U,1-V).
        const auto u=offset[0]+.75f*basis[0]+.875f*basis[1];
        const auto v=offset[1]+.75f*basis[2]+.875f*basis[3];
        check(u==(reverse ? -.0625f : .25f) && v==(reverse ? .6875f : .84375f),
              "Incorrect UV exchange order, offset or step boundary");
    };
    at(legacy,.5,false);
    at(swapped,.5-1e-12,false);
    at(swapped,.5,true);
    at(swapped,1-1e-12,true);
    at(swapped,1,false);
    // At zero depth, an oblique texture still has two valid axes. For
    // input (.75,.125,0), undo the translation, then 45 degrees around Z
    // and 30 around X. The animated UV exchange precedes both rotations.
    auto planar=clip;
    planar.tracks[0].rest={.125,-.25,.375};
    planar.tracks[1].rest={.5,2,0};
    planar.tracks.push_back({TransformProperty::Rotation,{30,0,45}});
    const auto tilted=encodeTextureCurves(planar,0,&exchange);
    for (double t:{0.,.5,1.}) {
        std::array<float,2> offset{};
        std::array<float,4> basis{};
        sampleWeightCurves(tilted,t,offset);
        sampleWeightCurves(tilted,t,basis);
        const auto u=offset[0]+.75f*basis[0]+.875f*basis[1];
        const auto v=offset[1]+.75f*basis[2]+.875f*basis[3];
        const auto expectedV=1.-((t==.5 ? 1. : -.25)*std::sqrt(3./8.)-.1875)/2.;
        check(std::abs(u-std::sqrt(2.))<1e-6 && std::abs(v-expectedV)<1e-6,
              "Zero depth collapsed a rotated texture placement");
    }
    for (auto axis:{0,1}) {
        auto collapsed=planar;
        collapsed.tracks[1].rest[axis]=0;
        const auto data=encodeTextureCurves(collapsed,0);
        std::array<float,4> basis{};
        sampleWeightCurves(data,0,basis);
        check(basis==std::array<float,4>{},"Invented a collapsed texture axis");
    }
    for (size_t size=0;size<swapped.size();++size)
        reject([&] { validateWeightCurves(std::span(swapped).first(size),4,1); });
    auto invalid=swapped;
    invalid.push_back(0);
    reject([&] { validateWeightCurves(invalid,2,1); });
    invalid=swapped;
    invalid[15]=255; // high byte of track length
    reject([&] { validateWeightCurves(invalid,4,1); });
    TransformClip parent{-2,-1,24000};
    parent.tracks.push_back({TransformProperty::Translation,{.5,.25,0}});
    parent.tracks.push_back({TransformProperty::Scaling,{1,1,0}});
    const std::array layers{TextureLayer{parent},TextureLayer{clip,exchange}};
    const auto nested=encodeTextureLayers(layers,0.);
    check(textureCurves(nested) && nested[3]==3 && validateWeightCurves(nested,4,1)==3,
          "Incorrect nested UV placement key count");
    allocations=0;
    watching=true;
    for (double t:{0.,.5,1.}) {
        std::array<float,2> offset{};
        std::array<float,4> basis{};
        sampleWeightCurves(nested,t,offset);
        sampleWeightCurves(nested,t,basis);
        const auto u=offset[0]+.75f*basis[0]+.875f*basis[1];
        const auto v=offset[1]+.75f*basis[2]+.875f*basis[3];
        check(u==(t==.5 ? -.1875f : 0.f) && v==(t==.5 ? .8125f : .90625f),
              "Incorrect layered UV order");
    }
    watching=false;
    check(allocations==0,"Texture placement sampling allocated");
    for (size_t size=0;size<nested.size();++size)
        reject([&] { validateWeightCurves(std::span(nested).first(size),4,1); });
    invalid=nested;
    invalid[12]=0; // layer count
    reject([&] { validateWeightCurves(invalid,2,1); });
    invalid=nested;
    invalid[23]=3; // a layer must be a placement, never a program
    reject([&] { validateWeightCurves(invalid,2,1); });
    // A final layered value just below one must not round up in FP32.
    auto& blend=exchange.layers.emplace_back();
    blend.op=CurveOperation::Blend;
    blend.value.constant=1.-1.e-10;
    at(encodeTextureCurves(clip,0,&exchange),.5,false);
    exchange.layers.clear();
    exchange.rest=1;
    at(encodeTextureCurves(clip,0,&exchange),0,true);
    exchange.rest=0;
    exchange.connected.emplace().property=TransformProperty::Scaling;
    exchange.connected->rest={0,-1,0};
    exchange.axis=1;
    at(encodeTextureCurves(clip,0,&exchange),0,true);
}

void textureAddresses() {
    using Field=TargetProperty;
    for (auto field:{Field::TextureOffset,Field::TextureScale,Field::TextureRotation,Field::TextureBasis}) {
        const auto width=field==Field::TextureBasis ? 4u : field==Field::TextureRotation ? 1u : 2u;
        for (uint32_t slot=0;slot<32;++slot) {
            const Parameter input{0,Field(uint32_t(field)+slot),1};
            check(input.valid()==(slot<Parameter::textureInputs) && !input.textureLayer() &&
                  input.textureField()==field && input.textureIndex()==slot && input.width()==width,
                  "Existing sampler target changed");
            for (auto step:{0u,1u,255u,256u,Parameter::layerSteps-1,Parameter::layerSteps}) {
                const Parameter operand{0,Parameter::layerTarget(field,slot,step),1};
                check(operand.valid()==(slot<Parameter::layerInputs && step<Parameter::layerSteps),
                      "Invalid texture layer target bounds");
                if (!operand.valid()) continue;
                check(operand.textureLayer() && operand.textureIndex()==slot && operand.layerStep()==step &&
                      operand.textureField()==field && operand.width()==width && operand.key()!=input.key(),
                      "Ambiguous texture layer target");
            }
        }
    }
    check(!Parameter{0,Field(Parameter::layerTag),1}.valid() &&
          !Parameter{0,Field(UINT32_MAX),1}.valid(),"Unknown texture layer marker");
}

void transforms() {
    TransformClip clip{2,3,24000};
    auto& track=clip.tracks.emplace_back();
    track.property=TransformProperty::Translation;
    auto& move=track.layers.emplace_back();
    move.axes[0].keys={{2,-.25,CurveMode::Next},{2.5,1.5,CurveMode::Hold},{3,-1}};
    move.axes[1].keys={{2,.25},{3,.75}};
    const auto simple=encodeTransformCurves(clip);
    check(validateTransformCurves(simple,1)==5,"Incorrect transform key count");
    check(sampleTransformCurves(simple,0).translation==glm::vec3(-.25,.25,0),"First local transform");
    check(sampleTransformCurves(simple,.5).translation==glm::vec3(1.5,.5,0),"Mixed translation keys");
    for (size_t i=0;i<simple.size();++i)
        reject([&] { validateTransformCurves(std::span(simple).first(i),1); });
    reject([&] { validateTransformCurves(simple,2); });
    reject([&] { validateWeightCurves(simple,1,1); });

    clip.tracks.clear();
    clip.tracks.push_back({TransformProperty::RotationPivot,{1,0,0}});
    auto& spin=clip.tracks.emplace_back();
    spin.property=TransformProperty::Rotation;
    auto& turn=spin.layers.emplace_back();
    turn.axes[2].keys={{2,0},{3,180}};
    const auto rotating=encodeTransformCurves(clip);
    const auto half=sampleTransformCurves(rotating,.5);
    check(glm::length(half.translation-glm::vec3(1,-1,0))<1e-6f,"Pivot transform changed");
    check(glm::length(half.rotation-glm::normalize(glm::vec4(0,0,1,1)))<1e-6f,"Missing rotation");
    clip.mirrorAxis=1;
    const auto mirrored=sampleTransformCurves(encodeTransformCurves(clip),.5);
    check(glm::length(mirrored.translation-glm::vec3(-1,-1,0))<1e-6f &&
          mirrored.rotation.z==-half.rotation.z,"Axis adjustment changed");
    clip.tracks.push_back({TransformProperty::Scaling,{1,2,-3}});
    clip.tracks.push_back({TransformProperty::ScaleFactor,{3,2,1}});
    const auto full=encodeTransformCurves(clip);
    allocations=0;
    watching=true;
    for (unsigned i=0;i<1000;++i)
        check(sampleTransformCurves(full,i/1000.).scale==glm::vec3(3,4,-3),"Inherited scale changed");
    watching=false;
    check(allocations==0,"Transform sampling allocated");
    clip.tracks.push_back({TransformProperty::Scaling,{1,1,1}});
    reject([&] { encodeTransformCurves(clip); });
}

void outside() {
    WeightClip clip{0,8,24};
    for (auto mode:{CurveOutside::Repeat,CurveOutside::Mirror,CurveOutside::Relative,CurveOutside::Slope}) {
        auto& curve=add(clip,{1},{{2,0,CurveMode::Linear,{},{.5,.25}},
                                 {4,1,CurveMode::Linear,{.5,.25},{}}}).layers[0].value;
        curve.before={mode,-1};
        curve.after={mode,2};
    }
    const auto blob=encodeWeightCurves(clip);
    std::array<float,4> values{};
    sampleWeightCurves(blob,.5,values);
    check(values==std::array<float,4>{.25f,.75f,-.75f,-.75f},"Pre-extrapolation mismatch");
    sampleWeightCurves(blob,4.5,values);
    check(values==std::array<float,4>{.25f,.75f,1.25f,1.25f},"Post-extrapolation mismatch");
    sampleWeightCurves(blob,8,values);
    check(values==std::array<float,4>{1,1,3,3},"Incorrect finite repeat end");
}
} // namespace

int main() try {
    mixed();
    cubic();
    outside();
    transforms();
    textureExchange();
    textureAddresses();
    coincident();
    connected();
    std::cout<<"Scalar curves, in-between shapes, connected layers and local transforms passed.\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}

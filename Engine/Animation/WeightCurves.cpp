#include "WeightCurves.hpp"
#include "Rig.hpp"
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace cosmic::animation {
namespace {
static_assert(std::endian::native==std::endian::little && sizeof(double)==8);
constexpr uint32_t version=0x01435743; // CWC, version 1
constexpr uint32_t textureVersion=0x01545543; // CUT, version 1
constexpr uint32_t textureSwapVersion=0x02545543; // CUT, version 2 with a swap lane
constexpr uint32_t textureLayerVersion=0x03545543; // CUT, version 3 with independent placements
constexpr size_t maxTextureLayers=257; // 256 parent groups and a file
constexpr uint32_t transformVersion=0x01544343; // CCT, version 1
constexpr size_t keyBytes=6*sizeof(double)+sizeof(uint32_t);

void check(bool valid,const char* message) {
    if (!valid) throw std::invalid_argument(message);
}
bool finiteValue(double value) {
    return std::isfinite(value) && std::abs(value)<=std::numeric_limits<float>::max();
}

struct Writer {
    std::vector<uint8_t> data;
    template<class T> void put(T value) {
        static_assert(sizeof(T)==4 || sizeof(T)==8);
        const auto offset=data.size();
        data.resize(offset+sizeof(T));
        std::memcpy(data.data()+offset,&value,sizeof(T));
    }
    void curve(const ScalarCurve& curve) {
        put(curve.constant);
        put(curve.before.mode);
        put(curve.before.repeats);
        put(curve.after.mode);
        put(curve.after.repeats);
        check(curve.keys.size()<=Rig::maxKeys,"Too many scalar keys");
        put(uint32_t(curve.keys.size()));
        for (const auto& k:curve.keys) {
            put(k.time);
            put(k.value);
            put(k.mode);
            put(k.left.dx);
            put(k.left.dy);
            put(k.right.dx);
            put(k.right.dy);
        }
    }
};

// All wire fields are tightly packed, with no reinterpretation of unaligned
// buffers as native C++ objects. The hot path skips directly over key arrays.
struct Reader {
    std::span<const uint8_t> data;
    std::span<const uint8_t> take(size_t bytes) {
        check(data.size()>=bytes,"Truncated morph curves");
        const auto field=data.first(bytes);
        data=data.subspan(bytes);
        return field;
    }
    template<class T> T get() {
        T result;
        std::memcpy(&result,take(sizeof(T)).data(),sizeof(T));
        return result;
    }
};

struct Clock {
    double start,end,rate;
    explicit Clock(Reader& reader,uint32_t expected=version) {
        check(reader.get<uint32_t>()==expected,"Unknown animation curve version");
        start=reader.get<double>();
        end=reader.get<double>();
        rate=reader.get<double>();
        check(finiteValue(start) && finiteValue(end) && end>=start && finiteValue(end-start) &&
              std::isfinite(rate) && rate>=1 && rate<=0x1p53 && std::floor(rate)==rate,
              "Invalid animation clock");
    }
    double position(double seconds) const {
        if (seconds<=0) return start;
        if (seconds>=float(end-start)) return end;
        return std::min(start+seconds,end);
    }
};

// Recover the Bezier parameter from the authored *time* handles. Newton
// iteration handles typical curves, while bracketing also covers flat
// derivatives and coincident handles.
double parameter(double first,double second,double time) {
    double left=0,right=1,t=time;
    for (unsigned i=0;i<64;++i) {
        const double s=1-t;
        const double x=3*s*t*(s*first+t*second)+t*t*t;
        const double error=x-time;
        if (error==0) break;
        if (error>0) right=t;
        else left=t;
        const double dx=3*(s*s*first+2*s*t*(second-first)+t*t*(1-second));
        const double next=dx>0 ? t-error/dx : left;
        t=next>left && next<right ? next : (left+right)*0.5;
        if (t==left || t==right) break;
    }
    return t;
}

struct Curve {
    double constant;
    CurveEnd before,after;
    uint32_t count;
    std::span<const uint8_t> data;
    explicit Curve(Reader& r)
        : constant(r.get<double>()),
          before{r.get<CurveOutside>(),r.get<int32_t>()},
          after{r.get<CurveOutside>(),r.get<int32_t>()},
          count(r.get<uint32_t>()),data(r.take(size_t(count)*keyBytes)) {}

    ScalarKey key(size_t i) const {
        Reader r{data.subspan(i*keyBytes,keyBytes)};
        return {r.get<double>(),r.get<double>(),r.get<CurveMode>(),
                {r.get<double>(),r.get<double>()},{r.get<double>(),r.get<double>()}};
    }
    void validate(uint32_t& keys) const {
        check(count<=Rig::maxKeys-keys && before.mode<=CurveOutside::Relative &&
              after.mode<=CurveOutside::Relative && finiteValue(constant),"Invalid scalar curve");
        keys+=count;
        ScalarKey prior{};
        for (size_t i=0;i<count;++i) {
            const auto v=key(i);
            check(finiteValue(v.time) && finiteValue(v.value) && v.mode<=CurveMode::Bezier &&
                  finiteValue(v.left.dx) && finiteValue(v.left.dy) &&
                  finiteValue(v.right.dx) && finiteValue(v.right.dy) && (!i || v.time>=prior.time),
                  "Invalid scalar curve key");
            if (i && prior.mode==CurveMode::Bezier && v.time>prior.time) {
                const double a=prior.right.dx,b=v.left.dx;
                const double delta=v.time-prior.time;
                check(a>=0 && b>=0 && a+b-std::sqrt(a*b)<=delta*(1+2*std::numeric_limits<float>::epsilon()),
                      "Non-monotone animation time handles");
            }
            prior=v;
        }
    }

    double within(double time) const {
        size_t first=0,last=count;
        while (first<last) {
            const auto mid=first+(last-first)/2;
            if (key(mid).time<=time) first=mid+1;
            else last=mid;
        }
        if (!first) return key(0).value;
        const auto a=key(first-1);
        if (first==count || a.time==time || a.mode==CurveMode::Hold) return a.value;
        const auto b=key(first);
        if (a.mode==CurveMode::Next) return b.value;
        // Match the native FBX key clock. A reciprocal followed by
        // multiplication can land exactly on a half turn where direct
        // division would select its other quaternion hemisphere.
        const double delta=b.time-a.time;
        const double reciprocal=1./delta;
        const auto relative=[&](double v){return std::isfinite(reciprocal) ? v*reciprocal : v/delta;};
        const double q=relative(time-a.time);
        if (a.mode==CurveMode::Linear) return (1-q)*a.value+q*b.value;
        const double t=parameter(relative(a.right.dx),1-relative(b.left.dx),q),s=1-t;
        return s*s*s*a.value+3*s*t*(s*(a.value+a.right.dy)+t*(b.value-b.left.dy))+t*t*t*b.value;
    }

    double evaluate(double time,double rate) const {
        if (!count) return constant;
        const auto first=key(0);
        if (count==1) return first.value;
        const auto last=key(count-1);
        if (time>=first.time && time<=last.time) return within(time);
        const bool pre=time<first.time;
        const auto edge=pre ? first : last;
        const auto end=pre ? before : after;
        if (end.mode==CurveOutside::Constant) return edge.value;
        if (end.mode==CurveOutside::Slope) {
            const auto handle=pre ? first.right : last.left;
            if (handle.dy==0) return edge.value;
            check(handle.dx!=0,"Vertical extrapolation tangent");
            return edge.value+(time-edge.time)*handle.dy/handle.dx;
        }
        // Repeat in the author's integer clock. Blending normalized phase
        // alone can move exact key hits onto the wrong side of a step.
        const double begin=std::round(first.time*rate),finish=std::round(last.time*rate);
        const double length=finish-begin;
        if (!end.repeats || length<1) return edge.value;
        const double elapsed=pre ? begin-time*rate : time*rate-finish;
        double iteration=std::floor(elapsed/length);
        double offset=elapsed-iteration*length;
        if (end.repeats>0 && iteration>=end.repeats) {
            iteration=end.repeats-1;
            offset=length;
        }
        if (end.mode==CurveOutside::Mirror && std::fmod(iteration,2.)==0) offset=length-offset;
        if (pre) offset=length-offset;
        const double result=within((begin+offset)/rate);
        const double increment=pre ? first.value-last.value : last.value-first.value;
        return end.mode==CurveOutside::Relative ? result+(iteration+1)*increment : result;
    }
};

using Vector=glm::dvec3;
// Keep the original marker for X. Layer counts cannot reach these
// sentinel values, including when reading an older curve payload.
constexpr uint32_t vectorDriver=UINT32_MAX;
constexpr uint32_t transferDriver=vectorDriver-3;
static_assert(Rig::maxChannels<transferDriver);
constexpr uint32_t compositionShift=30;
constexpr uint32_t layerMask=(1u<<compositionShift)-1;
static_assert(Rig::maxChannels<=layerMask);

void writeScalar(Writer& w,const ScalarCurve& curve,uint32_t& keys) {
    check(curve.keys.size()<=Rig::maxKeys-keys,"Excessive animation keys");
    keys+=uint32_t(curve.keys.size());
    w.curve(curve);
}
void writeLayers(Writer& w,const std::vector<CurveLayer>& layers,uint32_t& keys,uint32_t& budget) {
    check(layers.size()<=budget,"Too many scalar layers");
    budget-=uint32_t(layers.size());
    w.put(uint32_t(layers.size()));
    for (const auto& layer:layers) {
        w.put(layer.op);
        writeScalar(w,layer.value,keys);
        writeScalar(w,layer.weight,keys);
    }
}
void writeTrack(Writer& w,const TransformTrack& track,uint32_t& keys,uint32_t& budget) {
    check(track.layers.size()<=budget && track.composition<=CurveComposition::Scale,"Invalid vector layers");
    budget-=uint32_t(track.layers.size());
    w.put(track.property);
    for (double v:track.rest) w.put(v);
    w.put(uint32_t(track.layers.size())|(uint32_t(track.composition)<<compositionShift));
    if (track.composition==CurveComposition::Rotation) {
        w.put(track.order);
        writeLayers(w,track.orderLayers,keys,budget);
    } else check(track.order==0 && track.orderLayers.empty(),"Unexpected rotation driver");
    for (const auto& layer:track.layers) {
        w.put(uint32_t(layer.op)|(layer.compose ? 4u : 0u));
        for (const auto& c:layer.axes) writeScalar(w,c,keys);
        writeScalar(w,layer.weight,keys);
    }
}

// Saturation applies to layer opacity only. Deformation and transform
// values may be negative or exceed the usual authoring range.
double amountOf(double value) {
    return value>0.99999f ? 1 : std::max(0.,value);
}
double amountOf(const Curve& opacity,double time,double rate) {
    return amountOf(opacity.evaluate(time,rate));
}
double readLayers(Reader& reader,double rest,uint32_t layers,uint32_t& budget,
                  uint32_t* keys,double time,double rate) {
    check(layers<=budget && finiteValue(rest),"Invalid scalar layers");
    budget-=layers;
    double v=rest;
    for (uint32_t i=0;i<layers;++i) {
        const auto op=reader.get<CurveOperation>();
        check(op<=CurveOperation::Blend,"Unknown scalar layer");
        const Curve input(reader),opacity(reader);
        if (keys) {
            input.validate(*keys);
            opacity.validate(*keys);
        } else if (op==CurveOperation::Replace) v=input.evaluate(time,rate);
        else {
            const auto amount=amountOf(opacity,time,rate);
            v=v*(op==CurveOperation::Add ? 1 : 1-amount)+amount*input.evaluate(time,rate);
        }
    }
    check(std::isfinite(v),"Scalar curve overflow");
    return v;
}

struct ScaleMeasure;
Vector readTrack(Reader& reader,TransformProperty property,int order,uint32_t& budget,
                 uint32_t* keys,double time,double rate,const ScaleMeasure* measure=nullptr);

struct Driver {
    double rest;
    uint32_t size;
    std::span<const uint8_t> thresholds;
    uint32_t layers;
    explicit Driver(Reader& r)
        : rest(r.get<double>()),size(r.get<uint32_t>()),
          thresholds(r.take(size_t(size)*sizeof(double))),layers(r.get<uint32_t>()) {}

    double at(size_t index) const {
        return Reader{thresholds.subspan(index*sizeof(double))}.get<double>();
    }
    void validate(Reader& reader,uint32_t& keys,uint32_t& budget) const {
        check(size && finiteValue(rest),"Invalid morph driver");
        double last=-std::numeric_limits<double>::infinity();
        for (size_t i=0;i<size;++i) {
            const auto target=at(i);
            check(finiteValue(target) && target>=last,"Invalid in-between shape order");
            last=target;
        }
        sample(reader,budget,&keys,0,1);
    }
    static double input(Reader& reader,double initial,uint32_t count,uint32_t& budget,
                        uint32_t* keys,double time,double rate,bool raw=false) {
        if (count<vectorDriver-2) return readLayers(reader,initial,count,budget,keys,time,rate);
        const auto property=reader.get<TransformProperty>();
        check(finiteValue(initial) && (property==TransformProperty::Rotation || property==TransformProperty::Scaling),
              "Invalid connected curve driver");
        return (raw ? 1 : .01)*readTrack(reader,property,0,budget,keys,time,rate)[int(vectorDriver-count)];
    }
    double sample(Reader& reader,uint32_t& budget,uint32_t* keys,double time,double rate) const {
        if (layers!=transferDriver) return input(reader,rest,layers,budget,keys,time,rate);
        const auto combine=reader.get<CurveCombine>();
        const auto response=reader.get<CurveResponse>();
        const double gain=reader.get<double>(),bias=reader.get<double>();
        check(size==1 && at(0)==1 && combine<=CurveCombine::AnisotropyDirection && response<=CurveResponse::Absolute &&
              finiteValue(gain) && finiteValue(bias),"Invalid scalar curve operation");
        double value=input(reader,rest,reader.get<uint32_t>(),budget,keys,time,rate,true);
        if (combine!=CurveCombine::Single) {
            const double other=reader.get<double>();
            const double factor=input(reader,other,reader.get<uint32_t>(),budget,keys,time,rate,true);
            if (combine==CurveCombine::Product) value*=factor;
            else if (factor<0) value+=.25;
        }
        if (keys) return 0;
        if (response==CurveResponse::PhongRoughness)
            value=std::sqrt(std::sqrt(2./(std::max(0.,value)+2.)));
        else if (response==CurveResponse::InvertedRootPercent)
            value=std::max(0.,1.-std::sqrt(std::max(0.,value))*.1);
        else if (response==CurveResponse::Absolute) value=std::abs(value);
        const double output=bias+gain*value;
        check(finiteValue(output),"Scalar curve conversion overflow");
        return output;
    }
    double evaluate(Reader& reader,double time,double rate) const {
        uint32_t budget=Rig::maxChannels;
        return sample(reader,budget,nullptr,time,rate);
    }

    void project(double value,std::span<float> output) const {
        std::ranges::fill(output,0.f);
        if (value==0) return;
        // Insert an implicit rest shape at zero in the ordered thresholds,
        // then extrapolate beyond either end using the outermost interval.
        size_t first=0,last=size;
        while (first<last) {
            const size_t mid=(first+last)/2;
            if (at(mid)<0) first=mid+1;
            else last=mid;
        }
        const size_t zero=first;
        auto threshold=[&](size_t i) {return i==zero ? 0. : at(i-(i>zero));};
        auto write=[&](size_t i,double amount) {
            if (i==zero) return;
            check(finiteValue(amount),"Morph weight overflow");
            output[i-(i>zero)]=float(amount);
        };
        first=1;
        last=size;
        while (first<last) {
            const size_t mid=(first+last)/2;
            // Search away from rest. A repeated threshold is legitimate
            // when FullWeights was omitted. The key on the outward side
            // owns an exact tie. A zero-width final segment contributes 0.
            const auto v=threshold(mid);
            if (v<value || (v==value && value>0)) first=mid+1;
            else last=mid;
        }
        const auto a=threshold(first-1),b=threshold(first);
        if (a==b) return;
        write(first-1,(b-value)/(b-a));
        write(first,(value-a)/(b-a));
    }
};
void writeInput(Writer& w,const WeightDriver& d,uint32_t& keys,uint32_t& budget) {
    if (d.connected) {
        check(d.layers.empty(),"Mixed scalar and vector morph drivers");
        check(d.axis<3,"Invalid connected curve component");
        w.put(vectorDriver-d.axis);
        writeTrack(w,*d.connected,keys,budget);
    } else writeLayers(w,d.layers,keys,budget);
}

struct TextureProjection {
    double angle;
    std::span<const uint8_t> tracks,swap;
    explicit TextureProjection(Reader reader) {
        const auto tag=reader.get<uint32_t>();
        check(tag==textureVersion || tag==textureSwapVersion,"Invalid texture placement version");
        angle=reader.get<double>();
        check(finiteValue(angle),"Invalid UV rotation");
        if (tag==textureSwapVersion) {
            tracks=reader.take(reader.get<uint32_t>());
            swap=reader.data;
            check(!swap.empty(),"Missing UV swap lane");
        } else tracks=reader.data;
    }

    bool swapped(double seconds,uint32_t* keys=nullptr) const {
        if (swap.empty()) return false;
        Reader source{tracks},lane{swap};
        const Clock clock(source,transformVersion);
        const auto rest=lane.get<double>();
        uint32_t budget=Rig::maxChannels;
        const auto value=Driver::input(lane,rest,lane.get<uint32_t>(),budget,keys,
                                       clock.position(seconds),clock.rate,true);
        check(lane.data.empty(),"Trailing UV swap bytes");
        // FBX integer properties truncate after all layer blending. Keep
        // the double precision value until then, including at step edges.
        return std::abs(value)>=1.;
    }

    glm::dmat3 sample(double seconds) const {
        glm::dmat3 matrix;
        glm::dvec3 origin;
        sampleTransformCurves(tracks,seconds,&matrix,&origin);
        // A 2D texture may have zero depth. Complete its rotated normal
        // after pivot evaluation, as the importer does at rest. A missing
        // U or V axis still leaves the placement singular.
        if (matrix[2]==glm::dvec3(0.)) {
            const auto normal=glm::cross(matrix[0],matrix[1]);
            const auto length=glm::length(normal);
            if (length>0.) matrix[2]=normal/length;
        }
        auto inverse=std::abs(glm::determinant(matrix))<=std::sqrt(std::numeric_limits<double>::min()) ?
            glm::dmat3(0) : glm::inverse(matrix);
        const auto offset=-(inverse*origin);
        if (swapped(seconds)) std::swap(inverse[0],inverse[1]);
        inverse[0].z=inverse[1].z=0.;
        inverse[2]={offset.x,offset.y,1.};
        return inverse;
    }
};

// Walk a flat, length-delimited list. Nested programs are invalid, so
// validation and sampling have the same size bound and no recursion.
double visitTexture(std::span<const uint8_t> blob,auto visit) {
    Reader reader{blob};
    if (reader.get<uint32_t>()!=textureLayerVersion) {
        const TextureProjection layer(Reader{blob});
        visit(layer);
        return layer.angle;
    }
    const auto angle=reader.get<double>();
    const auto count=reader.get<uint32_t>();
    check(finiteValue(angle) && count>=2 && count<=maxTextureLayers,"Invalid texture layer count or rotation");
    for (uint32_t i=0;i<count;++i) {
        const TextureProjection layer(Reader{reader.take(reader.get<uint32_t>())});
        check(layer.angle==0.,"Unexpected child UV rotation");
        visit(layer);
    }
    check(reader.data.empty(),"Trailing texture layers");
    return angle;
}
} // namespace

std::vector<uint8_t> encodeWeightCurves(const WeightClip& clip) {
    Writer w;
    w.put(version);
    w.put(clip.start);
    w.put(clip.end);
    w.put(clip.ticksPerSecond);
    uint32_t width=0,keys=0,budget=Rig::maxChannels;
    const auto input=[&](const WeightDriver& d) { writeInput(w,d,keys,budget); };
    for (const auto& d:clip.drivers) {
        check(!d.thresholds.empty() && d.thresholds.size()<=Rig::maxWeights-width &&
              d.layers.size()<=budget,"Too many morph drivers or layers");
        width+=uint32_t(d.thresholds.size());
        w.put(d.rest);
        w.put(uint32_t(d.thresholds.size()));
        for (const auto target:d.thresholds) w.put(target);
        if (!d.transfer) {
            input(d);
            continue;
        }
        const auto& transfer=*d.transfer;
        w.put(transferDriver);
        w.put(transfer.combine);
        w.put(transfer.response);
        w.put(transfer.gain);
        w.put(transfer.bias);
        input(d);
        if (transfer.combine!=CurveCombine::Single) {
            check(!transfer.other.transfer,"Nested scalar operations");
            w.put(transfer.other.rest);
            input(transfer.other);
        }
    }
    validateWeightCurves(w.data,width,float(clip.end-clip.start));
    return std::move(w.data);
}

TextureFrame::TextureFrame(const glm::dmat3& inverse,const glm::dvec3& origin,double uvAngle) {
    // M maps source UV to texture coordinates. Both the vertex streams
    // and images are V-flipped. Undo the stream's optional planar rotation
    // before applying F M F, where F(u,v) = (u,1-v).
    const auto c=std::cos(uvAngle),s=std::sin(uvAngle);
    const auto x=inverse[0],y=inverse[1];
    basis={c*x.x-s*y.x,-s*x.x-c*y.x,-c*x.y+s*y.y,s*x.y+c*y.y};
    offset={y.x+origin.x,1-y.y-origin.y};
}

bool textureCurves(std::span<const uint8_t> blob) noexcept {
    uint32_t tag{};
    if (blob.size()>=sizeof(tag)) std::memcpy(&tag,blob.data(),sizeof(tag));
    return tag==textureVersion || tag==textureSwapVersion || tag==textureLayerVersion;
}

std::vector<uint8_t> encodeTextureCurves(const TransformClip& clip,double uvAngle,const WeightDriver* swapUV) {
    check(finiteValue(uvAngle),"Invalid UV rotation");
    const auto tracks=encodeTransformCurves(clip);
    Writer w;
    w.put(swapUV ? textureSwapVersion : textureVersion);
    w.put(uvAngle);
    if (swapUV) {
        check(tracks.size()<=UINT32_MAX && !swapUV->transfer,"Invalid UV swap driver");
        w.put(uint32_t(tracks.size()));
    }
    w.data.insert(w.data.end(),tracks.begin(),tracks.end());
    if (swapUV) {
        uint32_t keys=0,budget=Rig::maxChannels;
        w.put(swapUV->rest);
        writeInput(w,*swapUV,keys,budget);
        validateWeightCurves(w.data,2,float(clip.end-clip.start));
    }
    return std::move(w.data);
}

std::vector<uint8_t> encodeTextureLayers(std::span<const TextureLayer> layers,double uvAngle) {
    check(!layers.empty() && layers.size()<=maxTextureLayers,"Invalid texture layer count");
    const auto encode=[](const TextureLayer& layer,double angle) {
        return encodeTextureCurves(layer.placement,angle,layer.swapUV ? &*layer.swapUV : nullptr);
    };
    if (layers.size()==1) return encode(layers.front(),uvAngle);
    Writer w;
    w.put(textureLayerVersion);
    w.put(uvAngle);
    w.put(uint32_t(layers.size()));
    for (const auto& layer:layers) {
        const auto bytes=encode(layer,0.);
        check(bytes.size()<=UINT32_MAX,"Texture layer exceeds the curve storage limit");
        w.put(uint32_t(bytes.size()));
        w.data.insert(w.data.end(),bytes.begin(),bytes.end());
    }
    const auto& clock=layers.front().placement;
    validateWeightCurves(w.data,2,float(clock.end-clock.start));
    return std::move(w.data);
}

uint32_t validateWeightCurves(std::span<const uint8_t> blob,uint32_t width,double duration,
                              WeightCurveLayout* layout) {
    Reader reader{blob};
    if (textureCurves(blob)) {
        check(!layout && (width==2 || width==4),"Invalid UV projection");
        uint32_t keys=0;
        visitTexture(blob,[&](const TextureProjection& projection) {
            const auto used=validateTransformCurves(projection.tracks,duration);
            check(used<=Rig::maxKeys-keys,"Excessive texture layer keys");
            keys+=used;
            projection.swapped(0,&keys);
        });
        return keys;
    }
    const Clock clock(reader);
    check(width && width<=Rig::maxWeights && duration==float(clock.end-clock.start),
          "Wrong morph curve count or duration");
    if (layout) {
        layout->clock=blob.first(blob.size()-reader.data.size());
        layout->groups.clear();
    }
    uint32_t keys=0,budget=Rig::maxChannels;
    while (width) {
        const auto start=reader.data;
        const Driver d(reader);
        check(d.size<=width,"Excessive morph target count");
        d.validate(reader,keys,budget);
        if (layout) layout->groups.push_back({start.first(start.size()-reader.data.size()),d.size});
        width-=d.size;
    }
    check(reader.data.empty(),"Trailing morph curve bytes");
    return keys;
}

void sampleWeightCurves(std::span<const uint8_t> blob,double seconds,std::span<float> output) {
    Reader reader{blob};
    if (textureCurves(blob)) {
        check(output.size()==2 || output.size()==4,"Invalid UV projection");
        glm::dmat3 mapping(1.);
        bool first=true;
        const auto angle=visitTexture(blob,[&](const TextureProjection& projection) {
            const auto next=projection.sample(seconds);
            mapping=first ? next : next*mapping;
            first=false;
        });
        const TextureFrame frame(mapping,mapping[2],angle);
        const auto* values=output.size()==2 ? frame.offset.data() : frame.basis.data();
        for (size_t i=0;i<output.size();++i) {
            check(finiteValue(values[i]),"Invalid UV mapping");
            output[i]=float(values[i]);
        }
        return;
    }
    const Clock clock(reader);
    check(std::isfinite(seconds) && !output.empty(),"Invalid morph sample");
    const auto time=clock.position(seconds);
    while (!output.empty()) {
        const Driver d(reader);
        check(d.size && d.size<=output.size(),"Invalid morph output length");
        const auto value=d.evaluate(reader,time,clock.rate);
        d.project(value,output.first(d.size));
        output=output.subspan(d.size);
    }
    check(reader.data.empty(),"Incomplete morph output");
}

namespace {
using Rotation=glm::dquat;
constexpr int orders[][3]={{0,1,2},{0,2,1},{1,2,0},{1,0,2},{2,0,1},{2,1,0}};

Vector vector(Reader& reader) {
    Vector result{};
    for (int i=0;i<3;++i) {
        result[i]=reader.get<double>();
        check(finiteValue(result[i]),"Invalid transform component");
    }
    return result;
}
Rotation quaternion(Reader& reader) {
    const auto xyz=vector(reader);
    const auto w=reader.get<double>();
    check(std::abs(glm::dot(xyz,xyz)+w*w-1)<1e-8,"Invalid transform adjustment quaternion");
    return Rotation(w,xyz);
}
int orderOf(Vector order) {
    return order.x>=0 && order.x<7 ? int(order.x) : 0;
}
// A collapsed parent can put a child on a handedness boundary. Keep
// the source Hamilton product order when composing the local rotations.
Rotation composeRotation(Rotation a,Rotation b) {
    return {a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z,
            a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y,
            a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
            a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w};
}

Rotation rotate(Vector angles,int order=0) {
    if (order==6) return Rotation(1,0,0,0);
    // Expand the half-angle products in XYZ component order. Swapping
    // two applied axes changes the sign of their cross term.
    const auto [a,b,c]=orders[order];
    int rank[3];
    rank[a]=0;
    rank[b]=1;
    rank[c]=2;
    const auto h=angles*(std::numbers::pi/360.);
    const double cx=std::cos(h.x),cy=std::cos(h.y),cz=std::cos(h.z);
    const double sx=std::sin(h.x),sy=std::sin(h.y),sz=std::sin(h.z);
    return {cx*cy*cz+((a+1)%3==b ? 1 : -1)*sx*sy*sz,
            cy*cz*sx+(rank[2]<rank[1] ? 1 : -1)*cx*sy*sz,
            cx*cz*sy+(rank[0]<rank[2] ? 1 : -1)*cy*sx*sz,
            cx*cy*sz+(rank[1]<rank[0] ? 1 : -1)*cz*sx*sy};
}

// Convert back to the layer's Euler order so a subsequent component-wise
// operation sees the same axes. At a pole the first applied angle is zero.
Vector angles(Rotation q,int order) {
    if (order==6) return Vector(0);
    const auto [a,b,c]=orders[order];
    const auto m=glm::mat3_cast(q);
    const double sign=(a+1)%3==b ? 1. : -1.;
    const double sine=-sign*m[a][c];
    Vector result(0);
    if (std::abs(sine)<0.999999999) {
        result[a]=std::atan2(sign*m[b][c],m[c][c]);
        result[b]=std::asin(sine);
        result[c]=std::atan2(sign*m[a][b],m[a][a]);
    } else {
        result[b]=std::copysign(std::numbers::pi/2,sine);
        result[c]=std::atan2(sine*m[c][b],sign*sine*m[c][a]);
    }
    return glm::degrees(result);
}

double power(double v,double exponent) {
    if (exponent<=0) return 1;
    if (exponent>=1) return v;
    return std::copysign(std::pow(std::abs(v),exponent),v);
}

// Independent clock domains can overlap a clip only partially. Bound the
// actual scalar segments, including peaks between weighted Bezier keys.
struct Range {
    double low{},high{};
    void include(double value) {
        low=std::min(low,value);
        high=std::max(high,value);
    }
    double signedPeak() const { return -low>high ? low : high; }
};
struct ScaleMeasure {
    const Clock& clock;
    std::stop_token stop;
    Range range(const Curve& curve) const {
        const double first=curve.evaluate(clock.start,clock.rate);
        Range out{first,first};
        if (curve.count<2 || clock.end==clock.start) return out;
        out.include(curve.evaluate(clock.end,clock.rate));
        auto a=curve.key(0);
        const auto last=curve.key(curve.count-1);
        // Relative repeats add a fixed offset per cycle. The first and
        // farthest offsets enclose all complete and partial repeats.
        Range offset{};
        bool repeat{};
        const auto expand=[&](CurveEnd end,double elapsed,double delta) {
            if (elapsed<=0 || !end.repeats || end.mode==CurveOutside::Constant ||
                end.mode==CurveOutside::Slope) return;
            const double length=std::round(last.time*clock.rate)-std::round(a.time*clock.rate);
            if (length<1) return;
            repeat=true;
            if (end.mode!=CurveOutside::Relative) return;
            double count=std::floor(elapsed/length)+1;
            if (end.repeats>0) count=std::min(count,double(end.repeats));
            offset.include(count*delta);
        };
        expand(curve.before,std::round(a.time*clock.rate)-clock.start*clock.rate,a.value-last.value);
        expand(curve.after,clock.end*clock.rate-std::round(last.time*clock.rate),last.value-a.value);
        const auto include=[&](double v){out.include(v+offset.low);out.include(v+offset.high);};
        for (size_t i=1;i<curve.count;++i) {
            if (!(i&4095) && stop.stop_requested()) throw std::runtime_error("Scale measurement cancelled");
            const auto b=curve.key(i);
            if (repeat || (a.time<=clock.end && b.time>=clock.start)) {
                if (repeat || a.time>=clock.start) include(a.value);
                if (repeat || b.time<=clock.end) include(b.value);
                const double dt=b.time-a.time;
                if (dt>0 && a.mode==CurveMode::Bezier) {
                    const auto u=[&](double t) {
                        return parameter(a.right.dx/dt,1-b.left.dx/dt,(t-a.time)/dt);
                    };
                    const auto [low,high]=rangeOfCubic(a.value,a.value+a.right.dy,b.value-b.left.dy,b.value,
                        !repeat && a.time<clock.start ? u(clock.start) : 0.,
                        !repeat && b.time>clock.end ? u(clock.end) : 1.);
                    include(low);
                    include(high);
                }
            }
            a=b;
        }
        return out;
    }
};

// Enclose layers in one pass over their source keys. Replaying a full
// transform at every key would cost keys times layers on sparse stacks.
Vector measureLayers(const ScaleMeasure& measure,Reader& reader,Vector v,uint32_t layers,bool rotation,int order) {
    std::array<Range,3> extent{};
    for (int j=0;j<3;++j) extent[j]={v[j],v[j]};
    for (uint32_t i=0;i<layers;++i) {
        if (!(i&4095) && measure.stop.stop_requested()) throw std::runtime_error("Scale measurement cancelled");
        const auto flags=reader.get<uint32_t>();
        const auto op=CurveOperation(flags&3);
        const bool compose=bool(flags&4),add=op==CurveOperation::Add;
        std::array<Range,3> input;
        for (auto& axis:input) axis=measure.range(Curve(reader));
        const Curve opacity(reader);
        if (op==CurveOperation::Replace) {
            extent=input;
            continue;
        }
        const auto layer=measure.range(opacity);
        const double low=amountOf(layer.low),high=amountOf(layer.high);
        if (!high) continue;
        if (compose && rotation) {
            // A linked Euler driver may feed a scale. With varying inputs
            // its composed principal angles must stay within a half turn.
            Vector a,b;
            bool varies=low!=high;
            for (int j=0;j<3;++j) {
                a[j]=extent[j].low;
                b[j]=input[j].low;
                varies|=a[j]!=extent[j].high || b[j]!=input[j].high;
            }
            if (varies) extent.fill({-180,180});
            else {
                const auto x=rotate(a,order),y=rotate(b,order);
                const auto r=angles(add ? x*glm::slerp(Rotation(1,0,0,0),y,low) : glm::slerp(x,y,low),order);
                for (int j=0;j<3;++j) extent[j]={r[j],r[j]};
            }
            continue;
        }
        for (int j=0;j<3;++j) {
            const auto prior=extent[j];
            Range result{std::numeric_limits<double>::infinity(),-std::numeric_limits<double>::infinity()};
            for (const double a:{prior.low,prior.high}) for (const double b:{input[j].low,input[j].high})
                for (const double weight:{low,high}) {
                    const double keep=add ? 1 : 1-weight;
                    result.include(compose ? power(a,keep)*power(b,weight) : a*keep+b*weight);
                    // Signed power is discontinuous at exponent zero.
                    // Enclose the interior limit as well as the endpoint.
                    if (compose && !weight && b<0) result.include(-a);
                    if (compose && !keep && a<0 && low<1) result.include(-b);
                }
            extent[j]=result;
        }
    }
    for (int j=0;j<3;++j) v[j]=extent[j].signedPeak();
    return v;
}

Vector readTrack(Reader& reader,TransformProperty property,int order,uint32_t& budget,
                 uint32_t* keys,double time,double rate,const ScaleMeasure* measure) {
    using P=TransformProperty;
    using C=CurveComposition;
    Vector v=vector(reader);
    const auto tag=reader.get<uint32_t>();
    const auto composition=C(tag>>compositionShift);
    const auto layers=tag&layerMask;
    check(layers<=budget && composition<=C::Scale,"Invalid transform layers");
    budget-=layers;
    if (composition==C::Rotation) {
        const double rest=reader.get<double>();
        const uint32_t count=reader.get<uint32_t>();
        order=orderOf(Vector(readLayers(reader,rest,count,budget,keys,time,rate),0,0));
    }
    const bool rotation=composition==C::Rotation || (composition==C::AsProperty && property==P::Rotation);
    if (measure && (property==P::Scaling || property==P::ScaleFactor))
        return measureLayers(*measure,reader,v,layers,rotation,order);
    const bool scale=composition==C::Scale || (composition==C::AsProperty &&
        (property==P::Scaling || property==P::ScaleFactor || property==P::TranslationFactor ||
         property==P::InheritedTranslation));
    for (uint32_t i=0;i<layers;++i) {
        const auto flags=reader.get<uint32_t>();
        const auto op=CurveOperation(flags&3);
        const bool compose=bool(flags&4);
        check(flags<=6 && op<=CurveOperation::Blend && (!compose || rotation || scale),"Invalid transform layer");
        Vector input{};
        for (int axis=0;axis<3;++axis) {
            const Curve axisCurve(reader);
            if (keys) axisCurve.validate(*keys);
            else input[axis]=axisCurve.evaluate(time,rate);
        }
        const Curve opacity(reader);
        if (keys) {
            opacity.validate(*keys);
            continue;
        }
        if (op==CurveOperation::Replace) {
            v=input;
            continue;
        }
        const bool add=op==CurveOperation::Add;
        const double amount=amountOf(opacity,time,rate);
        if (compose && rotation) {
            const auto a=rotate(v,order),b=rotate(input,order);
            const Rotation identity{1,0,0,0};
            v=angles(add ? a*glm::slerp(identity,b,amount) : glm::slerp(a,b,amount),order);
        } else if (compose) {
            for (int axis=0;axis<3;++axis)
                v[axis]=power(v[axis],add ? 1 : 1-amount)*power(input[axis],amount);
        } else v=v*(add ? 1 : 1-amount)+input*amount;
    }
    return v;
}

struct Transform {
    uint32_t flags,mirror;
    Vector offset;
    Rotation before,after;
    double pre,post,units;
    uint32_t count;
    explicit Transform(Reader& reader)
        : flags(reader.get<uint32_t>()),mirror(reader.get<uint32_t>()),offset(vector(reader)),
          before(quaternion(reader)),after(quaternion(reader)),
          pre(reader.get<double>()),post(reader.get<double>()),units(reader.get<double>()),
          count(reader.get<uint32_t>()) {
        check(flags<=3 && mirror<=3 && finiteValue(pre) && finiteValue(post) &&
              finiteValue(units) && pre && post && units && count && count<=Rig::maxChannels,
              "Invalid transform adjustment");
    }
};
struct Channels {
    using P=TransformProperty;
    std::array<Vector,size_t(P::InheritedTranslation)+1> value{};
    Channels() {
        value.fill(Vector(0));
        (*this)[P::Scaling]=(*this)[P::TranslationFactor]=(*this)[P::ScaleFactor]=
            (*this)[P::InheritedTranslation]=Vector(1);
    }
    Vector& operator[](P p) { return value[size_t(p)]; }

    void read(Reader& reader,const Transform& transform,double time,double rate,uint32_t* keys,
              const ScaleMeasure* measure=nullptr) {
        uint32_t seen=0,budget=Rig::maxChannels;
        for (uint32_t t=0;t<transform.count;++t) {
            const auto p=reader.get<P>();
            check(p<=P::InheritedTranslation && (!t || p!=P::RotationOrder),"Invalid transform property");
            const auto bit=1u<<uint32_t(p);
            const bool factor=p==P::TranslationFactor || p==P::ScaleFactor || p==P::InheritedTranslation;
            check(factor || !(seen&bit),"Duplicate local transform property");
            seen|=bit;
            const auto order=orderOf((*this)[P::RotationOrder]);
            if (measure && !(t&4095) && measure->stop.stop_requested())
                throw std::runtime_error("Scale measurement cancelled");
            const auto v=readTrack(reader,p,order,budget,keys,time,rate,measure);
            if (factor) (*this)[p]*=v;
            else (*this)[p]=v;
        }
        check(reader.data.empty(),"Trailing transform bytes");
    }
    Local local(const Transform& t,glm::dmat3* basis,glm::dvec3* origin) {
        const auto scale=(*this)[P::Scaling];
        Rotation r,localBasis;
        if (t.flags&1) {
            const auto before=rotate((*this)[P::PreRotation]);
            const auto spin=rotate((*this)[P::Rotation],orderOf((*this)[P::RotationOrder]));
            const auto after=glm::conjugate(rotate((*this)[P::PostRotation]));
            const auto apply=[&](Rotation q) { return composeRotation(before,composeRotation(spin,q)); };
            r=apply(after);
            localBasis=t.after==Rotation(1,0,0,0) ? r : apply(composeRotation(after,t.after));
        } else {
            r=rotate((*this)[P::Rotation]);
            localBasis=composeRotation(r,t.after);
        }

        const Vector scaleOffset=(*this)[P::ScaleOffset]+(*this)[P::ScalePivot]*(Vector(1)-scale);
        const auto pivot=(*this)[P::RotationPivot];
        const Vector swivel=pivot+r*(scaleOffset-pivot)+(*this)[P::RotationOffset];
        const Vector translation=(*this)[P::Translation]*(*this)[P::TranslationFactor];
        Vector p=t.before*(t.offset+translation+swivel)*(t.pre*t.units);
        // Inherit the parent's complete scale after pivot compensation.
        // Older clips retain their pre-pivot TranslationFactor behavior.
        p*=(*this)[P::InheritedTranslation];
        const Vector s=(t.flags&2) ? Vector(1) : scale*t.post*t.pre*(*this)[P::ScaleFactor];
        r=composeRotation(t.before,localBasis);
        if (t.mirror) {
            p[t.mirror-1]*=-1;
            for (int i=0;i<3;++i) if (uint32_t(i+1)!=t.mirror) r[i]*=-1;
        }
        for (int i=0;i<3;++i)
            check(finiteValue(p[i]) && finiteValue(s[i]),"Invalid sampled translation or scale");
        check(std::abs(glm::dot(r,r)-1)<1e-6,"Invalid sampled rotation");
        if (basis) {
            *basis=glm::mat3_cast(r);
            for (int i=0;i<3;++i) (*basis)[i]*=s[i];
        }
        if (origin) *origin=p;
        return {glm::vec3(p),glm::vec4(r.x,r.y,r.z,r.w),glm::vec3(s)};
    }
};
} // namespace

std::vector<uint8_t> encodeTransformCurves(const TransformClip& clip) {
    Writer w;
    check(clip.tracks.size()<=Rig::maxChannels,"Too many transform tracks");
    w.put(transformVersion);
    w.put(clip.start);
    w.put(clip.end);
    w.put(clip.ticksPerSecond);
    w.put(uint32_t(clip.rotationSpace)|(clip.omitScale ? 2u : 0u));
    w.put(clip.mirrorAxis);
    for (double v:clip.preTranslation) w.put(v);
    for (double v:clip.preRotation) w.put(v);
    for (double v:clip.postRotation) w.put(v);
    w.put(clip.preScale);
    w.put(clip.postScale);
    w.put(clip.translationScale);
    w.put(uint32_t(clip.tracks.size()));
    uint32_t keys=0,budget=Rig::maxChannels;
    for (const auto& track:clip.tracks) writeTrack(w,track,keys,budget);
    validateTransformCurves(w.data,float(clip.end-clip.start));
    return std::move(w.data);
}

uint32_t validateTransformCurves(std::span<const uint8_t> blob,double duration) {
    Reader reader{blob};
    const Clock clock(reader,transformVersion);
    check(duration==float(clock.end-clock.start),"Wrong transform duration");
    const Transform t(reader);
    uint32_t keys=0;
    Channels().read(reader,t,0,clock.rate,&keys);
    return keys;
}

Local sampleTransformCurves(std::span<const uint8_t> blob,double seconds,glm::dmat3* basis,glm::dvec3* origin) {
    Reader reader{blob};
    const Clock clock(reader,transformVersion);
    const Transform transform(reader);
    check(std::isfinite(seconds),"Invalid transform time");
    Channels channels;
    channels.read(reader,transform,clock.position(seconds),clock.rate,nullptr);
    return channels.local(transform,basis,origin);
}

glm::vec3 scaleReference(const Channel& c,std::stop_token stop) {
    const auto cancelled=[&] {
        if (stop.stop_requested()) throw std::runtime_error("Scale measurement cancelled");
    };
    cancelled();
    if (c.interpolation==Interpolation::TransformCurves) {
        Reader reader{c.curves};
        const Clock clock(reader,transformVersion);
        const Transform t(reader);
        if (t.flags&2) return glm::vec3(1);
        const ScaleMeasure measure{clock,stop};
        Channels channels;
        channels.read(reader,t,clock.start,clock.rate,nullptr,&measure);
        using P=TransformProperty;
        return glm::vec3(channels[P::Scaling]*t.post*t.pre*channels[P::ScaleFactor]);
    }
    const bool cubic=c.interpolation==Interpolation::Cubic;
    check(c.property==Property::Scale && !c.times.empty() && c.values.size()==c.times.size()*(cubic ? 3 : 1),
          "Expected a scale channel");
    glm::vec3 result(0);
    for (size_t key=0;key<c.times.size();++key) {
        if (!(key&4095)) cancelled();
        const size_t j=cubic ? 3*key+1 : key;
        for (int axis=0;axis<3;++axis) {
            double peak=c.values[j][axis];
            if (key && cubic) {
                const double dt=(double(c.times[key])-c.times[key-1])/3;
                const double a=c.values[j-3][axis];
                const auto [low,high]=rangeOfCubic(a,a+dt*c.values[j-2][axis],peak-dt*c.values[j-1][axis],peak);
                peak=-low>high ? low : high;
            }
            if (std::abs(peak)>std::abs(result[axis])) result[axis]=float(peak);
        }
    }
    return result;
}

} // namespace cosmic::animation

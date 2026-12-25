#include "Pane.slang"
#include "Coverage.slang"
#include "MaterialScatter.slang"
#ifdef COSMIC_RAY_QUERY
#include "Trace.slang"
#endif

#include "Medium.slang"
#include "CameraColor.slang"
#include "SolarDisk.slang"

#include "PointSource.slang"

[[vk::binding(3, 0)]] SamplerCube<float4> radiance;
[[vk::binding(4, 0)]] Sampler2D<float4> response;
[[vk::binding(5, 0)]] StructuredBuffer<float4> physicalSH;
[[vk::binding(6, 0)]] Sampler2D<float4> cloudBeam;
[[vk::binding(7, 0)]] Sampler2D<float4> weatherDome;

float rayReach() { return grid[0].cameraClip.w; }
bool parallelCamera() { return grid[0].cameraClip.z > 0; }
float3 cameraForward() { return grid[0].cameraAxis.xyz; }
float cameraDepth(float3 p) { return dot(grid[0].cameraAxis,float4(p,1)); }
float3 towardCamera(float3 eye, float3 p) {
    return parallelCamera() ? -cameraForward() : normalize(eye-p);
}
// In parallel projection each pixel starts at a distinct point on the
// eye plane. Perspective pixels share an origin and diverge instead.
float3 pixelOrigin(float3 eye, float4 point) {
    if (!parallelCamera()) return eye;
    float3 p = point.xyz / point.w;
    return p - cameraForward()*cameraDepth(p);
}
float3 pixelDirection(float3 eye, float4 point) {
    return parallelCamera() ? cameraForward() : normalize(point.xyz-eye*point.w);
}
// Axial clip distances measured along a potentially off-axis ray.
float2 cameraInterval(float3 forward, float3 direction) {
    return grid[0].cameraClip.xy / max(1e-6,dot(forward,direction));
}
float displayedDepth(float z) {
    return log2(1 + z)/log2(1 + grid[0].cameraClip.y);
}

float pathBeam(float3 p, float3 direction, float maximum) {
    return beamTransmittance(p, direction, maximum, grid[0].fogCenter.xyz, grid[0].medium);
}

static const float pi = 3.14159265;
float3 exposed(float3 luminance) {
    return cameraColor(luminance * grid[0].photometry.z);
}

float3 solarAxis() { return grid[0].solar.xyz; }
float sourceSine() { return grid[0].solar.w; }
float sourceCap() { return grid[0].solarColor.w; }
float3 solarTint() { return grid[0].solarColor.rgb; }

// Integrals over the solar disk clipped to one horizon. Return the
// projected cosine integral and projected disk area, each scaled by
// pi. The caller only evaluates this for a partially visible disk.
float2 sunSegment(float t, float r) {
    float u = t/r, r2 = r*r;
    float angle = acos(clamp(-u*sqrt((1-r2)/(1-t*t)),-1,1));
    float q2 = max(0,(1-u*u)/(1-r2));
    float q = sqrt(q2);
    // x = r*q <= tan(0.2). Expand (x - atan(x))/x^3 to avoid
    // subtracting nearly equal terms for the physical solar radius.
    float x2 = r2*q2;
    float term = 1.0/3 - x2*(1.0/5 - x2*(1.0/7 - x2/9));
    float area = angle + u*q*(1-x2*term);
    float flux = t*angle + r*q*(1-q2*term);
    return float2(flux,area);
}

// Card shadows already exclude samples below the shading normal.
// Camera shadows are geometric so they can be filtered across normal
// maps. Approximate the overlap of two clipped disks by the smaller
// segment. Equal normals and a fully exposed face both give the exact
// unshadowed diffuse integral in the limit of enough visibility rays.
float sunCosine(float t, float face = -1) {
    float r = sourceSine();
    if (t >= r) return saturate(t);
    if (t <= -r) return 0;
    float2 segment = sunSegment(t,r);
    float area = segment.y;
    if (face >= r) area = pi;
    else if (face > t) area = sunSegment(face,r).y;
    return clamp(segment.x/max(area,1e-5),0,t+r);
}

float3 turnSky(float3 v, float sign) {
    float2 cs = grid[0].skyFrame.xy * float2(1, sign);
    return float3(v.x*cs.x - v.z*cs.y, v.y, v.z*cs.x + v.x*cs.y);
}

float3 rotateSky(float3 v, float sign) {
    // The editable yaw turns the entire environment in world space.
    // Invert it first on lookup, then invert the source orientation.
    float3 q = sign * float3(grid[0].diffuse[0].w,grid[0].diffuse[1].w,grid[0].diffuse[2].w);
    if (sign < 0) v = turnSky(v, sign);
    v += 2 * cross(q, cross(q,v) + grid[0].diffuse[3].w * v);
    return sign > 0 ? turnSky(v, sign) : v;
}

float3 skyLookup(float3 v, float roughness) {
    float mip = roughness * grid[0].diffuse[4].w;
    return radiance.SampleLevel(rotateSky(v, -1), mip).rgb * grid[0].skyColor.rgb;
}



// Moving cloud attenuation and an animated solar orbit both need the
// solar term separated from stationary emitter irradiance.
bool variableSun() { return grid[0].skyFrame.w == 2; }

float weatherTransmission(float3 p) {
    if (grid[0].skyColor.w <= 0) return 1;
    float3 q = rotateSky(p-grid[0].cloudRegion.xyz,-1);
    float3 sun = solarAxis();
    float2 offset = float2(q.z,q.y*length(sun.xz)-q.x*sun.y)/grid[0].cloudRegion.w;
    float edge=saturate((1-max(abs(offset.x),abs(offset.y)))*16);
    return lerp(1,cloudBeam.SampleLevel(offset*.5+.5,0).r,edge);
}

// The camera can sample the full sky without double filtering through
// the prefiltered reflection cube. Its grade and horizon are the same.
float3 visibleSky(float3 direction) {
    if (grid[0].skyColor.w > 0) {
        float3 v = rotateSky(direction,-1);
        float4 factors = physicalSH[10];
        float angle = asin(clamp(v.y,-1,1));
        if (angle > factors.w) {
            float u = atan2(v.z,v.x)/(2*pi);
            float h = (angle-factors.w)/(0.5*pi-factors.w);
            return weatherDome.SampleLevel(float2(u,h),0).rgb * factors.rgb;
        }
    }
    return skyLookup(direction,0);
}

float3 solarRadiance(float3 origin) {
    return solarTint() * (grid[0].photometry.x * weatherTransmission(origin) / (pi * sourceSine() * sourceSine()));
}

float3 diskRadiance(float3 origin, float3 direction) {
    float3 radial = cross(solarAxis(), direction);
    float r2 = sourceSine() * sourceSine();
    if (dot(direction, solarAxis()) <= 0 || dot(radial, radial) > r2) return 0;
    return solarRadiance(origin);
}

struct SkyPixel {
    float3 background;
    float disk;
    float sampledDisk;
};

SkyPixel skyPixel(float2 uv, float2 texel, float4x4 viewProjection) {
    float2 ndc = uv * 2 - 1;
    float3 forward = cameraForward();
    if (parallelCamera()) {
        SkyPixel constantSky;
        constantSky.background = visibleSky(forward)*grid[0].photometry.y;
        float3 radial = cross(solarAxis(),forward);
        constantSky.disk = dot(solarAxis(),forward) > 0 && dot(radial,radial) <= sourceSine()*sourceSine() ? 1 : 0;
        constantSky.sampledDisk = constantSky.disk;
        return constantSky;
    }
    float2 jitter = float2(dot(forward, viewProjection[0].xyz), dot(forward, viewProjection[1].xyz));
    float3 right = viewProjection[0].xyz - jitter.x * forward;
    float3 down = viewProjection[1].xyz - jitter.y * forward;
    // Keep analytic energy for the clear sky and subpixel highlights.
    right /= dot(right,right);
    down /= dot(down,down);
    float3 ray = forward + ndc.x*right + ndc.y*down;
    SkyPixel sky;
    sky.background = visibleSky(normalize(ray)) * grid[0].photometry.y;
    sky.disk = 0;
    sky.sampledDisk = 0;
    if (grid[0].photometry.x > 0) {
        float3 dx = 2*texel.x*right, dy = 2*texel.y*down;
        sky.disk = solarCoverage(solarAxis(),sourceSine(),ray,dx,dy);
        sky.sampledDisk = sky.disk;
        if (sky.disk > 0 && sky.disk < 1) {
            // At a silhouette estimate the disk at the same pinhole
            // direction as the raster sample. Small disks may be missed
            // for a whole jitter cycle, so blend in only as they resolve.
            float3 d = ray - jitter.x*right - jitter.y*down;
            float3 radial = cross(solarAxis(),d);
            float r2 = sourceSine()*sourceSine()*dot(d,d);
            float radius = sqrt(r2/max(dot(dx,dx),dot(dy,dy)));
            float visible = dot(radial,radial) <= r2 ? 1 : 0;
            sky.sampledDisk = lerp(sky.disk,visible,smoothstep(.5,1.5,radius));
        }
    }
    return sky;
}

float4 exposeSky(SkyPixel sky, float3 eye) {
    if (sky.disk > 0) sky.background += solarRadiance(eye)*sky.disk;
    return float4(exposed(sky.background),grid[0].cameraClip.y);
}

float4 skyRadiance(float2 uv, float2 texel, float4x4 viewProjection, float3 eye) {
    return exposeSky(skyPixel(uv,texel,viewProjection),eye);
}

bool atmosphereEnabled() { return grid[0].skyFrame.w != 0; }

float3 skyCoefficient(uint index) {
    if (atmosphereEnabled()) return physicalSH[index].rgb * physicalSH[9].w;
    return grid[0].diffuse[index].rgb;
}

float3 diffuseSky(float3 n) {
    // Third-order real harmonics, cosine kernel and 1/pi integrated at import.
    n = rotateSky(n, -1);
    return grid[0].skyColor.rgb * max(0.0, skyCoefficient(0)
        + skyCoefficient(1) * n.x + skyCoefficient(2) * n.y + skyCoefficient(3) * n.z
        + skyCoefficient(4) * (n.x*n.y) + skyCoefficient(5) * (n.y*n.z)
        + skyCoefficient(6) * (n.x*n.z) + skyCoefficient(7) * (n.x*n.x - n.y*n.y)
        + skyCoefficient(8) * (3*n.z*n.z - 1));
}

// Authored dielectric layer. The clearcoat normal and roughness are
// independent of both the substrate and weather-driven water film.
struct SurfaceLayer {
    float3 normal;
    float amount;
    float rough;
    float transmission;
    float ior;
    float4 throughTint; // independent transmission filter and reflection loss mode
    float4 sheen, anisotropy, iridescence, diffuseTransmission;
    float4 absorption;
    float4 scatter; // linear multi-scatter color, strength
    float scatterAnisotropy;
    float retroreflection; // Blend of the base reflection lobes at this shading point
    bool volume; // Authored thickness factor, independent of the sampled distance
    uint boundary;
    float thickness, dispersion;
};

struct SurfaceBRDF {
    float3 n, v, f0, diffuse;
    float edgeLoss; // 1 - Fresnel reflectance at grazing incidence
    float2 dielectric; // max F0 and 1 + authored dielectric strength
    float nv, alphaSquared;
    float3 filmBase;
    float4 filmDielectric;
    float3 coat;
    float wet;
    float2 weave; // fiber mixture and transmission control (leaf q when fiber fraction is zero)
    SurfaceLayer clear;
};

#include "Microfacet.slang"
#include "Film.slang"
#include "Sheen.slang"
#include "Emitters.slang"

[noinline]
float3 evaluateDirect(SurfaceBRDF s, float3 l, float cap = 0) {
    float3 dry;
    [branch] if (thinSheet(s)) dry=sharpResponse(s,l,cap) + broadProjected(s,l)/pi;
    else dry=evaluateDry(s,l,cap);
    [branch] if (s.wet > 0) dry = lerp(dry,evaluateFilm(s,l,cap),s.wet);
    [branch] if (s.clear.amount > 0)
        dry = lerp(dry,evaluateSingle(clearLobe(s),l,cap),clearWeight(s.clear,s.v));
    return dry;
}

#include "SurfaceScatter.slang"
#ifndef COSMIC_RAY_QUERY
#include "EmitterProjection.slang"
#endif
#include "NearEmitters.slang"
#if defined(COSMIC_VOXEL) && !defined(COSMIC_RAY_QUERY)
#include "Standard/LampVisibility.slang"
#endif

uint lightCell(float3 p, float4x4 viewProjection) {
    float4 clip = mul(viewProjection, float4(p,1));
    float2 uv = saturate(clip.xy * (0.5 / clip.w) + 0.5);
    float4 clusterInfo = grid[0].clusters;
    uint2 dims = uint2(clusterInfo.xy);
    uint2 cell = min(uint2(uv * clusterInfo.xy), dims - 1);
    float depth = parallelCamera() ? cameraDepth(p)-clusterInfo.w :
                                   log2(max(clip.w,clusterInfo.w)/clusterInfo.w);
    uint slice = uint(clamp(depth*clusterInfo.z,0.0,15.0));
    return (slice * dims.y + cell.y) * dims.x + cell.x;
}

[noinline]
float3 localLightPage(SurfaceBRDF s,float3 p,uint page,uint2 mask,float3 face,float2 rotation,
                      bool shadows,uint shadowSamples,bool lampsOnly) {
#if defined(COSMIC_VOXEL) && !defined(COSMIC_RAY_QUERY)
    LampVisibility occlusion = lampVisibility(p,face,shadows && !lampsOnly && any(mask),page);
    uint refined = 0;
#endif
    NearEmitters nearby = (NearEmitters)0;
    bool useDirections = shadows;
#ifndef COSMIC_RAY_QUERY
    // Keep the interactive raster integrator for lit views. Pair the
    // lamps diagnostic with the exact directional visibility proposal.
    useDirections = lampsOnly && rasterLightSamples == 0;
#endif
    float3 result = 0;
    [loop] for (uint word = 0; word < 2; ++word) {
        uint bits = mask[word];
        while (bits != 0) {
            uint index = 64*page + 32*word + firstbitlow(bits);
            bits &= bits - 1;
            PointSource light = sourceAt(index);
#if defined(COSMIC_VOXEL) && !defined(COSMIC_RAY_QUERY)
            float coverage = castsShadows(light) ? occlusion.fraction(index&63u) : 1;
            // Fully occluded sources may still contribute their shadow tint.
            if (coverage==0 && !any(light.shadowFog.rgb>0)) continue;
            if (meshSource(light)) { light.intensityRadius.rgb *= coverage; light.textureScale *= coverage; }
#endif
            if (light.directional != 0) {
                float3 toward = light.positionRange.xyz;
                float3 normal = dot(face,face) > 0 ? face : s.n;
                if (!sideMatches(s,normal,toward)) continue;
                float3 incident = light.intensityRadius.rgb * directionalWeight(light,p) * pathBeam(p,toward,light.positionRange.w);
#ifdef COSMIC_RAY_QUERY
                if (shadows && castsShadows(light))
                    incident *= shadowResponse(light.shadowFog.rgb,
                        beamColor(rayStart(p,incidentFace(normal,toward)),toward,light.positionRange.w));
#elif defined(COSMIC_VOXEL)
                incident *= shadowResponse(light.shadowFog.rgb,coverage);
#endif
                result += incident * (s.alphaSquared > 0 ? evaluateDirect(s,toward)
                                                        : s.diffuse*(saturate(dot(s.n,toward))/pi));
                continue;
            }
            float3 delta = light.positionRange.xyz - p;
            float d2 = dot(delta, delta);
            if (useDirections && nearEmitter(light,p)) {
                nearby.includeLight(index,light);
                continue;
            }
            if (outsideSource(light,d2) || (lacksDirection(light,d2) && !meshSource(light))) continue;
            if (meshSource(light)) {
                d2 = max(d2,1e-12);
                if (!any(light.intensityRadius.rgb > 0)) continue;
                float r = light.intensityRadius.w;
                if (!thinSheet(s) && (dot(face,delta) < -r || topCosine(s,delta) < -r)) continue;
                uint count = 24;
                float full = 1;
#ifndef COSMIC_RAY_QUERY
                if (rasterLightSamples > 0) count = rasterLightSamples;
                else if (!lampsOnly && light.textureScale<=0) {
                    EmitterProjection fit = projectionAt(index);
                    if (fit.tail.w > 0) {
                        full = quadratureBlend(s,face,r,delta,d2);
                        if (full < 1) result += (1-full)*projectedDirect(s,face,light,fit,p,delta);
                        if (full <= 0) continue;
                    }
                    // A receiver beside the shell can see a large part of
                    // the hemisphere through a tiny patch of physical area.
                    if (r*r > .235*d2) {
                        float nearWeight = smoothstep(.235,.52,r*r/d2);
                        if (light.triangles <= 512)
                            result += nearWeight * panelDirect(s,face,light,p,fit);
                        else result += nearWeight * densePanel(s,face,light,fit,p);
                        full *= 1-nearWeight;
                        if (full <= 0) continue;
                    }
                    count = 48;
                }
#endif
                float2 offset = frac((index+1)*float2(0.75487766,0.56984029));
                for (uint j = 0; j < count; ++j) {
                    MeshSample m = sampleEmitter(light,p,emitterSequence(j,count,offset));
                    if (m.pdf <= 0 || !sideMatches(s,face,m.direction)) continue;
#ifdef COSMIC_RAY_QUERY
                    if (shadows && !emitterVisible(rayStart(p,incidentFace(face,m.direction)),m)) continue;
#endif
                    result += m.light*evaluateDirect(s,m.direction)*(full*pathBeam(p,m.direction,m.reach)/count);
                }
                continue;
            }
            float radius = light.intensityRadius.w;
            bool cone = spotSource(light);
            if (cone && spotImportance(light,delta*rsqrt(d2),min(1.0,radius*rsqrt(d2))) <= 0) continue;
#if defined(COSMIC_VOXEL) && !defined(COSMIC_RAY_QUERY)
            if (d2>0 && coverage > .01 && coverage < .99 && refined < 4) {
                coverage = refineLampEdge(coverage,p,face,delta,d2,radius);
                ++refined;
            }
            light.intensityRadius.rgb *= shadowResponse(light.shadowFog.rgb,coverage);
#endif
#ifndef COSMIC_RAY_QUERY
            // A small apparent disk wholly inside a spot's plateau
            // has the same radiance as an omnidirectional lamp. The
            // chord bound encloses every direction across the disk.
            if (cone && !usesBarnDoors(light) && light.projectionMaterial==0xffffffffu &&
                !lampsOnly && radius*radius < .0004*d2) {
                float3 chord = delta*rsqrt(d2)+light.normalX.xyz;
                float bound = sqrt(.5*dot(chord,chord))+radius*rsqrt(d2);
                float inner = light.normalX.w-(light.normalY.x>0 ? rcp(light.normalY.x) : 0);
                cone = bound*bound >= inner;
            }
#endif
            float3 geometric = dot(face,face) > 0 ? face : s.n;
            // Integrate directions individually when the disk crosses a
            // geometric or shading horizon. Other omnidirectional lamps
            // keep their analytic glossy lobe and projected flux.
            bool partial = abs(dot(geometric,delta)) < radius || abs(dot(s.n,delta)) < radius ||
                           (s.wet > 0 && abs(dot(s.coat,delta)) < radius);
            if (cone || partial || emitterShape(light) != 0) {
                uint count = 12;
#ifdef COSMIC_RAY_QUERY
                if (shadows) count = max(1u,shadowSamples);
#else
                if (lampsOnly) count = max(1u,shadowSamples);
#endif
                float2 offset = float2(rotation.y,frac(rotation.x+(index+1)*.75487766));
                for (uint j = 0; j < count; ++j) {
                    SphereSample m = sampleSphere(light,delta,d2,emitterSequence(j,count,offset));
                    if (m.gain <= 0 || !sideMatches(s,geometric,m.direction)) continue;
                    float3 visibility=1;
#ifdef COSMIC_RAY_QUERY
                    if (shadows && castsShadows(light))
                        visibility=shadowResponse(light.shadowFog.rgb,sphereVisibility(p,
                            rayStart(p,incidentFace(geometric,m.direction)),m.direction,m.reach));
#endif
                    float3 f = s.alphaSquared > 0 ? evaluateDirect(s,m.direction)
                                                   : s.diffuse*(saturate(dot(s.n,m.direction))/pi);
                    result += f*visibility*projectedIntensity(light,m.direction)*(m.gain*pathBeam(p,m.direction,m.reach)/count);
                }
                continue;
            }
            float fade = distanceWeight(light,sqrt(d2));
            float3 lux = light.intensityRadius.rgb * (fade / max(d2, radius*radius));
            float3 l = delta * rsqrt(d2);
            if (thinSheet(s) && !sideMatches(s,face,l)) continue;
            // The visible sphere spans a spherical cap. Average the
            // specular lobe over its solid angle as for the solar disk.
            // A pure Lambertian calibration card uses projected flux.
            float sin2 = min(1.0, radius*radius/d2);
            float cap = sin2/(1 + sqrt(1-sin2));
            float3 reflected = lux * (s.alphaSquared > 0 ? evaluateDirect(s,l,cap)
                                                        : s.diffuse * (saturate(dot(s.n,l))/pi));
#ifdef COSMIC_RAY_QUERY
            if (shadows && castsShadows(light) && any(reflected > 0)) {
                if (!sideMatches(s,face,l)) continue;
                float3 origin = rayStart(p,incidentFace(face,l));
                float2 offset = float2(rotation.y,frac(rotation.x+(index+1)*.75487766));
                bool potential;
                result += reflected*sphereTransmission(p,origin,incidentFace(s.n,l),l,sqrt(d2),sin2,
                                                        max(1u,shadowSamples),offset,light.shadowFog.rgb,potential);
                continue;
            }
#endif
            result += reflected * pathBeam(p, l, max(0, sqrt(d2) - radius));
        }
    }
    if (useDirections)
        result += gatherNearby(s,p,face,nearby,uint2(asuint(rotation.x),239),0,24,false);
    return result;
}

float3 localLights(SurfaceBRDF s, float3 p, float4x4 viewProjection,
                   float3 face = float3(0), float2 rotation = float2(0), bool shadows = false, uint shadowSamples = 4,
                   bool lampsOnly = false) {
    uint cell = lightCell(p,viewProjection);
    float3 result = 0;
    [loop] for (uint page=0;page<sourcePages();++page) {
        uint2 mask = grid[page].masks[cell];
        if (any(mask)) result += localLightPage(s,p,page,mask,face,rotation,shadows,shadowSamples,lampsOnly);
    }
    return result;
}

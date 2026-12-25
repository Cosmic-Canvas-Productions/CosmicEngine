#pragma once
#include "SurfaceLighting.slang"
#ifdef COSMIC_BASE_GATHER
#include "DirectionProposal.slang"
#endif

float4 inspectCache(float3 origin, float3 direction) {
    float2 clip = cameraInterval(cameraForward(),direction);
    RayContact hit = traceSurface(origin,direction,clip.x,clip.y,surfaceMask);
    if (!hit.valid()) return float4(0,0,0,1);
    float kind = materials[drawPackets[hit.packet].z].y;
    if (kind != 0 && !sheetKind(kind)) return float4(0.06,0.16,0.6,1);
    uint index = findCard(hit, origin + direction * hit.t, direction);
    if (index == invalidCard) return float4(1,0,1,1);
    SurfaceSample texel = surfaceSamples[index];
    if (camera.debug == 18) return float4(0.08,0.66,0.42,1);
    if (camera.debug == 19) return float4(cardDiffuse(texel),1);
    float3 value = directLighting(texel,index) + outgoing[index].rgb;
    if (camera.debug == 20) value = directLighting(texel,index);
    if (camera.debug == 21) value = outgoing[index].rgb;
    value = exposed(value);
    return float4(value / (0.18 + value), 1);
}

#include "CacheComposite.slang"

float3 sampleIncident(float3 origin, float3 direction, bool broad, float rough, inout SampleSequence rng,
                      out float distance, bool cameraRay, uint route, out uint next);

// Broad response times projected cosine, before division by pi. The
// filtered path demodulates by integratedDiffuse after the ray sum.
float3 diffuseDirectionWeight(SurfaceBRDF s, float3 direction) {
    float3 dry = broadProjected(s,direction);
    if (s.wet <= 0) return dry;
    float wetCosine = saturate(dot(s.coat,direction));
    float3 wet = filmBase(s.diffuse)*filmResponse(dot(s.coat,s.v)).rgb*filmResponse(wetCosine).rgb;
    return lerp(dry,wet*wetCosine,s.wet);
}

float oppositeChance(float3 total, float3 back) {
    float3 observer = float3(0.2126,0.7152,0.0722);
    return clamp(dot(back,observer)/max(dot(total,observer),1e-6),0.08,0.88);
}

float oppositeChance(SurfaceBRDF s, float rough) {
    if (!thinSheet(s) || backWeight(s) <= 0) return 0;
    SheetAlbedo a = sheetAlbedo(s,rough,false);
    return oppositeChance(a.front+a.back,a.back);
}

[noinline]
bool mirrorProposal(SurfaceBRDF s, float3 face, bool coat, inout SampleSequence rng,
                    out float3 l, out float3 weight) {
    weight = 0;
    SurfaceBRDF selected = coat ? coatLobe(s) : s;
    float2 u = nextPair(rng);
    selected = reflectionComponent(selected,u);
    l = sampleGGX(selected,u);
    float nl = saturate(dot(selected.n,l));
    if (nl <= 0 || dot(face,l) <= 0) return false;
    // The projected GGX lobe and VNDF sampling PDF contain the same
    // distribution term. Only Fresnel and the masking ratio survive.
    float nv = selected.nv;
    float gv = projectedWidth(selected,selected.v,nv);
    float gl = projectedWidth(selected,l,nl);
    float3 h = (selected.v+l)*rsqrt(max(dot(selected.v+l,selected.v+l),1e-10));
    float vh = saturate(dot(selected.v,h));
    float3 f = coat ? float3(dielectricFresnel(vh,grid[0].filmRecycle.w))
                    : (1-s.weave.x)*surfaceFresnel(selected,vh)*sheenUnderlying(s,nl);
    weight = f * (nl*(nv+gv)/max(nl*gv+nv*gl,1e-8));
    return true;
}

[noinline]
float3 sampleMirror(float3 origin, SurfaceBRDF s, float3 face, float rough, bool coat,
                    inout SampleSequence rng, out float distance) {
    distance = 0;
    float3 l, weight;
    if (!mirrorProposal(s,face,coat,rng,l,weight)) return 0;
    uint ignored;
    return weight * sampleIncident(origin,l,false,rough,rng,distance,false,0,ignored);
}

[noinline]
float4 cacheLighting(float2 pixel, float3 p, float3 face, float3 n, float4 base, float4 surface, float z,
                     float occlusion, float4 reflectance, SurfaceLayer clear = (SurfaceLayer)0,
                     bool pane=false, float2 response=0) {
    float3 v = towardCamera(object.eyeTime.xyz,p);
    float4 direct = 0;
    SurfaceBRDF s = (SurfaceBRDF)0;
    float rough = 0, opposite = 0;
    if (!pane) {
        float kind = round(surface.w * 255);
        direct = shadeSurface(p,face,n,base,surface.x,surface.y,kind,z,1,true,pixel,false,
                              loadFilm(surface.z),1,reflectance,clear);
        if (kind == 2) return direct;
        RayMaterial mat = {face, n, base.rgb, clamp(surface.x, 0.08, 1), surface.y, uint(kind), loadFilm(surface.z),
                           float4(0,0,0,occlusion),reflectance,clear};
        if (kind == 1) {
            mat.rough = 0.12;
            mat.albedo = 0;
            mat.metal = 0;
        }
        if (dot(v, mat.n) <= 0.0001) mat.n = face;
        s = rayBRDF(mat,v);
        rough = mat.rough;
        opposite = oppositeChance(s,rough);
    }
    float3 origin = rayStart(p,face);
    SampleSequence rng = sequenceAt(uint2(pixel),pane ? camera.phase : camera.cacheIteration,pane ? 8213u : 783u);
    uint route = 0;
    float3 indirect = 0;
    // Camera panes visit every reflected branch. Other overlays draw four
    // cosine samples followed by substrate, water and clearcoat mirrors.
    // These estimators share transport but keep their original sequence,
    // layer weights and camera-specific filtering.
    [loop] for (uint j=0; j < (pane ? paneRouteCount : 7u); ++j) {
        bool broad = !pane && j<4;
        float3 l, weight, start = origin;
        float width = rough;
        bool valid = true;
        if (pane) {
            l = reflect(-v,face);
            weight = 1;
        } else if (broad) {
            bool film = s.wet > 0 && nextPair(rng).x < s.wet;
            bool reverse = opposite > 0 && nextPair(rng).x < opposite;
            l = cosineDirection(film ? s.coat : (reverse ? -s.n : s.n),nextPair(rng));
            if (dot(reverse ? -face : face,l) <= 0) continue;
            float cosine = lerp(saturate(dot(s.n,l)),saturate(dot(s.coat,l)),s.wet);
            cosine = reverse ? opposite*saturate(-dot(s.n,l)) : (1-opposite)*cosine;
            weight = diffuseDirectionWeight(s,l)/max(cosine,1e-8);
            start = reverse ? rayStart(p,-face) : origin;
        } else {
            if (j==4) indirect *= 0.25;
            if ((j==4 && s.wet>=1) || (j==5 && s.wet<=0) || (j==6 && s.clear.amount<=0)) continue;
            width = j==4 ? rough : j==5 ? grid[0].film.z : s.clear.rough;
            SurfaceBRDF selected = j==6 ? clearLobe(s) : s;
            valid = mirrorProposal(selected,face,j==5,rng,l,weight);
        }
        // An invalid clearcoat direction still attenuates lower layers.
        float distance;
        float3 contribution = 0;
        uint next = 0;
        if (valid) contribution = weight * sampleIncident(start,l,broad,width,rng,distance,pane,route,next);
        if (pane) {
            indirect += contribution;
            if (next==0) break;
            route = next;
        } else if (broad) indirect += contribution;
        else if (j==6) indirect = lerp(indirect,contribution,clearWeight(s.clear,s.v));
        else indirect += (j==4 ? 1-s.wet : s.wet)*contribution;
    }
    if (pane) return paneBlend(response,exposed(indirect));
    return float4(cameraColor(direct.rgb + exposed(indirect*occlusion)), z);
}

// The camera can resolve individual cache texels in a flat reflection.
// Interpolate the indirect field only. Keep the actual hit material,
// direct visibility and the receiver's measured surface normal sharp.
[noinline]
float3 filteredIrradiance(RayContact hit, float3 p, float3 face, float3 fallback, bool cameraRay) {
    uint4 map = cardMap[hit.packet];
    if (map.x == invalidCard) return fallback;
    uint axisBits = cards[(map.x & chartAddress)+15+hit.triangle/16];
    uint axis = (axisBits >> ((hit.triangle & 15)*2)) & 3;
    uint projection = map.x+axis*5;
    InstanceData instance = instances[drawPackets[hit.packet].y];
    if (!instanceHasInverse(instance)) return fallback;
    float3x3 inverse = transpose((float3x3)instance.normal);
    bool paired = asfloat(map.w) < 0;
    float density = abs(asfloat(map.w));
    float3 center = mul(instance.world,float4(0,0,0,1)).xyz;
    float3x3 world = (float3x3)instance.world;
    float3 local = mul(inverse,p-center);
    if (!cardPoint(hit,map.y,world,inverse,local)) return fallback;
    local *= density;
    float2 uv = axis == 0 ? local.yz : axis == 1 ? local.zx : local.xy;
    // A mirror seen through a pane resolves individual samples. A glossy
    // footprint also integrates over reflected directions, so gather only
    // the nearest four cells there.
    int2 first = int2(floor(uv-0.5)) - (cameraRay ? 1 : 0);
    float3 localFace = frameNormal(mul(face,world));
    float3 sum = 0, albedo = 0;
    float total = 0;
    // Depth layers inside a cell are independent. Compare the projected
    // tangent plane and orientation before touching the radiance buffer.
    [loop] for (int j = 0; j < (cameraRay ? 16 : 4); ++j) {
        int2 cell = first + (cameraRay ? int2(j&3,j>>2) : int2(j&1,j>>1));
        uint2 list = cardLayers(projection,cell);
        float best = 0;
        uint selected = invalidCard;
        for (uint k = 0; k < list.y; ++k) {
            uint offset = list.x + k;
            uint address = receiverBase(map) + (paired ? offset*2 : offset);
            SurfaceSample texel = surfaceSamples[address];
            if (texel.diffuse==uncoveredTexel) continue;
            float facing = dot(face,cardNormal(texel.normals));
            if (paired && facing < 0) { ++address; facing = -facing; }
            if (facing < 0.9) continue;
            float3 delta = mul(inverse,texel.position-p)*density;
            float plane = abs(dot(delta,localFace));
            if (plane > 0.25) continue;
            float w = exp2(-dot(delta,delta)-96*plane*plane) * smoothstep(0.90,0.99,facing);
            if (w > best) { selected = address; best = w; }
        }
        if (selected == invalidCard) continue;
        SurfaceSample texel = surfaceSamples[selected];
        float3 incident = outgoing[selected].rgb;
        float3 rho = broadReflectance(texel);
        if (sheetCard(texel)) rho += unpackDiffuse(texel.specular);
        sum += best*incident;
        albedo += best*rho;
        total += best;
    }
    // Normalize by the filtered albedo to avoid amplifying dark texels.
    return total > 1e-5 ? sum/max(0.025*total,albedo) : fallback;
}

[noinline]
float3 glossyReceiver(RadiancePath path, float cameraDistance, float rough,
                      inout SampleSequence rng, out float distance, bool cameraRay, bool broad) {
    RayContact hit = path.hit;
    distance = path.distance + hit.t;
    float3 origin = path.origin;
    float3 direction = path.direction;
    if (!hit.valid()) return pathResult(path,pathEnvironment(path,cameraRay),rng);
    float3 p = origin + hit.t * direction;
    uint address = findCard(hit, p, direction);
    float3 value = 0;
    // A broad incident cone can still see a directional retroreflector.
    // Test the sampled weight so zero texels retain the ordinary cache.
    bool detailed = !broad && rough < 0.48;
    RayMaterial material = (RayMaterial)0;
    [branch] if (detailed || directionalMaterial(hit)) {
        float spread = 2 * camera.texel.y / length(object.viewProjection[1].xyz);
        float footprint = spread*cameraDistance + max(spread,rough*rough*0.08)*distance;
        material = rayMaterial(hit,direction,clamp(footprint,0.00001,0.25));
        detailed = detailed || material.clear.retroreflection > 0;
    }
    if (!detailed) {
#ifdef COSMIC_SHORT_GATHER
        distance = -1;
        return 0;
#else
        if (address != invalidCard)
            value = cachedRadiance(hit,address,direction,false);
        else value = fallbackLight(hit, p, direction, camera.pointCount, rng) + pathEmission(path);
#endif
    } else {
        // Evaluate the source textures and direct visibility at the hit.
        // Retain only low-frequency indirect illumination from the card.
        if (material.kind == 5 || material.kind == 2) return pathResult(path,pathEmission(path,cameraRay),rng);
        SurfaceBRDF b = rayBRDF(material, -direction);
        if (sideMatches(b,material.face,solarAxis()) && grid[0].photometry.x > 0)
            value += beamColor(rayStart(p,incidentFace(material.face,solarAxis())),solarAxis(),rayReach()) * solarTint() * grid[0].photometry.x * weatherTransmission(p) * evaluateDirect(b, solarAxis(),sourceCap()) * pathBeam(p, solarAxis(), rayReach());
        float3 local = offscreenLights(b, p, material.face, camera.pointCount, rng, false);
#ifdef COSMIC_SHORT_GATHER
        if (local.r < 0) {
            distance = -1;
            return 0;
        }
#endif
        value += local;
        float3 back;
        float3 front = integratedFront(b,material.rough,back);
        float3 specular = integratedSpecular(b,material.rough);
        float3 weight = front + back + specular;
        float3 irradiance = 0;
        if (address != invalidCard) {
            SurfaceSample texel = surfaceSamples[address];
            float3 indirect = outgoing[address].rgb;
            float3 mean = broadReflectance(texel);
            if (sheetCard(texel)) mean += unpackDiffuse(texel.specular);
            irradiance = indirect / max(mean,0.025);
            if (cameraRay || rough < 0.15) irradiance = filteredIrradiance(hit,p,material.face,irradiance,cameraRay);
        } else if (retroWeight(b) > 0) {
            value += directionalSky(b,p,material.face,rng)*material.lighting.a;
        } else {
            // A missing chart still gets one sky ray. Split the azimuth
            // interval by reflected and transmitted energy, then remap
            // each side to the full circle without consuming another pair.
            float2 uv = nextPair(rng);
            float sign = 1;
            if (any(back > 0)) {
                float q = oppositeChance(weight,back);
                bool reverse = uv.y < q;
                float probability = reverse ? q : 1-q;
                uv.y = (reverse ? uv.y : uv.y-q)/probability;
                weight = (reverse ? back : front+specular)/probability;
                sign = reverse ? -1 : 1;
            }
            float3 face = sign*material.face;
            float3 l = cosineDirection(sign*b.n,uv);
            if (dot(face,l) > 0)
                irradiance = beamColor(rayStart(p,face),l,rayReach()) * skyValue(l) * pathBeam(p,l,rayReach());
        }
        value += irradiance * weight * material.lighting.a + material.lighting.rgb;
    }
    return pathResult(path,value,rng);
}

[noinline]
float3 sampleIncident(float3 origin, float3 direction, bool broad, float rough, inout SampleSequence rng,
                      out float distance, bool cameraRay, uint route, out uint next) {
#ifdef COSMIC_SHORT_GATHER
    next = 0;
    RadiancePath path = (RadiancePath)0;
    path.origin = origin;
    path.direction = direction;
    path.transmittance = 1;
    path.hit = traceSurface(origin,direction,0.0001,rayReach(),transportMask);
    if (path.hit.pane || transmissionPacket(path.hit.packet)) {
        distance = -1;
        return 0;
    }
#else
    RadiancePath path = followPanes(origin,direction,rng,cameraRay,route,next);
#endif
    return glossyReceiver(path,length(origin-object.eyeTime.xyz),rough,rng,distance,cameraRay,broad);
}

// Separate direct and indirect passes keep the visibility rays from
// competing for registers with the longer surface transport paths.
bool gatherMaterial(float4 position, out float3 p, out float3 face, out SurfaceBRDF s, out float rough) {
    p = face = 0;
    s = (SurfaceBRDF)0;
    rough = 0;
    int3 coord = int3(int2(position.xy),0);
    float depth = sceneDepth.Load(coord);
    float4 properties = surfaceImage.Load(coord);
    // Keep ordinary pixels out of the expensive layered shader. Draws
    // are disjoint and share one set of dynamic-rendering attachments.
#ifdef COSMIC_BASE_GATHER
    if (properties.z > 0 || sheetKind(round(properties.w*255))) return false;
    properties.z = 0;
#elif defined(COSMIC_FILM_GATHER)
#ifndef COSMIC_GROUPED_GATHER
    if (properties.z == 0 && !sheetKind(round(properties.w*255))) discard;
#endif
#endif
    uint kind = uint(round(properties.w*255));
    if (depth <= 0 || kind == 2 || kind == 5) return false;
    float4 h = mul(camera.inverseViewProjection, float4(position.xy * camera.texel * 2 - 1, depth, 1));
    p = h.xyz / h.w;
    float4 normals = normalImage.Load(coord);
    float3 n = decodeNormal(normals.xy);
    face = decodeNormal(normals.zw);
    float4 base=baseImage.Load(coord);
    float4 reflectance=loadReflectance(coord);
    SurfaceLayer clear=loadInterface(coord);
    s = makeBRDF(p, face, n, base.rgb, properties, rough,reflectance,clear);
#ifdef COSMIC_BASE_GATHER
    // Surfaces with either layer were excluded above.
    s.wet = 0;
    s.weave = 0;
#elif defined(COSMIC_COAT_GATHER)
    // Only wet, non-sheet tokens reach this entry.
    s.weave = 0;
#elif defined(COSMIC_BROAD_GATHER)
    // Only dry sheets enter this variant. The third material channel
    // controls transmission, independent of the water layer.
    s.wet = 0;
#endif
    return true;
}

// Reserve the same sequence prefix across quality settings. The
// smaller budgets do not change any steady-state sample index.
static const uint initialRays = 14;

uint cutRays() {
    return camera.raySamples == 4 ? initialRays : camera.raySamples == 2 ? 6u : 4u;
}

bool adaptiveBudget() {
    return (camera.flags & 2u) != 0 && camera.raySamples == 2 && camera.history != 0;
}

// On Balanced keep the one-ray sequence intact. A stable tile may
// still share that sample between compatible pixels after warm-up.
bool adaptiveGather() {
    return adaptiveBudget() || ((camera.flags & 2u) != 0 && camera.raySamples == 1 &&
                                camera.history != 0 && camera.phase >= 12 && camera.cacheIteration >= 12);
}

// A missing history sample and a noisy estimate need different budgets.
// Return -1 for excessive variance, 0 for no support and 1 for stable.
int probeBudget(int2 tile, int2 extent, uint step) {
    int2 probe = min(tile + int2(step&15,(step>>4)&15),extent-1);
    float z = sceneDepth.Load(int3(probe,0));
    if (z <= 0) return 0;
    float2 uv = (float2(probe)+0.5)*camera.texel;
    float4 h = mul(camera.inverseViewProjection,float4(uv*2-1,z,1));
    float4 clip = mul(camera.previousViewProjection,h);
    if (clip.w <= 0) return 0;
    float2 prev = clip.xy/clip.w*0.5+0.5;
    if (any(prev < 0) || any(prev >= 1)) return 0;
    int3 q = int3(min(int2(prev*extent),extent-1),0);
    float4 guide = previousGuide.Load(q);
    float expected = parallelCamera() ? lerp(grid[0].cameraClip.y,grid[0].cameraClip.x,clip.z/clip.w) : clip.w/h.w;
    if (guide.w < 6 || abs(guide.x-expected) > expected*0.05) return 0;
    float4 d = previousDiffuse.Load(q);
    float mean = brightness(d.rgb);
    float variance = max(0,diffuseMoment(d.w)-mean*mean);
    return variance < square(mean+0.0001)*30.0 ? 1 : -1;
}

// Rotate through the 16x16 tile. If the primary probe is missing during
// motion, two further probes in different quadrants must agree to reduce
// the tile. The per-pixel check still protects fast or uncovered samples.
bool reuseBudget(uint2 pixel) {
    if (camera.phase <= 6 || camera.cacheIteration < 6 ||
        camera.gainAndEye.x < 0.0625 || camera.gainAndEye.x > 16) return false;
    int2 extent = int2(round(rcp(camera.texel)));
    int2 tile = int2(pixel & ~15u);
    uint step = camera.phase * 37u;
    int first = probeBudget(tile,extent,step);
    if (first != 0 || (camera.flags&8u) == 0) return first > 0;
    return probeBudget(tile,extent,step^0x84u) > 0 && probeBudget(tile,extent,step^0x48u) > 0;
}

bool adaptiveCut() {
    // Balanced keeps its four-sample bootstrap on a new world. A later
    // change of viewpoint can use the existing surface lighting field.
    return (camera.flags & 32u) != 0 && camera.history == 0 &&
           (camera.raySamples == 2 || (camera.raySamples == 1 && camera.cacheIteration >= 12));
}

// A fresh estimate has no history. Use fewer rays where the wavelet filter
// has matching depth and face normals at four two-pixel offsets. This
// decision never looks at a random lighting sample.
uint cutSupport(int2 pixel) {
    int3 p = int3(pixel,0);
    float depth = sceneDepth.Load(p);
    float3 face = decodeNormal(normalImage.Load(p).zw);
    int2 extent = int2(round(rcp(camera.texel)));
    uint neighbors = 0;
    [unroll] for (int i = 0; i < 4; ++i) {
        int step = (i&1) != 0 ? 2 : -2;
        int2 test = pixel + (i < 2 ? int2(step,0) : int2(0,step));
        int3 q = int3(clamp(test,0,extent-1),0);
        float3 n = decodeNormal(normalImage.Load(q).zw);
        float d = sceneDepth.Load(q);
        if (all(q.xy == test) && abs(d-depth) < depth*camera.texel.y*12 &&
            dot(face,n) >= 0.945) ++neighbors;
    }
    return neighbors;
}

// Give fast-moving and newly uncovered surfaces more independent paths.
// The graphics path and the queue classifier use exactly the same test.
// On cuts the spatial support replaces the tile's temporal decision.
bool extraBudget(float2 position, inout bool reduced) {
    if (adaptiveCut()) {
        uint support = cutSupport(int2(position));
        reduced = support == 4;
        return support < 3;
    }
    if ((camera.flags & 10u) != 10u || camera.history == 0 || camera.phase <= 6 ||
        (camera.raySamples != 2 && !reduced)) return false;
    float4 v = velocityImage.Load(int3(int2(position),0));
    int2 size = int2(round(rcp(camera.texel)));
    int2 prior = clamp(int2(position + v.xy/camera.texel),0,size-1);
    float4 guide = previousGuide.Load(int3(prior,0));
    bool uncovered = v.w > 0.025 || v.z <= 0 || guide.w < 2 || abs(guide.x-v.z) > 0.05*v.z;
    if (camera.raySamples == 1) {
        reduced = reduced && !uncovered;
        return false;
    }
    return uncovered;
}

// Only an ordinary broad lobe can borrow. Its partner always traces this
// frame. Preserve each receiver's own direct visibility and material.
bool shareBroad(uint2 pixel, float4 props) {
    if (camera.phase < 10 || camera.cacheIteration < 10 || any(grid[0].moving.xy != 0) ||
        props.x < .48 || props.y > .2 || props.z > 0 || props.w > 0) return false;
    uint2 other = lightingPartner(pixel,camera.phase);
    if (all(other == pixel) || any(other >= uint2(round(rcp(camera.texel))))) return false;
    int3 p = int3(pixel,0), q = int3(other,0);
    float4 match = surfaceImage.Load(q);
    if (match.x < .48 || match.y > .2 || match.z > 0 || match.w > 0 ||
        abs(props.x-match.x) > .12 || abs(props.y-match.y) > .08) return false;
    float depth = sceneDepth.Load(p);
    float otherDepth = sceneDepth.Load(q);
    if (otherDepth <= 0 || abs(depth-otherDepth) > depth * camera.texel.y * 4) return false;
    float4 a = normalImage.Load(p), b = normalImage.Load(q);
    return dot(decodeNormal(a.zw),decodeNormal(b.zw)) > .98 &&
           dot(decodeNormal(a.xy),decodeNormal(b.xy)) > (min(props.x,match.x) < .56 ? .97 : .9);
}

LightSamples gatherWork(float4 position, bool burst, bool reduced) {
    float3 p, face;
    SurfaceBRDF s;
    float rough;
    if (!gatherMaterial(position,p,face,s,rough)) return (LightSamples)0;
#ifdef COSMIC_SHORT_GATHER
    LightSamples deferred = (LightSamples)0;
    deferred.diffuse.w = -1;
#ifdef COSMIC_BASE_GATHER
    // A broad non-burst token here already failed broadIncident.
    if (!burst && rough >= (adaptiveCut() ? .60 : .48)) return deferred;
#elif defined(COSMIC_COAT_GATHER)
    // A broad substrate shares its incident paths. Only the water
    // needs a separate reflection. Other tokens retry unchanged.
    if (rough < .48 || s.wet <= 0 || grid[0].film.z >= .48) return deferred;
#else
    if (rough >= .48 || s.wet > 0) return deferred;
    s.wet = 0;
#endif
#endif
    float3 start = rayStart(p, face);

    float3 irradiance = 0;
    // Spend more paths on a cut so the spatial-only reconstruction starts
    // with broad angular coverage. History carries steady-state sampling.
    uint rays = camera.history == 0 ? cutRays() : camera.raySamples;
    bool adaptive = adaptiveBudget();
#ifndef COSMIC_GROUPED_GATHER
    bool share = adaptiveGather();
    reduced = share && reuseBudget(uint2(position.xy));
    burst = extraBudget(position.xy,reduced);
#ifdef COSMIC_BASE_GATHER
    if (share && reduced && !burst && shareBroad(uint2(position.xy),surfaceImage.Load(int3(int2(position.xy),0)))) {
        LightSamples paired = (LightSamples)0;
        paired.diffuse.w = -1;
        return paired;
    }
#endif
#endif
    if (adaptiveCut()) {
        rays = burst ? cutRays() : 3u;
#ifdef COSMIC_BASE_GATHER
        // At high roughness the cosine proposal covers both lobes.
        // Only the base shader can take two samples, with all four taps.
        if (reduced && rough >= .60) rays = 2;
#endif
    } else if (burst) rays = 4u;
    else if (reduced) rays = 1u;
#ifdef COSMIC_BASE_GATHER
    CosineProposal cosineSampler = cosineProposal(s.n);
    SurfaceBRDF glossySampler = reflectionProposal(s,cosineSampler.primary);
#endif
#ifdef COSMIC_SHEET_DIFFUSE
    bool separate = rough < .48;
#elif defined(COSMIC_BROAD_GATHER) || defined(COSMIC_COAT_GATHER)
    // The substrate's broad lobe shares the diffuse incident samples.
    const bool separate = false;
#elif defined(COSMIC_SHORT_GATHER) && !defined(COSMIC_BASE_GATHER)
    const bool separate = true;
#else
    bool separate = rough < 0.48;
#endif
    float3 spec = 0;
    float distance = 0;
    float dryDistance = 0;
#ifndef COSMIC_SHEET_MIRROR
    // At higher roughness the two lobes have overlapping support. A
    // mixture PDF lets both estimators use the same incident samples,
    // with finite weights even at grazing angles.
    uint countGlossy = separate ? 0u : uint(round(0.36 * float(rays)));
    // On broad rough lobes cosine sampling alone covers both responses.
    // The MIS density below always uses the actual integer split. Narrow
    // reflections retain their own visible-normal sequence.
    if (adaptiveCut() && (!burst || camera.raySamples == 2))
        countGlossy = rough >= 0.60 || separate ? 0u : uint(round(0.32*float(rays)));
    float chance = camera.history == 0 ? float(countGlossy) / float(rays)
                                       : (separate ? 0 : lerp(0.52, 0.3, s.nv));
    // The tight water reflection has its own VNDF draw. Only the
    // uncovered part needs proposals from the substrate's specular lobe.
    if (s.wet > 0) {
        countGlossy = uint(round(float(countGlossy)*(1-s.wet)));
        chance = camera.history == 0 ? float(countGlossy)/rays : chance*(1-s.wet);
    }
    float opposite = oppositeChance(s,rough);
    uint reverseCount = 0;
    if (camera.history == 0 && opposite > 0) {
        uint broadRays = rays-countGlossy;
        reverseCount = clamp(uint(round(opposite*broadRays)),1u,broadRays-1);
        opposite = float(reverseCount)/float(broadRays);
    }
    for (uint i = 0; i < rays; ++i) {
        uint sampleIndex = (camera.phase == 0 ? 0 : initialRays + camera.raySamples * (camera.phase-1)) + i;
        uint seed = 774;
        // Two independent streams let the first ray visit the complete
        // Sobol sequence when only one sample is scheduled. Preserve the
        // cut and both warm-up rays at their original indices.
        if (adaptive && camera.phase > 6) {
            sampleIndex = camera.phase-7;
            if (i == 0) sampleIndex += initialRays+12;
            else seed = 215581u+0x9e3779b9u*(i-1u);
        }
        uint2 pixel = uint2(position.xy);
        // A fresh history depends on spatial reconstruction. Distribute
        // contiguous Sobol blocks across Morton-ordered pixels in each
        // 4x4 tile, preserving independent scrambles for the three lobes.
        if (camera.history == 0 && camera.raySamples < 4) {
            uint lane = (pixel.x & 1u) + 2u*(pixel.y & 1u);
            lane += 2u*(pixel.x & 2u) + 4u*(pixel.y & 2u);
            uint glossyEnd = countGlossy;
            uint backEnd = glossyEnd + reverseCount;
            uint startSample = i < glossyEnd ? 0u : (i < backEnd ? glossyEnd : backEnd);
            uint endSample = i < glossyEnd ? glossyEnd : (i < backEnd ? backEnd : rays);
            seed = i < glossyEnd ? 82003 : (i < backEnd ? 2839 : 43399);
            sampleIndex = lane*(endSample-startSample) + i-startSample;
            // Unequal block sizes can overlap. Give each budget its
            // own scramble and retain the full sequence at boundaries.
            if (rays == 3) seed ^= 0xE02AECD1u;
            if (rays == 2) seed ^= 0x4F6CDD1Du;
            pixel /= 4u;
        }
        SampleSequence rng = sequenceAt(pixel,sampleIndex,seed);
        float2 uv = nextPair(rng);
        bool drawGlossy = camera.history == 0 ? i < countGlossy : nextPair(rng).x < chance;
        bool coat = s.wet > 0 && nextPair(rng).x < s.wet;
        bool reverse = !drawGlossy && opposite > 0 && (camera.history == 0 ?
                       i-countGlossy < reverseCount : nextPair(rng).x < opposite);
#ifdef COSMIC_BASE_GATHER
        float3 d = drawGlossy ? visibleReflection(glossySampler,uv) : cosineDirection(cosineSampler.axis(rng),uv);
        float cosine = saturate(dot(s.n,d));
        if (cosine <= 0 || dot(d,face) <= 0) continue;
        float proposalPi = cosineSampler.densityPi(d);
#else
        float3 axis = coat ? s.coat : (reverse ? -s.n : s.n);
        float3 d = drawGlossy ? visibleReflection(s,uv) : cosineDirection(axis,uv);
        if (dot(d,reverse ? -face : face) <= 0 || (drawGlossy && dot(s.n,d) <= 0)) continue;
#endif
        float3 origin = reverse ? rayStart(p,-face) : start;
#if defined(COSMIC_BROAD_GATHER) || defined(COSMIC_SHORT_GATHER)
        float3 li;
        if (!broadIncident(origin,d,rng,li)) {
            LightSamples retry = (LightSamples)0;
            retry.diffuse.w = -1;
            return retry;
        }
#else
        float3 li = incidentRadiance(origin,d,camera.pointCount,false,rng);
#endif
#ifdef COSMIC_BASE_GATHER
        if (separate) {
            irradiance += li * broadResponse(s,cosine) * (cosine/max(1e-12,proposalPi));
            continue;
        }
        float density = lerp(proposalPi/pi,reflectionDensity(glossySampler,d),chance);
#else
        if (separate && s.wet <= 0 && !thinSheet(s)) {
            irradiance += li * broadResponse(s,saturate(dot(s.n,d)));
            continue;
        }
        float cosine = saturate(dot(s.n,d));
        float cosinePDF = lerp(cosine,saturate(dot(s.coat,d)),s.wet)/pi;
        cosinePDF = reverse ? opposite*saturate(-dot(s.n,d))/pi : (1-opposite)*cosinePDF;
        float density = lerp(cosinePDF,cosine > 0 ? reflectionDensity(s,d) : 0,chance);
#endif
        float3 transport = li/max(density,1e-12);
        irradiance += transport*(diffuseDirectionWeight(s,d)/pi);
        if (!separate && s.wet < 1 && !reverse) spec += transport*sharpResponse(s,d);
    }
    spec *= (1 - s.wet) / float(rays);
#endif
    // Invoke the same transport kernel for substrate, water and clearcoat.
    // The sample sequence and guide distances stay independent for each.
    uint specularRays=0;
#ifndef COSMIC_BROAD_GATHER
    if ((separate && s.wet<1) || s.wet>0)
        specularRays=camera.history==0 ? (camera.raySamples==4 ? 3u : 2u) : (s.wet>0 ? max(1u,rays/2) : 1);
#endif
    uint passes=specularRays+uint(s.clear.amount>0);
    [loop] for (uint j=0;j<passes;++j) {
        bool clearPass=j==specularRays;
        uint index=(camera.phase==0 ? 0 : (camera.phase-1)*specularRays+3)+j;
        uint seed=1483;
#ifndef COSMIC_BASE_GATHER
        // Adaptive water alternates between one and two samples. Advance
        // the first stream every frame and keep an independent second one.
        if (adaptive && camera.phase>6 && s.wet>0) {
            index=camera.phase+2;
            if (j!=0) seed=0x5ca49d13u;
        }
#endif
        SampleSequence rng=sequenceAt(uint2(position.xy),clearPass ? camera.phase : index,clearPass ? 5187u : seed);
        float hitDistance=0;
        uint lobes=1;
#if !defined(COSMIC_BASE_GATHER) && (!defined(COSMIC_SHORT_GATHER) || defined(COSMIC_COAT_GATHER))
        if (!clearPass && s.wet>0) lobes=2;
#endif
        [loop] for (uint lobe=0;lobe<lobes;++lobe) {
            bool water=lobe==1;
            if (!clearPass && !water && !(separate && s.wet<1)) continue;
            if (water) dryDistance+=hitDistance;
            SurfaceBRDF selected=clearPass ? clearLobe(s) : s;
            float width=clearPass ? s.clear.rough : water ? grid[0].film.z : rough;
            float3 mirror=sampleMirror(start,selected,face,width,water,rng,hitDistance);
#ifdef COSMIC_SHORT_GATHER
            if (hitDistance<0) return deferred;
#endif
            if (clearPass) {
                float weight=clearWeight(s.clear,s.v);
                irradiance*=1-weight;
                spec=lerp(spec,mirror,weight);
                distance=lerp(distance,hitDistance,weight);
            } else spec+=(water ? s.wet : 1-s.wet)*mirror/float(specularRays);
        }
        if (!clearPass) {
            distance+=hitDistance;
            if (j+1==specularRays) {
                distance/=float(specularRays);
                dryDistance/=float(specularRays);
            }
        }
    }
    LightSamples result;
#ifdef COSMIC_SHEET_MIRROR
    result.diffuse = 0; // The earlier pass already published this pixel's diffuse result.
#else
    float3 mean = integratedDiffuse(s,rough);
    result.diffuse = float4(min(exposed(irradiance / (max(mean,1e-6)*float(rays))),65504), float(rays));
#endif
    float coatEnergy;
    float3 energy = integratedSpecular(s,rough,coatEnergy);
    if (separate && s.wet > 0 && s.wet < 1) {
        // With two narrow lobes, mix d/(3+d) in the guide's distance
        // space, then decode. Weight by integrated reflectance so a
        // single bright sample cannot choose its own temporal trust.
        float t = saturate(coatEnergy / max(brightness(energy),1e-8));
        distance = (3*lerp(dryDistance,distance,t) + dryDistance*distance) /
                   (3+lerp(distance,dryDistance,t));
    }
    result.glossy = float4(min(exposed(spec / energy),65504), distance);
    return result;
}

[shader("fragment")]
LightSamples gatherPS(float4 position : SV_Position) {
    return gatherWork(position,false,false);
}

// Use a cross in the previous visibility field to predict the penumbra.
// Only the ray count changes. No previous visibility enters this estimate
// and no stopping decision depends on a sample from the current disk.
bool movingPenumbra(float2 pixel, inout bool reduce) {
    float4 v = velocityImage.Load(int3(int2(pixel),0));
    int2 last = int2(round(rcp(camera.texel))) - 1;
    int2 q = int2(pixel + v.xy/camera.texel);
    if (v.z <= 0 || any(q < 0) || any(q > last)) return true;
    // Only established receivers with a matching depth and slow motion
    // can use the single-sample estimate.
    if (reduce) {
        float4 prior = previousGuide.Load(int3(q,0));
        reduce = prior.w >= 2 && abs(prior.x-v.z) <= .05*v.z && v.w <= .004;
    }
    float sum = previousLocal.Load(int3(q,0)).a;
    const int d = 2;
    sum += previousLocal.Load(int3(clamp(q+int2(d,0),0,last),0)).a;
    sum += previousLocal.Load(int3(clamp(q-int2(d,0),0,last),0)).a;
    sum += previousLocal.Load(int3(clamp(q+int2(0,d),0,last),0)).a;
    sum += previousLocal.Load(int3(clamp(q-int2(0,d),0,last),0)).a;
    if (sum > .003 && sum < 4.997) return true;
    // A diagonal crossing can miss the cross. Keep at least the normal
    // budget wherever these extra taps disagree.
    if (reduce) {
        sum += previousLocal.Load(int3(clamp(q+int2(1,1),0,last),0)).a;
        sum += previousLocal.Load(int3(clamp(q-int2(1,1),0,last),0)).a;
        sum += previousLocal.Load(int3(clamp(q+int2(-1,1),0,last),0)).a;
        sum += previousLocal.Load(int3(clamp(q-int2(-1,1),0,last),0)).a;
        reduce = sum <= .003 || sum >= 8.997;
    }
    return false;
}

// Project along the unchanged sun axis. A clear cell excludes every
// changed caster at both endpoints, including the full disk at maximum reach.
bool staticSunReceiver(float3 p, float2 pixel) {
    uint start = object.materialIndex;
    // A panning view can cross a penumbra even on a static receiver.
    if (start == 0 || (camera.flags & 12u) != 12u || solarTravel() != 0) return false;
    float4 v = velocityImage.Load(int3(int2(pixel),0));
    if (v.w > 0 || v.z <= 0) return false;
    float4 point = float4(p,1);
    float2 cell = float2(dot(asfloat(cardMap[start]),point),dot(asfloat(cardMap[start+1]),point));
    if (any(cell < 0) || any(cell >= 64)) return true;
    uint2 at = uint2(cell);
    float limit = asfloat(cardMap[start+2+16*at.y+at.x/4][at.x&3]);
    return dot(solarAxis(),p) > limit;
}

uint sunBudget(float2 pixel, uint rays, bool fixedSun) {
    if (camera.debug == sunReferenceView) return 256u;
    if (camera.history == 0) return camera.raySamples < 4 ? 4u : min(rays,6u);
    bool moving = solarTravel() >= 0.002 || (!fixedSun && (camera.flags & 8u) != 0);
    bool reduce = adaptiveBudget() && camera.phase > 6 && solarTravel() < .002;
    if (!(moving || reduce)) return rays;
    if (!movingPenumbra(pixel,reduce)) return reduce ? 1u : rays;
    if (!moving) return (camera.flags & 4u) != 0 ? 4u : rays;
    // More current directions when there is little angular overlap.
    if (rays == 1) return 4u;
    return (solarTravel() >= 0.05 ? 6u : 4u)*rays;
}

[shader("fragment")]
float4 gatherDirectPS(float4 position : SV_Position) : SV_Target {
    float3 p, face;
    SurfaceBRDF s;
    float rough;
    if (!gatherMaterial(position,p,face,s,rough)) return 0;
    uint rays = camera.history == 0 ? cutRays() : camera.raySamples;
    float rotation = frac(sampleRotation(position.xy) + float(camera.phase & 4095) * 0.61803398875);
    float sunVis = 0;
    bool dry = !thinSheet(s) && s.wet <= 0;
    bool litSide = dry ? dot(face,solarAxis()) > -sourceSine() :
                   thinSheet(s) ? sideMatches(s,face,solarAxis()) : dot(face,solarAxis()) > 0;
    if (litSide && grid[0].photometry.x > 0) {
        bool fixedSun = staticSunReceiver(p,position.xy);
        uint solarSamples = sunBudget(position.xy,rays,fixedSun);
        float radius = sourceSine();
        if (solarSamples == 1) {
            // One disk sample at a fixed radius would never visit the
            // center. Stratify area independently of the angular rotation.
            float area = frac(sampleRotation(position.yx + 7) + float(camera.phase & 4095) * 0.754877666);
            radius *= sqrt(2*area);
        }
        bool potential;
        float3 side = dry ? face : incidentFace(face,solarAxis());
        sunVis = sourceVisibility(rayStart(p,side),solarAxis(),radius,
                                  rayReach(),rotation,solarSamples,potential,adaptiveBudget() && solarTravel() < .002,
                                  0u,dry ? face : 0);
        // Carry the classification to reprojection in the sign of the
        // raw scalar. Use a distinct zero marker to survive FP16 storage.
        if (fixedSun) sunVis = sunVis > 0 ? -sunVis : -2;
    }
    uint cell = lightCell(p,object.viewProjection);
    uint samples = camera.history == 0 ? 2 : max(camera.raySamples / 2, 1u);
    float mergeBelow = 0;
    if (adaptiveBudget() && camera.phase > 6 && !any(grid[0].moving.xy != 0))
        mergeBelow = min(.00025 * grid[0].photometry.x, .003*pi/max(grid[0].photometry.z,1e-10));
    float3 lamps = 0;
    for (uint j = 0; j < samples; ++j) {
        uint index = (camera.phase == 0 ? 0 : 2 + samples * (camera.phase - 1)) + j;
        lamps += resampleLights(s,p,face,cell,sourceCount(),uint2(position.xy), index, rays > 1, false, mergeBelow);
    }
    lamps /= float(samples);
    return float4(min(exposed(lamps),65504), sunVis);
}

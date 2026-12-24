#pragma once
#include "RayMaterial.slang"
#include "Transport.slang"
#include "LightSampling.slang"
#include "SurfaceCache.slang"
#include "Scattering.slang"

float3 cardFresnel(RayMaterial m, float wet) {
    float3 f0 = lerp(float3(0.04),m.albedo,m.metal);
    if (wet > 0) f0 = lerp(f0,float3(dielectricFresnel(1,grid[0].filmRecycle.w)),wet);
    return f0;
}

// A chart holds one directional lobe. Mix GGX slope parameters in
// proportion to each lobe's single-scattered energy. A small amount
// of water over a bright metal must not focus the whole reflection.
float projectedRoughness(RayMaterial m, float wet, float3 single) {
    if (wet <= 0) return m.rough;
    float coat = grid[0].film.z;
    if (wet >= 1) return coat;
    float total = dot(single, float3(0.2126,0.7152,0.0722));
    float share = saturate(wet*asfloat(grid[0].moving.w) / max(total,1e-8));
    return sqrt(lerp(m.rough*m.rough,coat*coat,share));
}

float3 averageScattering(RayMaterial m, out float3 transmitted, out float3 single) {
    single = 0;
    transmitted = 0;
    if (sheetKind(m.kind)) {
        SheetAlbedo a = sheetAlbedo(rayBRDF(m,m.n),m.rough,true);
        transmitted = a.back;
        return a.front + a.single;
    }
    float3 rho = m.albedo * (1 - m.metal);
    float3 f0 = lerp(float3(0.04),m.albedo,m.metal);
    float2 mean = ggxResponse(1,m.rough).zw;
    float3 dry = broadAlbedo(f0,rho,mean.xyxy);
    single = singleAlbedo(f0,mean)*(1-m.layer);
    if (m.layer <= 0) return dry;
    // The film interface still reflects lamp light even when the
    // substrate absorbs everything. Transmission also includes losses.
    single += m.layer*asfloat(grid[0].moving.w);
    // Integrate over both hemispheres. Shiny camera-dependent terms
    // are evaluated at a ray hit and never written into the diffuse field.
    float3 transmission = grid[0].filmMean.rgb;
    return lerp(dry, filmBase(rho) * transmission * transmission, m.layer);
}

// Diffuse transport uses the Lambert integral. The cached direct term contains
// reflected sunlight and local emitters. Sky arrives on hemisphere misses.
float3 cacheSun(float3 p, RayMaterial m, inout SampleSequence rng, uint sunSamples,
                out float solarVisibility, uint sources, out uint links, uint priorExtreme = 0) {
    // Each bit means at least one evaluated shadow sample of this source
    // has no proven permanent blocker. Sources above 31 may conservatively
    // share bits. Always advance the sequence for skipped sources too.
    links = 0;
    solarVisibility = 0;
    float3 origin = rayStart(p, m.face);
    float3 irradiance = 0;
    float cosine = dot(m.n,solarAxis());
    float horizon = min(dot(m.face,solarAxis()),cosine);
    if (grid[0].photometry.x > 0 && horizon > -sourceSine()) {
        float rotation = nextPair(rng).x;
        float visibility = 0;
        if ((sources & 0x80000000u) != 0) {
            bool potential;
            visibility = sourceVisibility(origin,solarAxis(),sourceSine(),150,rotation,sunSamples,potential,
                                          false,horizon < sourceSine() ? 0u : priorExtreme,m.face,m.n);
            if (potential) links |= 0x80000000u;
        }
        visibility *= pathBeam(p, solarAxis(), 150);
        // Fallback hits are shaded immediately. Only the resident cache
        // factors moving weather out of the baked direct term.
        if (sunSamples == 1 || !variableSun()) {
            visibility *= weatherTransmission(p);
            irradiance = solarTint() * (grid[0].photometry.x * sunCosine(cosine) * visibility);
        }
        solarVisibility = visibility;
    }
    return irradiance;
}

#ifdef COSMIC_CAPTURE_CARDS
void addEmitters(inout float3 irradiance, float3 p, RayMaterial m, uint count,
                 inout SampleSequence rng, uint sources, inout uint links,
                 bool replay, uint packed, uint address, bool fixedCard, inout uint proof) {
    const uint samples = 4;
    const uint allSamples = (1u << samples)-1u;
    float3 origin = rayStart(p,m.face);
    // The visibility word reserves bit 31 for the sun. For large scenes
    // each group of 31 lights shares the same conservative source mask.
    // Rank in the *unpruned* eligible set preserves the original random
    // pair when replay skips any number of permanently occluded lights.
    // Rigid charts can keep the exact accumulation and RNG state
    // immediately before the first mobile source. Save a prefix only.
    // Remaining fixed and mobile sources retain their original ordering.
    // With visibility links the suffix contains only analytic mobile
    // lights. The caller restores the prefix's original link bits.
    uint base = (update.stationary & ~1u) + address*16;
    uint begin = 0;
    bool retained = (update.stationary & 1u) != 0;
    if (retained) {
        uint4 saved = captureBuffer.Load4(base);
        irradiance = asfloat(saved.xyz);
        rng.stream = saved.w;
        begin = update.firstMobile;
    }
    for (uint start = begin; start < count; start += 31) {
        uint eligible = 0;
        uint last = min(count,start+31u);
        for (uint i = start; i < last; ++i) {
            PointSource source = grid[0].points[i];
            // A mobile source always owns one slot, even outside its
            // range. Its motion cannot reshuffle samples of later lamps
            // on a receiver excluded by the spatial update.
            if (mobileSource(source)) {
                eligible |= 1u << (i-start);
                continue;
            }
            float3 delta = source.positionRange.xyz - p;
            float range = source.positionRange.w;
            float d2 = dot(delta, delta);
            if (d2 >= range*range || (d2 < 1e-8 && !meshSource(source))) continue;
            // A lamp whose center lies below the horizon may have a visible rim.
            float radius = source.intensityRadius.w;
            if (dot(m.n,delta) < -radius || dot(m.face,delta) < -radius || !any(source.intensityRadius.rgb > 0)) continue;
            eligible |= 1u << (i-start);
        }
        proof |= eligible;
        uint live = eligible & sources;
        // A replay can change the prefix while the first mobile source
        // is blocked. Visit its slot to save the sum even in that case.
        if (replay && update.stationary != 0) live |= 1u << update.firstMobile;
        [loop] while (live != 0) {
            uint bit = live & (0u-live);
            uint i = start+firstbitlow(live);
            live ^= bit;
            SampleSequence stream = rng;
            advancePairs(stream,countbits(eligible & (bit-1u)));
            // A mobile light always has an eligible slot, including
            // outside its range. Never start from a quantized RGB value.
            if (update.stationary != 0 && !retained && i == update.firstMobile) {
                captureBuffer.Store4(base,uint4(asuint(irradiance),stream.stream));
                if ((sources & bit) == 0) continue;
            }
            PointSource source = grid[0].points[i];
            if (meshSource(source)) {
                float2 offset = nextPair(stream);
                // Use unused bits below the sun to remember individual
                // area samples of the first few linked lights. Read rank
                // from the original links, never from this frame's hits.
                uint slot = countbits((replay ? sources : links) & (bit-1u));
                uint shift = count + samples*slot;
                bool stored = shift + samples <= 31u;
                uint alive = replay && stored ? ((packed >> shift) & allSamples) : allSamples;
                uint liveRays = 0u;
                // Accumulate visibility over the samples replay can
                // visit. Near-field sampling and glass always fall back.
                uint states = 0;
                NearEmitters nearby = (NearEmitters)0;
                AngularEmitter panel = (AngularEmitter)0;
                if (nearEmitter(source,p)) {
                    states = 3;
                    panel.prepare(source,p);
                    if (panel.omega == 0) nearby.includeLight(i,source);
                }
                // Use the strongest channel and nearest distance to the
                // bounding sphere. Keep four link bits and one RNG pair
                // per light regardless of the visibility sample count.
                uint paths = samples;
                if (fixedCard && nearby.reach == 0 && panel.omega == 0) {
                    paths = meshPaths(source,p);
                    alive &= (1u<<paths)-1u;
                }
                [loop] while (alive != 0) {
                    uint j = firstbitlow(alive);
                    alive &= alive - 1u;
                    float2 uv = emitterSequence(j,paths,offset);
                    if (nearby.reach > 0) {
                        // Cosine sampling cancels nl / pi. Keep the link
                        // through any temporary occlusion for replay.
                        float3 l = cosineDirection(m.n,uv);
                        if (dot(m.face,l) > 0)
                            irradiance += (pi/samples)*incidentMesh(p,m.face,l,nearby);
                        liveRays |= 1u<<j;
                        continue;
                    }
                    MeshSample point;
                    if (panel.omega > 0) {
                        point = panel.samplePoint(p,uv);
                        point.light = emittedRadiance(source)*(rangeFade(source,p)*panel.omega);
                    } else point = sampleEmitter(source,p,uv);
                    float nl = dot(m.n,point.direction);
                    if (point.pdf <= 0 || nl <= 0 || dot(m.face,point.direction) <= 0) continue;
                    bool potential, binary;
                    bool visible = emitterVisible(origin,point,potential,binary);
                    // A fixed opaque hit contributes zero through every pose.
                    // It need not agree with the live samples, even if this
                    // lamp has no room for an individual sample mask.
                    if (potential) states |= binary ? (visible ? 1u : 2u) : 3u;
                    if (visible)
                        irradiance += point.light*(nl*pathBeam(p,point.direction,point.reach)/paths);
                    if (potential) liveRays |= 1u<<j;
                }
                if ((replay || liveRays != 0) && states != 1) {
                    if (states == 2) proof &= ~bit;
                    else proof |= replayException(slot);
                }
                if (liveRays != 0) {
                    links |= bit;
                    if (stored) links |= liveRays << shift;
                }
                continue;
            }
            float3 delta = source.positionRange.xyz - p;
            float range = source.positionRange.w;
            float d2 = dot(delta,delta);
            if (d2 >= range*range || d2 < 1e-8) continue;
            float radius = source.intensityRadius.w;
            float2 offset = nextPair(stream);
            if (!spotSource(source) && dot(m.n,delta) > radius && dot(m.face,delta) > radius) {
                float d = sqrt(d2);
                float3 l = delta/d;
                bool potential;
                float tr = sphereTransmission(p,origin,m.n,l,d,min(1.0,radius*radius/d2),samples,offset,potential);
                if (potential) links |= bit;
                float flux = (1-smoothstep(.8*range,range,d))/d2;
                irradiance += source.intensityRadius.rgb*(dot(m.n,l)*tr*flux);
                continue;
            }
            if (spotImportance(source,delta*rsqrt(d2),min(1.0,radius*rsqrt(d2))) <= 0)
                continue;
#ifdef COSMIC_SOFTWARE
            [loop]
#endif
            for (uint j = 0; j < samples; ++j) {
                SphereSample q = sampleSphere(source,delta,d2,emitterSequence(j,samples,offset));
                float nl = dot(m.n,q.direction);
                if (nl <= 0 || dot(m.face,q.direction) <= 0 || q.gain <= 0) continue;
                bool potential;
                float visibility = sphereVisibility(p,origin,q.direction,q.reach,potential);
                if (potential) links |= bit;
                irradiance += source.intensityRadius.rgb*(nl*visibility*q.gain*pathBeam(p,q.direction,q.reach)/samples);
            }
        }
        advancePairs(rng,countbits(eligible));
    }
}
#endif

float3 uncoveredHemisphere(RayMaterial m, float3 p, uint points, inout SampleSequence rng,
                           out float3 lamps, out float3 skyLight, out float solarVisibility) {
    uint links;
    float3 value = cacheSun(p,m,rng,1,solarVisibility,0xffffffffu,links) / pi;
    SurfaceBRDF b = (SurfaceBRDF)0;
    b.n = m.n;
    b.diffuse = 1;
    lamps = offscreenLights(b,p,m.face,points,rng,true);
    value += lamps;
    float3 sky = cosineDirection(m.n,nextPair(rng));
    skyLight = 0;
    if (dot(m.face,sky) > 0)
        skyLight = skyValue(sky)*pathBeam(p,sky,150)*beamVisibility(rayStart(p,m.face),sky,150);
    return value + skyLight;
}

// Trace the relevant hemispheres on a miss, including the opposite
// incident hemisphere for a transmitting sheet.
float3 fallbackLight(RayContact hit, float3 p, float3 d, uint points, inout SampleSequence rng) {
    RayMaterial m = rayMaterial(hit,d,clamp(0.02*hit.t,0.005,0.16));
    // Mesh lights are integrated explicitly at the receiving vertex.
    if (m.kind == 5) return 0;
    bool sheet = sheetKind(m.kind);
    float wet = sheet ? 0 : m.layer;
    if (wet > 0) m.n = normalize(lerp(m.n,m.face,wet*(1-grid[0].film.w)));
    float3 lamps, sky;
    float visible;
    float3 incident = uncoveredHemisphere(m,p,points,rng,lamps,sky,visible);
    float3 back, single;
    float3 front = averageScattering(m,back,single);
    float3 value = front*incident + single*lamps;
    if (!sheet) {
        // Match broadReflectance for sky and preserve the directional
        // solar lobe. The one-sample cacheSun already includes weather.
        float3 f0 = cardFresnel(m,wet);
        float roughness = projectedRoughness(m,wet,single);
        float3 reflected = singleAlbedo(f0,ggxResponse(1,roughness).zw);
        value += (min(0.999,front+reflected)-front)*sky;
        value += solarReflection(m.n,f0,roughness,d,visible);
    } else if (any(back > 0)) {
        m.face = -m.face;
        m.n = -m.n;
        value += back*uncoveredHemisphere(m,p,points,rng,lamps,sky,visible);
    }
    return value;
}

// Cosine-weighted mean over both hemispheres. The broad term stored
// at capture already includes microfacet recycling and substrate losses.
float3 broadReflectance(SurfaceSample texel) {
    if (sheetCard(texel)) return unpackDiffuse(texel.diffuse);
    float2 mean = ggxResponse(1,cardRoughness(texel)).zw;
    float3 specular = singleAlbedo(unpackDiffuse(texel.specular),mean);
    return min(0.999,unpackDiffuse(texel.diffuse) + specular);
}

float3 cachedRadiance(RayContact hit, uint address, float3 d, bool firstIteration) {
    SurfaceSample texel = readSurface(address);
    float3 value = directLighting(texel,address);
    // The update reads last frame's bounce buffer. A newly
    // shown receiver has no valid data there. Camera gathers
    // already see this frame's completed update.
#ifdef COSMIC_UPDATE_CARDS
    if ((update.motion & 1u) != 0 && (cardMap[hit.packet].z & freshCard) != 0)
        firstIteration = true;
#endif
    if (!firstIteration) value += outgoing[address].rgb;
    value += cacheSolarReflection(texel, d);
    return value;
}

#if defined(COSMIC_BROAD_GATHER) || defined(COSMIC_SHORT_GATHER)
// The full estimator handles panes and uncharted hits. Restart those
// pixels from their original sequence so no random draws are lost.
bool broadIncident(float3 origin, float3 d, inout SampleSequence rng, out float3 li) {
    li = 0;
    RayContact hit = traceSurface(origin,d,0.0001,150,transportMask);
    if (hit.pane) return false;
    float3 value;
    if (hit.valid()) {
        uint address = findCard(hit,origin+d*hit.t,d);
        if (address == invalidCard) return false;
        value = cachedRadiance(hit,address,d,false);
    } else value = skyLookup(d,0) * grid[0].photometry.y;
    li = transportSegment(origin,d,hit.t,value,rng);
    return true;
}
#endif

float3 incidentRadiance(float3 origin, float3 d, uint points, bool firstIteration, inout SampleSequence rng) {
    RadiancePath path = followPanes(origin,d,rng);
    RayContact hit = path.hit;
    origin = path.origin;
    d = path.direction;
    float3 value;
    if (hit.valid()) {
        float3 p = origin + d * hit.t;
        uint address = findCard(hit, p, d);
        if (address != invalidCard) value = cachedRadiance(hit,address,d,firstIteration);
        else value = fallbackLight(hit,p,d,points,rng) + pathEmission(path);
    } else value = pathEnvironment(path);
    return pathResult(path,value,rng);
}

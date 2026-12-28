#include "Standard.slang"
#include "Deferred.slang"
#include "SurfaceConstants.slang"
#include "SurfaceLighting.slang"

// Bit 31 is free above the F0 or transmission payload and sheet side.
// The capture writes a new flag for this pose before any bounce reads it.
static const uint stablePose = 0x80000000u;
static const uint staggerPoses = 128u;
static const uint measurePoses = staggerPoses | 256u;

#ifdef COSMIC_CAPTURE_CARDS
#include "SurfaceEmitters.slang"

// A partially covered cell may have its representative point in a hole.
// Reproject a 5x5 subgrid into the original triangle, testing the exact
// opacity function. Never borrow lighting across a fold or from another
// triangle. Empty cells stay invalid and go to the hit-shading fallback.
bool refineCoverage(inout RayContact hit, uint axis, float density, bool posed) {
    if (coveredHit(hit.packet,hit.triangle,hit.barycentric)) return true;
    uint4 packet = drawPackets[hit.packet];
    uint first = packet.x + 3*hit.triangle;
    uint a0 = indexStream[first], a1 = indexStream[first+1], a2 = indexStream[first+2];
    // Only positions and normals are persistent in the bind tail. The
    // original UVs stay on the live mesh even when its positions move.
    MeshVertex v0 = loadVertex(a0), v1 = loadVertex(a1), v2 = loadVertex(a2);
    if (posed) {
        v0.position = bindPosition(a0);
        v1.position = bindPosition(a1);
        v2.position = bindPosition(a2);
    }
    float2 a = capturePlane(v0.position,axis)*density;
    float2 u = capturePlane(v1.position,axis)*density - a;
    float2 v = capturePlane(v2.position,axis)*density - a;
    float det = u.x*v.y-u.y*v.x;
    if (abs(det) < 1e-12) return false;
    float2 corner = floor(a + u*hit.barycentric.x + v*hit.barycentric.y) - a;
    float4 material = materials[packet.z];
    float best = 2;
    [loop] for (int i = 0; i < 25; ++i) {
        float2 offset = (float2(i%5,i/5)+0.5)*0.2;
        float2 d = corner + offset;
        float2 bary = float2(d.x*v.y-d.y*v.x,u.x*d.y-u.y*d.x)/det;
        if (min(bary.x,bary.y) < 0 || bary.x+bary.y > 1) continue;
        float cost = dot(offset-0.5,offset-0.5);
        if (cost >= best) continue;
        float4 uv = v0.uv + (v1.uv-v0.uv)*bary.x + (v2.uv-v0.uv)*bary.y;
        float alpha = vertexTint(a0,a1,a2,float3(1-bary.x-bary.y,bary)).a;
        SurfaceInputs additional=triangleInputs(uint3(a0,a1,a2),float3(1-bary.x-bary.y,bary),0,0,packet.z);
        if (!covered(material,uv,packet.z,alpha,additional)) continue;
        hit.barycentric = bary;
        best = cost;
    }
    return best < 1;
}
#endif

#ifdef COSMIC_CAPTURE_CARDS

void clearReceiver(uint address, uint linkAddress) {
    SurfaceSample empty = (SurfaceSample)0;
    empty.diffuse = uncoveredTexel;
    writeSurface(address,empty);
    if (update.links != 0) captureBuffer.Store(linkAddress,0);
}

// Keep the direct solar term independent of the captured lamp irradiance.
// Full capture and in-place updates must use the SAME stored receiver and
// stratification, including on the two opposite faces of a thin material.
float sampleSolarDisk(SurfaceSample texel, SampleSequence rng) {
    if (grid[0].photometry.x <= 0 || texel.diffuse==uncoveredTexel) return 0;
    float3 face = cardNormal(texel.normals);
    float3 direction = solarAxis();
    float3 n = cardNormal(texel.normals >> 16);
    if (min(dot(face,direction),dot(n,direction)) <= -sourceSine()) return 0;
    float3 origin = rayStart(texel.position,face);
    bool potential;
    return sourceVisibility(origin,direction,sourceSine(),rayReach(),nextPair(rng).x,4,potential,false,0u,face,n) *
           pathBeam(texel.position,direction,rayReach());
}

void refreshSun(uint address, SampleSequence rng) {
    SurfaceSample texel = readSurface(address);
    uint visibility = uint(round(saturate(sampleSolarDisk(texel,rng))*255));
    captureBuffer.Store(address*32+20,(texel.light.y & 0x00ffffffu) | (visibility << 24));
}
#endif

#ifdef COSMIC_UPDATE_CARDS
groupshared float3 oppositeLight[64];
// A completed receiver has a positive history count in its upper
// byte. Empty receivers have all bits clear. Neither can alias this
// intermediate value, even when the 24-bit sample ordinal wraps.
static const uint pendingBounce = 0x00ffffffu;

// The sample count never exceeds 128. Use the top two bits together
// only between lookup and completion, leaving all three floats intact
// for a terminal hit's barycentrics and distance. Each dispatch has
// the same packet count. Out-of-range IDs use the normal path replay.
static const uint terminalBounce = 0xc0000000u;
uint packetBits() {
    return min(30u,firstbithigh(max(1u,update.packets-1u))+1u);
}
BounceHistory deferredBounce(RayContact terminal) {
    BounceHistory result = (BounceHistory)0;
    result.samples = pendingBounce;
    uint bits = packetBits();
    if (terminal.packet < (1u << bits) && terminal.triangle <= (~terminalBounce >> bits)) {
        result.rgb = float3(terminal.barycentric,terminal.t);
        result.samples = terminalBounce | (terminal.triangle << bits) | terminal.packet;
    }
    return result;
}

// All passes use the absolute group ID, even across scratch-buffer
// batches. The lookup and replay decisions must agree on every tick.
bool heldBounceGroup(uint groupID) {
    if (update.iteration==0 || update.iteration<update.warmup ||
        update.period<=1 || variableSun()) return false;
    uint phase = update.iteration-update.warmup;
    return ((hash32(groupID) ^ phase) & (update.period-1)) != 0;
}

#if defined(COSMIC_TRACE_CARDS) || defined(COSMIC_RESOLVE_CARDS)
static const uint tracedBounce = 0x00fffffeu;

// Each dispatch starts on a multiple of pathRows. The group ID remains
// absolute for chart and sampling purposes. Only the scratch address
// wraps at batch boundaries, after the previous batch has consumed it.
uint pathRecord(uint groupID, uint lane) {
    return update.pathOffset + 5u*((groupID%(update.pathRows*256u))*64u+lane);
}

// Preserve the complete incidentEndpoint inputs without quantizing
// positions, radiance, ray direction or the random sequence. Distance
// to earlier interfaces and the pane flag are local to followPanes.
void storePath(uint base, RadiancePath path, SampleSequence rng) {
    BounceHistory a = {float3(path.hit.barycentric,path.hit.t),path.hit.packet};
    BounceHistory b = {path.origin,path.hit.triangle};
    BounceHistory c = {path.direction,rng.stream};
    BounceHistory d = {path.scatter,uint(path.reflected)};
    BounceHistory e = {path.transmittance,rng.index};
    updated[base] = a;
    updated[base+1] = b;
    updated[base+2] = c;
    updated[base+3] = d;
    updated[base+4] = e;
}

RadiancePath loadPath(uint base, out SampleSequence rng) {
    BounceHistory a = updated[base], b = updated[base+1], c = updated[base+2];
    BounceHistory d = updated[base+3], e = updated[base+4];
    RadiancePath path = (RadiancePath)0;
    path.hit.barycentric = a.rgb.xy;
    path.hit.t = a.rgb.z;
    path.hit.packet = a.samples;
    path.hit.triangle = b.samples;
    path.origin = b.rgb;
    path.direction = c.rgb;
    path.scatter = d.rgb;
    path.reflected = d.samples != 0;
    path.transmittance = e.rgb;
    rng.index = e.samples;
    rng.stream = c.samples;
    return path;
}
#endif
#ifdef COSMIC_LOOKUP_CARDS
groupshared uint oppositePending[64];
#endif

bool nearDeformation(float3 p) {
    uint start = update.motionCells;
    float3 origin = asfloat(cardMap[start].xyz);
    float3 scale = asfloat(cardMap[start+1].xyz);
    float3 cell = (p-origin)*scale;
    if (any(cell < 0) || any(cell >= 32)) return false;
    uint3 at = uint3(cell);
    return (cardMap[start+2+8*at.y+at.x/4][at.x&3] & (1u<<at.z)) != 0;
}
#endif

[shader("compute")]
[numthreads(64,1,1)]
void surfaceCS(uint3 group : SV_GroupID, uint lane : SV_GroupIndex) {
    uint groupID = group.y * 256 + group.x;
    if (groupID >= update.groups) return;
#ifdef COSMIC_UPDATE_CARDS
    // On a stationary held group the first pass already copied every
    // completed history. No lane can contain a pending or traced bounce.
    // Exit uniformly before loading task or sheet data. Moving groups
    // still require the per-receiver deformation and history tests.
    if ((update.resolvePending != 0 || update.preserveHeld != 0) &&
        update.motion == 0 && heldBounceGroup(groupID)) {
        if (update.resolvePending != 0) return;
        // Two consecutive stationary holds mean both slots already
        // contain identical history. The first hold still copies it.
        uint previous = update.iteration - update.warmup - 1u;
        if (((hash32(groupID) ^ previous) & (update.period-1u)) != 0) return;
    }
#endif
#if defined(COSMIC_CAPTURE_CARDS) && !defined(COSMIC_SOFTWARE)
    // Each batch covers four original 64-lane tasks. Recover the exact
    // group and lane before looking up a material or seeding its RNG.
    if ((update.motion & compactShadowReplay) != 0) {
        uint first = (groupID/4)*65;
        uint count = outgoing[first].samples;
        if (count < 256) {
            uint index = (groupID&3u)*64u+lane;
            if (index >= count) return;
            uint work = outgoing[first+1+index/4].samples;
            uint code = (work >> (8u*(index & 3u))) & 255u;
            groupID = (groupID&~3u)+code/64u;
            lane = code&63u;
        }
    }
#elif defined(COSMIC_CAPTURE_CARDS) && defined(COSMIC_SOFTWARE)
    if ((update.motion & 16u) != 0) {
        uint index = groupID*64+lane;
        uint tail = update.packets+update.groups;
        if (index >= cardMap[tail].x) return;
        uint code = cardMap[tail+1+index/4][index&3u];
        groupID = code/64;
        lane = code&63u;
    }
#endif
    uint4 task = cardMap[update.packets + groupID];
    bool active = lane < (task.z & 255u);
    uint4 map = cardMap[task.x];
    uint address = receiverBase(map) + task.y + lane;
#ifdef COSMIC_RESOLVE_CARDS
    // Keep the material and visibility loops independent of the sheet
    // barrier. Only traced exceptions read the temporary path buffer.
    if (!active) return;
    if (updated[address].samples != tracedBounce) return;
    SampleSequence rng;
    RadiancePath path = loadPath(pathRecord(groupID,lane),rng);
    BounceHistory result;
    result.rgb = incidentEndpoint(path,update.points,update.iteration == 0,rng);
    result.samples = pendingBounce;
    updated[address] = result;
#else
    bool fresh = (update.motion & 1u) != 0 && (map.z & freshCard) != 0;
#ifdef COSMIC_CAPTURE_CARDS
    if (!active) return;
    uint sampleIndex = 0;
#else
    bool paired = skipSheets == 0 && asfloat(map.w) < 0;
    // Two-sided solids have independent receivers. Only a transmitting
    // sheet needs its partner's sample. Use the group's common draw,
    // including for lanes beyond the last receiver. Where authored sheen
    // or diffuse transmission can vary per hit, keep the whole pair.
    bool exchange = paired && ((materialFeatures & (36u << 23)) != 0 ||
                               sheetKind(float(uint(materials[drawPackets[task.x].z].y))));
    // Replay unresolved paths from the original history and sample
    // sequence. Inactive lanes of a paired group still owe a barrier.
    uint continuation = 0;
    if (update.resolvePending != 0) {
        if (active) {
            uint tag = updated[address].samples;
            if ((tag & terminalBounce) == terminalBounce) continuation = tag;
            active = tag == pendingBounce || continuation != 0;
        }
#ifdef COSMIC_TRACE_CARDS
        if (!active) return;
#else
        if (!active && !exchange) return;
#endif
    }
    uint sampleIndex = update.iteration;
    BounceHistory prior = (BounceHistory)0;
    if (update.iteration > 0 && !fresh) {
        if (active) prior = outgoing[address];
        // Keep posed cards and both halves of sheets on the same tick.
        // Only single-sided groups may diverge before the sheet barrier.
        bool fixedReceiver = (map.y & movingCard) == 0 && !paired && (task.z & 0xff00u) == 0;
        uint motion = update.motion & ~measurePoses;
        if ((motion == 0 || (motion == 1 && fixedReceiver)) && heldBounceGroup(groupID)) {
            if (motion == 0 || !active) {
                if (active) updated[address] = prior;
                return;
            }
            if (!nearDeformation(surfaceSamples[address].position)) {
                updated[address] = prior;
                return;
            }
        }
        sampleIndex = prior.samples & 0x00ffffffu;
    }
#endif
    SampleSequence rng = sequenceAt(uint2(address, task.x), sampleIndex, 341);
#ifdef COSMIC_CAPTURE_CARDS
    // The aligned tail offset doubles as an enable flag. Bit zero asks
    // for a replay of the exact source sequence of a fixed receiver.
    bool orbit = (update.sunMotion & 1u) != 0;
    if ((update.sunMotion & 2u) != 0) {
        refreshSun(address,rng);
        return;
    }
    uint linkAddress = (update.links & ~3u) + address*4;
    bool fixedCard = (map.y & movingCard) == 0;
    if (update.movingOnly != 0 && fixedCard) return;
    // Rebuild links on a material edit or a changed rigid shadow.
    bool newMaterial = (update.motion & 2u) != 0 && (task.z & 65536u) != 0;
    bool relight = (update.motion & 4u) != 0 && (task.z & 131072u) != 0;
#ifndef COSMIC_SOFTWARE
    // A pure light update can reuse the complete mapping. Mixed
    // updates can refine the CPU's replay list with the same test.
    // Both need this view's old lights to match the surface cache.
    if ((update.motion & 8u) != 0 && (fixedCard || (update.motion & settledPose) != 0) && !newMaterial) {
        bool onlyLights = (update.motion & 3u) == 0 && update.sunHistory == 0;
        if ((onlyLights || relight) && !movingLightAt(readSurface(address).position)) {
            if (onlyLights) return;
            relight = false;
        }
    }
#endif
    bool replay = (update.links & 1u) != 0 && fixedCard && !newMaterial && !relight;
    uint sources = 0xffffffffu;
    uint packed = 0;
    if (replay) {
        // Only the low source bits and the sun index the influence table.
        // Spare bits encode individual unblocked area samples.
        packed = captureBuffer.Load(linkAddress);
        uint localMask = (1u << min(update.points,31u))-1u;
        sources = packed & (0x80000000u | localMask);
        // A solar mask is valid only for the direction at which it was
        // captured. An orbit updates all solar rays while retaining the
        // links to stationary local light sources.
        if (orbit) sources &= 0x7fffffffu;
        if (sources == 0 || ((update.links & 2u) != 0 &&
                             !needsRelight(cardMap,readSurface(address).position,sources))) {
            if (orbit) refreshSun(address,rng);
            return;
        }
    }
    // A two-sided solid has two addresses even with opaque-only rays.
    bool paired = asfloat(map.w) < 0;
    uint offset = task.y + lane;
    uint sample = (map.y & ~movingCard) + (paired ? offset/2 : offset) * 2;
    uint bary = cards[sample+1];
    float2 uv = float2(uint2(bary, bary >> 16) & 0xffffu) / 65535.0;
    uv.y = min(uv.y, 1 - uv.x);
    RayContact hit = {0, task.x, cards[sample], uv, false};
    uint axes = cards[(map.x & chartAddress)+15+hit.triangle/16];
    uint axis = (axes >> (2*(hit.triangle&15))) & 3;
    float density = abs(asfloat(map.w));
    bool posed = (map.y & movingCard) != 0;
    SurfaceSample texel;
    if (paired && (materialAttributes & 64u) != 0 && !refineCoverage(hit,axis,density,posed)) {
        clearReceiver(address,linkAddress);
        return;
    }
    float alpha;
    RayMaterial m = resolveRayMaterial(hit,0,rcp(density),texel.position,alpha,
                                       paired && (offset & 1u) != 0,axis,posed);
    if (!any(m.face != 0)) {
        clearReceiver(address,linkAddress);
        return;
    }
    const bool sheet = (sheetKind(m.kind) || opticalSheet(m.clear)) && paired;
    float wet = sheet ? 0 : m.layer;
    if (wet > 0) m.n = normalize(lerp(m.n,m.face,wet*(1-grid[0].film.w)));
    texel.normals = packCardNormal(m.face) | (packCardNormal(m.n) << 16);
    float3 transmission, single;
    float3 front = averageScattering(m,transmission,single);
    // Lamp direction is lost at capture. Retain the hemispheric mean
    // of the dry and coated single-scatter lobes. Sunlight has a directional term
    // evaluated separately at the hit. Sheets store incident energy.
    float3 solarResponse = sheet ? float3(1) : front;
    float3 lampResponse = solarResponse + single;
    float roughness = projectedRoughness(m,wet,single);
    texel.diffuse = packCardDiffuse(front);
    float solarVisibility;
    uint links;
    // Fixed attachments keep exactly the same sample sequence for a
    // partial replay. Posed attachments use the spare link word for a
    // running estimate of incident local light, independent of the sun.
    bool keepLamp = !fixedCard && update.links != 0 && update.period > 1;
    // Bit 18 marks an animated receiver in a changed rigid shadow.
    // Replace its local lamp estimate immediately, even at rest.
    bool relightPose = (update.motion & 1u) != 0 && (task.z & 262144u) != 0;
    if (relightPose && !fresh)
        relightPose = inRigidShadow(cardMap,texel.position,task.w) ||
                      inRigidShadow(cardMap,readSurface(address).position,task.w);
    bool stochastic = keepLamp && update.lampRays != 0 && !relightPose;
    bool measure = !fixedCard && (update.motion & measurePoses) != 0;
    float retention = 0;
    uint priorSun = 0;
    if (!fresh && !relightPose && (stochastic || measure))
        retention = lampRetention(texel.position,m.n,address,(update.motion & 4u) != 0,priorSun);
    // Only the posed lamp path is eligible for early termination.
    // The lamp resolve also restores full solar quality on pause.
    bool reduce = stochastic && (update.motion & staggerPoses) != 0 && retention > .74 &&
                  (priorSun == 0 || priorSun == 255);
    uint initialStream = rng.stream;
    float3 sun = 0;
    bool retained = (update.stationary & 1u) != 0;
    // A posed lamp prefix excludes the sun. Re-evaluate the solar
    // term exactly as in the dense resolve before adding it separately.
    if (retained && !keepLamp) {
        solarVisibility = float(captureBuffer.Load(address*32+20) >> 24) / 255.0;
        links = 0;
    } else if (orbit) {
        // Reserve the first pair even when the sun is below the horizon.
        // Otherwise a sunrise would move the stratification of every lamp.
        solarVisibility = sampleSolarDisk(texel,rng);
        nextPair(rng);
        links = 0;
    } else sun = cacheSun(texel.position,m,rng,4,solarVisibility,sources,links,
                          reduce ? (priorSun == 0 ? 1u : 2u) : 0u);
    float3 direct;
    if (stochastic) {
        float history = retention;
        float3 lamp = movingEmitterLight(texel.position,m.n,m.face,update.points,
                                         uint2(address,task.x),update.iteration,update.lampRays,address-lane,history);
        if (history > 0) lamp = lerp(lamp,unpackLamp(captureBuffer.Load(linkAddress)),history);
        if (history < 1) captureBuffer.Store(linkAddress,packLamp(lamp));
        direct = (sun/pi)*solarResponse + lamp*lampResponse;
    } else {
        // The mobile-light checkpoint stores one RGB prefix. Fold
        // sunlight into the same units before adding any lamp energy
        // so replay can resume with exactly the original FP32 sum.
        float3 energy = keepLamp ? float3(0) : sun*(solarResponse/max(lampResponse,1e-8));
        uint proof = rng.stream != initialStream ? solarPair : 0u;
        addEmitters(energy,texel.position,m,update.points,rng,sources,links,replay,packed,address,fixedCard,proof);
        if (retained && fixedCard && update.links != 0) {
            // The analytic suffix is evaluated relative to firstMobile.
            // Replace just its source bits. Keep the sun, mesh masks and
            // packed area samples for the next deformation replay.
            uint suffix = (1u << update.points) - (1u << update.firstMobile);
            links = (captureBuffer.Load(linkAddress) & ~suffix) | (links << update.firstMobile);
        }
        if (fixedCard && update.replayOffset != 0) captureBuffer.Store(update.replayOffset + address*4,proof);
        if (keepLamp) captureBuffer.Store(linkAddress,packLamp(energy/pi));
        direct = (energy/pi)*lampResponse;
        if (keepLamp) direct += (sun/pi)*solarResponse;
    }
    if (update.links != 0 && fixedCard && !replay) captureBuffer.Store(linkAddress,links);
    if (sheet) {
        texel.diffuse |= sheetBit;
        texel.specular = packDiffuse(transmission) | ((offset & 1u) != 0 ? sheetBit : 0u);
    } else {
        texel.specular = packDiffuse(cardFresnel(m,wet));
    }
    // A small displacement and consistent normals permit a longer
    // history even if another joint on this mesh moved quickly.
    if (measure && retention > .74) texel.specular |= stablePose;
    // Opaque cards store outgoing direct radiance. Self-emission is
    // independent of sunlight, lamp visibility and surface reflectance.
    if (!sheet) direct += m.lighting.rgb;
    texel.light = packLighting(direct, roughness, solarVisibility);
    writeSurface(address,texel);
#else
    SurfaceSample texel = (SurfaceSample)0;
    if (active) texel = surfaceSamples[address];
    bool occupied = active && texel.diffuse!=uncoveredTexel;
    float3 radiance = 0;
    float3 opposite = 0;
#ifdef COSMIC_LOOKUP_CARDS
    bool pending = false;
    RayContact terminal = (RayContact)0;
    terminal.packet = invalidCard;
#endif
    bool sheet = sheetCard(texel);
    bool stable = occupied && (update.motion & measurePoses) != 0 && (texel.specular & stablePose) != 0;
    uint other = (texel.specular & sheetBit) != 0 ? address-1 : address+1;
    // Both sides must agree on any skipped ray. All lanes still reach
    // the group barrier. A newly covered receiver builds history first.
    uint history = prior.samples >> 24;
    if (stable && sheet) {
        stable = (surfaceSamples[other].specular & stablePose) != 0;
        history = min(history, outgoing[other].samples >> 24);
    }
    bool halfRate = (update.motion & staggerPoses) != 0;
    // Two scrambled streams interleave on stable receivers. Full rate
    // evaluates both, half rate always follows the first. Striding one
    // low-discrepancy sequence by two would repeat a single half of it.
    uint phase = (hash32(groupID) ^ update.iteration) & 1u;
    bool hold = stable && halfRate && history >= 10 && phase != 0;
    if (stable) rng = sequenceAt(uint2(address, task.x), update.iteration >> 1, 347u + phase);
    if (occupied && !hold) {
        float3 face = cardNormal(texel.normals);
        float3 n = cardNormal(texel.normals >> 16);
        float3 origin = rayStart(texel.position, face);
        float2 xi = nextPair(rng);
        float3 back = n;
        if (sheet) back = -cardNormal(surfaceSamples[other].normals >> 16);
        // One incident path estimates reflection toward this side and
        // transmission toward the other. Sample a mixture of the two
        // cosine lobes so normal maps can lean differently on each side.
        float3 axis = n;
        if (sheet) axis = nextPair(rng).x < 0.5 ? back : n;
        float3 d = cosineDirection(axis,xi);
        // Keep only the normalized mixture weights live over traversal.
        float2 weight = float2(1,0);
        if (sheet) {
            float a = saturate(dot(n,d)), b = saturate(dot(back,d));
            weight = float2(a,b)*(2/max(a+b,1e-8));
        }
        float3 incident = 0;
#ifdef COSMIC_LOOKUP_CARDS
        // Traversal already tested the horizon. An untraced partner's
        // pending record was cleared to zero. Do not classify a grazing
        // direction twice in separately optimized pipelines.
        if (update.resolvePending != 0) incident = updated[address].rgb;
        else
#endif
        // A saved hit already passed lookup's horizon test. In a split
        // trace never leave its contact data in the incident-light slot
        // because a separately optimized grazing dot rounded to zero.
        if (continuation != 0 || dot(face,d) > 0) {
#ifdef COSMIC_LOOKUP_CARDS
            // Most rays terminate on a cached surface or the sky. Keep
            // traversal of those paths independent of the material,
            // refraction and explicit light loops for exceptional hits.
            pending = !broadIncident(origin,d,rng,incident,update.iteration == 0,terminal);
#else
            // Both kernels regenerate the ray and RNG from the same
            // sample ordinal. At the first opaque hit followPanes has
            // unit transmission and no scatter or reflected segment.
            RadiancePath path = (RadiancePath)0;
            [branch] if (continuation != 0) {
                uint bits = packetBits();
                float3 contact = updated[address].rgb;
                path.hit.packet = continuation & ((1u << bits)-1u);
                path.hit.triangle = (continuation & ~terminalBounce) >> bits;
                path.hit.barycentric = contact.xy;
                path.hit.t = contact.z;
                path.origin = origin;
                path.direction = d;
                path.transmittance = 1;
            } else path = followPanes(origin,d,rng);
#ifdef COSMIC_TRACE_CARDS
            // A pane may end at the sky or another cached receiver.
            // Only a missing or directional surface needs shading.
            RayContact hit = path.hit;
            uint card = invalidCard;
            if (hit.valid()) {
                if (!directionalMaterial(hit)) card = findCard(hit,path.origin+path.direction*hit.t,path.direction);
            }
            if (hit.valid() && card == invalidCard) {
                storePath(pathRecord(groupID,lane),path,rng);
                updated[address].samples = tracedBounce;
            } else {
                float3 endpoint;
                if (hit.valid()) endpoint = cachedRadiance(hit,card,path.direction,update.iteration == 0);
                else endpoint = pathEnvironment(path);
                updated[address].rgb = pathResult(path,endpoint,rng);
            }
#else
            incident = incidentEndpoint(path,update.points,update.iteration == 0,rng);
#endif
#endif
        }
        opposite = incident*weight.y;
        radiance = broadReflectance(texel)*(incident*weight.x);
    }
#ifndef COSMIC_TRACE_CARDS
    if (exchange) {
        // Dispatches start on pair boundaries. The last group must reach
        // the barrier even for the inactive lanes of a partial card.
        oppositeLight[lane] = opposite;
#ifdef COSMIC_LOOKUP_CARDS
        oppositePending[lane] = uint(pending);
#endif
        GroupMemoryBarrierWithGroupSync();
#ifdef COSMIC_LOOKUP_CARDS
        // A sheet uses the sample from both sides. Replay both or
        // neither so the completion pass never sees a missing partner.
        pending = pending || oppositePending[lane^1u] != 0;
#endif
        if (sheetCard(texel)) radiance += unpackDiffuse(texel.specular)*oppositeLight[lane^1u];
    }
#ifdef COSMIC_LOOKUP_CARDS
    if (pending && active) {
        // A sheet may be pending solely because of its opposite side.
        // Replay these pairs together from their original state.
        if (exchange) terminal.packet = invalidCard;
        updated[address] = deferredBounce(terminal);
        return;
    }
#endif
    if (hold) {
        updated[address] = prior;
        return;
    }
    if (!occupied) {
        if (active) updated[address] = (BounceHistory)0;
        return;
    }
    // Only the stochastic indirect component has temporal memory. Direct
    // lighting is resolved from current material, visibility and weather at
    // every read, so it can change independently of the bounce history.
    if (!all(isfinite(radiance))) radiance = 0;
    uint cap = variableSun() || update.motion != 0 ? 24u : 128u;
    uint localCap = (task.z >> 8) & 255u;
    // A light-only refresh may reuse an older geometry mapping. Its
    // local caps only apply on the pose or material edit that set them.
    if ((update.motion & 3u) != 0 && localCap != 0) cap = localCap;
    // At most 13.5 mm per step. A half-rate history of 12 estimates
    // spans the same 24 steps and less than the 35 cm travel bound.
    if (stable) cap = halfRate ? 12u : 24u;
    if ((update.motion & measurePoses) != 0 && (map.y & movingCard) == 0 && localCap == 0) cap = 32;
    if (update.sunHistory != 0) cap = min(cap,update.sunHistory);
    if ((update.motion & 4u) != 0) cap = min(cap,6u);
    uint count = min((prior.samples >> 24)+1u,cap);
    BounceHistory next;
    next.rgb = count > 1 ? max(0,lerp(prior.rgb,radiance,rcp(float(count)))) : radiance;
    next.samples = (count << 24) | ((sampleIndex+1u) & 0x00ffffffu);
    updated[address] = next;
#endif
#endif
#endif
}

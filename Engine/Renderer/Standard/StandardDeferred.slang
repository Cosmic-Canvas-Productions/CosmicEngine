#include "Standard.slang"
#include "Deferred.slang"
#ifndef COSMIC_RAY_QUERY
#include "MaterialChart.slang"
#endif
#ifdef COSMIC_CACHE
#include "CacheGather.slang"
#endif

GBuffer evaluateMaterial(uint materialIndex, uint instanceID, bool front, float3 world, float3 normal, float4 uv,
                         Gradients grad, float3 previousWorld, float4 tint,SurfaceInputs inputs,uint mode) {
    // Surface derivatives have no plane on a line or point. A supplied
    // tangent still defines the normal map basis in mappedNormal.
    if (mode!=0) { grad.dx=0; grad.dy=0; }
    float4 material = materials[materialIndex];
    float4 previous = mul(camera.previousViewProjection,float4(previousWorld,1));
    float travel = length(world-previousWorld);
    if (travel < 1e-5*(1+abs(previous.w))) travel = 0;
    bool temporal = (camera.flags & 1u) != 0 && camera.history != 0;
    bool moving = movingCamera() || travel > 0;
    float footprint = temporal ? 0.6*camera.renderScale : 1;
    MaterialExtras extra = materialExtras(materialIndex);
    extra.inputs=inputs;
    extra.inputs.footprint=footprint;
    float3 albedo = materialBase(material.x,uv,grad.tx * footprint,grad.ty * footprint,extra).rgb * tint.rgb;
    // Moving surfaces need a wider normal footprint to avoid specular
    // flashes. Preserve fine color and locked-camera subpixel detail.
    float surfaceWidth = temporal && moving ? camera.renderScale : footprint;
    float4 reflectance;
    extra.inputs.footprint=surfaceWidth;
    SubstrateSamples samples;
    float4 packed = materialSurface(material.x,uv, grad.tx * surfaceWidth, grad.ty * surfaceWidth, extra,reflectance,samples);
    float width = temporal && !moving ? .25*camera.renderScale : footprint;
    packed.z = filteredRoughness(packed.z,normal,grad.nx,grad.ny,width);
    float3 geometric = faceCamera(normal, world);
    extra.inputs.footprint=1;
    float3 n = mappedNormal(geometric, grad.dx, grad.dy,textureDx(grad.tx,extra,extra.sampling.z),
                            textureDy(grad.ty,extra,extra.sampling.z),packed.xy,inputs.tangent);
    extra.inputs.footprint=footprint;
    GBuffer result;
    result.emission = sampledLighting(uv, grad.tx * footprint, grad.ty * footprint, extra);
    result.base = float4(albedo, 1);
    // Resolve the full emitter ID before writing a half-float target.
    // The albedo diagnostics still show the original sampled material.
    if (material.y == 2) result.base.a = usesUnlitColor(material) ? unlitBaseColorMode : 0;
    if (material.y == 5 && camera.debug != 1 && camera.debug != 6 && camera.debug != 50)
        result.base.rgb = front ? visibleEmitter(emitterCode(instanceID,materialIndex),albedo) : 0;
    float3 face = cross(grad.dx, grad.dy);
    face = dot(face, face) > 1e-24 ? faceCamera(face, world) : geometric;
    float3 view = towardCamera(object.eyeTime.xyz,world);
    extra.inputs.footprint=surfaceWidth;
    SurfaceLayer clear = readInterface(uv,grad.tx*surfaceWidth,grad.ty*surfaceWidth,extra,
        geometric,grad.dx,grad.dy,face,view,instanceID,samples);
    // Keep the dielectric unmixed until shading, just like a unit
    // specular layer. Iridescence evaluates it separately from metal.
    if (material.y==0 && clear.ior>0 && clear.ior!=1.5 && reflectance.a==0)
        reflectance=float4(float3(interfaceF0(clear.ior)),-1);
#if defined(COSMIC_OUTPUT_CLEARCOAT) || defined(COSMIC_OUTPUT_OPTICAL)
    float4 coat=0;
    if (clear.amount>0) {
        coat=float4(encodeNormal(clear.normal),clear.amount,
            filteredRoughness(clear.rough,normal,grad.nx,grad.ny,width));
        result.emission.rgb *= 1-clearWeight(clear,view);
    }
#endif
#ifdef COSMIC_OUTPUT_OPTICAL
    result.reflectance=uint4(opticalPair(reflectance),packInterference(clear.iridescence));
    result.clearcoat=uint4(opticalPair(coat),opticalPair(clear.sheen));
    result.physical=uint4(opticalPair(clear.diffuseTransmission),packLobes(clear));
#else
    result.reflectance=opticalPair(reflectance);
#ifdef COSMIC_OUTPUT_CLEARCOAT
    result.clearcoat=opticalPair(coat);
#endif
#endif
    n = validShadingNormal(n,face,towardCamera(object.eyeTime.xyz,world));
    result.normal = float4(encodeNormal(material.y == 1 ? geometric : n), encodeNormal(face));
    // Reserve a G-buffer class for diffuse transmission and sheen. It
    // routes the pixel to both hemispheres without changing scene kinds.
    float kind=material.y==0 && opticalSheet(clear) ? 9 : material.y;
    result.surface = float4(packed.z, metalContent(material.y,packed.w),
                            storeFilm(layerWeight(material,world,face,packed.w)), kind / 255.0);
    // Validate history against the same material point before motion.
    // Camera motion alone cannot predict this depth on a moving surface.
    float2 motion = motionVector(mul(object.viewProjection, float4(world, 1)), previous);
    float previousDepth = parallelCamera() ? lerp(grid[0].cameraClip.y,grid[0].cameraClip.x,previous.z) : previous.w;
    result.velocity = float4(motion,clamp(previousDepth,0,65504),min(travel,65504));
    if (mode>=3) {
        result.base.a=unlitBaseColorMode;
        result.surface=float4(1,0,0,2.0/255.0);
        // Keep HDR emission separate from the linear albedo so lighting
        // and exposure can apply their distinct multipliers.
        extra.inputs.footprint=footprint;
        result.emission=sampledLighting(uv,grad.tx*footprint,grad.ty*footprint,extra);
    }
    if (usesUnlitColor(material)) result.emission.rgb=0;
    if (streamTextures != 0 && (camera.flags & 16u) != 0) {
        uint count, stride;
        materials.GetDimensions(count,stride);
        float age = materials[count-2u-materialIndex/4u][materialIndex%4u];
        // Age zero invalidates previous lighting, AO and resolved color
        // only at the pixels that reference the changed pair. Encode the
        // short stationary integration count where there is no travel.
        if (age == 0) result.velocity.z = 0;
        if (travel == 0 && age < 64 && (camera.flags & 4u) != 0) result.velocity.w = -1-age;
    }
    return result;
}

// Reference path using the fixed-function interpolator and helper lanes.
struct MaterialVertex {
    float4 clip : SV_Position;
    float3 world;
    float3 normal;
    float4 uv;
    float3 previousWorld;
    nointerpolation uint instanceID;
    float4 tint;
    float4 tangent;
    RasterUV additional;
};

MaterialVertex materialVertex(float3 position, float3 normal, float4 uv, uint slot, float3 previous, uint index, RasterUV extra) {
    MaterialVertex v;
    v.instanceID = slot;
    v.tint = vertexTint(index);
    v.tangent=vertexTangent(index,instances[slot].world);
    v.additional=extra;
    v.world = mul(instances[slot].world, float4(position, 1)).xyz;
    v.clip = mul(object.viewProjection, float4(v.world, 1));
    v.normal = instanceNormal(instances[slot],normal);
    v.uv = uv;
    v.previousWorld = mul(instances[slot].previous,float4(previous,1)).xyz;
    return v;
}

[shader("vertex")]
MaterialVertex gbufferVS(float3 position : POSITION, float3 normal : NORMAL, float4 uv : TEXCOORD0,
                         uint slot : SV_VulkanInstanceID, uint index : SV_VulkanVertexID,
                             out float pointSize : SV_PointSize) {
    pointSize=1;
    return materialVertex(position,normal,uv,slot,position,index,directUVs(index));
}

[shader("vertex")]
MaterialVertex gbufferPoseVS(float3 position : POSITION, float3 normal : NORMAL, float4 uv : TEXCOORD0,
                             uint slot : SV_VulkanInstanceID, uint index : SV_VulkanVertexID,
                             out float pointSize : SV_PointSize) {
    pointSize=1;
    return materialVertex(position,normal,uv,slot,previousPosition(index,position,instances[slot].upper.w),index,directUVs(index));
}

[shader("vertex")]
MaterialVertex pulledGBufferVS(uint slot : SV_VulkanInstanceID, uint corner : SV_VulkanVertexID,
                               out float pointSize : SV_PointSize) {
    pointSize=1;
    RasterVertex v=pullVertex(corner);
    return materialVertex(v.position,v.normal,v.uv,slot,v.position,v.index,v.additional);
}

[shader("vertex")]
MaterialVertex pulledGBufferPoseVS(uint slot : SV_VulkanInstanceID, uint corner : SV_VulkanVertexID,
                                   out float pointSize : SV_PointSize) {
    pointSize=1;
    RasterVertex v=pullVertex(corner);
    float3 previous=previousPosition(v.index,v.position,instances[slot].upper.w);
    return materialVertex(v.position,v.normal,v.uv,slot,previous,v.index,v.additional);
}

[shader("fragment")]
GBuffer gbufferPS(MaterialVertex v, bool front : SV_IsFrontFace) {
    Gradients grad = { ddx(v.world), ddy(v.world), ddx(v.uv), ddy(v.uv), ddx(v.normal), ddy(v.normal) };
    SurfaceInputs inputs=rasterInputs(v.additional,v.tangent,object.materialIndex);
    if ((rasterTopology()==0 && !visibleFace(object.materialIndex,front,instances[v.instanceID])) ||
        !coveredRaster(materials[object.materialIndex],v.uv,object.materialIndex,v.tint.a,inputs)) discard;
    return evaluateMaterial(object.materialIndex,v.instanceID,front, v.world, v.normal, v.uv, grad, v.previousWorld,v.tint,inputs,rasterTopology());
}

struct Pixel {
    float4 position : SV_Position;
    float2 uv;
};

[shader("fragment")]
GBuffer resolvePS(Pixel pixel) {
    uint2 hit = visibilityIds.Load(int3(int2(pixel.position.xy), 0));
    if (hit.x == 0xffffffffu) return (GBuffer)0;
    uint4 packet = drawPackets[hit.x];
    if (hit.y >= primitiveCount(packet)) return (GBuffer)0;
    if (camera.debug == 6) {
        GBuffer preview = (GBuffer)0;
        preview.base = float4(triangleColor(hit), 1);
        return preview;
    }
    if (camera.debug == 50) {
        if (primitiveWidth(packet)!=3) {
            GBuffer line=(GBuffer)0;
            line.base=float4(.55,.79,.96,1);
            return line;
        }
        // Distances to the three projected edges in pixels. Evaluate helper
        // lanes on the same triangle to avoid seams at material boundaries.
        uint first = packet.x + 3 * hit.y;
        float4x4 matrix = mul(object.viewProjection, instances[packet.y].world);
        float4 a = mul(matrix, float4(loadVertex(indexStream[first]).position, 1));
        float4 b = mul(matrix, float4(loadVertex(indexStream[first + 1]).position, 1));
        float4 c = mul(matrix, float4(loadVertex(indexStream[first + 2]).position, 1));
        TriangleSample t = triangleSample(a, b, c, pixel.position.xy);
        float3 x = float3(-t.dx.x - t.dx.y, t.dx);
        float3 y = float3(-t.dy.x - t.dy.y, t.dy);
        float3 d = abs(t.weight) * rsqrt(max(x*x + y*y, 1e-18));
        float interior = smoothstep(.3, 1.05, min(min(d.x,d.y),d.z));
        GBuffer preview = (GBuffer)0;
        preview.base = float4(lerp(float3(.55,.79,.96), float3(.02,.035,.05),interior), 1);
        return preview;
    }
    ResolvedVertex v = resolveVertex(packet, hit, instances[packet.y], object.viewProjection, pixel.position.xy);
    uint3 ids=primitiveIndices(packet,hit.y);
    float4 tint=vertexTint(ids.x,ids.y,ids.z,v.weights);
    SurfaceInputs inputs=triangleInputs(ids,v.weights,v.baryX,v.baryY,packet.z);
    inputs.tangent=triangleTangent(ids,v.weights,instances[packet.y].world);
    return evaluateMaterial(packet.z,packet.y,primitiveWidth(packet)!=3 || dot(v.winding,towardCamera(object.eyeTime.xyz,v.world)) > 0,
                            v.world, v.normal, v.uv, v.grad, v.previousWorld, tint,inputs,packet.w>>29);
}

// Five calibrated gray cards with a 16000 cd source at the eye.
// Sample the same cluster list, BRDF and exposure as regular surfaces.
float3 photometryChart(float2 uv) {
    uint patchIndex = uint(uv.x * 5);
    if (patchIndex == 4) {
        float3 sky = diffuseSky(float3(0,1,0)) * grid[0].photometry.y;
        return exposed(float3(0.18 * dot(sky, float3(0.2126, 0.7152, 0.0722))));
    }
    float distance = patchIndex == 3 ? 6.0 : exp2(float(patchIndex));
    float3 forward = cameraForward();
    SurfaceBRDF card = (SurfaceBRDF)0;
    card.n = card.v = -forward;
    card.f0 = 0;
    card.diffuse = 0.18;
    card.nv = 1;
    return exposed(localLights(card, object.eyeTime.xyz + distance * forward, object.viewProjection));
}

#ifdef COSMIC_CACHE
float4 cacheOutput(float2 uv) {
    float4 farPoint = mul(camera.inverseViewProjection, float4(uv * 2 - 1, 0, 1));
    return inspectCache(pixelOrigin(object.eyeTime.xyz,farPoint),pixelDirection(object.eyeTime.xyz,farPoint));
}

[shader("fragment")]
float4 cacheInspectPS(Pixel pixel) : SV_Target {
    return cacheOutput(pixel.uv);
}
#endif

[shader("fragment")]
float4 lightingPS(Pixel pixel) : SV_Target {
    int3 coord = int3(int2(pixel.position.xy), 0);
    // Cache pipelines only handle lit output (including fog), filter
    // diagnostics and cache inspection. Keep the general debug paths
    // out of them, including the standalone ray queries.
#ifdef COSMIC_CACHE
#ifndef COSMIC_FILTER
    if (camera.debug >= 18 && camera.debug <= 22) return cacheOutput(pixel.uv);
#endif
#else
#ifndef COSMIC_RAY_QUERY
    if (camera.debug == 47) {
        float2 t = floor(pixel.uv*float2(384,192)) / float2(383,191);
        LeafFlux f = leafFlux(float3(t.x), t.y);
        float r = f.reflected.x, b = f.transmitted.x;
        return float4(r,b,1-r-b,1);
    }
    if (camera.debug == 45 || camera.debug == 46)
        return float4(materialChart(pixel.uv,camera.debug == 46,true,true),1);
    if (camera.debug == 42) {
        uint row = min(uint(pixel.uv.y*128),127u);
        float4 depths = float4(0,0.08,1.05,5.25);
        float2 rt = slabResponse(pixel.uv.x,1+float(row & 31)/16,depths[row>>5]);
        return float4(rt,saturate(1-rt.x-rt.y),1);
    }
    if (camera.debug == 41 || camera.debug == 49) return float4(emitterChart(pixel.uv,camera.debug == 49),1);
    if (camera.debug >= 37 && camera.debug <= 40)
        return float4(materialChart(pixel.uv,(camera.debug & 1) == 0,camera.debug >= 39),1);
#endif
    if (camera.debug == 36) {
        float transmission = grid[0].skyColor.w > 0 ? cloudBeam.SampleLevel(pixel.uv,0).x : 1;
        return float4(float3(transmission),1);
    }
    if (camera.debug == 13) return float4(photometryChart(pixel.uv), 1);
    // Equal solid-angle chart. A unit here is 10,000 cd/m². Keep the
    // separate high-intensity disk out of sky-energy measurements.
    if (camera.debug >= 33 && camera.debug <= 35) {
        float y = 1-2*pixel.uv.y;
        float phi = 2*pi*pixel.uv.x;
        float r = sqrt(max(1-y*y,0));
        float3 d = float3(r*cos(phi),y,r*sin(phi));
        float3 L = camera.debug == 34 ? diffuseSky(d) : camera.debug == 35 ? skyLookup(d,5.0/9.0) : visibleSky(d);
        return float4(L*grid[0].photometry.y*0.0001,1);
    }
#ifdef COSMIC_RAY_QUERY
    if (camera.debug == 43) {
        // Compare the local interface model with the actual light connection.
        float4 farPoint = mul(camera.inverseViewProjection,float4(pixel.uv*2-1,0,1));
        float3 d = pixelDirection(object.eyeTime.xyz,farPoint);
        float3 origin = pixelOrigin(object.eyeTime.xyz,farPoint);
        float2 clip = cameraInterval(cameraForward(),d);
        RayContact hit = traceSurface(origin,d,clip.x,clip.y,transportMask);
        if (!hit.pane) return float4(0,0,0,1);
        float3 n;
        float2 rt = hitPane(hit,d,n);
        RayContact receiver = traceSurface(origin,d,clip.x,clip.y,shadowMask);
        float tr = beamVisibility(origin,d,max(hit.t+0.0004,receiver.t-0.0001));
        return float4(rt,tr,1);
    }
    if (camera.debug == 15 || camera.debug == 16 || (camera.debug >= 30 && camera.debug <= 32)) {
        float4 farPoint = mul(camera.inverseViewProjection, float4(pixel.uv * 2 - 1, 0, 1));
        float3 direction = pixelDirection(object.eyeTime.xyz,farPoint);
        float3 origin = pixelOrigin(object.eyeTime.xyz,farPoint);
        float2 clip = cameraInterval(cameraForward(),direction);
        RayContact hit = traceSurface(origin,direction,clip.x,clip.y,
                                      camera.debug == 32 ? shadowMask : surfaceMask);
        if (!hit.valid()) return float4(0,0,0,1);
        if (camera.debug == 30 || camera.debug == 32) return float4(hit.t, hit.barycentric, 1);
        if (camera.debug == 15) {
            float z = hit.t * dot(direction,cameraForward());
            return float4(float3(displayedDepth(z)),1);
        }
        uint4 packet = drawPackets[hit.packet];
        uint first = packet.x + 3 * hit.triangle;
        MeshVertex a = loadVertex(indexStream[first]);
        MeshVertex b = loadVertex(indexStream[first + 1]);
        MeshVertex c = loadVertex(indexStream[first + 2]);
        if (camera.debug == 31) {
            // Exact integer diagnostic stored in a half-float EXR. Sign
            // encodes winding. Zero marks a miss, including the sky.
            float3 e1 = mul(instances[packet.y].world,float4(b.position-a.position,0)).xyz;
            float3 e2 = mul(instances[packet.y].world,float4(c.position-a.position,0)).xyz;
            float sign = dot(cross(e1,e2),direction) <= 0 ? 1 : -1;
            if (hit.packet >= 2048 || hit.triangle >= 4194304) return float4(0,-1,-1,1);
            return float4(sign*(hit.packet+1),hit.triangle & 2047,hit.triangle >> 11,1);
        }
        float3 w = float3(1-hit.barycentric.x-hit.barycentric.y, hit.barycentric);
        float3 localNormal = a.normal * w.x + b.normal * w.y + c.normal * w.z;
        float3 worldNormal = instanceNormal(instances[packet.y],localNormal);
        if (dot(worldNormal, direction) > 0) worldNormal *= -1;
        return float4(worldNormal * 0.5 + 0.5, 1);
    }
#endif
    float visibilityTerm = camera.ambientEnabled != 0 ? ambientImage.Load(coord).r : 1;
    if (camera.debug >= 7 && camera.debug <= 11) return float4(float3(visibilityTerm), 1);
#endif
    float depth = sceneDepth.Load(coord);
    if (depth == 0.0) {
        if (camera.debug != 0) return float4(0,0,0,1);
        SkyPixel sky = skyPixel(pixel.uv,camera.texel,object.viewProjection);
        // Testing an independently averaged disk against a jittered
        // silhouette leaks energy when only the empty sky is visible.
        [branch] if ((camera.flags & 1u) != 0 && sky.disk != sky.sampledDisk) {
            int2 last = int2(round(rcp(camera.texel)))-1;
            float nearest = 0;
            [unroll] for (int j=-1;j<=1;++j)
                [unroll] for (int i=-1;i<=1;++i) {
                    int2 q = clamp(coord.xy+int2(i,j),0,last);
                    nearest = max(nearest,sceneDepth.Load(int3(q,0)));
                }
            if (nearest > 0) sky.disk = sky.sampledDisk;
        }
        return exposeSky(sky,object.eyeTime.xyz);
    }
    float4 h = mul(camera.inverseViewProjection, float4(pixel.uv * 2.0 - 1.0, depth, 1.0));
    float3 p = h.xyz / h.w;
    float4 base = baseImage.Load(coord);
    float4 surface = surfaceImage.Load(coord);
    float4 normals = normalImage.Load(coord);
    float4 lighting = emissionImage.Load(coord);
    float4 reflectance = loadReflectance(coord);
    SurfaceLayer clear = loadInterface(coord);
    float3 n = decodeNormal(normals.xy);
    float3 face = decodeNormal(normals.zw);
    float axialDepth = parallelCamera() ? lerp(grid[0].cameraClip.y,grid[0].cameraClip.x,depth) : rcp(h.w);
    if (camera.debug == 0 && round(surface.a*255) == 2 && base.a == unlitBaseColorMode)
        return float4(cameraColor(base.rgb+lighting.rgb),axialDepth);
    if (camera.debug == 0 && round(surface.a*255) == 5) return float4(base.rgb,axialDepth);
#ifdef COSMIC_FILTER
    float rough;
    SurfaceBRDF s = makeBRDF(p, face, n, base.rgb, surface, rough,reflectance,clear);
    float4 lit = compositeLight(coord, s, rough, round(surface.w * 255), axialDepth, float3(1),lighting.a);
#elif defined(COSMIC_CACHE)
    float4 lit = cacheLighting(pixel.position.xy, p, face, n, base, surface, axialDepth,lighting.a,reflectance,clear);
#else
    if (camera.debug == 14) {
        float rotation = 0;
#ifdef COSMIC_RAY_QUERY
        rotation = sampleRotation(pixel.position.xy);
#endif
        if (sheetKind(round(surface.w*255))) face = incidentFace(face,solarAxis());
        return float4(float3(sunVisibility(p, face, rotation)), 1);
    }
    if (camera.debug == 1 || camera.debug == 6 || camera.debug == 50) return base;
    if (camera.debug == 2) return float4(n * 0.5 + 0.5, 1);
    if (camera.debug == 3) return float4(surface.rgb, 1);
    if (camera.debug == 4) return float4(saturate(0.5 + velocityImage.Load(coord).xy * 8.0), 0.5, 1);
    if (camera.debug == 5) return float4(float3(displayedDepth(axialDepth)), 1);
    float kind = round(surface.a * 255.0);
    bool directOnly = camera.debug == 12 || camera.debug == 17;
    float4 lit = shadeSurface(p, face, n, base, surface.x, surface.y, kind, axialDepth,
                              min(visibilityTerm, base.a), directOnly, pixel.position.xy, camera.debug == 17, loadFilm(surface.z),lighting.a,reflectance,clear);
    if (directOnly) return float4(lit.rgb / (1 + lit.rgb), 1);
#endif
    if (camera.debug == 0) lit.rgb = cameraColor(lit.rgb + exposed(lighting.rgb*grid[0].photometry.w));
    return lit;
}

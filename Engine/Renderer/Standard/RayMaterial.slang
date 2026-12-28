#pragma once

// Evaluate the same packed FBX layers at an arbitrary ray hit. Both camera
// and off-screen hits address the original draw packet and instance slot.
struct RayMaterial {
    float3 face, n;
    float3 albedo;
    float rough, metal;
    uint kind;
    float layer; // water coverage or sheet transmission
    float4 lighting; // linear emission and ambient visibility
    float4 reflectance; // independent F0 and presence flag
    SurfaceLayer clear;
};

float4 uvFootprint(float3 offset, float3 gu, float3 gv, float4 uv1, float4 uv2) {
    return dot(offset, gu) * uv1 + dot(offset, gv) * uv2;
}

// Capture and shadow replay both offset the ray from this exact side.
// Quantizing the geometric normal first would move silhouette rays.
float3 captureFront(InstanceData instance, float3 face, float3 normals, uint material) {
    // Match visibleFace and coveredRayHit. Smooth normals need not agree
    // with the authored winding, and a mirrored placement reverses it.
    if (singleSided(material))
        return reversedWinding(instance) ? -face : face;
    float3 front = mul(instance.normal,float4(normals,0)).xyz;
    return dot(front,face) < 0 ? -face : face;
}

float2 capturePlane(float3 p, uint axis) {
    return axis == 0 ? p.yz : axis == 1 ? p.zx : p.xy;
}

[noinline]
RayMaterial resolveRayMaterial(RayContact hit, float3 direction, float diameter, out float3 position,
                               out float alpha, bool captureBack = false, uint chartAxis = 3, bool posed = false) {
    alpha = 1;
    uint4 packet = drawPackets[hit.packet];
    InstanceData instance = instances[packet.y];
    uint first = packet.x + 3u * hit.triangle;
    MeshVertex a = loadVertex(indexStream[first]);
    MeshVertex b = loadVertex(indexStream[first + 1]);
    MeshVertex c = loadVertex(indexStream[first + 2]);
    float3 w = float3(1 - hit.barycentric.x - hit.barycentric.y, hit.barycentric);
    float3 e1 = mul(instance.world, float4(b.position - a.position, 0)).xyz;
    float3 e2 = mul(instance.world, float4(c.position - a.position, 0)).xyz;
    // A zero face signals an empty chart texel, including a skinned
    // triangle that closed to a line while its bind chart stayed populated.
    float3 face = rayPlaneNormal(e1,e2,posed);
    if (!any(face != 0)) {
        position = 0;
        return (RayMaterial)0;
    }
    position = mul(instance.world, float4(a.position * w.x + b.position * w.y + c.position * w.z, 1)).xyz;
    // Emission is one-sided and follows the original triangle winding.
    // Preserve that side even when transport arrives from the interior.
    if (materials[packet.z].y == 5) {
        RayMaterial light = (RayMaterial)0;
        light.face = face;
        light.kind = 5;
        return light;
    }
    if (chartAxis < 3) {
        // Capture the authored front first, then its partner when present.
        face = captureFront(instance,face,a.normal + b.normal + c.normal,packet.z);
        if (captureBack) face = -face;
        direction = -face;
    } else if (dot(face, direction) > 0) face = -face;

    float4 uv1 = b.uv - a.uv, uv2 = c.uv - a.uv;
    float3 dx, dy;
    float4 tx, ty;
    float2 baryX,baryY;
    if (chartAxis < 3) {
        // Atlas cells have a fixed footprint in the projected bind
        // triangle. Carry the same barycentric derivatives into the live
        // triangle for the tangent frame and into UV space for the mips.
        float3 v0 = a.position, v1 = b.position, v2 = c.position;
        if (posed) {
            v0 = bindPosition(indexStream[first]);
            v1 = bindPosition(indexStream[first+1]);
            v2 = bindPosition(indexStream[first+2]);
        }
        // Form the determinant in chart texels. Squaring bind units
        // first can overflow or underflow and select mip zero even when
        // the placed geometry and its texture footprint are unchanged.
        float2 u = capturePlane(v1-v0,chartAxis)/diameter;
        float2 v = capturePlane(v2-v0,chartAxis)/diameter;
        float det = u.x*v.y-u.y*v.x;
        float scale = abs(det) > 1e-30 ? rcp(det) : 0;
        dx = (e1*v.y - e2*u.y)*scale;
        dy = (e2*u.x - e1*v.x)*scale;
        baryX=float2(v.y,-u.y)*scale;
        baryY=float2(-v.x,u.x)*scale;
        tx = (uv1*v.y - uv2*u.y)*scale;
        ty = (uv2*u.x - uv1*v.x)*scale;
    } else {
        // Project the ray cone onto the triangle plane. These anisotropic
        // differentials drive the same texture filtering as the raster path.
        float3 t = tangentAxis(direction), s = cross(direction, t);
        float3 project = direction / max(0.0001, -dot(face, direction));
        dx = (t + dot(face, t) * project) * diameter;
        dy = (s + dot(face, s) * project) * diameter;
        float3 gu, gv;
        rayPlaneGradients(e1,e2,gu,gv);
        baryX=float2(dot(dx,gu),dot(dx,gv));
        baryY=float2(dot(dy,gu),dot(dy,gv));
        tx = uvFootprint(dx, gu, gv, uv1, uv2);
        ty = uvFootprint(dy, gu, gv, uv1, uv2);
    }
    float4 material = materials[packet.z];
    float4 uv = a.uv * w.x + b.uv * w.y + c.uv * w.z;
    MaterialExtras extra = materialExtras(packet.z);
    uint3 ids=uint3(indexStream[first],indexStream[first+1],indexStream[first+2]);
    extra.inputs=triangleInputs(ids,w,baryX,baryY,packet.z);
    extra.inputs.tangent=triangleTangent(ids,w,instance.world);
    float4 color = materialBase(material.x,uv,tx,ty,extra) *
                   vertexTint(indexStream[first],indexStream[first+1],indexStream[first+2],w);
    float3 base = color.rgb;
    alpha = color.a;
    float4 reflectance;
    SubstrateSamples samples;
    float4 maps = materialSurface(material.x, uv, tx, ty, extra,reflectance,samples);
    float3 n = instanceNormal(instance,a.normal) * w.x +
               instanceNormal(instance,b.normal) * w.y +
               instanceNormal(instance,c.normal) * w.z;
    // Opposing authored normals can cancel at a valid barycentric hit.
    // In that case the geometric normal is the defined shading frame.
    float normal2 = dot(n,n);
    n = normal2 > 0 && isfinite(normal2) ? n * rsqrt(normal2) : face;
    alpha*=angularOpacity(extra,n,direction);
    if (dot(n, direction) > 0) n = -n;
    SurfaceLayer clear = readInterface(uv,tx,ty,extra,n,dx,dy,face,-direction,packet.y,samples);
    if (material.y != 1) n = mappedNormal(n, dx, dy,
        textureDx(tx,extra,extra.sampling.z),textureDy(ty,extra,extra.sampling.z),maps.xy,extra.inputs.tangent);
    n = validShadingNormal(n,face,-direction);
    RayMaterial result = {face, n, base, clamp(maps.z, 0.08, 1), metalContent(material.y,maps.w), uint(material.y),
                          layerWeight(material,position,face,maps.w),sampledLighting(uv,tx,ty,extra),reflectance,clear};
    result.lighting.rgb *= grid[0].photometry.w*(1-clearWeight(clear,-direction));
    if (result.kind == 1) {
        result.rough = 0.12;
        result.metal = 0;
        result.reflectance = 0;
        result.albedo = 0;
    }
    return result;
}

[noinline]
RayMaterial rayMaterial(RayContact hit, float3 direction, float diameter) {
    float3 position;
    float alpha;
    return resolveRayMaterial(hit,direction,diameter,position,alpha);
}

SurfaceBRDF rayBRDF(RayMaterial m, float3 v) {
    SurfaceBRDF s = (SurfaceBRDF)0;
    s.n = m.n;
    s.v = v;
    s.nv = max(saturate(dot(m.n, v)), 0.0001);
    s.f0 = materialF0(m.albedo,m.metal,m.reflectance);
    s.diffuse = m.albedo * (1 - m.metal);
    s.alphaSquared = m.rough * m.rough * m.rough * m.rough;
    configureLayers(s,m.face,float(m.kind),m.metal,m.layer);
    applyInterface(s,m.clear,m.albedo,m.metal,m.reflectance);
    return s;
}

float mediumIndex(RayVolumes media,uint depth,uint band) {
    if (depth==0) return 1;
    MaterialExtras extra=volumeData(media.entries[depth-1]);
    return opticalIndex(media.indices[depth-1],opticalFactor(extra,5).w,band);
}

// RGB remains a single ray until dispersion produces distinct paths.
// Choose a band once, including its inverse probability, and retain it
// across both interfaces and subsequent reflections.
[noinline]
float selectMedia(RayMaterial m,uint packet,inout SampleSequence rng,inout RayVolumes media,
                  out float3 filter) {
    filter=1;
    if (m.clear.dispersion>0 && media.band==0) {
        uint selected=min(2u,uint(nextPair(rng).x*3));
        media.band=selected+1;
        filter=0;
        filter[selected]=3;
    }
    uint band=media.band==0 ? 1u : media.band-1;
    bool leaving=interiorSlot(media)==drawPackets[packet].y;
    float incident=mediumIndex(media,media.depth,band);
    float destination=leaving ? mediumIndex(media,max(media.depth,1u)-1,band)
                              : opticalIndex(m.clear.ior,m.clear.dispersion,band);
    return incident/destination;
}

// A non-scattering segment uses the original deterministic Beer
// attenuation and consumes no random numbers. Textured scattering
// coefficients have already been filtered at the entry point.
bool sampleInterior(RayVolumes media,float maximum,inout SampleSequence rng,
                    inout float3 throughput,out float distance,out float phase) {
    distance=maximum;
    phase=0;
    float4 scatter=media.mediumScatter[media.depth-1];
    if (!any(scatter.rgb>0)) {
        throughput*=segmentColor(media,maximum);
        return false;
    }
    phase=scatter.w;
    float4 attenuation=opticalFactor(volumeData(media.entries[media.depth-1]),1);
    float3 weight;
    bool event=scatterFreePath(attenuation,scatter.rgb,maximum,nextPair(rng),distance,weight);
    throughput*=weight;
    return event;
}

// Split the dielectric's reflected and transmitted terms without
// changing their sum. Keep a nonzero chance for each supported direction.
[noinline]
bool crossInterface(RayMaterial m,float3 incoming,uint packet,inout SampleSequence rng,inout RayVolumes media,
                    out float3 outgoing,out float3 multiplier,out float spread) {
    outgoing=incoming;
    multiplier=1;
    spread=0;
    bool volume=volumeTransport() && closedVolume(volumeData(packet));
    float ratio=1;
    if (volume) {
        ratio=selectMedia(m,packet,rng,media,multiplier);
        if (ratio>1 && ratio*ratio*(1-pow(saturate(dot(m.n,-incoming)),2.0))>=1) {
            outgoing=reflect(incoming,m.n);
            return true;
        }
    }
    float3 through=transmittedColor(m.clear,m.n,-incoming,m.albedo,m.metal,m.reflectance);
    float peak=max(through.r,max(through.g,through.b));
    if (peak<=0) return false;
    float probability=clamp(peak,0.05,0.98);
    if (nextPair(rng).x >= probability) {
        multiplier*=rcp(1-probability);
        return false;
    }
    float rough=transmissionRoughness(m.rough,m.clear.ior);
    spread=0.08*rough*rough;
    float weight=transmissionDirection(m.n,-incoming,m.face,rough,nextPair(rng),outgoing);
    if (volume) {
        float3 h=rough>0 ? normalize(reflect(outgoing,m.n)-incoming) : m.n;
        float3 bent=refract(incoming,h,ratio);
        if (dot(bent,bent)>0 && dot(m.face,bent)<0) {
            outgoing=normalize(bent);
            float4 scatter=0;
            if (m.clear.scatter.a>0)
                scatter=float4(singleScatterAlbedo(m.clear.scatter,m.clear.scatterAnisotropy),
                               m.clear.scatterAnisotropy);
            crossBoundary(media,packet,m.clear.ior,scatter);
        } else outgoing=reflect(incoming,h);
    }
    multiplier*=through*(weight/probability);
    return true;
}

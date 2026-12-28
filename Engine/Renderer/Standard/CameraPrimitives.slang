#pragma once

// A point or line has a one-pixel footprint on the camera film. Test
// against the sampled ray, so motion blur, projection and the pupil all
// use the same camera as the triangle trace. No invented surface is
// inserted into the shadow, reflection or diffuse acceleration structure.
struct FilmRay {
    float3 right, down, forward, origin, ray;
    float axial, radius;
    bool parallel;
};

float2 filmOffset(FilmRay film,float3 p) {
    float z=dot(p,film.forward);
    float3 delta=p-film.ray*(z/film.axial);
    return float2(dot(delta,film.right),dot(delta,film.down))/
           (2*camera.texel*(film.parallel ? 1 : z));
}

bool filmBox(FilmRay film,float3 lower,float3 upper,float minimum,float maximum) {
    float3 farCorner=select(film.forward>=0,upper,lower)-film.origin;
    float z=min(dot(film.forward,farCorner),maximum*film.axial);
    if (z<minimum*film.axial) return false;
    float pad=film.radius*(film.parallel ? 1 : z);
    float3 delta=lower-film.origin-pad;
    float3 extent=upper-film.origin+pad;
    float3 inv=1/select(abs(film.ray)>1e-30,film.ray,float3(1e-30));
    float3 a=delta*inv,b=extent*inv;
    float3 lo=min(a,b),hi=max(a,b);
    return max(minimum,max(lo.x,max(lo.y,lo.z)))<=min(maximum,min(hi.x,min(hi.y,hi.z)));
}

// Clip against the near and far planes before dividing. Convert the
// closest position on the projected segment back to its original affine
// parameter, including the derivative needed for texture mip selection.
bool filmElement(FilmRay film,float minimum,float maximum,uint2 key,
                 out RayContact candidate,out float2 gradient) {
    candidate=(RayContact)0;
    gradient=0;
    uint4 packet=drawPackets[key.x];
    uint3 ids=primitiveIndices(packet,key.y);
    float4x4 world=instances[packet.y].world;
    float3 a=mul(world,float4(loadVertex(ids.x).position,1)).xyz-film.origin;
    float3 b=mul(world,float4(loadVertex(ids.y).position,1)).xyz-film.origin;
    float za=dot(a,film.forward),zb=dot(b,film.forward);
    float near=minimum*film.axial,far=maximum*film.axial;
    if (max(za,zb)<near || min(za,zb)>=far) return false;
    float t=0;
    if (primitiveWidth(packet)==1) {
        float2 delta=filmOffset(film,a);
        if (any(abs(delta)>.5)) return false;
    } else {
        float2 end=float2(0,1);
        if (za!=zb) {
            float2 cuts=saturate((float2(near,far)-za)/(zb-za));
            end=za<zb ? cuts : cuts.yx;
        }
        float2 u=filmOffset(film,lerp(a,b,end.x));
        float2 d=filmOffset(film,lerp(a,b,end.y))-u;
        float len2=dot(d,d);
        if (len2<1e-18) return false;
        float alpha=-dot(u,d)/len2;
        float2 delta=u+alpha*d;
        if (alpha<0 || alpha>1 || dot(delta,delta)>.25) return false;
        float2 z=film.parallel ? float2(1) : za+(zb-za)*end;
        float denom=lerp(z.y,z.x,alpha);
        t=lerp(end.x,end.y,alpha*z.x/denom);
        gradient=(end.y-end.x)*(z.x/denom)*(z.y/denom)*d/len2;
    }
    candidate.t=lerp(za,zb,t)/film.axial;
    candidate.packet=key.x;
    candidate.triangle=key.y;
    candidate.barycentric.x=t;
    return candidate.t>=minimum && candidate.t<maximum;
}

[noinline]
bool filmMaterial(RayContact hit,float2 gradient,float3 direction,float coverage,
                  out RayMaterial result) {
    result=(RayMaterial)0;
    uint4 packet=drawPackets[hit.packet];
    InstanceData instance=instances[packet.y];
    uint3 ids=primitiveIndices(packet,hit.triangle);
    MeshVertex a=loadVertex(ids.x),b=loadVertex(ids.y);
    float t=hit.barycentric.x;
    float3 weight=float3(1-t,t,0);
    float4 material=materials[packet.z];
    float4 uv=lerp(a.uv,b.uv,t);
    float4 tx=(b.uv-a.uv)*gradient.x,ty=(b.uv-a.uv)*gradient.y;
    MaterialExtras extra=materialExtras(packet.z);
    extra.inputs=triangleInputs(ids,weight,float2(gradient.x,0),float2(gradient.y,0),packet.z);
    extra.inputs.tangent=triangleTangent(ids,weight,instance.world);
    float4 tint=vertexTint(ids.x,ids.y,ids.z,weight);
    float4 color=materialBase(material.x,uv,tx,ty,extra)*tint;
    if (!coveredSample(material,uv,tint.a,extra,color.a)) return false;
    if ((material.y==3 || material.y==7 || (material.y==8 && material.z>0)) &&
        coverage>=overlayCoverage(material,color.a)) return false;
    result.albedo=color.rgb;
    if (usesUnlitColor(material)) return true;
    result.lighting=sampledLighting(uv,tx,ty,extra);
    if ((packet.w>>29)>=3) {
        result.albedo+=result.lighting.rgb;
        return true;
    }
    float3 face=lerp(instanceNormal(instance,a.normal),instanceNormal(instance,b.normal),t);
    face=dot(face,face)>1e-20 ? normalize(face) : -direction;
    if (dot(face,direction)>0) face=-face;
    float4 reflectance;
    SubstrateSamples samples;
    float4 maps=materialSurface(material.x,uv,tx,ty,extra,reflectance,samples);
    float3 position=mul(instance.world,float4(lerp(a.position,b.position,t),1)).xyz;
    result.face=face;
    result.clear=readInterface(uv,tx,ty,extra,face,0,0,face,-direction,packet.y,samples);
    float3 n=mappedNormal(face,0,0,textureDx(tx,extra,extra.sampling.z),
                          textureDy(ty,extra,extra.sampling.z),maps.xy,extra.inputs.tangent);
    result.n=validShadingNormal(n,face,-direction);
    result.rough=clamp(maps.z,.08,1);
    result.metal=metalContent(material.y,maps.w);
    result.kind=uint(material.y);
    result.layer=layerWeight(material,position,face,maps.w);
    result.reflectance=reflectance;
    result.lighting.rgb*=grid[0].photometry.w*(1-clearWeight(result.clear,-direction));
    return true;
}

[noinline]
bool filmTrace(FilmRay film,float minimum,inout SampleSequence opacity,inout RayContact hit,out RayMaterial material) {
    // All offsets are relative to the suffix, independent of how many
    // surface draw packets precede this hierarchy.
    material=(RayMaterial)0;
    uint first=camera.cameraPrimitives.x,rows=camera.cameraPrimitives.y;
    uint row=0;
    bool found=false;
    [loop] while (row<rows) {
        uint4 lo=drawPackets[first+row],hi=drawPackets[first+row+1];
        if (!filmBox(film,asfloat(lo.xyz),asfloat(hi.xyz),minimum,hit.t)) {
            row=lo.w;
            continue;
        }
        row+=2;
        if (hi.w==0) continue;
        [loop] for (uint i=0;i<hi.w;++i) {
            uint4 pair=drawPackets[first+row+i/2];
            RayContact candidate;
            float2 gradient;
            if (!filmElement(film,minimum,hit.t,(i&1)==0 ? pair.xy : pair.zw,candidate,gradient)) continue;
            RayMaterial shaded;
            if (!filmMaterial(candidate,gradient,film.ray,nextPair(opacity).x,shaded)) continue;
            found=true;
            material=shaded;
            hit=candidate;
        }
        row=lo.w;
    }
    return found;
}

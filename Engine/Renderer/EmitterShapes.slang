#pragma once

struct SphereSample {
    float3 direction;
    float reach;
    float gain;
    float inversePdf;
};

// Sample a transformed emitter. The frame columns are normalized by
// the enclosing radius. The rectangle has constant one-sided radiance.
// For a sphere or a volume, sample a cone in unit-sphere coordinates,
// then change solid angle under the full affine map.
SphereSample extendedConnection(PointSource source,float3 delta,float d2,float2 uv,bool glossy,float3 ray) {
    SphereSample s = (SphereSample)0;
    float3 x = source.normalX.xyz, y = source.normalZ.xyz, z = source.plane.xyz;
    float r = source.intensityRadius.w;
    float fade = distanceWeight(source,sqrt(d2));
    uint shape = emitterShape(source);
    if (shape == 1) {
        float3 v = delta+r*((2*uv.x-1)*x+(2*uv.y-1)*y);
        float3 normal = source.areas.xyz;
        if (glossy) {
            float denominator = dot(ray,normal);
            if (denominator >= 0) return s;
            float t = dot(delta,normal)/denominator;
            if (t <= 0) return s;
            v = t*ray;
            float3 onPlane = (v-delta)/r;
            if (max(abs(dot(cross(onPlane,y),normal)),abs(dot(cross(x,onPlane),normal))) >
                .25*source.areas.w) return s;
        }
        float len2 = dot(v,v);
        if (len2 <= 0) return s;
        s.reach = sqrt(len2);
        s.direction = v/s.reach;
        float factor = saturate(-dot(s.direction,normal))/len2;
        s.gain = fade*factor;
        s.inversePdf = source.areas.w*r*r*factor;
        return s;
    }
    float3 center = float3(dot(cross(y,z),delta),dot(cross(z,x),delta),dot(cross(x,y),delta)) *
                    (source.areas.x/r);
    float d = length(center);
    float3 axis = d>0 ? center/d : float3(0,0,1);
    float sin2 = d>1 ? rcp(d*d) : 1;
    float cap = d<1 ? 2 : sin2/(1+sqrt(1-sin2));
    // Split the azimuth coordinate into an angular stratum and an
    // independent position along the chord for a uniform glowing volume.
    // This lets occlusion and participating media act inside the volume.
    float axial = 0;
    if (shape == 3) {
        float bins = uv.y*4096;
        axial = frac(bins);
        uv.y = (floor(bins)+.5)/4096;
    }
    float3 l = capDirection(axis,cap,uv);
    if (glossy) {
        float3 localRay = float3(dot(cross(y,z),ray),dot(cross(z,x),ray),dot(cross(x,y),ray));
        l = normalize(localRay)*sign(source.areas.x);
    }
    float3 v = x*l.x+y*l.y+z*l.z;
    float stretch = length(v);
    if (stretch <= 0) return s;
    s.direction = v/stretch;
    float h = cap*uv.x;
    float along = d*(1-h);
    float perp2 = (d*h)*(d*(2-h));
    if (glossy) {
        float3 radial = cross(center,l);
        perp2 = dot(radial,radial);
        along = dot(center,l);
        if (perp2 > 1 || (d>=1 && along<=0)) return s;
    }
    float halfChord = sqrt(max(0,1-perp2));
    s.inversePdf = (6.283185307*cap)/(abs(source.areas.x)*stretch*stretch*stretch);
    float entry = max(0,along-halfChord);
    float segment = d>=1 ? 2*halfChord : max(0,along+halfChord);
    float unit = r*stretch;
    // The projected area of the ellipsoid sets the axial candela.
    // A uniform volume distributes 4*pi*I over its affine volume.
    if (shape == 2) {
        s.gain = 2*fade*cap*source.areas.y/(unit*unit*stretch);
        s.reach = (d>=1 ? entry : segment)*unit;
    } else {
        s.gain = 1.5*fade*cap*segment/(unit*unit);
        s.reach = (entry+axial*segment)*unit;
    }
    return s;
}

SphereSample sampleExtended(PointSource source,float3 delta,float d2,float2 uv) {
    return extendedConnection(source,delta,d2,uv,false,float3(0));
}

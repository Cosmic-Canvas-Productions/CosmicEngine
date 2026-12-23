#pragma once

// Omit the distribution entirely when the library contains no eligible
// mesh. The directional integrator remains available to every source.
[vk::constant_id(2707)]
const uint angularLights = 1;

// The bounding sphere of a long strip can enclose a room even when the
// emitting face covers very little of a receiver's hemisphere. Give
// each front-facing triangle probability proportional to the solid angle
// it actually subtends. Twelve triangles cover a box, including its ends.
struct AngularEmitter {
    float4 low, middle, high;
    float omega;
    uint first;

    [mutating]
    void prepare(PointSource source, float3 p) {
        if (angularLights == 0 || source.triangles > 12) return;
        first = source.first;
        [loop] for (uint j = 0; j < source.triangles; ++j) {
            LightTriangle t = emitterTriangle(first+j);
            float3 a = t.a-p, b = a+t.u, c = a+t.v;
            float3 n = cross(t.u,t.v);
            float volume = -dot(a,n);
            if (volume > 1e-6*length(n)) {
                // Use the unnormalized determinant to avoid subtracting
                // nearly parallel unit vectors on slender triangles.
                float x = length(a), y = length(b), z = length(c);
                float bottom = x*y*z + x*dot(b,c) + y*dot(a,c) + z*dot(a,b);
                omega += 2*atan2(volume,bottom);
            }
            if (j < 4) low[j] = omega;
            else if (j < 8) middle[j-4] = omega;
            else high[j-8] = omega;
        }
        // Unused entries must not participate in the inverse CDF.
        low = select(uint4(0,1,2,3) >= source.triangles,omega,low);
        middle = select(uint4(4,5,6,7) >= source.triangles,omega,middle);
        high = select(uint4(8,9,10,11) >= source.triangles,omega,high);
        // Keep hemisphere sampling at very close seams. In that case
        // the triangle can have antipodal edges and its inverse becomes
        // poorly conditioned.
        if (omega >= 2.0 || !(omega > 1e-7)) omega = 0;
    }

    // Sample a spherical triangle uniformly. Let D move along AC. Its
    // position splits off area u.x * area(ABC) in ABD. Inverting the
    // solid-angle formula at A gives tan(angle(A,D)/2) = x / z below.
    // Along BD the area element is uniform in the cosine about B.
    MeshSample samplePoint(float3 p, float2 uv) {
        float choice = min(uv.x*omega,asfloat(asuint(omega)-1u));
        float4 end = low;
        uint base = 0;
        float start = 0;
        if (choice >= middle.w) { end = high; base = 8; start = middle.w; }
        else if (choice >= low.w) { end = middle; base = 4; start = low.w; }
        uint i = uint(choice >= end.x) + uint(choice >= end.y) + uint(choice >= end.z);
        if (i > 0) start = end[i-1];
        LightTriangle t = emitterTriangle(first+base+i);
        float3 n = cross(t.u,t.v);
        float3 a = t.a-p, b = a+t.u, c = a+t.v;
        float h = -dot(a,n);
        float det = h / (length(a)*length(b)*length(c));
        a = normalize(a);
        b = normalize(b);
        c = normalize(c);
        // Make AB the shortest arc to keep 1 + dot(a,b) away from zero.
        float ab = dot(a,b), ac = dot(a,c), bc = dot(b,c);
        if (bc > max(ab,ac)) { float3 swap = a; a = c; c = swap; }
        else if (ac > ab) { float3 swap = b; b = c; c = swap; }
        float3 axis = cross(a,c);
        float inverse = rsqrt(max(dot(axis,axis),1e-24));
        float3 tangent = cross(axis,a)*inverse;
        float sine, cosine;
        sincos(.5*(choice-start),sine,cosine);
        float x = (1+dot(a,b))*sine;
        float z = max(0,det*inverse*cosine-dot(b,tangent)*sine);
        float3 d = a + 2*x*(z*tangent-x*a)/max(x*x+z*z,1e-24);
        float3 edge = d-b;
        float cap = min(2,.5*uv.y*dot(edge,edge));
        float3 radial = edge-dot(edge,b)*b;
        float3 l = b*(1-cap) + radial*sqrt(cap*(2-cap)/max(dot(radial,radial),1e-24));
        MeshSample point = (MeshSample)0;
        float facing = -dot(n,l);
        if (!(facing > 0)) return point;
        point.direction = l;
        point.reach = h/facing;
        point.normal = normalize(n);
        point.position = p+point.reach*l;
        point.pdf = 1/omega;
        return point;
    }
};

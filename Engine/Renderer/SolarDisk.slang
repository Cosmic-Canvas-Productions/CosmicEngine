#pragma once

// Exact pixel coverage of the perspective projection of a uniform disk
// at infinity. Work in a local pixel basis even for very small apparent
// diameters. Testing 1 - cos(radius) in clip space loses the small disks.
float cross2D(float2 a, float2 b) { return a.x*b.y - a.y*b.x; }

float arc(float2 a, float2 b) {
    return atan2(cross2D(a,b), dot(a,b));
}

// Twice the signed overlap area swept out by one edge around the origin.
// The boundary inside the unit circle is a chord. Outside it follows the
// circle itself. Opposite radial edges cancel when summing all four sides.
float circleEdge(float2 a, float2 b) {
    float area = cross2D(a,b);
    bool innerA = dot(a,a) <= 1, innerB = dot(b,b) <= 1;
    if (innerA && innerB) return area;
    float2 edge = b-a;
    float length2 = dot(edge,edge);
    float discriminant = length2 - area*area;
    if (discriminant <= 0) return arc(a,b);
    float center = -dot(a,edge);
    float halfSpan = sqrt(discriminant);
    float t0 = saturate((center-halfSpan)/length2);
    float t1 = saturate((center+halfSpan)/length2);
    if (t0 >= t1) return arc(a,b);
    float result = (t1-t0)*area;
    if (!innerA) result += arc(a,a+t0*edge);
    if (!innerB) result += arc(a+t1*edge,b);
    return result;
}

float solarCoverage(float3 axis, float sine, float3 ray, float3 dx, float3 dy) {
    // ray + x*dx + y*dy is the unnormalized pinhole direction in this
    // pixel. The sign of |axis x r| - sine*|r| defines the solar cone.
    if (dot(axis,ray) <= 0) return 0;
    float3 v = cross(axis,ray);
    float d = length(v) - sine*length(ray);
    float extent = (1+sine)*0.5*sqrt(dot(dx,dx)+dot(dy,dy));
    [branch] if (abs(d) >= extent) return d < 0 ? 1 : 0;

    // Complete the square q = p'A p + 2 b'p + c, then transform the
    // pixel to a parallelogram in unit-circle space via Cholesky.
    float3 vx = cross(axis,dx), vy = cross(axis,dy);
    float s = sine*sine;
    float xx = dot(vx,vx) - s*dot(dx,dx);
    float xy = dot(vx,vy) - s*dot(dx,dy);
    float yy = dot(vy,vy) - s*dot(dy,dy);
    float2 b = float2(dot(v,vx),dot(v,vy)) - s*float2(dot(ray,dx),dot(ray,dy));
    float c = dot(v,v) - s*dot(ray,ray);
    float det = xx*yy - xy*xy;
    if (det <= 0 || xx <= 0) {
        // A very wide field of view can cut across an open conic.
        // Integrate this rare edge directly from the quadratic.
        float coverage = 0;
        for (int j = 0; j < 16; ++j) {
            for (int i = 0; i < 16; ++i) {
                float2 p = (float2(i,j)+0.5)/16 - 0.5;
                float2 ap = float2(xx*p.x+xy*p.y,xy*p.x+yy*p.y);
                coverage += dot(p,ap+2*b)+c <= 0 ? 1 : 0;
            }
        }
        return coverage / 256;
    }
    float2 offset = float2(yy*b.x - xy*b.y,xx*b.y - xy*b.x)/det;
    float r2 = dot(b,offset)-c;
    if (r2 <= 0) return 0;
    float k = rsqrt(xx*r2);
    float2 u = float2(xx*k,0);
    float2 w = float2(xy*k,sqrt(det)*k);
    float2 a = (offset.x-0.5)*u + (offset.y-0.5)*w;
    float area = circleEdge(a,a+u) + circleEdge(a+u,a+u+w)
               + circleEdge(a+u+w,a+w) + circleEdge(a+w,a);
    return saturate(0.5*area*r2*rsqrt(det));
}

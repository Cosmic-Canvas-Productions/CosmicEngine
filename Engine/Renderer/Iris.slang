#pragma once

// A regular iris is the union of equal-area triangles. Sample a blade
// interval with one coordinate, then a point on the triangle with sqrt
// radial density. Stretch both axes reciprocally to preserve throughput.
float2 samplePupil(float2 u, uint blades, float rotation, float aspect) {
    float2 p;
    if (blades == 0) {
        float angle = 6.283185307*u.y;
        p = sqrt(u.x)*float2(cos(angle),sin(angle));
    } else {
        float sector = u.y*float(blades);
        float arc = 6.283185307/float(blades);
        float a = rotation+floor(sector)*arc;
        float b = a+arc;
        p = lerp(float2(cos(a),sin(a)),float2(cos(b),sin(b)),frac(sector));
        p *= sqrt(u.x*arc/sin(arc));
    }
    float stretch = sqrt(aspect);
    return p*float2(stretch,rcp(stretch));
}

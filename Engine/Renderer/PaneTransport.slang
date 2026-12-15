#pragma once
#ifdef COSMIC_RAY_QUERY

// A camera reflection, a GI sample or a phase sample can cross several
// thin panes before it reaches the next diffuse or glossy surface.
// Preserve the radiance deposited by fog on each separate segment.
struct RadiancePath {
    RayContact hit;
    float3 origin;
    float3 direction;
    float3 scatter;
    float transmittance;
    float distance;
    bool reflected;
};

RadiancePath followPanes(float3 origin, float3 direction, inout SampleSequence rng, bool cameraRay = false) {
    RadiancePath path = (RadiancePath)0;
    path.origin = origin;
    path.direction = direction;
    path.transmittance = 1;
    uint mask = cameraRay ? surfaceMask | paneMask : transportMask;
    [loop] for (uint j = 0; j <= maxPaneEvents; ++j) {
        path.hit = traceSurface(path.origin,path.direction,0.0001,150,mask);
        if (!path.hit.pane) return path;
        if (j == maxPaneEvents) {
            path.transmittance = 0;
            path.hit.packet = 0xffffffffu;
            return path;
        }
        float3 face;
        float2 rt = hitPane(path.hit,path.direction,face);
        float sum = rt.x+rt.y;
#if !defined(COSMIC_MEDIUM_UPDATE) && (defined(COSMIC_CACHE) || defined(COSMIC_FOG_CACHE) || defined(COSMIC_UPDATE_CARDS) || defined(COSMIC_CAPTURE_CARDS))
        if (grid[0].medium.x > 0) path.scatter += path.transmittance *
            transportSegment(path.origin,path.direction,path.hit.t,0,rng);
#endif
        path.transmittance *= sum * pathBeam(path.origin,path.direction,path.hit.t);
        path.distance += path.hit.t;
        path.origin += path.direction*path.hit.t;
        if (nextPair(rng).x * sum < rt.x) {
            path.origin = rayStart(path.origin,face);
            path.direction = reflect(path.direction,face);
            path.reflected = true;
        }
    }
    return path;
}

// Explicit connections already account for straight-line lamp and solar
// emission. A reflected path may see the emitters through a specular turn.
float3 pathEnvironment(RadiancePath path, bool cameraRay = false) {
    float3 d = path.direction;
    if (cameraRay || path.reflected)
        return visibleSky(d) * grid[0].photometry.y + diskRadiance(path.origin,d);
    return skyLookup(d,0) * grid[0].photometry.y;
}

float3 pathEmission(RadiancePath path, bool cameraRay = false) {
    if ((!cameraRay && !path.reflected) || !path.hit.valid()) return 0;
    uint4 packet = drawPackets[path.hit.packet];
    float kind = materials[packet.z].y;
    if (kind == 2) return grid[0].photometry.w * 13000 * float3(1.63,0.88,0.32);
    uint code = frontEmitter(path.hit,path.direction);
    if (code == 0) return 0;
    return emittedRadiance(grid[0].points[code-1]);
}

float3 pathResult(RadiancePath path, float3 endpoint, inout SampleSequence rng) {
#if !defined(COSMIC_MEDIUM_UPDATE) && (defined(COSMIC_CACHE) || defined(COSMIC_FOG_CACHE) || defined(COSMIC_UPDATE_CARDS) || defined(COSMIC_CAPTURE_CARDS))
    float3 value = transportSegment(path.origin,path.direction,path.hit.t,endpoint,rng);
#else
    float3 value = endpoint*pathBeam(path.origin,path.direction,path.hit.t);
#endif
    return path.scatter + path.transmittance*value;
}
#endif

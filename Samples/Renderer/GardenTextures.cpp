#include "DecorationMaps.hpp"

#include <Assets/SceneCache.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>

namespace sponza::garden {
using glm::vec2;
using glm::vec3;
namespace {
using namespace cosmic::cache;
struct Mark {
    vec3 srgb;
    float height;
    float rough;
    float channel; // Metallic coverage or leaf thickness control
};

float grain(int x, int y) {
    uint32_t v = uint32_t(x)*0x9e3779b9u + uint32_t(y)*0x84222325u;
    v ^= v >> 16;
    v *= 0x7feb352du;
    v ^= v >> 15;
    v *= 0x846ca68bu;
    return float((v^(v>>16))>>8)*(1.f/16777216.f)-0.5f;
}
float noise(vec2 p) {
    glm::ivec2 cell(glm::floor(p));
    vec2 f = glm::fract(p);
    f = f*f*(3.f-2.f*f);
    const auto x = cell.x, y = cell.y;
    return glm::mix(glm::mix(grain(x,y),grain(x+1,y),f.x),
                    glm::mix(grain(x,y+1),grain(x+1,y+1),f.x),f.y);
}
float pulse(float d) {
    d = std::max(0.f,1.f-std::abs(d));
    return d*d*(3-2*d);
}

Mark enamel(uint32_t tile, vec2 uv, float fleck) {
    const float u = uv.x, v = uv.y;
    const auto offset = uv + vec2(float(tile)*1.13f,0.f);
    const float mottling = noise(offset*7.f) + 0.6f*noise(offset*32.f);
    const float wear = 0.45f*mottling+0.35f*fleck;
    switch (tile) {
    case Faience: case Cobalt: {
        const float x = 2*glm::fract(14*u)-1;
        const float y = 2*v-1;
        const float r = std::abs(y);
        const float ring = pulse((r-0.77f)*14);
        const float lattice = pulse((std::abs(x)+r*1.35f-0.95f)*10);
        const float dot = pulse(4.f*std::sqrt(x*x+2*y*y));
        const float border = std::max(ring,std::max(lattice,dot));
        const float blue = noise(uv*vec2(67,9));
        vec3 base = tile == Cobalt ? vec3(26,60,106) : vec3(30,105,106);
        vec3 pattern = glm::mix(base,vec3(220,192,130),border);
        if (r > 0.88f) pattern = vec3(148,78,43);
        return {pattern*(1+0.24f*wear+0.09f*blue),0.45f*border+0.12f*wear,0.22f+0.1f*wear,0};
    }
    case Bark: case Twig: case Stem: {
        const float x = u + 0.04f*noise(uv*5.f);
        const float ridges = noise(vec2(x*36,v*2)) + 0.65f*noise(vec2(x*80,v*4));
        const auto color = tile == Stem ? vec3(92,100,46) : tile == Twig ? vec3(100,77,46) : vec3(81,62,47);
        return {color*(1+0.46f*ridges+0.5f*wear),0.72f*ridges+0.35f*wear,0.76f+0.10f*wear,0};
    }
    case Orange: case Citron: {
        const float oil = noise(uv*vec2(129,68));
        const float dimples = std::min(0.f,oil-0.18f);
        const float stem = glm::smoothstep(0.82f,1.f,v);
        const vec3 peel = glm::mix(tile == Orange ? vec3(234,104,10) : vec3(228,157,24),vec3(144,144,31),stem);
        return {peel*(1+0.12f*oil+0.14f*mottling+0.05f*fleck),
                0.42f*dimples+0.05f*fleck,0.36f+0.10f*oil,0};
    }
    case Earth:
        return {vec3(55,40,30)*(1+1.25f*wear),1.1f*wear,0.97f,0};
    case Turquoise:
        return {vec3(43,117,114)*(1+0.36f*wear),0.10f*wear,0.26f+0.12f*wear,0};
    case Brass:
        return {vec3(214,153,77)*(1+0.14f*wear),0.24f*wear,0.36f+0.22f*wear,0.92f};
    default: {
        vec3 base;
        if (tile == Limestone) base = vec3(167,142,107);
        else if (tile == Ochre) base = vec3(164,105,40);
        else if (tile == Olive) base = vec3(82,88,41);
        else if (tile == Ivory) base = vec3(224,212,182);
        else if (tile == Pollen) base = vec3(255,176,35);
        else base = vec3(167,81,44);
        const float wheel = 0.06f*std::sin(v*300+3*mottling);
        const float pale = std::max(0.f,mottling-0.16f);
        return {base*(1+0.36f*wear+wheel)+vec3(31,42,37)*pale,
                0.50f*wear+wheel,0.67f+0.14f*wear,0};
    }
    }
}

Mark lamina(uint32_t tile, vec2 uv, float fleck) {
    constexpr vec3 tones[]{
        {67,107,39},{76,115,41},{63,99,37},{72,116,54},
        {96,131,49},{104,137,55},{114,142,61},{95,124,39},
        {65,106,57},{87,122,53},{56,90,44},{79,110,45},
        {226,67,103},{178,28,69},{200,37,96},{235,219,182}
    };
    float x = uv.x*2-1;
    float y = uv.y;
    float a = std::abs(x);
    float field = noise(uv*11.f+vec2(float(tile),2)) + 0.4f*noise(uv*52.f);
    if (tile >= Pink) {
        float rib = noise(vec2(x*40.f,y*2.5f));
        vec3 dye = tones[tile]*glm::mix(0.68f,1.10f,glm::smoothstep(0.f,0.85f,y));
        return {dye*(1+0.15f*rib+0.08f*field),0.33f*rib+0.04f*fleck,0.59f,0.54f+0.08f*field};
    }
    const bool ivy = tile >= Ivy0;
    float midrib = pulse(x*(19.f+41.f*y));
    float fork = ivy ? pulse((a-0.57f*std::sin(2.6f*y))*34) : 0;
    float capillary = (8.f*y - 1.77f*a - 0.42f*a*a + 0.18f*field + (x<0 ? 0.13f : 0.f));
    float vein = pulse((glm::fract(capillary)-0.5f)*16.f)*(1-0.5f*a);
    float fine = pulse((glm::fract(capillary*3+2*x)-0.5f)*10);
    float tissue = std::max(midrib,std::max(0.7f*fork,0.39f*vein+0.07f*fine));
    float margin = glm::smoothstep(0.84f,1.f,a);
    float scar = glm::smoothstep(0.36f,0.46f,noise(uv*22.f + float(tile)));
    vec3 base = tones[tile]*(0.95f+0.22f*field+0.09f*y+0.06f*fleck);
    base += vec3(35,25,11)*(tissue+0.33f*margin);
    base = glm::mix(base,vec3(125,82,28),scar*0.58f);
    const float q = (tile >= Young && !ivy ? 0.61f : 0.55f) + 0.04f*field - 0.19f*tissue;
    return {base,0.60f*tissue+0.04f*fleck+0.08f*field,
            (ivy ? 0.45f : 0.337f)+0.09f*field+0.11f*tissue,q};
}

uint8_t octet(float v) { return uint8_t(std::clamp(v+0.5f,0.f,255.f)); }

} // namespace

void appendPlantMaps(std::vector<uint8_t>& paint, std::vector<uint8_t>& maps, bool leaf, float thickness) {
    static_assert(colorSize == 2*surfaceSize);
    const auto firstColor = paint.size(), firstSurface = maps.size();
    paint.resize(firstColor+colorBytes);
    maps.resize(firstSurface+surfaceBytes);
    std::vector<float> height(surfaceSize*surfaceSize);
    constexpr uint32_t tileSize = colorSize/4;
    for (uint32_t j = 0; j < colorSize; ++j) {
        for (uint32_t i = 0; i < colorSize; ++i) {
            uint32_t tile = (i/tileSize)+4*(j/tileSize);
            vec2 uv = ((vec2(i%tileSize,j%tileSize)+0.5f)/float(tileSize)-0.035f)/0.93f;
            uv = glm::clamp(uv,vec2(0),vec2(1));
            const float fleck = grain(i,j);
            const auto v = leaf ? lamina(tile,uv,fleck) : enamel(tile,uv,fleck);
            const auto rgb = firstColor+4*(j*colorSize+i);
            paint[rgb] = octet(v.srgb.r);
            paint[rgb+1] = octet(v.srgb.g);
            paint[rgb+2] = octet(v.srgb.b);
            paint[rgb+3] = 255;
            if (((i|j)&1) == 0) {
                const auto k = i/2+(j/2)*surfaceSize;
                height[k] = v.height;
                maps[firstSurface+4*k+2] = octet(v.rough*255);
                // Scale the optical path before quantizing q = 1/(1+S*d).
                const float channel = leaf ? v.channel/(v.channel+thickness*(1-v.channel)) : v.channel;
                maps[firstSurface+4*k+3] = octet(channel*255);
            }
        }
    }
    for (uint32_t j = 0; j < surfaceSize; ++j) {
        for (uint32_t i = 0; i < surfaceSize; ++i) {
            const auto k = i+j*surfaceSize;
            const auto left = i ? k-1 : k, above = j ? k-surfaceSize : k;
            const auto right = i+1<surfaceSize ? k+1 : k, below = j+1<surfaceSize ? k+surfaceSize : k;
            maps[firstSurface+4*k] = octet(127.5f-45*(height[right]-height[left]));
            maps[firstSurface+4*k+1] = octet(127.5f+45*(height[below]-height[above]));
        }
    }
}
} // namespace sponza::garden

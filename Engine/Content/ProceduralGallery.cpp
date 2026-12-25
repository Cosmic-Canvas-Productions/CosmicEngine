#include "ProceduralGallery.hpp"
#include <Core/WorkBatch.hpp>

namespace cosmic::gallery {

cosmic::standard::Model createModel(Style style) {
    const auto geometry=shapes(style);
    std::vector<cosmic::standard::MeshSource> sources;
    for (const auto& shape : geometry) sources.push_back({shape.vertices,shape.indices});
    std::array<Layer,Count> pixels;
    std::array<cosmic::standard::TextureLayer,Count> layers;
    std::array<cosmic::SceneMaterial,Count+1> table;
    cosmic::WorkBatch work(6);
    work.run(Count,[&](size_t i) {
        pixels[i].bake(uint32_t(i),style);
        layers[i] = {{Layer::side,pixels[i].rgb},{Layer::side,pixels[i].maps}};
        table[i] = cosmic::standard::opaque(uint32_t(i),{.wettable=1});
    });
    table[Count] = cosmic::standard::meshEmitter(Turquoise);
    return {sources,layers,table,32};
}

} // namespace cosmic::gallery

#include "SourceDocument.hpp"
#include <Content/GallerySource.hpp>
#include <Core/WorkBatch.hpp>

namespace cosmic::authoring {

void gallerySource(const std::filesystem::path& destination) {
    SourceDocument out(destination);
    using namespace gallery;
    const auto geometry=shapes(Style::Classic);
    for (size_t i=0;i<geometry.size();++i) {
        auto* mesh=out.object(out.meshes);
        out.text(mesh,"name",meshSources[i]);
        out.primitive(out.array(mesh,"primitives"),geometry[i].vertices,geometry[i].indices,0);
        out.number(out.object(out.nodes),"mesh",i);
        out.index(out.roots,i);
    }
    std::array<Layer,Count> pixels;
    WorkBatch work(6);
    work.run(Count,[&](size_t i) {pixels[i].bake(uint32_t(i),Style::Classic);});
    std::array<SourceDocument::Maps,Count> maps;
    for (size_t i=0;i<pixels.size();++i)
        maps[i]=out.standardMaps(pixels[i].rgb,Layer::side,pixels[i].maps,Layer::side);
    for (uint32_t i=0;i<=Count;++i) {
        const auto& textures=maps[i==Count ? uint32_t(Turquoise) : i];
        auto* material=out.object(out.materials);
        out.text(material,"name",materialSources[i]);
        auto* pbr=out.object(material,"pbrMetallicRoughness");
        out.bind(pbr,"baseColorTexture",textures.color);
        out.bind(pbr,"metallicRoughnessTexture",textures.metalRough);
        out.bind(material,"normalTexture",textures.normal);
        // The gallery's emitter is a sampled mesh light. The recipe owns
        // its radiance, so avoid adding a second, reflective emission map.
    }
    out.publish();
}

} // namespace cosmic::authoring

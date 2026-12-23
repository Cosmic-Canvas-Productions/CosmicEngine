#include "Accessor.h"
#include "SkinDecode.h"

#include <glm/gtc/type_ptr.hpp>

namespace cosmic::content {
namespace {
using namespace detail;
using namespace animation;
using namespace accessor;

uint32_t selectedNode(const cgltf_data& data, std::span<const uint8_t> active,
                      std::optional<uint32_t> target) {
    uint32_t node=none;
    for (uint32_t i=0;i<data.nodes_count;++i) {
        const auto& item=data.nodes[i];
        if (!active[i] || !item.skin || !item.mesh || (target && *target!=i)) continue;
        require(node==none,"Choose one skinned mesh node from this scene");
        require(!item.has_mesh_gpu_instancing && !item.weights_count && !item.mesh->weights_count,
                "Skinned mesh must not use GPU instancing or morph weights");
        node=i;
    }
    require(node!=none,"No matching skinned mesh node in this scene");
    return node;
}

glm::vec4 rotation(const Stream& stream, cgltf_component_type type, uint32_t row, bool tangent) {
    const auto* value=stream.get(row);
    if (stream.width==4) return load<glm::vec4>(value);
    const bool sign=type==cgltf_component_type_r_8 || type==cgltf_component_type_r_16;
    const auto divisor=stream.width==1 ? (sign ? 127.f : 255.f) : (sign ? 32767.f : 65535.f);
    glm::vec4 result;
    for (unsigned i=0;i<4;++i) {
        const auto* p=value+i*stream.width;
        const auto code=sign ? (stream.width==1 ? int(load<int8_t>(p)) : int(load<int16_t>(p)))
                             : int(integer(p,stream.width));
        result[i]=std::max(-1.f,float(code)/divisor);
    }
    // A unit vector rounded componentwise by half a quantization step
    // can differ in length by one step. Cubic tangents are derivatives.
    if (!tangent) {
        const auto length=glm::length(result);
        require(std::abs(length-1.f)<=1.f/divisor+1.e-6f,"Non-unit integer rotation key");
        result/=length;
    }
    return result;
}

void decodeChannel(Reader& reader, SkinDecode& skin, Channel& track, const cgltf_animation_channel& input,
                   uint32_t& available, std::stop_token stop) {
    require(input.target_node && input.sampler,"Missing animation channel target or sampler");
    track.node=uint32_t(input.target_node-reader.scene.data().nodes);
    switch (input.target_path) {
    case cgltf_animation_path_type_translation: track.property=Property::Translation; break;
    case cgltf_animation_path_type_rotation: track.property=Property::Rotation; break;
    case cgltf_animation_path_type_scale: track.property=Property::Scale; break;
    default: throw std::invalid_argument("Only glTF TRS animation channels are supported");
    }
    const auto& sampler=*input.sampler;
    switch (sampler.interpolation) {
    case cgltf_interpolation_type_step: track.interpolation=Interpolation::Step; break;
    case cgltf_interpolation_type_linear: track.interpolation=Interpolation::Linear; break;
    case cgltf_interpolation_type_cubic_spline: track.interpolation=Interpolation::Cubic; break;
    default: throw std::invalid_argument("Invalid glTF animation interpolation");
    }
    const bool angles=track.property==Property::Rotation;
    const bool cubic=track.interpolation==Interpolation::Cubic;
    require(sampler.input && sampler.output && sampler.input->count<=available &&
            sampler.output->count==sampler.input->count*(cubic?3:1),"Invalid or excessive key count");
    available-=uint32_t(sampler.input->count);
    skin.charge(sampler.input->count*sizeof(float)+sampler.output->count*sizeof(glm::vec4));
    const auto time=reader.read(sampler.input,cgltf_type_scalar,Use::Key);
    const auto output=reader.read(sampler.output,angles ? cgltf_type_vec4 : cgltf_type_vec3,
                                  angles ? Use::Rotation : Use::Key);
    track.times.resize(time.count);
    track.values.resize(output.count);
    for (uint32_t i=0;i<time.count;++i) {
        if (!(i&65535)) checkStop(stop);
        track.times[i]=load<float>(time.get(i));
    }
    for (uint32_t i=0;i<output.count;++i) {
        if (!(i&65535)) checkStop(stop);
        track.values[i]=angles ? rotation(output,sampler.output->component_type,i,cubic && i%3!=1)
                               : glm::vec4(load<glm::vec3>(output.get(i)),0);
    }
}

Rig decodeRig(Reader& reader, SkinDecode& skin, uint32_t selected, std::span<const uint8_t> active,
              std::stop_token stop) {
    const auto& data=reader.scene.data();
    const auto& source=*data.nodes[selected].skin;
    require(data.nodes_count<=Rig::maxNodes && data.animations_count<=Rig::maxClips &&
            source.joints_count && source.joints_count<=data.nodes_count,"Invalid character dimensions");
    skin.jointCount=uint32_t(source.joints_count);
    skin.charge(data.nodes_count*sizeof(Node)+source.joints_count*sizeof(Joint)+data.animations_count*sizeof(Clip));
    std::vector<Node> nodes(data.nodes_count);
    for (uint32_t i=0;i<nodes.size();++i) {
        const auto& n=data.nodes[i];
        auto& dst=nodes[i];
        if (n.name) {
            skin.charge(std::strlen(n.name));
            dst.name=n.name;
        }
        if (n.parent) dst.parent=uint32_t(n.parent-data.nodes);
        if (n.has_matrix) dst.matrix=glm::make_mat4(n.matrix);
        if (n.has_translation) dst.rest.translation=glm::make_vec3(n.translation);
        if (n.has_rotation) dst.rest.rotation=glm::make_vec4(n.rotation);
        if (n.has_scale) dst.rest.scale=glm::make_vec3(n.scale);
    }
    checkStop(stop);
    const auto* matrices=source.inverse_bind_matrices;
    require(!matrices || (matrices->count>=skin.jointCount && matrices->count<=Rig::maxNodes),
            "Wrong inverse bind matrix count");
    const auto binds=reader.read(matrices,cgltf_type_mat4,Use::Bind);
    static_assert(sizeof(glm::mat4)==64);
    std::vector<Joint> joints(skin.jointCount);
    for (uint32_t i=0;i<skin.jointCount;++i) {
        const auto* node=source.joints[i];
        require(node && active[node-data.nodes],"Skin joint outside the selected scene");
        joints[i].node=uint32_t(node-data.nodes);
        if (source.skeleton) {
            const cgltf_node* parent=node;
            while (parent && parent!=source.skeleton) parent=parent->parent;
            require(parent,"Skeleton root must be an ancestor of every joint");
        }
        if (matrices) joints[i].inverseBind=load<glm::mat4>(binds.get(i));
    }
    std::vector<Clip> clips(data.animations_count);
    uint32_t remaining=Rig::maxChannels, keys=Rig::maxKeys;
    for (uint32_t i=0;i<clips.size();++i) {
        const auto& clip=data.animations[i];
        auto& dst=clips[i];
        require(clip.channels_count && clip.channels_count<=remaining,"Invalid or excessive animation channels");
        remaining-=uint32_t(clip.channels_count);
        skin.charge(clip.channels_count*sizeof(Channel));
        if (clip.name) {
            skin.charge(std::strlen(clip.name));
            dst.name=clip.name;
        }
        dst.channels.resize(clip.channels_count);
        for (uint32_t j=0;j<dst.channels.size();++j) {
            checkStop(stop);
            decodeChannel(reader,skin,dst.channels[j],clip.channels[j],keys,stop);
        }
    }
    return {std::move(nodes),std::move(joints),std::move(clips)};
}
} // namespace

uint32_t Character::requiredSlots(const scene::Document& scene,std::span<const scene::AssetId> scripts,
                                  uint32_t capacity,std::vector<Controller>* result) {
    std::vector<Controller> next;
    if ((!scripts.empty() && !scripts.front()) || !std::ranges::is_sorted(scripts) ||
        std::ranges::adjacent_find(scripts)!=scripts.end())
        throw std::invalid_argument("Invalid animation controller list");
    uint32_t active{};
    bool rest=false;
    for (const auto& entry:scene.objects) {
        scene::AssetId controller{};
        if (!scripts.empty()) for (auto script:entry.scripts)
            if (std::ranges::binary_search(scripts,script)) {
                if (controller) throw std::invalid_argument("An object needs a single animation controller");
                controller=script;
            }
        const bool character=entry.mesh && entry.mesh->asset==skinMesh;
        if (controller) {
            if (!character) throw std::invalid_argument("Animation controller needs a character mesh");
            if (++active>4096) throw std::length_error("Too many character controllers");
            if (result) next.push_back({entry.transform.id,controller});
        } else if (character) rest=true;
    }
    const auto needed=std::max(1u,active+uint32_t(rest));
    if (needed>4096) throw std::length_error("Too many character slots");
    if (capacity>4096 || (capacity && needed>capacity))
        throw std::length_error("Not enough reserved character slots for this scene");
    if (result) {
        std::ranges::sort(next,{},&Controller::object);
        *result=std::move(next);
    }
    return needed;
}

Character::Character(LibraryPtr library, animation::Rig rig, std::vector<Influence> influences,
                     uint32_t index, uint64_t bytes,std::unique_ptr<const scene::Document> scenery)
    : assets(std::move(library)), skeleton(std::move(rig)), weights(std::move(influences)),
      selected(index), payload(bytes), placed(std::move(scenery)) {}

Bounds Character::bounds(animation::Time time,std::stop_token stop) const {
    checkStop(stop);
    animation::Pose pose(rig());
    if (time.clip!=animation::none || time.seconds!=0) pose.sample(time);
    const auto palette=pose.palette();
    const auto& geometry=*assets->meshes().front().data;
    const auto limit=glm::vec3(std::numeric_limits<float>::max());
    Bounds result{limit,-limit};
    size_t visited=0;
    for (auto index:geometry.indices) {
        if (!(visited++&65535)) checkStop(stop);
        const auto& w=weights[index];
        glm::mat4 sum(0.f);
        for (unsigned j=0;j<4;++j)
            if (w.weights[j]!=0) sum+=palette[w.joints[j]]*w.weights[j];
        const auto point=glm::vec3(sum*glm::vec4(geometry.vertices[index].position,1));
        if (!glm::all(glm::lessThanEqual(glm::abs(point),limit)))
            throw std::invalid_argument("Non-finite character position");
        result.lower=glm::min(result.lower,point);
        result.upper=glm::max(result.upper,point);
    }
    return result;
}

CharacterPtr Character::open(const std::filesystem::path& input, const CharacterOptions& options,
                             std::stop_token stop) {
    checkStop(stop);
    validateOptions(options.textureSize,options.chartDensity);
    const auto path=fs::absolute(input);
    const auto name=pathToUtf8(path.filename());
    Loader loader(options.workers);
    Builder builder(stop,loader);
    builder.sources.emplace_back(); // Generated recipe identity, never written beside the source
    Files files(builder,path.parent_path());
    SkinDecode skin{std::min(options.motionLimitBytes,maxCooked)};
    std::optional<animation::Rig> rig;
    std::unique_ptr<scene::Document> scenery;
    if (options.withScenery) scenery=std::make_unique<scene::Document>();
    uint32_t node{};
    auto catalog=[&] {
        Gltf gltf(files,name);
        SourceSelection selection;
        selection.scene=options.scene;
        const auto active=sceneNodes(gltf,selection);
        node=selectedNode(gltf.data(),active,options.node);
        Recipe recipe{options.textureSize,options.chartDensity,options.approximate};
        recipe.sources.push_back(discover(gltf,selection,active,gltf.data().nodes[node].mesh,options.withScenery));
        auto resources=configure(builder,recipe);
        Hasher digest;
        Provenance origin;
        Reader reader{gltf,origin,digest};
        const auto encoded=recipe.encode();
        digest.field("Cosmic character import 1");
        digest.field(encoded);
        digest.scalar(node);
        rig.emplace(decodeRig(reader,skin,node,active,stop));
        builder.sources[0]={"Character.import.json",encoded.size(),digest.finish()};
        compile(builder,gltf,recipe.sources.front(),scenery.get(),active,&skin);
        if (scenery) {
            require(scenery->lastId<=scene::Document::maxObjects-2,"No room for the character and camera");
            (void)scenery->compile();
        }
        return resources;
    }();
    builder.stats.bytesRead=files.bytesRead();
    auto library=builder.finish(std::move(catalog));
    files.verify(library->files());
    checkStop(stop);
    return CharacterPtr(new Character(std::move(library),std::move(*rig),std::move(skin.weights),
                                      node,skin.used,std::move(scenery)));
}

} // namespace cosmic::content

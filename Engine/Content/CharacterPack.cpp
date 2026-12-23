#include "SkinDecode.h"
#include "PackIO.h"

#include <Platform/PublishFile.hpp>

#include <limits>
#include <random>

namespace cosmic::content {
namespace {
using namespace detail;
using namespace animation;
using pack::Writer;
using pack::Reader;

// Model.cpack stays a normal material/geometry pack. The full model
// checksum binds this motion to that exact pack rather than its filename,
// asset IDs, source list, vertex count or catalog.
constexpr std::array<uint8_t,8> signature{'C','O','S','R','I','G',0,1};
constexpr std::array<uint8_t,8> scenerySignature{'C','O','S','R','I','G',0,2};
static_assert(sizeof(glm::vec3)==12 && sizeof(glm::vec4)==16 && sizeof(glm::mat4)==64);
static_assert(std::is_trivially_copyable_v<glm::vec4> && std::is_trivially_copyable_v<glm::mat4>);
static_assert(sizeof(Influence)==32 && offsetof(Influence,weights)==16 && std::is_trivially_copyable_v<Influence>);

void saveMotion(const Character& input, const Digest& packId, std::ostream& out, std::stop_token stop) {
    Writer w{out,stop};
    const auto& marker=input.library()->meshes().size()==1 ? signature : scenerySignature;
    w.raw(marker.data(),marker.size());
    w.digest(packId);
    w.u32(input.node());
    if (marker==scenerySignature) w.u64(Character::skinMesh);
    const auto& rig=input.rig();
    w.u32(uint32_t(rig.nodes().size()));
    w.u32(uint32_t(rig.joints().size()));
    w.u32(uint32_t(rig.clips().size()));
    w.u32(uint32_t(input.influences().size()));
    for (const auto& node:rig.nodes()) {
        w.u32(node.parent);
        w.text(node.name);
        w.u32(node.matrix ? 1u : 0u);
        if (node.matrix) w.raw(&*node.matrix,64);
        else {
            w.raw(&node.rest.translation,12);
            w.raw(&node.rest.rotation,16);
            w.raw(&node.rest.scale,12);
        }
    }
    for (const auto& j:rig.joints()) {
        w.u32(j.node);
        w.raw(&j.inverseBind,64);
    }
    for (const auto& clip:rig.clips()) {
        w.text(clip.name);
        w.u32(uint32_t(clip.channels.size()));
        for (const auto& channel:clip.channels) {
            w.u32(channel.node);
            w.u32(uint32_t(channel.property));
            w.u32(uint32_t(channel.interpolation));
            w.array(channel.times);
            w.array(channel.values);
        }
    }
    w.raw(input.influences().data(),input.influences().size_bytes());
    checkStop(stop);
    const auto footer=w.h.finish();
    out.write(reinterpret_cast<const char*>(footer.bytes.data()),32);
    if (!out) throw std::runtime_error("Cannot finish character motion");
}

std::string readName(Reader& input, SkinDecode& skin) {
    const auto n=input.u32();
    require(n<=1024 && n<=input.left,"Invalid packed animation name");
    skin.charge(n);
    std::string name(n,'\0');
    input.raw(name.data(),n);
    return name;
}

template<class T>
void loadSamples(Reader& input, SkinDecode& skin, std::vector<T>& output, size_t max, size_t expected=0) {
    const auto count=input.u32();
    require(count && count<=max && (!expected || count==expected) && count<=input.left/sizeof(T),
            "Wrong packed animation sample count");
    skin.charge(count*sizeof(T));
    output.resize(count);
    input.raw(output.data(),count*sizeof(T));
}

Rig loadMotion(Reader& input, SkinDecode& skin, uint32_t selected, uint32_t vertexCount) {
    const auto n=input.u32(), joints=input.u32(), clips=input.u32(), count=input.u32();
    require(n && n<=Rig::maxNodes && selected<n && joints && joints<=n && clips<=Rig::maxClips &&
            count==vertexCount && count,"Invalid packed character dimensions");
    skin.jointCount=joints;
    const auto influences=size_t(count)*sizeof(Influence);
    require(input.left>=influences+52ull*n+68ull*joints+8ull*clips,"Truncated character motion");
    skin.charge(influences+n*sizeof(Node)+joints*sizeof(Joint)+clips*sizeof(Clip));
    std::vector<Node> nodes(n);
    for (auto& node:nodes) {
        node.parent=input.u32();
        node.name=readName(input,skin);
        const auto matrix=input.u32();
        require(matrix<=1,"Unknown packed node transform");
        if (matrix) input.raw(&node.matrix.emplace(),64);
        else {
            input.raw(&node.rest.translation,12);
            input.raw(&node.rest.rotation,16);
            input.raw(&node.rest.scale,12);
        }
    }
    std::vector<Joint> skeleton(joints);
    for (auto& joint:skeleton) {
        joint.node=input.u32();
        input.raw(&joint.inverseBind,64);
    }
    std::vector<Clip> animations(clips);
    size_t available=Rig::maxChannels,keys=Rig::maxKeys;
    for (auto& clip:animations) {
        clip.name=readName(input,skin);
        const auto channels=input.u32();
        require(channels && channels<=available && channels<=input.left/40,"Invalid packed channel count");
        available-=channels;
        skin.charge(channels*sizeof(Channel));
        clip.channels.resize(channels);
        for (auto& track:clip.channels) {
            track.node=input.u32();
            const auto property=input.u32(),mode=input.u32();
            require(property<=uint32_t(Property::Scale) && mode<=uint32_t(Interpolation::Cubic),
                    "Unknown packed animation channel");
            track.property=Property(property);
            track.interpolation=Interpolation(mode);
            loadSamples(input,skin,track.times,keys);
            keys-=track.times.size();
            const size_t values=track.times.size()*(track.interpolation==Interpolation::Cubic ? 3 : 1);
            loadSamples(input,skin,track.values,values,values);
        }
    }
    require(input.left==influences,"Invalid packed influence length");
    skin.weights.resize(count);
    input.raw(skin.weights.data(),influences);
    input.verify();
    for (size_t i=0;i<skin.weights.size();++i) {
        if (!(i&65535)) checkStop(input.stop);
        const auto& row=skin.weights[i];
        double sum{};
        for (unsigned j=0;j<4;++j) {
            const auto weight=row.weights[j];
            require(row.joints[j]<joints && weight>=0 && weight<=1,"Invalid packed influence");
            if (weight>0) for (unsigned k=0;k<j;++k)
                require(row.joints[k]!=row.joints[j] || row.weights[k]==0,"Repeated packed joint");
            sum+=weight;
        }
        require(std::abs(sum-1.0)<=4*std::numeric_limits<float>::epsilon(),"Unnormalized packed influence");
    }
    return {std::move(nodes),std::move(skeleton),std::move(animations)};
}

struct Stage {
    const fs::path& path;
    const fs::path& model;
    const fs::path& motion;
    const fs::path& scenery;
    bool active=true;
    ~Stage() {
        if (!active) return;
        std::error_code ec;
        fs::remove(model,ec);
        fs::remove(motion,ec);
        fs::remove(scenery,ec);
        fs::remove(path,ec);
    }
};
} // namespace

void Character::stageNew(const fs::path& model,const fs::path& motionFile,std::stop_token stop) const {
    checkStop(stop);
    const auto packId=assets->writePack(model,stop);
    platform::writeNew(motionFile,[&](std::ostream& out) { saveMotion(*this,packId,out,stop); });
    checkStop(stop);
}

void Character::saveNew(const fs::path& destination,std::stop_token stop) const {
    checkStop(stop);
    const auto folder=fs::absolute(destination);
    require(!folder.filename().empty() && !fs::exists(folder) && fs::is_directory(folder.parent_path()),
            "Choose a new character folder inside an existing directory");
    auto stage=folder;
    stage+=".cooking-"+std::to_string(std::random_device{}());
    const auto model=stage/"Model.cpack",motionFile=stage/"Motion.crig";
    if (!fs::create_directory(stage)) throw std::runtime_error("Cannot stage character");
    const auto placements=stage/"Scenery.scene.json";
    Stage cleanup{stage,model,motionFile,placements};
    stageNew(model,motionFile,stop);
    if (placed) placed->saveNew(placements);
    checkStop(stop);
    platform::publishNewDirectory(stage,folder);
    cleanup.active=false;
}

CharacterPtr Character::openPacked(const fs::path& folder, uint64_t motionLimitBytes,
                                    unsigned workers, std::stop_token stop) {
    checkStop(stop);
    return load({},fs::absolute(folder)/"Motion.crig",motionLimitBytes,workers,stop);
}

CharacterPtr Character::openMotion(LibraryPtr model,const fs::path& motion,
                                   uint64_t motionLimitBytes,std::stop_token stop) {
    checkStop(stop);
    require(model && model->stats().packed,"Character motion requires a loaded model pack");
    return load(std::move(model),fs::absolute(motion),motionLimitBytes,1,stop);
}

CharacterPtr Character::load(LibraryPtr library,const fs::path& path,uint64_t motionLimitBytes,
                             unsigned workers,std::stop_token stop) {
    const auto length=fs::file_size(path);
    require(length>=92 && length<=pack::maxPack,"Invalid motion pack size");
    SkinDecode skin{std::min(motionLimitBytes,maxCooked)};
    // Even the smallest node needs an object, an inverse bind and a vertex.
    require(skin.limit>=sizeof(Node)+sizeof(Joint)+sizeof(Influence),"Character motion budget exceeded");
    Reader input(path,length,stop);
    auto marker=signature;
    input.raw(marker.data(),marker.size());
    require(marker==signature || marker==scenerySignature,"Wrong character format or version");
    const auto expected=input.digest();
    const auto index=input.u32();
    if (marker==scenerySignature) require(input.u64()==skinMesh,"Unsupported character mesh ID");
    if (!library) library=Library::open(path.parent_path()/"Model.cpack",{},workers,stop);
    const auto shapes=library->meshes();
    // The model reader validates the optional lighting charts. Their
    // presence changes the model digest, but never the skin vertex order.
    require(library->data->packHash==expected && !shapes.empty() && shapes.front().id==skinMesh &&
            (marker==scenerySignature ? shapes.size()>1 : shapes.size()==1),
            "Character geometry and motion do not match");
    const auto count=library->meshes().front().data->vertices.size();
    require(count<=UINT32_MAX,"Character too large");
    auto rig=loadMotion(input,skin,index,uint32_t(count));
    checkStop(stop);
    return CharacterPtr(new Character(std::move(library),std::move(rig),std::move(skin.weights),index,skin.used));
}

} // namespace cosmic::content

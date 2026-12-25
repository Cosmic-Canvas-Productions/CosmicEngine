// Check the actual shipped rig, its sole geometry and the two live animation clocks.
// Check an editable project or a published game without a graphics device.
#include <Content/Character.hpp>
#include <Core/Paths.hpp>
#include <iomanip>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>

namespace {
namespace ca=cosmic::animation;
namespace cc=cosmic::content;
namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;

void check(bool good,const char* message) {
    if (!good) throw std::runtime_error(message);
}

uint32_t bone(const ca::Rig& rig,std::string_view name) {
    const auto nodes=rig.nodes();
    for (uint32_t i=0;i<nodes.size();++i)
        if (nodes[i].name==name) return i;
    throw std::invalid_argument("Missing Mica joint");
}
uint32_t clipNamed(const ca::Rig& rig,std::string_view name) {
    const auto clips=rig.clips();
    for (uint32_t i=0;i<clips.size();++i)
        if (clips[i].name==name) return i;
    throw std::invalid_argument("Missing Starline clip");
}

void contact(const ca::Rig& rig) {
    const auto clips=rig.clips();
    const auto sprint=clipNamed(rig,"Sprint"), vault=clipNamed(rig,"Vault");
    check(rig.duration(sprint)==.5 && std::abs(rig.duration(vault)-.8)<1e-6,"Wrong clips");
    const std::array ankles{bone(rig,"AnkleR"),bone(rig,"AnkleL")};
    ca::Pose pose(rig);
    float worst=0, keys=0, floor=0, turn=0;
    unsigned contacts=0;
    constexpr unsigned rate=960, period=rate/2;
    for (unsigned tick=0;tick<rate*4;++tick) {
        pose.sample(rig.atTick(sprint,tick,rate,ca::Wrap::Loop));
        for (unsigned foot=0;foot<2;++foot) {
            const unsigned p=(tick+foot*(period/2))%period;
            const auto& m=pose.models()[ankles[foot]];
            for (float z : {-.09f, .047f, .184f}) {
                const auto sole=glm::vec3(m*glm::vec4(0,-.092f,z,1));
                check(std::isfinite(glm::length(sole)),"Non-finite sole");
                floor=std::min(floor,sole.y);
                if (p>period*3/10) continue;
                const glm::vec3 ideal{foot ? .165f : -.165f,0,.3f-4.f*float(p)/float(rate)+z};
                worst=std::max(worst,glm::length(sole-ideal));
                if (tick%(rate/120)==0) keys=std::max(keys,glm::length(sole-ideal));
                turn=std::max(turn,glm::length(glm::vec3(m[1])-glm::vec3(0,1,0)));
                ++contacts;
            }
        }
    }
    std::cout<<"contacts="<<contacts<<" peak deviation mm="<<worst*1000
             <<" keys mm="<<keys*1000<<" penetration mm="<<-floor*1000<<" up deviation="<<turn<<'\n';
    check(contacts==6960 && keys<.00001f && worst<.0005f && floor>-.0005f && turn<.0001f,"Foot contact error");
    for (uint32_t clip=0;clip<clips.size();++clip) {
        pose.sample({clip,0});
        const auto joints=pose.palette();
        std::vector<glm::mat4> start(joints.begin(),joints.end());
        pose.sample({clip,rig.duration(clip)});
        check(std::ranges::equal(pose.palette(),start),"Clip endpoints disagree");
    }
}

struct Cursor {
    int32_t clip;
    uint32_t loop;
    uint64_t ticks;
    ca::Time time(const ca::Rig& rig) const {
        check(clip>=-1 && (clip<0 || uint32_t(clip)<rig.clips().size()) && loop<=1,"Invalid animation trace");
        if (clip==-1) return {};
        return rig.atTick(uint32_t(clip),ticks,120,loop?ca::Wrap::Loop:ca::Wrap::Clamp);
    }
};
static_assert(sizeof(Cursor)==16 && sizeof(glm::mat4)==64);

template<class T> void get(std::istream& f,T& value) {
    if (!f.read(reinterpret_cast<char*>(&value),sizeof(value))) throw std::runtime_error("Incomplete trace");
}
struct Sole {
    glm::vec4 p;
    cc::Influence weights;
};
std::vector<Sole> feet(const cc::Character& actor) {
    auto joints=actor.rig().joints();
    const auto r=bone(actor.rig(),"AnkleR"), l=bone(actor.rig(),"AnkleL");
    std::vector<Sole> points;
    for (const auto& part:actor.parts()) {
        auto shape=actor.library()->mesh(part.mesh);
        check(shape && shape->data && shape->data->vertices.size()==part.vertices,"Missing bind geometry");
        for (size_t i=0;i<part.vertices;++i) {
            const auto& w=actor.influences()[part.firstVertex+i];
            const auto node=joints[w.joints.x].node;
            if (node!=r && node!=l) continue;
            const auto p=shape->data->vertices[i].position;
            if (p.y>.057f) continue;
            points.push_back({glm::vec4(p,1),w});
        }
    }
    check(points.size()>100,"Missing heel and toe data");
    return points;
}

void replay(const cc::Character& actor,const fs::path& path) {
    const auto& rig=actor.rig();
    const auto soles=feet(actor);
    ca::Pose pose(rig);
    std::ifstream f(path,std::ios::binary);
    check(f.good(),"Missing motion trace");
    auto report=path.parent_path()/path.stem();
    report+="-Contacts.csv";
    std::ofstream out(report);
    out<<"tick,phase,course,from,to,weight,rootY,lowest,rootX,rootZ\n"<<std::setprecision(9);
    unsigned tick=0,pierced=0,lowestAt=0,blends=0,leaps=0;
    float worst=0, high=0;
    std::array<float,5> floor{};
    const auto vault=int32_t(clipNamed(rig,"Vault"));
    std::vector<glm::vec4> height(pose.palette().size());
    while (f.peek()!=EOF) {
        ++tick;
        uint32_t phase,course;
        glm::mat4 root;
        Cursor a{},b{};
        float weight;
        get(f,phase);get(f,course);get(f,root);get(f,a);get(f,b);get(f,weight);
        check(phase<=4 && course<=5760 && tick<=100000 && weight>=0 && weight<=1,"Bad route");
        if (weight==1) pose.sample(b.time(rig));
        else {
            pose.sample(a.time(rig),b.time(rig),weight);
            ++blends;
        }
        if (b.clip==vault) ++leaps;
        for (size_t i=0;i<height.size();++i)
            height[i]=glm::transpose(root*pose.palette()[i])[1];
        float low=10000;
        for (const auto& sole:soles) {
            float y=0;
            const auto& w=sole.weights;
            for (int n=0;n<4;++n) if (w.weights[n]!=0)
                y+=glm::dot(height[w.joints[n]],sole.p)*w.weights[n];
            low=std::min(low,y);
        }
        check(std::isfinite(low) && low>-1 && low<2.5f,"Invalid foot height");
        if (worst>low) { lowestAt=tick; worst=low; }
        high=std::max(high,low);
        if (low<-.0005f) ++pierced;
        floor[phase]=std::min(floor[phase],low);
        out<<tick<<','<<phase<<','<<course<<','<<a.clip<<','<<b.clip<<','<<weight<<','<<root[3].y<<','
           <<low<<','<<root[3].x<<','<<root[3].z<<'\n';
    }
    check(tick>0 && f.eof() && out.flush().good(),"Trace or report failed");
    std::cout<<cosmic::pathToUtf8(path.parent_path().filename())<<'/'<<cosmic::pathToUtf8(path.stem())<<" ticks="<<tick<<" blends="<<blends
             <<" vault="<<leaps<<" sole points="<<soles.size()<<" penetration mm="<<-worst*1000
             <<" at="<<lowestAt<<" pierced="<<pierced<<" peak m="<<high<<" phase lows mm=";
    for (float v:floor) std::cout<<v*1000<<' ';
    std::cout<<'\n';
    check(pierced==0 && worst>-.0005f,"Boot pierced the deck");
}
}
#if defined(_WIN32)
int wmain(int argc,wchar_t** argv) try {
#else
int main(int argc,char** argv) try {
#endif
    check(argc>1,"Specify the game Assets folder and optional motion traces");
    const fs::path assets(argv[1]);
    auto actor=fs::exists(assets/"Game.library.json")
        ? cc::Character::openEditable(assets/"Game.library.json",256u<<20)
        : cc::Character::openMotion(cc::Library::open(assets/"Game.cpack"),assets/"Game.crig");
    for (int i=2;i<argc;++i) replay(*actor,fs::path(argv[i]));
    contact(actor->rig());
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}

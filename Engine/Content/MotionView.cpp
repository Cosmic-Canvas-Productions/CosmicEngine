#include "MotionView.hpp"
#include <Simulation/Cloth.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <stdexcept>

namespace cosmic::content {
namespace {
using glm::vec3;
using Settings=scene::MeshMotion;
using Slots=MotionView::Slots;

void checkpoint(std::stop_token stop) {
    if (stop.stop_requested()) throw std::runtime_error("Mesh motion upload cancelled");
}

// Streamed levels can contain a strict subset of the game-wide plan.
template<class F>
void selected(std::span<const Mesh> meshes,Slots plan,F visit) {
    if (!std::ranges::is_sorted(plan) || (!plan.empty() && !plan.front()))
        throw std::invalid_argument("Mesh motion needs sorted, nonzero asset IDs");
    while (!plan.empty()) {
        const auto id=plan.front();
        const auto count=std::ranges::upper_bound(plan,id)-plan.begin();
        const auto found=std::ranges::lower_bound(meshes,id,{},&Mesh::id);
        if (found!=meshes.end() && found->id==id) {
            if (size_t(count)>scene::Document::maxObjects) throw std::length_error("Too many motion instances");
            visit(*found,uint32_t(found-meshes.begin()),uint32_t(count));
        }
        plan=plan.subspan(size_t(count));
    }
}

// Vertices can be shared across material sections. Preserve each triangle's
// original corner order and make the spans private for GPU pose uploads.
template<class F>
uint32_t split(const Geometry& mesh,F emit) {
    const MeshRange all{0,uint32_t(mesh.indices.size())};
    const auto parts=mesh.sections.empty() ? std::span(&all,1) : std::span<const MeshRange>(mesh.sections);
    std::vector<uint32_t> remap(mesh.vertices.size(),UINT32_MAX);
    uint32_t count{};
    for (const auto& range:parts) {
        const auto first=count;
        for (auto index:std::span(mesh.indices).subspan(range.firstIndex,range.indexCount)) {
            auto& current=remap.at(index);
            const bool fresh=current==UINT32_MAX || current<first;
            if (fresh) current=count++;
            emit(index,current,fresh);
        }
    }
    return count;
}

struct Source {
    std::vector<vec3> position, normal, faceNormal;
    std::vector<uint32_t> original, corners;
    // Keep endpoint streams for raster motion. Only triangles contribute area.
    std::vector<MeshRange> surfaces;
    // The following arrays live through standard::Model construction only.
    Geometry upload;
    uint32_t vertices{};
    explicit Source(const Geometry& input) : vertices(uint32_t(input.vertices.size())) {
        upload.sections=input.sections;
        upload.topologies=input.topologies;
        if (input.sections.empty()) surfaces.push_back({0,uint32_t(input.indices.size())});
        for (size_t i=0;i<input.sections.size();++i)
            if (input.topology(i)==MeshTopology::Triangles) surfaces.push_back(input.sections[i]);
        split(input,[&](uint32_t from,uint32_t to,bool fresh) {
            if (fresh) {
                upload.vertices.push_back(input.vertices[from]);
                if (!input.colors.empty()) upload.colors.push_back(input.colors[from]);
                if (!input.tangents.empty()) upload.tangents.push_back(input.tangents[from]);
                if (const auto stride=input.uvStride()) {
                    auto uv=std::span(input.additionalUV).subspan(stride*from,stride);
                    upload.additionalUV.insert(upload.additionalUV.end(),uv.begin(),uv.end());
                }
                original.push_back(from);
                position.push_back(input.vertices[from].position);
                normal.push_back(input.vertices[from].normal);
            }
            corners.push_back(to);
        });
    }
};

inline vec3 unit(vec3 v,vec3 fallback) {
    const float square=glm::dot(v,v);
    return square>1e-18f && std::isfinite(square) ? v/std::sqrt(square) : fallback;
}

vec3 airAt(vec3 wind,const Settings& settings,vec3 position,double seconds) {
    if (settings.gust==0) return wind;
    const auto phase=seconds*settings.frequency-
        double(glm::dot(unit(wind,{0,0,0}),position))/settings.wavelength;
    return wind*(1.f+settings.gust*float(std::sin(phase*(2*std::numbers::pi))));
}

struct Fabric {
    std::vector<uint32_t> particles;
    std::vector<vec3> targets, local, air;
    std::vector<simulation::ClothPlane> planes;
    std::vector<simulation::ClothSphere> spheres;
    std::unique_ptr<simulation::ClothPatch> solver;
    vec3 origin{};
    glm::mat4 previous{1};

    Fabric(const Source& source,const Settings& settings,std::span<const float> weights,const glm::mat4& world)
        : origin(world[3]),previous(world) {
        // Reunite UV and material seams for simulation only. Normals and
        // UVs still belong to separate render vertices. Retain the option
        // to keep intentionally coincident sheets disconnected.
        std::map<std::array<float,3>,uint32_t> locations;
        std::vector<uint32_t> indices(source.vertices,UINT32_MAX);
        std::vector<uint8_t> pinned;
        std::vector<uint8_t> onSurface(source.position.size());
        for (const auto& range:source.surfaces)
            for (auto v:std::span(source.corners).subspan(range.firstIndex,range.indexCount)) onSurface[v]=1;
        for (size_t i=0;i<source.position.size();++i) {
            if (!onSurface[i]) {particles.push_back(UINT32_MAX); continue;}
            const auto v=source.position[i];
            auto& at=indices[source.original[i]];
            if (at==UINT32_MAX) {
                at=uint32_t(local.size());
                if (settings.weld) at=locations.emplace(std::array{v.x,v.y,v.z},at).first->second;
                if (at==local.size()) {
                    local.push_back(v);
                    pinned.push_back(0);
                    targets.push_back(glm::mat3(world)*v);
                }
            }
            if (!weights[i]) pinned[at]=1;
            particles.push_back(at);
        }
        if (std::ranges::all_of(pinned,[](uint8_t fixed){return fixed!=0;}))
            throw std::invalid_argument("Cloth needs a free particle outside the pinned region");
        std::vector<uint32_t> faces;
        faces.reserve(source.corners.size());
        for (const auto& range:source.surfaces)
            for (auto corner:std::span(source.corners).subspan(range.firstIndex,range.indexCount))
                faces.push_back(particles[corner]);
        const simulation::SurfaceMaterial material{settings.massPerArea,settings.stretch,settings.bending,
            settings.damping,settings.pressure,settings.skinFriction};
        solver=std::make_unique<simulation::ClothPatch>(targets,faces,pinned,material);
        air.resize(targets.size());
        for (const auto& c:settings.contacts) {
            if (c.radius) spheres.push_back({c.center-origin,c.radius,c.friction});
            else planes.push_back({c.normal,c.offset-glm::dot(c.normal,origin),c.friction});
        }
    }

    void advance(const Settings& settings,vec3 wind,const glm::mat4& world,uint64_t last,uint64_t tick) {
        static_assert(simulation::ClothPatch::frequency==240);
        constexpr auto rate=simulation::ClothPatch::frequency;
        const auto start=glm::mat3(previous),finish=glm::mat3(world);
        const auto from=vec3(previous[3])-origin,to=vec3(world[3])-origin;
        for (auto t=last;t<tick;++t) {
            for (int step=1;step<=2;++step) {
                const double elapsed=double(t-last)+.5*step;
                const float f=float(elapsed/double(tick-last));
                const auto offset=glm::mix(from,to,f);
                const auto basis=start*(1.f-f)+finish*f;
                const auto p=solver->positions();
                for (size_t i=0;i<p.size();++i) {
                    targets[i]=basis*local[i]+offset;
                    air[i]=airAt(wind,settings,p[i]+origin,(double(t)*2+step)/rate);
                }
                solver->advance(air,settings.gravity,planes,spheres,targets);
            }
        }
        previous=world;
    }
};

void accumulate(const Source& source,std::span<const DeformedVertex> shape,std::span<vec3> result) {
    std::ranges::fill(result,vec3(0));
    const auto position=[&](uint32_t i) {return shape.empty() ? source.position[i] : shape[i].position;};
    for (const auto& range:source.surfaces) {
        const auto stream=std::span(source.corners).subspan(range.firstIndex,range.indexCount);
        for (size_t i=0;i<stream.size();i+=3) {
            const auto a=stream[i], b=stream[i+1], c=stream[i+2];
            const auto area=glm::cross(position(b)-position(a),position(c)-position(a));
            result[a]+=area;
            result[b]+=area;
            result[c]+=area;
        }
    }
}

struct Instance {
    std::shared_ptr<const Source> source;
    scene::ObjectId object{};
    scene::MotionComponent settings;
    uint64_t generation{},tick{};
    glm::mat4 lastWorld{1};
    vec3 lastWind{};
    uint32_t first{},count{};
    std::vector<float> weights;
    std::vector<DeformedVertex> output;
    std::vector<vec3> normals;
    std::unique_ptr<Fabric> cloth;

    explicit Instance(std::shared_ptr<const Source> input):source(std::move(input)) {}

    void initialize(const scene::MotionComponent& config,const glm::mat4& world) {
        const auto& points=source->position;
        const auto axis=glm::normalize(config->axis);
        const auto [low,high]=std::ranges::minmax_element(points,{},[&](vec3 p){return glm::dot(axis,p);});
        const float minimum=glm::dot(*low,axis), span=glm::dot(*high,axis)-minimum;
        const bool explicitOnly=config->anchored<0;
        if (!(span>0) && !explicitOnly) throw std::invalid_argument("Anchor axis has no extent on this mesh");
        std::vector<uint8_t> pins(source->vertices);
        for (auto pin:config->pins) {
            if (pin>=pins.size()) throw std::invalid_argument("Pinned vertex is outside this mesh");
            pins[pin]=1;
        }
        const float fixed=std::max(0.f,config->anchored);
        weights.resize(points.size());
        for (size_t i=0;i<points.size();++i) {
            const float distance=explicitOnly ? 1.f : (glm::dot(points[i],axis)-minimum)/span;
            auto& status=pins[source->original[i]];
            if (status) status=2;
            weights[i]=status || distance<=fixed ? 0.f :
                std::pow(std::clamp((distance-fixed)/(1.f-fixed),0.f,1.f),config->exponent);
        }
        if (std::ranges::find(pins,uint8_t(1))!=pins.end())
            throw std::invalid_argument("A pinned vertex is unused by this mesh");
        if (std::ranges::none_of(weights,[](float w){return w>0;}))
            throw std::invalid_argument("Mesh motion needs a vertex outside the pinned region");
        output.resize(points.size());
        normals.resize(points.size());
        if (config->kind==Settings::Kind::Cloth)
            cloth=std::make_unique<Fabric>(*source,*config,weights,world);
        else cloth.reset();
        settings=config;
        tick=0;
    }

    void evaluate(const scene::Session& scene,uint32_t slot,RenderScene& target,std::vector<PoseUpdate>& edits) {
        const auto& row=scene.document().objects[slot];
        const auto& config=row.mesh->motion;
        const auto& world=scene.world().matrices()[slot];
        const auto gen=scene.world().generation();
        const auto at=scene.fixedTick();
        const bool changed=generation!=gen || object!=row.transform.id || settings!=config || at<tick;
        auto wind=config->wind;
        if (config->sceneWind) {
            const auto env=scene.document().environment.value_or(scene::EnvironmentSettings{});
            wind+=vec3(env.windX,0,env.windZ);
        }
        if (!changed && tick==at && lastWorld==world && wind==lastWind) return;
        const auto linear=glm::mat3(world);
        if (!std::isfinite(glm::determinant(linear)) || glm::determinant(linear)==0)
            throw std::invalid_argument("Mesh motion needs an invertible transform");
        if (changed) initialize(config,world);
        // Keep authoring and inspection at rest. The first play tick starts
        // motion. A paused or repeatedly rendered tick never advances cloth.
        if (!at) {
            if (generation) for (uint32_t j=0;j<count;++j) edits.push_back({first+j,{}});
        } else {
            const auto inverse=glm::inverse(linear);
            if (cloth) {
                cloth->advance(*config,wind,world,tick,at);
                const auto p=cloth->solver->positions();
                for (size_t i=0;i<output.size();++i)
                    output[i].position=cloth->particles[i]==UINT32_MAX ? source->position[i] :
                        inverse*(p[cloth->particles[i]]-(vec3(world[3])-cloth->origin));
            } else {
                for (size_t i=0;i<output.size();++i) {
                    const auto p=source->position[i];
                    const auto flow=airAt(wind,*config,linear*p+vec3(world[3]),double(at)/120.);
                    output[i].position=p+inverse*(flow*(weights[i]*config->flexibility));
                }
            }
            // Transport the authored normal by the bend of the local
            // surface. A zero bend preserves hard seams and custom normals.
            accumulate(*source,output,normals);
            for (size_t i=0;i<output.size();++i) {
                const auto base=source->faceNormal[i],now=unit(normals[i],base);
                output[i].normal=unit(glm::quat(base,now)*source->normal[i],now);
            }
            size_t cursor{};
            for (uint32_t j=0;j<count;++j) {
                const auto n=target.deformation()->section(first+j)->vertexCount;
                edits.push_back({first+j,PoseUpdate::Vertices(output).subspan(cursor,n)});
                cursor+=n;
            }
        }
        lastWorld=world;
        lastWind=wind;
        tick=at;
        object=row.transform.id;
        generation=gen;
    }
};
} // namespace

struct MotionView::State {
    std::vector<std::shared_ptr<Source>> sources;
    std::vector<Instance> instances;
    std::vector<PoseUpdate> edits;
    PoseWorkspace storage;
};

MotionView::MotionView():state(std::make_unique<State>()) {}
MotionView::~MotionView()=default;

uint64_t MotionView::uploadBytes(std::span<const Mesh> meshes,Slots plan) {
    uint64_t bytes{};
    selected(meshes,plan,[&](const Mesh& mesh,uint32_t,uint32_t count) {
        const auto& input=*mesh.data;
        const uint64_t vertices=split(input,[](uint32_t,uint32_t,bool){});
        const auto size=vertices*(sizeof(Vertex)+(input.colors.empty() ? 0 : sizeof(glm::vec4))+
                        (input.tangents.empty() ? 0 : sizeof(glm::vec4))+input.uvStride()*sizeof(glm::vec2))+
                        input.indices.size()*sizeof(uint32_t)+(mesh.charts ? mesh.charts->bytes() : 0);
        if (size>(UINT64_MAX-bytes)/count) throw std::length_error("Mesh motion upload overflow");
        bytes+=size*count;
    });
    return bytes;
}

std::unique_ptr<MotionView> MotionView::append(std::span<const Mesh> meshes,Slots plan,
        std::vector<standard::MeshSource>& sources,std::vector<uint32_t>& order,std::stop_token cancel) {
    if (plan.empty()) return {};
    auto view=std::unique_ptr<MotionView>(new MotionView);
    auto& state=*view->state;
    selected(meshes,plan,[&](const Mesh& mesh,uint32_t index,uint32_t count) {
        checkpoint(cancel);
        if (count>scene::Document::maxObjects-view->table.size()) throw std::length_error("Motion slot capacity exceeded");
        auto data=std::make_shared<Source>(*mesh.data);
        data->faceNormal.resize(data->normal.size());
        accumulate(*data,{},data->faceNormal);
        for (size_t i=0;i<data->normal.size();++i)
            data->faceNormal[i]=unit(data->faceNormal[i],glm::normalize(data->normal[i]));
        auto& copy=data->upload;
        for (uint32_t j=0;j<count;++j) {
            view->table.push_back({mesh.id,uint32_t(sources.size())});
            state.instances.emplace_back(data);
            order.push_back(index);
            sources.push_back({copy.vertices,data->corners,copy.sections,mesh.charts.get(),copy.colors,mesh.chartDensity,
                               copy.tangents,copy.additionalUV,copy.topologies});
        }
        state.sources.push_back(std::move(data));
    });
    if (view->table.empty()) return {};
    return view;
}

void MotionView::finalize(const standard::Model& model,std::vector<uint32_t>& direct) {
    for (size_t i=0;i<table.size();++i) {
        const auto& mesh=model.mesh(table[i].slot);
        auto& instance=state->instances[i];
        instance.first=mesh.firstPrimitive;
        instance.count=mesh.primitiveCount;
        for (uint32_t j=0;j<mesh.primitiveCount;++j) direct.push_back(mesh.firstPrimitive+j);
    }
    for (auto& source:state->sources) source->upload={};
    state->sources.clear();
    state->edits.reserve(direct.size());
}

void MotionView::sample(const scene::Session& scene,const scene::Publication& publication,RenderScene& target,
                        WorkBatch* workers) {
    state->edits.clear();
    try {
        for (auto owner:publication.motionOwners())
            state->instances.at(owner.motion).evaluate(scene,owner.object,target,state->edits);
        if (!state->edits.empty()) target.setPose(state->edits,state->storage,workers);
    } catch (...) {
        // A rejected batch must not suppress a retry on the same tick.
        for (auto& instance:state->instances) instance.generation=0;
        throw;
    }
}
} // namespace cosmic::content

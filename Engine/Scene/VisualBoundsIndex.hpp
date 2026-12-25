#pragma once

#include "VisualBounds.hpp"
#include <Core/WorkBatch.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <memory_resource>
#include <optional>
#include <span>
#include <vector>

namespace cosmic::scene {

// One lazily prepared branch per reader. No mesh pointers outlive the
// call. The caller must change the asset version when replacing a provider
// or its bounds, even if the asset IDs are unchanged.
class VisualBoundsIndex {
    static constexpr uint32_t width = 128;
    static constexpr uint32_t threshold = 8192;
    struct Key {
        Entity root;
        uint64_t components, world, assets;
        bool operator==(const Key&) const = default;
    };
    struct Block {
        std::array<uint32_t,width> slots;
        uint32_t count;
        glm::mat4 first, last;
        glm::vec3 localMin, localMax;
        glm::dvec3 nearCorner,farCorner;

        // A tight world-space enclosure retains correlations between the
        // basis terms and mesh sizes. This helps most with a thin strip of
        // mixed geometry, where every block spans nearly the full height.
        void cover(const glm::mat4& world,const Bounds& box,bool reset) noexcept {
            detail::VisualProjection<true> range(glm::mat4(1));
            range.include(world,box);
            nearCorner=reset ? range.minimum() : glm::min(nearCorner,range.minimum());
            farCorner=reset ? range.maximum() : glm::max(farCorner,range.maximum());
        }

        void extend(const glm::mat4& world) noexcept {
            for (int i=0;i<4;++i) {
                first[i] = glm::min(first[i],world[i]);
                last[i] = glm::max(last[i],world[i]);
            }
        }

        void append(uint32_t offset,uint32_t slot,const glm::mat4& world,const Bounds& box) noexcept {
            slots[offset] = slot;
            cover(world,box,offset==0);
            if (offset==0) {
                first = last = world;
                localMin = box.lower;
                localMax = box.upper;
                return;
            }
            extend(world);
            localMin = glm::min(localMin,box.lower);
            localMax = glm::max(localMax,box.upper);
        }

        // Propagate intervals through the same arithmetic as the narrow
        // projection. Take each row's signs into account before summing.
        // This deliberately loses correlations between instances. It can
        // only force additional exact visits, never contribute an extent.
        bool enclosed(const glm::dmat3& inverse,const glm::dvec3& origin,
                      const glm::dvec3& low,const glm::dvec3& high,uint32_t changed,double slack) const noexcept {
            for (int k=0;k<3;++k) {
                if (!(changed & (1u<<k))) continue;
                const glm::dvec3 row(inverse[0][k],inverse[1][k],inverse[2][k]);
                const auto a0=(nearCorner-origin)*row, b0=(farCorner-origin)*row;
                const auto lo=glm::min(a0,b0), hi=glm::max(a0,b0);
                if (lo.x+lo.y+lo.z-slack>=low[k] && hi.x+hi.y+hi.z+slack<=high[k]) continue;
                const auto range = [&](int column,glm::dvec3 shift) {
                    const auto a = glm::dvec3(first[column])-shift;
                    const auto b = glm::dvec3(last[column])-shift;
                    const auto x = a*row, y = b*row;
                    auto u = glm::min(x,y), v = glm::max(x,y);
                    return glm::dvec2(u.x+u.y+u.z,v.x+v.y+v.z);
                };
                auto limit = range(3,origin);
                for (int i=0;i<3;++i) {
                    const auto axis = range(i,glm::dvec3(0));
                    const auto a = axis*double(localMin[i]), b = axis*double(localMax[i]);
                    limit.x += std::min(std::min(a.x,a.y),std::min(b.x,b.y));
                    limit.y += std::max(std::max(a.x,a.y),std::max(b.x,b.y));
                }
                if (!(limit.x >= low[k] && limit.y <= high[k])) return false;
            }
            return true;
        }
    };
    // Assign origins to a coarse regular grid. Split the largest extent
    // first so flat, tall and linear arrangements also use the cell budget.
    // Assignment is only a locality heuristic. Each block separately
    // encloses the actual transforms and the actual local mesh extents.
    static constexpr uint32_t maxCells = 1024;
    struct Grid {
        glm::dvec3 start{0}, scale{0};
        glm::uvec3 dimensions{1};
        uint32_t cells{1};

        void fit(glm::vec3 first,glm::vec3 last,uint32_t count) noexcept {
            start=first;
            auto size=glm::dvec3(last)-start;
            dimensions=glm::uvec3(1);
            cells=1;
            while (cells<maxCells && cells*width*4 <= count+width*2-1) {
                int k=size.x>=size.y ? 0 : 1;
                if (size.z>size[k]) k=2;
                if (size[k]==0) break;
                size[k]*=.5;
                dimensions[k]*=2;
                cells*=2;
            }
            for (int k=0;k<3;++k) scale[k]=(size[k]>0 ? 1/size[k] : 0);
        }
        uint32_t cell(const glm::vec4& translation) const noexcept {
            const auto v=(glm::dvec3(translation)-start)*scale;
            auto bucket=[&](int k) {
                return uint32_t(std::clamp(v[k],0.0,double(dimensions[k]-1)));
            };
            return bucket(0)+dimensions.x*(bucket(1)+dimensions.y*bucket(2));
        }
    };
    // Retain a full-precision projection from an actual traversal. A changed
    // pivot translates every exact range by the same amount. Rounding can
    // depend on the pivot, especially after cancellation. Reuse an answer
    // only if both ends of a conservative error interval yield the same
    // outward float. Never carry an estimate into another translation.
    struct Projection {
        glm::mat4 frame{1};
        detail::ProjectionRange range;
        double scale{};

        bool translate(const glm::mat4& next,Bounds& box) const {
            if (glm::mat3(next)!=glm::mat3(frame) || next[3]==frame[3]) return false;
            if (const char* problem=BodyComponent::rootIssue({1,0,next})) throw std::invalid_argument(problem);
            const auto inverse=glm::inverse(glm::dmat3(next));
            const auto origin=glm::dvec3(frame[3]), nextOrigin=glm::dvec3(next[3]);
            const auto shift=inverse*(origin-nextOrigin);

            // Rigid validation bounds every inverse coefficient by 2.
            // A projected corner has absolute term sum <= 6*(T+P+3*B*L)
            // for maximum world translation T, pivot P, basis B and
            // local coordinate L. At most 12 rounded operations on any
            // term contribute to each projection. Allow both projections,
            // the delta and endpoint arithmetic, including outward tests.
            const auto pivot=glm::max(glm::abs(origin),glm::abs(nextOrigin));
            const auto margin=1024*std::numeric_limits<double>::epsilon()*
                              (scale+std::max({pivot.x,pivot.y,pivot.z}));
            glm::dvec3 error(0);
            for (int k=0;k<3;++k) for (int j=0;j<3;++j) {
                if (inverse[j][k]!=0 && origin[j]!=nextOrigin[j]) error[k]=margin;
            }
            const auto low=range.lower+shift, high=range.upper+shift;
            Bounds a,b;
            if (!detail::narrow({low-error,high+error},a) ||
                !detail::narrow({low+error,high-error},b) ||
                a.lower!=b.lower || a.upper!=b.upper) return false;
            box=a;
            return true;
        }
    };
    Projection previous;

    // Each partition owns its grid and a contiguous range in blocks.
    // The survey and the initial build can run concurrently over the
    // disjoint ranges. Later queries need only one caller and the index.
    static constexpr uint32_t maxParts=8;
    struct Region {
        TransformGraph::SubtreePart part{};
        Grid grid{};
        uint32_t first{},limit{};
        template<class Visit>
        void walk(const TransformGraph& graph,Entity root,Visit visit) const {
            if (part.size()) graph.visitPart(part,visit);
            else graph.visitSubtree(root,visit);
        }
    };
    struct Layout {
        std::array<Region,maxParts> regions{};
        uint32_t count{1},capacity{};
    };
    struct Partial {
        VisualBounds result;
        detail::ProjectionRange range;
        double scale{};
    };
    using Reduction=std::array<Partial,maxParts>;
    unsigned workerLimit;
    std::unique_ptr<WorkBatch> team;
    Layout layout;

    Layout divide(const TransformGraph& graph,Entity root) {
        Layout plan;
        if (workerLimit<2 || graph.size()<threshold*4) return plan;
        std::array<TransformGraph::SubtreePart,maxParts> parts;
        const auto count=graph.partition(root,parts,threshold);
        if (count==1) return plan;
        if (!team) {
            try { team=std::make_unique<WorkBatch>(workerLimit); }
            catch (const std::bad_alloc&) { return plan; }
        }
        plan.count=count;
        for (size_t i=0;i<count;++i) plan.regions[i].part=parts[i];
        return plan;
    }

    template<class Process>
    VisualBounds reduce(Layout& plan,Projection& result,Process&& process) {
        Reduction outputs{};
        const auto execute=[&](size_t i) { process(plan.regions[i],outputs[i]); };
        if (plan.count>1 && team) team->run(plan.count,[&execute](size_t i){ execute(i); });
        else for (size_t i=0;i<plan.count;++i) execute(i);

        // Fold in partition order. A segment with no meshes contributes
        // to the object count but cannot make the range include zero.
        VisualBounds answer;
        for (const auto& partial : std::span(outputs).first(plan.count)) {
            answer.objects+=partial.result.objects;
            if (!partial.result.meshes) continue;
            if (!answer.meshes) result.range=partial.range;
            else {
                result.range.lower=glm::min(result.range.lower,partial.range.lower);
                result.range.upper=glm::max(result.range.upper,partial.range.upper);
            }
            result.scale=std::max(result.scale,partial.scale);
            answer.meshes+=partial.result.meshes;
        }
        if (!detail::narrow(result.range,answer.box))
            throw std::invalid_argument("Transformed mesh bounds exceed scene precision");
        return answer;
    }

    template<class Lookup>
    VisualBounds survey(const Session& scene,const Key& key,const glm::mat4& frame,Lookup& lookup) {
        const auto& graph=scene.world();
        const auto world=graph.matrices();
        auto plan=divide(graph,key.root);
        Projection reference;
        reference.frame=frame;
        const auto result=reduce(plan,reference,[&](Region& region,Partial& out) {
            glm::vec3 first(std::numeric_limits<float>::max()), last(std::numeric_limits<float>::lowest());
            glm::vec3 basis(0),local(0);
            out.result=detail::readVisuals(scene,key.root,frame,lookup,
                [&](auto& visit,auto&,VisualBounds&) {
                    region.walk(graph,key.root,[&](uint32_t slot) {
                        if (const auto* box=visit(slot)) {
                            const auto pose=detail::visualWorld(world[slot],*scene.document().objects[slot].mesh,lookup);
                            for (int c=0;c<3;++c) basis=glm::max(basis,glm::abs(glm::vec3(pose[c])));
                            local=glm::max(local,glm::max(glm::abs(box->lower),glm::abs(box->upper)));
                            first=glm::min(first,glm::vec3(pose[3]));
                            last=glm::max(last,glm::vec3(pose[3]));
                        }
                    });
                },&out.range);
            if (!out.result.meshes) return;
            const auto peak=[](glm::vec3 v) { return double(std::max({v.x,v.y,v.z})); };
            out.scale=1+peak(glm::max(glm::abs(first),glm::abs(last)))+3*peak(basis)*peak(local);
            region.grid.fit(first,last,out.result.meshes);
            // At most one partially filled block per cell.
            region.limit=(out.result.meshes+width-1)/width+region.grid.cells-1;
        });
        evaluated=result.meshes;
        if (result.meshes>=threshold) {
            for (auto& region : std::span(plan.regions).first(plan.count)) {
                region.first=plan.capacity;
                plan.capacity+=region.limit;
                region.limit=plan.capacity;
            }
            previous=reference;
            layout=plan;
            target=key;
            outline=scene.outlineRevision();
            dirty=0;
            objects=result.objects;
            meshes=result.meshes;
            ready=false;
        }
        return result;
    }
    // Even an empty vector can request iterator bookkeeping from the
    // resource in a checked library build. Create all storage inside
    // prepare(), where a failed allocation can fall back to a scan.
    std::pmr::memory_resource* resource;
    std::optional<std::pmr::vector<Block>> storage;
    std::span<Block> blocks;
    Key target{};
    uint32_t objects{},meshes{},evaluated{};
    uint64_t outline{};
    std::array<uint32_t,16> changedSlots;
    size_t dirty{};

    // Keep the grid partition until the next rebuild. A moved instance
    // stays in its original block. Refit that block from the current poses
    // and retain its local bounds, which only a component change can affect.
    template<class Lookup>
    void refit(const Session& scene,Lookup& lookup) {
        const auto poses=scene.world().matrices();
        const auto& entries=scene.document().objects;
        for (auto& block : blocks) {
            if (!block.count) continue;
            const auto begin=block.slots.begin(), end=begin+block.count;
            bool rebuild=false;
            for (size_t j=0;j<dirty && !rebuild;++j)
                rebuild=std::find(begin,end,changedSlots[j])!=end;
            if (!rebuild) continue;
            for (auto i=begin;i!=end;++i) {
                const auto pose=detail::visualWorld(poses[*i],*entries[*i].mesh,lookup);
                if (i==begin) block.first=block.last=pose;
                else block.extend(pose);
                block.cover(pose,{block.localMin,block.localMax},i==begin);
            }
            const auto peak=[](glm::vec3 v) { return double(std::max({v.x,v.y,v.z})); };
            const auto bound=[&](int i) {
                return peak(glm::max(glm::abs(glm::vec3(block.first[i])),glm::abs(glm::vec3(block.last[i]))));
            };
            const auto basis=std::max({bound(0),bound(1),bound(2)});
            const auto local=peak(glm::max(glm::abs(block.localMin),glm::abs(block.localMax)));
            previous.scale=std::max(previous.scale,1+bound(3)+3*basis*local);
        }
        seeded=false;
    }
    // Blocks defining the previous six extremes are good starting points
    // for a nearby frame. The interval tests remain valid for any rotation.
    std::array<uint32_t,6> seeds{};
    bool ready{}, seeded{};
    glm::dmat3 previousAxes{1};
    glm::dvec3 previousOrigin{0};

    // The six seed blocks contain exact witnesses for the last result.
    // Once those blocks have been evaluated, an unchanged output equation
    // needs no further checks. A horizontal drag may change only X.
    uint32_t changedRows(const glm::dmat3& inverse,const glm::dvec3& origin) const noexcept {
        if (!seeded) return 7;
        uint32_t mask=0;
        for (int row=0;row<3;++row) for (int i=0;i<3;++i) {
            const auto term=inverse[i][row];
            if (previousAxes[i][row]!=term || (term!=0 && previousOrigin[i]!=origin[i]))
                mask|=1u<<row;
        }
        return mask;
    }

    bool prepare() {
        const auto size=layout.capacity;
        try {
            if (!storage || storage->capacity()<size) {
                blocks={};
                storage.emplace(size,std::pmr::polymorphic_allocator<Block>(resource));
            } else storage->resize(size);
            blocks=*storage;
            return true;
        } catch (const std::bad_alloc&) {
            // The optimization is optional. A full query needs no heap.
            return false;
        }
    }

    template<class Lookup>
    VisualBounds build(const Session& scene,const glm::mat4& frame,Lookup& lookup) {
        const auto& graph=scene.world();
        const auto world=graph.matrices();
        Projection reference;
        reference.scale=previous.scale;
        reference.frame=frame;
        const auto measured=reduce(layout,reference,[&](const Region& region,Partial& out) {
            std::array<uint32_t,maxCells> current{};
            uint32_t cursor=region.first;
            out.result=detail::readVisuals(scene,target.root,frame,lookup,
                [&](auto& visit,auto&,VisualBounds&) {
                    region.walk(graph,target.root,[&](uint32_t slot) {
                        if (const auto* box=visit(slot)) {
                            const auto pose=detail::visualWorld(world[slot],*scene.document().objects[slot].mesh,lookup);
                            auto& id=current[region.grid.cell(pose[3])];
                            if (!id || blocks[id-1].count==width) {
                                if (cursor>=region.limit) throw std::logic_error("Changed geometry during bounds query");
                                id=++cursor;
                                blocks[id-1].count=0;
                            }
                            auto& block=blocks[id-1];
                            block.append(block.count++,slot,pose,*box);
                        }
                    });
                },&out.range);
            for (auto i=cursor;i<region.limit;++i) blocks[i].count=0;
        });
        if (measured.objects!=objects || measured.meshes!=meshes)
            throw std::logic_error("Changed branch during bounds query");
        previous=reference;
        uint32_t first=0,last=layout.capacity-1;
        while (!blocks[first].count) ++first;
        while (!blocks[last].count) --last;
        seeds.fill(first);
        seeds[1]=last;
        seeded=false;
        ready=true;
        return measured;
    }

    template<class Lookup>
    VisualBounds query(const Session& scene, const glm::mat4& frame, Lookup& lookup) {
        const auto answer=detail::readVisuals(scene,target.root,frame,lookup,
            [&](auto& visit,auto& projection,VisualBounds& result) {
                auto next=seeds;
                const auto evaluate = [&](uint32_t block) {
                    const auto before=projection.minimum(), after=projection.maximum();
                    const auto count=blocks[block].count;
                    for (uint32_t i=0;i<count;++i) visit(blocks[block].slots[i]);
                    const auto low=projection.minimum(), high=projection.maximum();
                    for (int i=0;i<3;++i) {
                        if (low[i]<before[i]) next[size_t(i)]=block;
                        if (high[i]>after[i]) next[size_t(i+3)]=block;
                    }
                };
                const auto inverse = glm::inverse(glm::dmat3(frame));
                const auto origin = glm::dvec3(frame[3]);
                const auto changed=changedRows(inverse,origin);
                // The same absolute bound as Projection::translate, with
                // extra room for first enclosing the box in world axes.
                const auto slack=4096*std::numeric_limits<double>::epsilon()*
                                 (previous.scale+std::max({std::abs(origin.x),std::abs(origin.y),std::abs(origin.z)}));
                auto sorted=seeds;
                std::sort(sorted.begin(),sorted.end());
                const auto end=std::unique(sorted.begin(),sorted.end());
                for (auto i=sorted.begin();i!=end;++i) evaluate(*i);
                auto seed=sorted.begin();
                for (uint32_t b=0;b<layout.capacity;++b) {
                    if (!blocks[b].count) continue;
                    if (seed!=end && *seed==b) { ++seed; continue; }
                    if (!blocks[b].enclosed(inverse,origin,projection.minimum(),projection.maximum(),changed,slack))
                        evaluate(b);
                }
                previousAxes=inverse;
                previousOrigin=origin;
                seeded=true;
                seeds=next;
                evaluated=result.meshes;
                result.objects=objects;
                result.meshes=meshes;
            },&previous.range);
        previous.frame=frame;
        return answer;
    }
public:
    // Opt into parallel cold reads only for thread-safe, immutable
    // resolvers. Indexed queries and refits stay on the calling thread.
    explicit VisualBoundsIndex(std::pmr::memory_resource* memory=std::pmr::get_default_resource(),
                               unsigned workers=1)
        : workerLimit(std::clamp(workers,1u,maxParts)), resource(memory) {
        if (!resource) throw std::invalid_argument("Null bounds memory resource");
    }
    VisualBoundsIndex(const VisualBoundsIndex&)=delete;
    VisualBoundsIndex& operator=(const VisualBoundsIndex&)=delete;
    void releaseWorkers() noexcept { team.reset(); }
    uint32_t evaluatedMeshes() const noexcept { return evaluated; }
    size_t reservedBytes() const noexcept { return storage ? storage->capacity()*sizeof(Block) : 0; }

    // Optional between measurements. Missing a publication always falls
    // back to a scan. The outline guard excludes reparenting even when
    // the same slots and object IDs remain alive.
    void follow(const Session& scene) noexcept {
        if (!ready || scene.playing()) return;
        const auto& graph=scene.world();
        if (graph.generation()==target.root.generation && scene.componentRevision()==target.components) {
            if (graph.revision()==target.world) {
                outline=scene.outlineRevision();
                return;
            }
            const auto affected=graph.affected();
            if (graph.revision()==target.world+1 && scene.outlineRevision()==outline &&
                affected.size()<=changedSlots.size()-dirty) {
                for (auto slot : affected) changedSlots[dirty++]=slot;
                target.world=graph.revision();
                return;
            }
        }
        target={};
        ready=false;
        dirty=0;
    }

    template<class Lookup>
    VisualBounds measure(const Session& scene, Entity entity, bool descendants,
                         const glm::mat4& frame, uint64_t assets, Lookup&& lookup) {
        const auto& graph=scene.world();
        const Key key{entity,scene.componentRevision(),graph.revision(),assets};
        const bool eligible=descendants && graph.size()>=threshold && !scene.playing();
        if (eligible) follow(scene);
        if (eligible && key==target && meshes>=threshold) {
            if (!graph.contains(entity)) throw std::invalid_argument("Invalid bounds target");
            if (dirty) {
                refit(scene,lookup);
                const auto result=query(scene,frame,lookup);
                dirty=0;
                return result;
            }
            VisualBounds shifted;
            if (previous.translate(frame,shifted.box)) {
                evaluated=0;
                shifted.objects=objects;
                shifted.meshes=meshes;
                return shifted;
            }
            if (ready) return query(scene,frame,lookup);
            if (prepare()) {
                evaluated=meshes;
                return build(scene,frame,lookup);
            }
        }
        // A leaf or a live pose change never needs index storage.
        if (!eligible) {
            const auto result=measureVisuals(scene,entity,descendants,frame,lookup);
            evaluated=result.meshes;
            return result;
        }
        return survey(scene,key,frame,lookup);
    }
};

} // namespace cosmic::scene

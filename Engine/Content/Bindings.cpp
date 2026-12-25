#include "GltfReader.h"

namespace cosmic::content::detail {
namespace {
using Value = yyjson_val;
using Label = std::string_view;

Label name(Value* item) {
    auto* value = yyjson_obj_get(item,"name");
    return value ? scene::json::text(value) : Label{};
}

struct Rows {
    explicit Rows(Value* values) {
        size_t i{}, count{};
        Value* item{};
        yyjson_arr_foreach(values,i,count,item) {
            rows.push_back(item);
            ++counts[name(item)];
        }
        uses.resize(rows.size());
    }

    bool unique(size_t index) const { return counts.at(name(rows[index]))==1; }

    std::vector<Value*> rows;
    std::unordered_map<Label,size_t> counts;
    std::vector<std::vector<Digest>> uses;
};

enum class Kind { Plain, Buffer, View, Accessor, Image, Sampler, Texture,
                  Primitive, Attributes, Sparse, SparseRange, Material, Map,
                  PrimitiveExtensions, ViewExtensions, TextureExtensions, Draco, Meshopt };

// Collapse structural references from the leaves upwards. Reading the
// declarations never opens a sidecar of an unselected mesh. Bound the
// work by hashing each referenced table once, even with shared accessors.
struct Records {
    std::vector<Digest> buffers, views, accessors, images, samplers, textures;

    void record(Hasher& hash, Value* item, Kind kind) const;

    void collect(Value* root, const char* field, Kind kind, std::vector<Digest>& rows) {
        auto* array=yyjson_obj_get(root,field);
        rows.reserve(yyjson_arr_size(array));
        size_t i{}, count{};
        Value* item{};
        yyjson_arr_foreach(array,i,count,item) {
            Hasher hash;
            record(hash,item,kind);
            rows.push_back(hash.finish());
        }
    }

    void geometry(Value* root) {
        collect(root,"buffers",Kind::Buffer,buffers);
        collect(root,"bufferViews",Kind::View,views);
        collect(root,"accessors",Kind::Accessor,accessors);
    }

    void appearance(Value* root) {
        if (!images.empty() || !textures.empty() || !samplers.empty()) return;
        collect(root,"images",Kind::Image,images);
        collect(root,"samplers",Kind::Sampler,samplers);
        collect(root,"textures",Kind::Texture,textures);
    }
};

// Hash a validated glTF record independent of formatting and key order.
// The material reference is paired with the resulting primitive key.
void Records::record(Hasher& hash, Value* item, Kind kind) const {
    size_t i{}, count{};
    Value *key{}, *value{};
    if (yyjson_is_obj(item)) {
        std::vector<std::pair<Label,Value*>> fields;
        yyjson_obj_foreach(item,i,count,key,value) {
            const auto field = scene::json::text(key);
            if (kind==Kind::Primitive && field=="material") continue;
            // Alternative finishes are identified by their source roles
            // below, never by potentially reordered table indices.
            if (kind==Kind::PrimitiveExtensions && field=="KHR_materials_variants") continue;
            fields.emplace_back(field,value);
        }
        std::ranges::sort(fields,{},[](const auto& pair) { return pair.first; });
        hash.scalar('o');
        hash.scalar(uint64_t(fields.size()));
        for (auto [field,child] : fields) {
            hash.field(field);
            const auto reference=[&](const std::vector<Digest>& table) {
                const double index=yyjson_get_num(child);
                require(yyjson_is_num(child) && index>=0 && index<double(table.size()) && std::trunc(index)==index,
                        "Invalid glTF binding reference");
                hash.scalar('r');
                hash.field(table[size_t(index)]);
            };
            if (kind==Kind::Attributes || (kind==Kind::Primitive && field=="indices")) reference(accessors);
            else if ((kind==Kind::View || kind==Kind::Meshopt) && field=="buffer") reference(buffers);
            else if ((kind==Kind::Accessor || kind==Kind::SparseRange || kind==Kind::Image ||
                      kind==Kind::Draco) && field=="bufferView")
                reference(views);
            else if (kind==Kind::Texture && field=="source") reference(images);
            else if (kind==Kind::Texture && field=="sampler") reference(samplers);
            else if (kind==Kind::Map && field=="index") reference(textures);
            else {
                auto next=Kind::Plain;
                if (kind==Kind::Primitive && (field=="attributes" || field=="targets")) next=Kind::Attributes;
                else if (kind==Kind::Primitive && field=="extensions") next=Kind::PrimitiveExtensions;
                else if (kind==Kind::View && field=="extensions") next=Kind::ViewExtensions;
                else if (kind==Kind::Texture && field=="extensions") next=Kind::TextureExtensions;
                else if (kind==Kind::TextureExtensions && textureExtension(field)) next=Kind::Texture;
                else if (kind==Kind::PrimitiveExtensions && field=="KHR_draco_mesh_compression") next=Kind::Draco;
                else if (kind==Kind::ViewExtensions &&
                         (field=="EXT_meshopt_compression" || field=="KHR_meshopt_compression")) next=Kind::Meshopt;
                else if (kind==Kind::Accessor && field=="sparse") next=Kind::Sparse;
                else if (kind==Kind::Sparse && (field=="indices" || field=="values")) next=Kind::SparseRange;
                else if (kind==Kind::Material && field!="extras")
                    next=field.ends_with("Texture") ? Kind::Map : Kind::Material;
                record(hash,child,next);
            }
        }
    } else if (yyjson_is_arr(item)) {
        hash.scalar('a');
        hash.scalar(uint64_t(yyjson_arr_size(item)));
        yyjson_arr_foreach(item,i,count,value) record(hash,value,kind);
    } else if (yyjson_is_str(item)) {
        hash.scalar('s');
        hash.field(scene::json::text(item));
    } else if (yyjson_is_num(item)) {
        hash.scalar('n');
        hash.scalar(yyjson_get_num(item));
    } else hash.scalar(yyjson_is_null(item) ? '0' : yyjson_get_bool(item) ? 't' : 'f');
}

void references(Hasher& hash, std::vector<Digest>& uses) {
    std::ranges::sort(uses,{},&Digest::bytes);
    hash.scalar(uint64_t(uses.size()));
    for (const auto& use : uses) hash.field(use);
}

void nodeReferences(Value* nodes, Rows& meshes,const Records* placements=nullptr) {
    size_t i{}, count{};
    Value* node{};
    yyjson_arr_foreach(nodes,i,count,node) {
        auto* index = yyjson_obj_get(node,"mesh");
        if (!index) continue;
        const auto mesh = size_t(yyjson_get_num(index));
        require(mesh<meshes.rows.size(),"Invalid glTF node mesh reference");
        if (meshes.unique(mesh)) continue;
        Hasher hash;
        hash.field(name(node));
        if (placements) {
            for (const auto* field:{"translation","rotation","scale","matrix","weights"})
                if (auto* value=yyjson_obj_get(node,field)) {
                    hash.field(std::string_view(field));
                    placements->record(hash,value,Kind::Plain);
                }
        }
        meshes.uses[mesh].push_back(hash.finish());
    }
}

struct MaterialUse {
    size_t mesh{}, material{};
    Digest primitive;
    size_t slot{},variant{},stableSlot{};
};

// Distinguish repeated menu labels by their complete assignment sets.
// For example, a "Gold" alternative affecting one button is different
// from another "Gold" affecting both the button and the zipper, even
// when their button materials are identical. Only genuinely identical
// roles need an occurrence number in the source declaration order.
std::vector<uint64_t> variantRanks(Rows& variants,const Rows& materials,
                                   std::span<const MaterialUse> uses,std::span<const Digest> identities,
                                   std::span<const std::string> declared={}) {
    std::vector<uint64_t> ranks(variants.rows.size()+1,1);
    ranks.front()=0; // Default material.
    if (variants.rows.size()==variants.counts.size()) return ranks;
    std::vector<std::vector<Digest>> finishes;
    if (!declared.empty()) finishes.resize(variants.rows.size());
    for (const auto& use:uses) if (use.variant && !variants.unique(use.variant-1)) {
        Hasher hash;
        hash.field(identities[use.mesh]);
        hash.field(use.primitive);
        hash.scalar(uint64_t(use.stableSlot));
        hash.field(name(materials.rows[use.material]));
        const auto assignment=hash.finish();
        variants.uses[use.variant-1].push_back(assignment);
        if (!declared.empty()) {
            Hasher finish;
            finish.field(assignment);
            finish.field(declared[use.material]);
            finishes[use.variant-1].push_back(finish.finish());
        }
    }
    using Signature=std::array<uint8_t,32>;
    using Role=std::pair<std::pair<Signature,Signature>,size_t>;
    std::unordered_map<Label,std::vector<Role>> groups;
    for (size_t i=0;i<variants.rows.size();++i) if (!variants.unique(i)) {
        Hasher hash;
        references(hash,variants.uses[i]);
        Hasher finish;
        if (!declared.empty()) references(finish,finishes[i]);
        groups[name(variants.rows[i])].push_back({{hash.finish().bytes,finish.finish().bytes},i});
    }
    for (auto& entry:groups) {
        auto& group=entry.second;
        std::ranges::sort(group);
        // A repeated label may target the same slots with materials
        // sharing names but having distinct appearances. Only refine
        // those exact assignment ties. Separate refined ranks from
        // historical positional aliases when they imply another order.
        for (size_t begin=0,end;begin<group.size();begin=end) {
            end=begin+1;
            while (end<group.size() && group[end].first.first==group[begin].first.first) ++end;
            const bool refined=group[begin].first.second!=group[end-1].first.second;
            for (size_t i=begin;i<end;++i)
                ranks[group[i].second+1]=(uint64_t(refined)<<63)|uint64_t(i+1);
        }
    }
    return ranks;
}

Digest meshBinding(Rows& meshes,size_t index,const Rows& materials,const Records& records,
                   std::vector<MaterialUse>& uses,const Rows& variants) {
    auto* mesh = meshes.rows[index];
    const bool repeated = !meshes.unique(index);
    Hasher hash;
    hash.field("glTF mesh binding 1");
    hash.field(name(mesh));
    hash.scalar(repeated);
    if (repeated) references(hash,meshes.uses[index]);

    std::vector<Digest> parts;
    size_t i{}, count{};
    Value* part{};
    yyjson_arr_foreach(yyjson_obj_get(mesh,"primitives"),i,count,part) {
        auto* target = yyjson_obj_get(part,"material");
        const auto material = target ? size_t(yyjson_get_num(target)) : materials.rows.size();
        require(!target || material<materials.rows.size(),"Invalid glTF material reference");
        const bool needPart = target && !materials.unique(material);
        auto* extension=yyjson_obj_get(yyjson_obj_get(part,"extensions"),"KHR_materials_variants");
        auto* sets=yyjson_obj_get(extension,"mappings");
        const bool roles=sets && materials.counts.size()!=materials.rows.size();
        if (!repeated && !needPart && !roles) continue;
        Hasher section;
        records.record(section,part,Kind::Primitive);
        const auto key = section.finish();
        if (repeated) parts.push_back(key);
        if (needPart) uses.push_back({index,material,key,i});
        if (!roles) continue;
        size_t row{},length{};
        Value* mapping{};
        yyjson_arr_foreach(sets,row,length,mapping) {
            const auto mapped=size_t(yyjson_get_num(yyjson_obj_get(mapping,"material")));
            require(mapped<materials.rows.size(),"Invalid variant material binding");
            // A uniquely named finish can still identify a repeated
            // variant's role on a different material slot.
            if (materials.unique(mapped) && variants.counts.size()==variants.rows.size()) continue;
            size_t j{},n{};
            Value* choice{};
            yyjson_arr_foreach(yyjson_obj_get(mapping,"variants"),j,n,choice) {
                const auto variant=size_t(yyjson_get_num(choice));
                require(variant<variants.rows.size(),"Invalid named material variant");
                Hasher role;
                role.field("glTF named finish 1");
                role.field(key);
                role.field(name(variants.rows[variant]));
                uses.push_back({index,mapped,role.finish(),i,variant+1});
            }
        }
    }
    if (repeated) references(hash,parts);
    return hash.finish();
}

// A primitive's default alone is ambiguous both when one material is
// used twice and when separate declarations are identical. Distinguish
// roles by their finish assignments first. Use geometry and appearance
// only to resolve remaining ties, leaving ordinary edits independent.
using SlotRanks=std::vector<std::vector<size_t>>;
SlotRanks bindPrimitiveSlots(Value* root,const Rows& meshes,const Rows& variants,const Rows& materials,
                             Records& records,SourceBindings& keys,const std::vector<std::string>& declared) {
    SlotRanks ranks;
    if (!declared.empty()) ranks.resize(meshes.rows.size());
    for (auto* mesh:meshes.rows) {
        auto* parts=yyjson_obj_get(mesh,"primitives");
        auto& table=keys.primitiveSlots.emplace_back();
        table.count=yyjson_arr_size(parts);
        if (table.count<2 || variants.rows.empty()) continue;
        struct Slot { Value* item; Value* mappings; size_t material; };
        std::vector<Slot> slots;
        std::unordered_map<size_t,size_t> counts;
        bool mapped=false;
        size_t i{},count{};
        Value* part{};
        yyjson_arr_foreach(parts,i,count,part) {
            auto* target=yyjson_obj_get(part,"material");
            auto* ext=yyjson_obj_get(yyjson_obj_get(part,"extensions"),"KHR_materials_variants");
            const auto material=target ? size_t(yyjson_get_num(target)) : materials.rows.size();
            ++counts[material];
            mapped|=ext!=nullptr;
            slots.push_back({part,yyjson_obj_get(ext,"mappings"),material});
        }
        const bool shared=counts.size()!=slots.size();
        if (!mapped || (!shared && declared.empty())) continue;
        const auto owner=[&](size_t slot,const auto& ids) -> Label {
            const auto material=slots[slot].material;
            return material<ids.size() ? Label(ids[material]) : Label{};
        };
        const auto assignment=[&](size_t slot,const auto& ids) {
            std::vector<Digest> assignments;
            size_t j{},rows{};
            Value* mapping{};
            yyjson_arr_foreach(slots[slot].mappings,j,rows,mapping) {
                const auto material=size_t(yyjson_get_num(yyjson_obj_get(mapping,"material")));
                size_t k{},length{};
                Value* choice{};
                yyjson_arr_foreach(yyjson_obj_get(mapping,"variants"),k,length,choice) {
                    const auto variant=size_t(yyjson_get_num(choice));
                    require(variant<variants.rows.size() && material<ids.size(),"Invalid primitive variant binding");
                    Hasher hash;
                    hash.field(name(variants.rows[variant]));
                    hash.field(ids[material]);
                    assignments.push_back(hash.finish());
                }
            }
            Hasher role;
            role.field("glTF primitive role 1");
            references(role,assignments);
            return role.finish().hex();
        };
        std::vector<std::string> roles(slots.size());
        for (i=0;i<slots.size();++i) roles[i]=assignment(i,keys.materials);
        const auto refine=[&](auto append) {
            std::map<std::pair<std::string,Label>,size_t> repeated;
            for (size_t j=0;j<slots.size();++j) ++repeated[{roles[j],owner(j,keys.materials)}];
            for (size_t j=0;j<slots.size();++j) {
                if (repeated.at({roles[j],owner(j,keys.materials)})<2) continue;
                Hasher hash;
                hash.field(roles[j]);
                append(hash,j);
                roles[j]=hash.finish().hex();
            }
        };
        refine([&](Hasher& hash,size_t slot) {
            if (records.accessors.empty()) records.geometry(root);
            records.record(hash,slots[slot].item,Kind::Primitive);
        });
        if (!declared.empty()) {
            refine([&](Hasher& hash,size_t slot) {
                hash.field(owner(slot,declared));
                hash.field(assignment(slot,declared));
            });
            std::vector<std::pair<std::pair<Label,Label>,size_t>> order;
            for (i=0;i<slots.size();++i) order.push_back({{roles[i],owner(i,keys.materials)},i});
            std::ranges::sort(order);
            // Equal assignments, defaults, geometry and declarations
            // have no identity beyond their original occurrence order.
            if (order.front().first!=order.back().first) {
                auto& rank=ranks[keys.primitiveSlots.size()-1];
                rank.resize(slots.size());
                for (i=0;i<slots.size();++i) rank[order[i].second]=i;
            }
        }
        if (shared) {
            table.keys.resize(slots.size());
            for (i=0;i<slots.size();++i)
                if (counts.at(slots[i].material)>1) table.keys[i]=std::move(roles[i]);
        }
    }
    return ranks;
}

// Two anonymous mesh records can share all accessor references. Use
// placement evidence only for those ties, so a normal transform edit
// remains independent from the persistent mesh identity. If that still
// leaves a tie, pair each primitive with its declared material.
// When different declarations share geometry, labels, node transforms and
// appearance, the ordered placement in the scene can still identify them.
// Walk each node at most once. Source array indices do not enter the key.
std::vector<std::vector<Digest>> orderedPlacements(Value* root,size_t meshCount) {
    std::vector<std::vector<Digest>> result(meshCount);
    auto* nodes=yyjson_obj_get(root,"nodes");
    const auto count=yyjson_arr_size(nodes);
    std::vector<Value*> table;
    table.reserve(count);
    size_t index{},total{};
    Value* item{};
    yyjson_arr_foreach(nodes,index,total,item) table.push_back(item);
    std::vector<bool> visited(count);
    std::vector<std::pair<size_t,Digest>> queue;
    auto visit=[&](Value* children,const Digest& parent) {
        size_t i{},n{};
        Value* child{};
        yyjson_arr_foreach(children,i,n,child) {
            const double id=yyjson_get_num(child);
            require(yyjson_is_num(child) && id>=0 && id<double(count) && id==std::trunc(id),
                    "Invalid glTF placement reference");
            if (visited[size_t(id)]) continue;
            visited[size_t(id)]=true;
            Hasher edge;
            edge.field(parent);
            edge.scalar(uint64_t(i));
            queue.emplace_back(size_t(id),edge.finish());
        }
    };
    size_t i{},n{};
    Value* scene{};
    yyjson_arr_foreach(yyjson_obj_get(root,"scenes"),i,n,scene) {
        Hasher parent;
        parent.field("glTF scene position 1");
        parent.scalar(uint64_t(i));
        visit(yyjson_obj_get(scene,"nodes"),parent.finish());
    }
    for (size_t cursor=0;cursor<queue.size();++cursor) {
        const auto [slot,path]=queue[cursor];
        auto* node=table[slot];
        // nodeReferences already validated the mesh reference.
        if (auto* mesh=yyjson_obj_get(node,"mesh"))
            result.at(size_t(yyjson_get_num(mesh))).push_back(path);
        visit(yyjson_obj_get(node,"children"),path);
    }
    return result;
}

void distinguishMeshes(Value* root,Rows& meshes,const Rows& materials,Records& records,
                       std::vector<Digest>& identities,MeshAliases& aliases) {
    if (meshes.counts.size()==identities.size()) return;
    std::map<std::array<uint8_t,32>,size_t> counts;
    for (const auto& id:identities) ++counts[id.bytes];
    if (counts.size()==identities.size()) return;
    for (auto& items:meshes.uses) items.clear();
    nodeReferences(yyjson_obj_get(root,"nodes"),meshes,&records);
    for (size_t i=0;i<identities.size();++i) if (counts.at(identities[i].bytes)>1) {
        Hasher hash;
        hash.field(identities[i]);
        references(hash,meshes.uses[i]);
        identities[i]=hash.finish();
    }

    counts.clear();
    for (const auto& id:identities) ++counts[id.bytes];
    if (counts.size()==identities.size()) return;
    records.appearance(root);
    std::vector<Digest> finishes;
    for (size_t i=0;i<materials.rows.size();++i) {
        Hasher hash;
        if (materials.unique(i)) hash.field(name(materials.rows[i]));
        else records.record(hash,materials.rows[i],Kind::Material);
        finishes.push_back(hash.finish());
    }
    std::map<std::array<uint8_t,32>,std::vector<uint32_t>> ties;
    for (size_t i=0;i<identities.size();++i) if (counts.at(identities[i].bytes)>1) {
        std::vector<Digest> parts;
        size_t j{},size{};
        Value* part{};
        yyjson_arr_foreach(yyjson_obj_get(meshes.rows[i],"primitives"),j,size,part) {
            Hasher section;
            records.record(section,part,Kind::Primitive);
            if (auto* target=yyjson_obj_get(part,"material"))
                section.field(finishes.at(size_t(yyjson_get_num(target))));
            auto* choices=yyjson_obj_get(yyjson_obj_get(part,"extensions"),"KHR_materials_variants");
            if (auto* mappings=yyjson_obj_get(choices,"mappings")) {
                auto* table=yyjson_obj_get(yyjson_obj_get(root,"extensions"),"KHR_materials_variants");
                auto* variants=yyjson_obj_get(table,"variants");
                std::vector<Digest> alternatives;
                size_t k{},rows{};
                Value* mapping{};
                yyjson_arr_foreach(mappings,k,rows,mapping) {
                    const auto mapped=size_t(yyjson_get_num(yyjson_obj_get(mapping,"material")));
                    size_t l{},n{};
                    Value* choice{};
                    yyjson_arr_foreach(yyjson_obj_get(mapping,"variants"),l,n,choice) {
                        Hasher alternate;
                        alternate.field(name(yyjson_arr_get(variants,size_t(yyjson_get_num(choice)))));
                        alternate.field(finishes.at(mapped));
                        alternatives.push_back(alternate.finish());
                    }
                }
                references(section,alternatives);
            }
            parts.push_back(section.finish());
        }
        Hasher hash;
        hash.field(identities[i]);
        references(hash,parts);
        identities[i]=hash.finish();
        ties[identities[i].bytes].push_back(uint32_t(i));
    }

    // Sharing is safe only when the complete declarations are equal,
    // including primitive order, actual table references, weights and
    // extensions. A structural binding tie by itself does not prove that.
    // The group count prevents a split from retargeting the surviving row.
    std::vector<std::vector<Digest>> placements;
    for (auto& entry:ties) {
        auto& group=entry.second;
        if (group.size()<2) continue;
        const auto first=group.front();
        if (!std::ranges::all_of(group,[&](auto i) {
            return i==first || yyjson_equals(meshes.rows[first],meshes.rows[i]);
        })) {
            if (placements.empty()) placements=orderedPlacements(root,meshes.rows.size());
            uint64_t unplaced{};
            for (auto i:group) {
                Hasher hash;
                hash.field("glTF distinct mesh position 1");
                hash.field(identities[i]);
                references(hash,placements[i]);
                if (placements[i].empty()) {
                    records.record(hash,meshes.rows[i],Kind::Plain);
                    hash.scalar(unplaced++);
                }
                identities[i]=hash.finish();
            }
            continue;
        }
        Hasher hash;
        hash.field("glTF exact mesh group 1");
        hash.field(identities[first]);
        hash.scalar(uint64_t(group.size()));
        const auto id=hash.finish();
        for (auto i:group) identities[i]=id;
        aliases.emplace(id.hex(),std::move(group));
    }
}
// Keep declaration edits from moving other finishes between slots. Match
// unchanged declarations before inferring an edit. A complete structural
// group with a single unmatched identity has only one possible assignment.
// The original digest influences selectors alone, never the material data.
void reconcileDeclarations(const std::vector<std::string>& groups,std::vector<std::string>& declared,
                           BindingHistory previous) {
    std::map<Label,std::vector<Label>> known;
    for (const auto& item:previous.materials)
        if (!item.bindingGroup.empty()) known[item.bindingGroup].push_back(item.bindingDeclaration);
    const auto offset=groups.size()*6*64;
    if (previous.encoded.size()>offset) {
        const auto rows=previous.encoded.subspan(offset);
        require(rows.size()%128==0 && rows.size()/128<=maxMaterials,"Invalid material identity history");
        for (size_t i=0;i<rows.size();i+=128) {
            const Label group(rows.data()+i,64),declaration(rows.data()+i+64,64);
            const auto hex=[](char c){ return (c>='0' && c<='9') || (c>='a' && c<='f'); };
            require(std::ranges::all_of(group,hex) && std::ranges::all_of(declaration,hex),
                    "Invalid material identity digest");
            known[group].push_back(declaration);
        }
    }
    if (known.empty()) return;
    std::map<Label,std::vector<size_t>> observed;
    for (size_t i=0;i<groups.size();++i)
        if (known.contains(groups[i])) observed[groups[i]].push_back(i);
    for (const auto& [group,indices]:observed) {
        const auto& wanted=known.at(group);
        if (indices.size()!=wanted.size()) continue;
        std::map<Label,size_t> counts;
        for (auto key:wanted) ++counts[key];
        std::vector<size_t> changed;
        for (auto i:indices) {
            auto match=counts.find(declared[i]);
            if (match==counts.end()) changed.push_back(i);
            else if (!--match->second) counts.erase(match);
        }
        if (counts.size()==1)
            for (auto i:changed) declared[i]=counts.begin()->first;
    }
}
} // namespace

// Assign graph identities without opening unselected files. For unique
// names (including a sole anonymous item) no usage constraint is needed.
// Otherwise follow referring nodes and primitive definitions across table
// reorderings. Actual vertex bytes and texture bytes stay editable.
SourceBindings sourceBindings(yyjson_val* root,BindingHistory previous) {
    Rows meshes(yyjson_obj_get(root,"meshes")), materials(yyjson_obj_get(root,"materials"));
    nodeReferences(yyjson_obj_get(root,"nodes"),meshes);
    Records records;
    if (meshes.rows.size()!=meshes.counts.size() || materials.rows.size()!=materials.counts.size())
        records.geometry(root);
    SourceBindings keys;
    std::vector<MaterialUse> uses;
    auto* extension=yyjson_obj_get(yyjson_obj_get(root,"extensions"),"KHR_materials_variants");
    Rows variants(yyjson_obj_get(extension,"variants"));
    std::vector<Digest> identities;
    for (size_t i=0; i<meshes.rows.size(); ++i)
        identities.push_back(meshBinding(meshes,i,materials,records,uses,variants));
    distinguishMeshes(root,meshes,materials,records,identities,keys.aliases);
    for (const auto& id:identities) keys.meshes.push_back(id.hex());
    for (const auto& binding:uses) {
        if (materials.unique(binding.material)) continue;
        Hasher hash;
        hash.field(identities[binding.mesh]);
        hash.field(binding.primitive);
        materials.uses[binding.material].push_back(hash.finish());
    }

    std::unordered_map<std::string,size_t> occurrences;
    for (size_t i=0; i<materials.rows.size(); ++i) {
        Hasher hash;
        hash.field("glTF material binding 1");
        hash.field(name(materials.rows[i]));
        hash.scalar(!materials.unique(i));
        if (!materials.unique(i)) references(hash,materials.uses[i]);
        auto& key = keys.materials.emplace_back(hash.finish().hex());
        ++occurrences[key];
    }
    std::vector<std::string> declared;
    if (occurrences.size()!=keys.materials.size()) {
        records.appearance(root);
        declared=keys.materials;
        for (size_t i=0;i<declared.size();++i) if (occurrences.at(declared[i])>1) {
            Hasher hash;
            hash.field(declared[i]);
            records.record(hash,materials.rows[i],Kind::Material);
            declared[i]=hash.finish().hex();
        }
        if (!variants.rows.empty()) reconcileDeclarations(keys.materials,declared,previous);
    }
    const auto slotRanks=bindPrimitiveSlots(root,meshes,variants,materials,records,keys,declared);
    if (declared.empty()) return keys;
    // Keep an alias for selectors that recorded the original table ordinal.
    for (auto& use:uses) use.stableSlot=use.slot;
    const auto namedRanks=variantRanks(variants,materials,uses,identities);
    for (auto& group:variants.uses) group.clear();
    // Defaults and alternative materials both move with their primitive.
    // Keep canonical positions distinct from ordinary source ordinals.
    for (auto& use:uses) {
        const auto& order=slotRanks[use.mesh];
        if (!order.empty()) use.stableSlot=uint64_t(maxSections)+order[use.slot];
    }
    const auto ranks=variantRanks(variants,materials,uses,identities,declared);
    std::vector<std::vector<Digest>> slots(materials.rows.size()),prior(materials.rows.size());
    std::vector<std::vector<Digest>> labels(materials.rows.size());
    std::vector<bool> named(materials.rows.size()),contextual(materials.rows.size());
    keys.materialSlots.resize(materials.rows.size());
    keys.priorMaterialSlots.resize(materials.rows.size());
    keys.namedMaterialSlots.resize(materials.rows.size());
    if (!variants.rows.empty()) {
        keys.materialGroups.resize(materials.rows.size());
        keys.materialDeclarations.resize(materials.rows.size());
    }
    for (const auto& use:uses) {
        if (occurrences.at(keys.materials[use.material])==1) continue;
        Hasher hash;
        hash.field(identities[use.mesh]);
        hash.field(use.primitive);
        if (ranks.size()>1) {
            auto old=hash;
            old.scalar(uint64_t(use.slot));
            auto label=old;
            old.scalar(uint64_t(use.variant));
            prior[use.material].push_back(old.finish());
            label.scalar(namedRanks.at(use.variant));
            labels[use.material].push_back(label.finish());
        }
        hash.scalar(uint64_t(use.stableSlot));
        if (use.variant) named[use.material]=true;
        if (use.stableSlot!=use.slot) contextual[use.material]=true;
        hash.scalar(ranks.at(use.variant));
        slots[use.material].push_back(hash.finish());
    }
    // Preserve existing selectors for roles distinguished by declaration.
    // If even the declarations agree, identify the two independently
    // editable finishes by their primitive and variant assignments. Retain
    // those identifiers for a later edit that makes the declarations differ.
    std::unordered_map<std::string,size_t> declarations;
    for (size_t i=0; i<materials.rows.size(); ++i) {
        auto& key = keys.materials[i];
        if (occurrences.at(key)==1) continue;
        if (!slots[i].empty()) {
            const auto identify=[&](std::string_view kind,std::vector<Digest>& assignments) {
                Hasher role;
                role.field(kind);
                role.field(key);
                references(role,assignments);
                return role.finish().hex();
            };
            constexpr auto original="glTF distinct material slot 1";
            const auto kind=named[i] ? "glTF named material slot 2" : original;
            keys.materialSlots[i]=identify(kind,slots[i]);
            if (named[i] || contextual[i]) {
                keys.priorMaterialSlots[i]=identify(original,prior[i]);
                keys.namedMaterialSlots[i]=identify(kind,labels[i]);
                keys.materialGroups[i]=key;
                keys.materialDeclarations[i]=declared[i];
            }
        }
        key=std::move(declared[i]);
        ++declarations[key];
    }
    for (size_t i=0;i<keys.materials.size();++i) if (!keys.materialSlots[i].empty()) {
        auto& key=keys.materials[i];
        if (declarations.at(key)>1) key=keys.materialSlots[i];
    }
    return keys;
}
} // namespace cosmic::content::detail

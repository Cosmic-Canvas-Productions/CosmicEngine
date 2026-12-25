// Compare the cooked model against a second source evaluation. This path
// never reads the intermediate glTF weights or converted geometry streams.
#include <Animation/WeightCurves.hpp>
#include <Content/Character.hpp>
#include <Scene/Json.h>
#include <Scene/Session.hpp>
#include <ufbx.h>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <numeric>

namespace {
namespace ca=cosmic::animation;
namespace cc=cosmic::content;
namespace json=cosmic::scene::json;
namespace fs=std::filesystem;
using json::require;
using Scene=std::unique_ptr<ufbx_scene,decltype(&ufbx_free_scene)>;
using Document=std::unique_ptr<yyjson_doc,decltype(&yyjson_doc_free)>;

Scene input(const fs::path& path,bool posed=false) {
    ufbx_load_opts options{};
    options.target_unit_meters=1;
    options.target_axes=ufbx_axes_right_handed_y_up;
    options.geometry_transform_handling=UFBX_GEOMETRY_TRANSFORM_HANDLING_PRESERVE;
    options.inherit_mode_handling=UFBX_INHERIT_MODE_HANDLING_PRESERVE;
    options.space_conversion=UFBX_SPACE_CONVERSION_ADJUST_TRANSFORMS;
    options.generate_missing_normals=true;
    options.normalize_normals=true;
    options.evaluate_skinning=posed;
    options.retain_dom=true;
    const auto data=json::readFile(path,32u<<20);
    Scene result(ufbx_load_memory(data.data(),data.size(),&options,nullptr),ufbx_free_scene);
    require(bool(result),"Cannot open reference FBX");
    return result;
}

glm::dvec3 vector(ufbx_vec3 v) { return {v.x,v.y,v.z}; }

// Get the node from the original scene and sample it by ID. The
// connection list of an evaluated FBX can point back into the original.
const ufbx_node* relativeTo(const ufbx_skin_cluster& cluster) {
    for (const auto& c:cluster.element.connections_dst)
        if (const auto* n=ufbx_as_node(c.src);n && n!=cluster.bone_node) return n;
    for (const auto& c:cluster.element.connections_src)
        if (const auto* n=ufbx_as_node(c.dst);n && c.src_prop.length) return n;
    if (const auto* a=ufbx_dom_find(cluster.element.dom_node,"AssociateModel");a && a->values.count) {
        const auto raw=a->values.data[0].value_blob;
        std::string_view name(static_cast<const char*>(raw.data),raw.size);
        if (const auto end=name.find('\0');end!=name.npos) name=name.substr(0,end);
        else if (name.starts_with("Model::")) name.remove_prefix(7);
        return ufbx_find_node_len(cluster.element.scene,name.data(),name.size());
    }
    return nullptr;
}

// A world matrix formed by multiplying a rotated child with a flattened
// parent can have a roundoff determinant near 1e-17 even though the
// authored zero scale leaves no inverse. Check the original FBX scale
// hierarchy before applying the source's singular inverse convention.
bool collapsedWorld(const ufbx_node& node,bool geometry=false) {
    const auto flat=[](ufbx_vec3 v){return !v.x || !v.y || !v.z;};
    if (geometry && flat(node.geometry_transform.scale)) return true;
    bool includeScale=true;
    for (auto* at=&node;at;at=at->parent) {
        if (includeScale && flat(at->inherit_scale)) return true;
        includeScale=at->inherit_mode==UFBX_INHERIT_MODE_NORMAL;
    }
    return false;
}

// Reconstruct the six ViewScene factors in file order. Calibrate file
// coordinates against the known global link bind rather than relying on
// the conversion path used to build the cooked relative matrices.
ufbx_matrix relativeDeformation(const ufbx_skin_cluster& original,const ufbx_node& associate,
                                const ufbx_scene& evaluated) {
    const auto* dom=original.element.dom_node;
    const auto matrix=[&](const ufbx_dom_node* field) {
        const auto values=ufbx_dom_as_real_list(field);
        require(values.count==16,"Missing source bind transform");
        ufbx_matrix m{};
        const auto& meta=original.element.scene->metadata;
        for (int c=0;c<4;++c) for (int r=0;r<3;++r) {
            double x=values.data[c*4+r];
            if (c==3) x*=meta.geometry_scale;
            const auto mirror=int(meta.mirror_axis)-1;
            m.cols[c].v[r]=(mirror==r)!=(mirror==c) ? -x : x;
        }
        return m;
    };
    const auto mul=[](ufbx_matrix a,ufbx_matrix b) { return ufbx_matrix_mul(&a,&b); };
    const auto inv=[](ufbx_matrix a) { return ufbx_matrix_invert(&a); };
    auto* field=ufbx_dom_find(dom,"TransformAssociateModel");
    if (!field) if (const auto* obj=ufbx_dom_find(dom,"AssociateModel"))
        field=ufbx_dom_find(obj,"Transform");
    ufbx_matrix atBind{};
    if (field) {
        const auto adjust=mul(original.bind_to_world,inv(matrix(ufbx_dom_find(dom,"TransformLink"))));
        atBind=mul(adjust,matrix(field));
    } else {
        const auto* pose=associate.bind_pose ? ufbx_get_bone_pose(associate.bind_pose,&associate) : nullptr;
        require(pose,"Missing source associate bind pose");
        atBind=pose->bone_to_world;
    }
    const auto* bone=original.bone_node;
    const auto reference=mul(original.bind_to_world,original.geometry_to_bone);
    auto result=inv(reference);
    result=mul(result,mul(atBind,associate.geometry_to_node));
    const auto& current=*evaluated.nodes.data[associate.typed_id];
    result=mul(result,collapsedWorld(current) ? ufbx_matrix{} : inv(current.node_to_world));
    result=mul(result,evaluated.nodes.data[bone->typed_id]->node_to_world);
    result=mul(result,inv(mul(original.bind_to_world,bone->geometry_to_node)));
    return mul(result,reference);
}

// ufbx evaluates only the first skin modifier. For combined rigs, use
// Autodesk's ViewScene algorithm in mesh-local space. Visit the raw
// control-point indices of each cluster, independent of the importer's
// per-point weight lists, palette remapping and glTF normalization.
void multipleSkins(const ufbx_scene& source,const ufbx_node& node,std::vector<ufbx_vec3>& points) {
    const auto& groups=node.mesh->skin_deformers;
    const auto& first=*groups.data[0];
    const auto* dom=first.clusters.data[0]->element.dom_node;
    const auto* link=ufbx_dom_find(dom,"Mode");
    const auto value=link ? link->values.data[0].value_str : ufbx_string{};
    const std::string_view mode(value.data ? value.data : "",value.length);
    const bool total=mode=="Total1" || mode=="TotalOne",additive=mode=="Additive";
    const auto inverse=collapsedWorld(node,true) ? ufbx_matrix{} : ufbx_matrix_invert(&node.geometry_to_world);
    const auto xyz=[](glm::dvec3 p){ return ufbx_vec3{p.x,p.y,p.z}; };
    struct State {
        glm::dvec3 linear{};
        glm::dquat rotation{0,0,0,0},offset{0,0,0,0};
        double sum{};
    };
    std::vector<State> samples(points.size());
    if (additive) for (size_t i=0;i<points.size();++i) samples[i].linear=vector(points[i]);
    for (const auto* group:groups) for (size_t j=0;j<group->clusters.count;++j) {
        const auto* c=group->clusters.data[j];
        const auto* original=source.skin_clusters.data[c->typed_id];
        const auto* associate=additive ? relativeTo(*original) : nullptr;
        const auto local=associate ? relativeDeformation(*original,*associate,*node.element.scene) :
                                    ufbx_matrix_mul(&inverse,&c->geometry_to_world);
        const auto parts=ufbx_matrix_to_transform(&local);
        const auto& r=parts.rotation;
        const glm::dquat q{r.w,r.x,r.y,r.z};
        const auto d=glm::dquat(0.,vector(parts.translation)*.5)*q;
        for (size_t k=0;k<c->num_weights;++k) {
            const auto i=c->vertices.data[k];
            const auto w=c->weights.data[k];
            if (i>=points.size() || !w) continue;
            auto& s=samples[i];
            if (additive) {
                s.linear+=w*(vector(ufbx_transform_position(&local,xyz(s.linear)))-s.linear);
                s.sum=1;
            } else {
                s.linear+=w*vector(ufbx_transform_position(&local,points[i]));
                s.sum+=w;
            }
            if (!j || additive) {
                // The additive branch replaces its previous dual pair.
                // Divide both components by their common magnitude
                // before normalization so a tiny scalar stays testable.
                const auto scale=additive ? std::copysign(1.,w) : w;
                s.rotation=q*scale;
                s.offset=d*scale;
            } else {
                const double amount=glm::dot(s.rotation,q)<0 ? -w : w;
                s.rotation+=q*amount;
                s.offset+=d*amount;
            }
        }
    }
    for (size_t i=0;i<points.size();++i) {
        const auto src=vector(points[i]);
        const auto& s=samples[i];
        auto out=src;
        if (s.sum) {
            out=total ? s.linear+src*(1.-s.sum) : s.linear/s.sum;
            const auto method=first.skinning_method;
            const auto w=method==UFBX_SKINNING_METHOD_DUAL_QUATERNION ? 1. :
                         method==UFBX_SKINNING_METHOD_BLENDED_DQ_LINEAR ? first.vertices.data[i].dq_weight : 0.;
            if (w) {
                const auto q=glm::normalize(s.rotation);
                const auto t=(s.offset*glm::conjugate(q))*(2./glm::length(s.rotation));
                auto dq=q*src+glm::dvec3(t.x,t.y,t.z);
                dq=total ? dq+src*(1.-s.sum) : dq/s.sum;
                out=out*(1.-w)+dq*w;
            }
        }
        points[i]=ufbx_transform_position(&node.geometry_to_world,xyz(out));
    }
}

struct Stats {
    size_t comparisons{};
    double peak{};
    void compare(double a,double b,const char* what,double seconds) {
        ++comparisons;
        const double difference=std::abs(a-b);
        peak=std::max(peak,difference);
        if (!(difference<=0.000002)) {
            std::cerr.precision(17);
            std::cerr<<what<<" at "<<seconds<<", expected "<<b<<", received "<<a
                     <<", error "<<difference<<'\n';
            throw std::runtime_error("Mismatched FBX evaluation");
        }
    }
    void compare(glm::dvec3 a,glm::dvec3 b,const char* what,double seconds) {
        for (int i=0;i<3;++i) compare(a[i],b[i],what,seconds);
    }
};

// The Blender fixture writes independently evaluated vertices after all
// modifiers, in glTF axes. Neither ufbx nor the converter prepares this data.
struct Blender {
    Document frames{nullptr,yyjson_doc_free};
    void read(const fs::path& path) {
        const auto text=json::readFile(path,32u<<20);
        frames.reset(yyjson_read(text.data(),text.size(),0));
        require(frames && yyjson_arr_size(yyjson_doc_get_root(frames.get())),"Missing Blender samples");
    }
    yyjson_val* frame(double seconds) const {
        if (!frames) return nullptr;
        auto* all=yyjson_doc_get_root(frames.get());
        const auto index=size_t(std::round(seconds*24));
        auto* row=yyjson_arr_get(all,index);
        if (!row || std::abs(yyjson_get_num(yyjson_obj_get(row,"time"))-seconds)>1.e-10) return nullptr;
        return row;
    }
    static glm::dvec3 position(yyjson_val* row,uint32_t point) {
        auto* xyz=yyjson_arr_get(yyjson_obj_get(row,"positions"),point);
        require(yyjson_arr_size(xyz)==3,"Missing Blender vertex");
        return {json::scalar(yyjson_arr_get(xyz,0)),json::scalar(yyjson_arr_get(xyz,1)),
                json::scalar(yyjson_arr_get(xyz,2))};
    }
};

struct Study {
    const ufbx_scene& source;
    const Blender& blender;
    cc::LibraryPtr library;
    cc::CharacterPtr actor;
    glm::dmat4 placement{1};
    Stats weights,vertices,normals,transforms,dcc,skinInputs;
    bool separateSkin{};
    double peakSource{},peakRange{};
    size_t samples{},unlitComponents{};
    double peakLinePosition{},peakLineMatrix{},peakLineDot{};

    Study(const ufbx_scene& scene,const Blender& samplesFromBlender,const fs::path& model)
        : source(scene),blender(samplesFromBlender) {
        if (fs::exists(model/"Game.library.json")) {
            library=cc::Loader(1).open(model/"Game.library.json");
            actor=cc::Character::fromLibrary(library);
            if (!actor) {
                // Check the actual authored scene, including static parents.
                // Reapplying the FBX reference transform on both sides would
                // hide a converter that discarded or approximated a scale.
                cosmic::scene::Session game(cosmic::scene::Document::load(model/"Game.scene.json"));
                size_t count{};
                for (const auto& object:game.document().objects) if (object.mesh) {
                    require(object.mesh->asset==library->meshes().front().id,"Wrong static mesh binding");
                    placement=glm::dmat4(game.world().world(game.world().find(object.transform.id)));
                    ++count;
                }
                require(count==1,"Lost or repeated static FBX placement");
            }
        } else {
            actor=cc::Character::openPacked(model);
            library=actor->library();
        }
        require(bool(actor)==(source.anim_stacks.count || source.skin_deformers.count),
                "Unexpected actor selection");
        if (actor) require(actor->rig().clips().size()==source.anim_stacks.count,"Lost FBX actions");
    }

    // The FBX Line attribute is separate from ufbx_mesh. Evaluate its
    // controls through the source transform at every pose and compare the
    // rendered endpoint order, including breaks and isolated points.
    void compareLine(const ufbx_node& node,const cc::Mesh& mesh,const cc::CharacterPart* part,
                     const ca::Pose* pose,double time) {
        const auto* line=ufbx_as_line_curve(node.attrib);
        require(line,"Missing reference line");
        std::vector<uint32_t> points,ends;
        const auto count=line->point_indices.count;
        if (!count) {
            points.resize(line->control_points.count);
            std::iota(points.begin(),points.end(),0u);
        } else {
            size_t first{};
            for (const auto& segment:line->segments) {
                const auto last=std::min(count-1,size_t(segment.index_begin)+segment.num_indices);
                require(first<=last,"Invalid line break");
                if (first==last) points.push_back(line->point_indices.data[first]);
                for (auto j=first;j<last;++j) {
                    ends.push_back(line->point_indices.data[j]);
                    ends.push_back(line->point_indices.data[j+1]);
                }
                first=last+1;
            }
            require(first==count,"Missing line endpoints");
        }
        const auto& data=*mesh.data;
        size_t cursor{};
        for (size_t slot=0;slot<data.sections.size();++slot) {
            const auto mode=data.topology(slot);
            require(cosmic::unlitElements(mode),"Changed source line shading");
            auto& indices=cosmic::elementWidth(mode)==1 ? points : ends;
            const auto& range=data.sections[slot];
            require(range.firstIndex==cursor && range.indexCount==indices.size(),"Changed line segments");
            for (const auto control:indices) {
                require(control<line->control_points.count,"Invalid source control");
                const auto expected=ufbx_transform_position(&node.geometry_to_world,line->control_points.data[control]);
                const auto row=data.indices.at(cursor++);
                const auto p=data.vertices.at(row).position;
                const auto actual=part ? glm::dvec3(actor->skinPosition(part->firstVertex+row,pose->palette(),p,pose->jointBases(),pose->jointOrigins()))
                                       : glm::dvec3(placement*glm::dvec4(p,1));
                const auto reference=vector(expected);
                if (part) {
                    // Rigid line motion has no vertex deformation. Require
                    // the source control and the independently recomputed
                    // float32 world position exactly. Pose matrices are
                    // checked against ufbx separately at each sample.
                    const auto sourcePoint=glm::dvec4(vector(line->control_points.data[control]),1);
                    const auto input=glm::vec3(sourcePoint);
                    require(input==p,"Changed FBX line control");
                    const auto& model=pose->models()[part->rigNode];
                    const auto rounded=glm::dvec3(model*glm::vec4(input,1));
                    const auto promoted=glm::dvec3(glm::dmat4(model)*glm::dvec4(input,1));
                    require(rounded==actual,"Line endpoint differs from the evaluated pose");
                    vertices.compare(actual,rounded,"Rendered endpoint",time);
                    for (int c=0;c<3;++c) {
                        const auto error=std::abs(reference[c]-actual[c]);
                        peakLinePosition=std::max(peakLinePosition,error);
                        peakLineMatrix=std::max(peakLineMatrix,std::abs(reference[c]-promoted[c]));
                        peakLineDot=std::max(peakLineDot,std::abs(promoted[c]-rounded[c]));
                        // Propagate the independently checked matrix and
                        // control errors. An affine dot product rounds each
                        // product and up to three sums. Bound that error by
                        // gamma(4) times the absolute products, even when
                        // the terms cancel in the final world coordinate.
                        double perturbation{},magnitude{};
                        for (int j=0;j<4;++j) {
                            const double exact=vector(node.geometry_to_world.cols[j])[c];
                            const double stored=model[j][c];
                            const double value=j==3 ? 1. : double(input[j]);
                            require(std::abs(exact-stored)<=0.000002,"Inconsistent line transform");
                            perturbation+=std::abs(exact-stored)*std::abs(value)+
                                          std::abs(exact)*std::abs(sourcePoint[j]-value);
                            magnitude+=std::abs(stored*value);
                        }
                        constexpr double u=std::numeric_limits<float>::epsilon()/2.;
                        constexpr double gamma4=4.*u/(1.-4.*u);
                        const auto bound=perturbation+gamma4*magnitude;
                        require(std::isfinite(bound) && error<=std::max(0.000002,bound),
                                "Excessive error in animated FBX line position");
                    }
                } else vertices.compare(actual,reference,"Rendered endpoint",time);
                unlitComponents+=3;
            }
            indices.clear();
        }
        require(cursor==data.indices.size() && points.empty() && ends.empty(),"Missing source strokes");
    }

    void compare(const ufbx_node& node,const cc::Mesh& mesh,const cc::CharacterPart* part,
                 const ca::Pose* pose,double time) {
        if (!node.mesh) return compareLine(node,mesh,part,pose,time);
        const auto& original=*node.mesh;
        const auto* rest=source.nodes.data[node.typed_id]->mesh;
        bool authoredNormals=!rest->generated_normals,hasTargets=false;
        for (auto* blend:original.blend_deformers) for (auto* channel:blend->channels) {
            if (channel->keyframes.count) hasTargets=true;
            for (const auto& k:channel->keyframes)
                if (k.shape->normal_offsets.count) authoredNormals=true;
        }
        bool multiple=original.skin_deformers.count>1;
        if (original.skin_deformers.count==1) {
            for (const auto* c:original.skin_deformers.data[0]->clusters) {
                const auto* mode=ufbx_dom_find(c->element.dom_node,"Mode");
                if (!mode || !mode->values.count) continue;
                const auto text=mode->values.data[0].value_str;
                multiple=std::string_view(text.data,text.length)!="Normalize";
                break;
            }
        }
        const bool smooth=original.num_triangles && !authoredNormals && !original.skinned_is_local;
        std::vector<ufbx_vec3> beforeSkin,positions;
        if (smooth || multiple) {
            positions.assign(rest->vertices.begin(),rest->vertices.end());
            for (auto* blend:original.blend_deformers)
                ufbx_add_blend_vertex_offsets(blend,positions.data(),positions.size(),1);
        }
        if (smooth) {
            // ufbx exposes the final skinned normals in world space.
            // Reconstruct the normals before skinning independently from
            // original control points, source weights and polygon groups.
            auto stream=rest->vertex_position;
            stream.values.data=positions.data();
            stream.values.count=positions.size();
            const auto& groups=rest->vertex_normal.indices;
            beforeSkin.resize(rest->vertex_normal.values.count);
            ufbx_compute_normals(rest,&stream,groups.data,groups.count,beforeSkin.data(),beforeSkin.size());
        }
        // A series of additive inverse scales can produce a 200 km
        // excursion. At that distance even the nearest binary32 value
        // differs by millimetres. In the high-range test, verify the
        // morph input first, independently skin that input, then demand
        // the nearest representable rendered point at those distances.
        struct Sample { uint32_t point; glm::dvec3 value; };
        std::vector<Sample> samplesAtPoint;
        std::vector<ufbx_vec3> inputs,sourceInputs;
        if (separateSkin) {
            require(multiple && part && pose && !pose->jointOrigins().empty(),"Expected an ordered skin");
            sourceInputs=positions;
            inputs=positions;
        }
        if (multiple) multipleSkins(source,node,positions);
        auto posed=*mesh.data;
        auto* frame=time<0 ? nullptr : blender.frame(time);
        const bool compareBlender=frame && std::string_view(node.name.data,node.name.length)=="Shaped panel";
        // A skin without clips stores its static morph result in the
        // vertex stream. Check those positions and normals below without
        // requiring a runtime weight channel that the file never had.
        if (part && hasTargets && (source.anim_stacks.count || actor->hasMorphs(mesh.id))) {
            require(actor->hasMorphs(mesh.id),"Lost animated targets");
            actor->morph(mesh,pose->weights(),{posed.vertices,posed.tangents,posed.colors,posed.additionalUV});
            const auto begin=actor->rig().morphs().offsets.at(part->rigNode);
            const auto count=actor->rig().restWeights(part->rigNode).size();
            const auto current=pose->weights().subspan(begin,count);
            size_t index=0;
            for (auto* blend:original.blend_deformers) for (auto* channel:blend->channels)
                for (const auto& k:channel->keyframes) {
                    require(index<count,"Omitted progressive shape");
                    weights.compare(current[index],k.effective_weight,"Weight",time);
                    if (compareBlender) {
                        auto* key=yyjson_obj_get(yyjson_obj_get(frame,"weights"),channel->name.data);
                        dcc.compare(current[index],json::scalar(key),"Blender weight",time);
                    }
                    ++index;
                }
            require(index==count,"Additional progressive shape");
        }

        const bool cloud=!original.num_indices;
        // A cloud has no corner array for ufbx to expand the normal
        // indices through. Consult the authored FBX table independently.
        const auto* layer=cloud && rest->element.dom_node ?
            ufbx_dom_find(rest->element.dom_node,"LayerElementNormal") : nullptr;
        const auto* lookup=layer ? ufbx_dom_find(layer,"NormalsIndex") : nullptr;
        const auto* mapping=layer ? ufbx_dom_find(layer,"MappingInformationType") : nullptr;
        const auto rows=lookup ? ufbx_dom_as_int32_list(lookup) : ufbx_int32_list{};
        const auto kind=mapping && mapping->values.count ? mapping->values.data[0].value_str : ufbx_string{};
        const bool shared=kind.length && std::string_view(kind.data,kind.length)=="AllSame";
        auto cloudNormal=[&](uint32_t point) {
            uint32_t row=shared ? 0u : point;
            if (rows.count) {
                require(row<rows.count,"Missing source cloud normal index");
                if (rows.data[row]==-1) return ufbx_vec3{};
                row=uint32_t(rows.data[row]);
            }
            require(row<rest->vertex_normal.values.count,"Missing source cloud normal");
            return rest->vertex_normal.values.data[row];
        };
        size_t cursor{},slot{};
        auto verify=[&](std::span<const uint32_t> corners,bool unlit) {
            const auto& range=posed.sections.at(slot++);
            require(range.firstIndex==cursor && range.indexCount==corners.size(),"Changed source elements");
            for (const auto corner:corners) {
                const auto point=cloud ? corner : original.vertex_indices.data[corner];
                ufbx_vec3 expected{};
                if (multiple) expected=positions.at(point);
                else {
                    require(!cloud || point<original.skinned_position.values.count,"Missing source point sample");
                    expected=cloud ? original.skinned_position.values.data[point] :
                                     ufbx_get_vertex_vec3(&original.skinned_position,corner);
                    if (original.skinned_is_local) expected=ufbx_transform_position(&node.geometry_to_world,expected);
                }
                const auto row=posed.indices.at(cursor++);
                const auto& v=posed.vertices.at(row);
                const auto p=v.position;
                const auto actual=part ? glm::dvec3(actor->skinPosition(part->firstVertex+row,pose->palette(),p,pose->jointBases(),pose->jointOrigins()))
                                       : glm::dvec3(placement*glm::dvec4(p,1));
                if (separateSkin) {
                    const auto src=vector(expected);
                    for (int c=0;c<3;++c) {
                        peakRange=std::max(peakRange,std::abs(src[c]));
                        peakSource=std::max(peakSource,std::abs(actual[c]-src[c]));
                    }
                    skinInputs.compare(p,vector(sourceInputs.at(point)),"Pre-skin position",time);
                    inputs[point]={p.x,p.y,p.z};
                    samplesAtPoint.push_back({point,actual});
                } else vertices.compare(actual,vector(expected),"Rendered position",time);
                if (compareBlender) dcc.compare(actual,Blender::position(frame,point),"Blender position",time);
                if (unlit) {
                    unlitComponents+=3;
                    continue;
                }
                if (authoredNormals) {
                    // ufbx's shape evaluator recomputes geometric normals
                    // even with explicit deltas. Compare supplied offsets
                    // against the rest mesh directly in that case.
                    auto normal=vector(cloud ? cloudNormal(point) :
                                               ufbx_get_vertex_vec3(&rest->vertex_normal,corner));
                    for (auto* blend:original.blend_deformers) for (auto* channel:blend->channels)
                        for (const auto& k:channel->keyframes) {
                            const auto& shape=*k.shape;
                            for (size_t i=0;i<shape.normal_offsets.count;++i) {
                                if (shape.offset_vertices.data[i]!=point) continue;
                                const auto mask=i<shape.offset_weights.count ? shape.offset_weights.data[i] : 1.;
                                normal+=vector(shape.normal_offsets.data[i])*k.effective_weight*mask;
                            }
                        }
                    normals.compare(v.normal,glm::normalize(normal),"Bind-space normal",time);
                } else if (original.skinned_is_local) {
                    const auto normal=ufbx_get_vertex_vec3(&original.skinned_normal,corner);
                    normals.compare(v.normal,vector(normal),"Recomputed smoothing group normal",time);
                } else {
                    const auto group=rest->vertex_normal.indices.data[corner];
                    normals.compare(v.normal,vector(beforeSkin.at(group)),"Pre-skin smoothing group normal",time);
                }
            }
        };
        // Compare the actual indices against independent FBX evaluation.
        // Material slots may each contain several primitive types. Match
        // their mode without assuming a particular order inside that slot.
        using Mode=std::pair<uint32_t,bool>;
        auto typed=[&] {
            require(slot<posed.sections.size(),"Missing source primitive");
            const auto type=posed.topology(slot);
            return Mode{cosmic::elementWidth(type),cosmic::unlitElements(type)};
        };
        const bool hasSource=!rest->generated_normals && rest->vertex_normal.exists;
        if (cloud) {
            std::map<Mode,std::vector<uint32_t>> byMode;
            for (uint32_t point=0;point<original.num_vertices;++point) {
                const bool unlit=!hasSource || vector(cloudNormal(point))==glm::dvec3(0);
                byMode[{1,unlit}].push_back(point);
            }
            while (!byMode.empty()) {
                auto sourceRows=byMode.find(typed());
                require(sourceRows!=byMode.end(),"Changed source point cloud");
                verify(sourceRows->second,sourceRows->first.second);
                byMode.erase(sourceRows);
            }
        } else for (const auto& section:original.material_parts) {
            std::map<Mode,std::vector<uint32_t>> byMode;
            for (auto faceId:section.face_indices) {
                const auto face=original.faces.data[faceId];
                if (!face.num_indices) continue;
                if (face.num_indices<=2) {
                    bool unlit=true;
                    if (hasSource) for (uint32_t j=0;j<face.num_indices;++j)
                        if (vector(ufbx_get_vertex_vec3(&rest->vertex_normal,face.index_begin+j))!=glm::dvec3(0))
                            unlit=false;
                    auto& corners=byMode[{face.num_indices,unlit}];
                    for (uint32_t j=0;j<face.num_indices;++j) corners.push_back(face.index_begin+j);
                } else {
                    auto& corners=byMode[{3,false}];
                    const size_t count=3*size_t(face.num_indices-2),start=corners.size();
                    corners.resize(start+count);
                    const auto n=ufbx_triangulate_face(corners.data()+start,count,&original,face);
                    require(3*n==count,"Invalid source triangle count");
                }
            }
            while (!byMode.empty()) {
                auto sourceRows=byMode.find(typed());
                require(sourceRows!=byMode.end(),"Unexpected source primitive");
                verify(sourceRows->second,sourceRows->first.second);
                byMode.erase(sourceRows);
            }
        }
        require(cursor==posed.indices.size() && slot==posed.sections.size(),"Omitted source corners");
        if (separateSkin) {
            multipleSkins(source,node,inputs);
            for (const auto& sample:samplesAtPoint) {
                const auto expected=glm::vec3(vector(inputs[sample.point]));
                vertices.compare(sample.value,expected,"Skin output",time);
            }
        }
    }

    void run(const fs::path& path) {
        if (!actor) {
            require(library->meshes().size()==1 && source.meshes.count+source.line_curves.count==1,
                    "Unexpected static fixture");
            ufbx_evaluate_opts options{};
            options.evaluate_skinning=true;
            Scene scene(ufbx_evaluate_scene(&source,source.anim,0,&options,nullptr),ufbx_free_scene);
            require(bool(scene),"Reference rest evaluation failed");
            const auto& instances=scene->meshes.count ? scene->meshes.data[0]->instances :
                                                        scene->line_curves.data[0]->instances;
            require(instances.count==1,"Unexpected static instance count");
            const auto& node=*instances.data[0];
            for (int c=0;c<4;++c)
                transforms.compare(glm::dvec3(placement[c]),vector(node.geometry_to_world.cols[c]),
                                   "Static model transform",0);
            compare(node,library->meshes()[0],nullptr,nullptr,0);
            ++samples;
            return;
        }
        size_t count=0;
        std::vector<uint8_t> included(source.nodes.count);
        std::vector<uint32_t> originals;
        const auto include=[&](const ufbx_node* node) {
            for (;node;node=node->parent) included[node->typed_id]=1;
        };
        for (auto* node:source.nodes) if (node->mesh || ufbx_as_line_curve(node->attrib)) {
            include(node);
            ++count;
            if (node->mesh) for (auto* skin:node->mesh->skin_deformers)
                for (auto* cluster:skin->clusters) {
                    include(cluster->bone_node);
                    include(relativeTo(*cluster));
                }
        }
        require(actor->parts().size()==count,"Omitted FBX mesh instances");
        ca::Pose pose(actor->rig());
        // Evaluate the unsplit FBX hierarchy. The exported placement has
        // a separate scale child only when some descendants bypass it.
        const auto split=[](const ufbx_node& node) {
            return !node.is_root && std::ranges::any_of(node.children,[](const auto* c){
                return c->inherit_mode!=UFBX_INHERIT_MODE_NORMAL;
            });
        };
        size_t restIndex=0;
        for (auto* node:source.nodes) if (included[node->typed_id]) {
            originals.push_back(node->typed_id);
            require(restIndex<pose.models().size(),"Lost source rest node");
            const auto& world=split(*node) ? node->unscaled_node_to_world : node->node_to_world;
            for (int c=0;c<4;++c)
                transforms.compare(glm::dvec3(pose.models()[restIndex][c]),vector(world.cols[c]),
                                   "Rest model transform",0);
            ++restIndex;
        }
        const auto compareParts=[&](const ufbx_scene& evaluated,double t) {
            for (const auto& part:actor->parts()) {
                auto ancestor=part.rigNode;
                while (ancestor>=originals.size()) {
                    require(ancestor<actor->rig().nodes().size(),"Lost source node parent");
                    ancestor=actor->rig().nodes()[ancestor].parent;
                }
                const auto* node=evaluated.nodes.data[originals[ancestor]];
                require(node->mesh || ufbx_as_line_curve(node->attrib),"Wrong reference node");
                for (int c=0;c<4;++c)
                    transforms.compare(glm::dvec3(pose.models()[part.rigNode][c]),
                        vector(node->geometry_to_world.cols[c]),"Geometric transform",t);
                compare(*node,*library->mesh(part.mesh),&part,&pose,t);
            }
        };
        // Negative time denotes the authored rest pose, independent of
        // the first frame of an animation or any DCC playback samples.
        // ufbx marks generated skinned normals on evaluation. Load a
        // separate rest result to keep authored normal flags and corner
        // domains on the original mesh available to the verifier.
        compareParts(*input(path,true),-1.);
        ++samples;
        for (uint32_t slot=0;slot<source.anim_stacks.count;++slot) {
            const auto* stack=source.anim_stacks.data[slot];
            auto start=stack->time_begin,end=stack->time_end;
            std::vector<double> sourceKeys;
            for (auto* layer:stack->layers)
                for (auto* property:layer->anim_values)
                    for (auto* curve:property->curves) if (curve)
                        for (const auto& k:curve->keyframes) sourceKeys.push_back(k.time);
            if (!(end>start) && !sourceKeys.empty()) {
                const auto range=std::ranges::minmax(sourceKeys);
                start=range.min;
                end=range.max;
            }
            const auto duration=end-start;
            require(std::abs(duration-actor->rig().duration(slot))<1e-6,"Changed playback duration");
            std::vector<double> probes;
            for (unsigned tick=0;tick<=240;++tick) probes.push_back(duration*tick/240.);
            // Near each authored edge a regular grid can miss an incorrect
            // hold direction or a step shifted by narrowing the clock.
            for (double absolute:sourceKeys) if (absolute>start && absolute<end) {
                const auto t=absolute-start;
                probes.push_back(t);
                probes.push_back(std::max(0.,t-1.e-9));
                probes.push_back(std::min(duration,t+1.e-9));
            }
            std::ranges::sort(probes);
            probes.erase(std::unique(probes.begin(),probes.end()),probes.end());
            for (const double t:probes) {
                pose.sample({slot,t});
                ufbx_evaluate_opts options{};
                options.evaluate_skinning=true;
                Scene scene(ufbx_evaluate_scene(&source,stack->anim,start+t,&options,nullptr),ufbx_free_scene);
                require(bool(scene),"Reference animation evaluation failed");
                size_t index=0;
                for (auto* node:scene->nodes) if (included[node->typed_id]) {
                    require(index<pose.locals().size(),"Lost source rig node");
                    auto effectiveLocal=node->local_transform;
                    if (node->parent && node->inherit_mode!=UFBX_INHERIT_MODE_NORMAL) {
                        for (int j=0;j<3;++j) effectiveLocal.translation.v[j]*=node->parent->inherit_scale.v[j];
                        effectiveLocal.scale=node->inherit_scale;
                    }
                    if (split(*node)) effectiveLocal.scale={1,1,1};
                    const auto local=ufbx_transform_to_matrix(&effectiveLocal);
                    const auto& world=split(*node) ? node->unscaled_node_to_world : node->node_to_world;
                    for (int c=0;c<4;++c) {
                        transforms.compare(glm::dvec3(pose.locals()[index][c]),vector(local.cols[c]),
                                           "Animated local transform",t);
                        transforms.compare(glm::dvec3(pose.models()[index][c]),vector(world.cols[c]),
                                           "Animated model transform",t);
                    }
                    ++index;
                }
                compareParts(*scene,t);
                ++samples;
            }
        }
    }

    void report() const {
        require(vertices.comparisons && vertices.comparisons==normals.comparisons+unlitComponents &&
                (!actor || transforms.comparisons) &&
                (!actor || !source.anim_stacks.count || !source.blend_shapes.count || weights.comparisons) &&
                (!blender.frames || dcc.comparisons),
                "Reference comparison did not run");
        std::cout<<"poses="<<samples<<" weights="<<weights.comparisons<<" positions="<<vertices.comparisons
                 <<" normals="<<normals.comparisons<<" transforms="<<transforms.comparisons<<" Blender="<<dcc.comparisons
                 <<" peakWeight="<<weights.peak<<" peakPosition="<<vertices.peak
                 <<" peakNormal="<<normals.peak<<" peakTransform="<<transforms.peak
                 <<" peakBlender="<<dcc.peak;
        // Report the native key counts as well as sampled positions. A
        // linear sampler's two boundary times do not describe the number
        // of authored, double-precision keys in the attached curves.
        if (actor) for (const auto& clip:actor->rig().clips()) {
            for (const auto& track:clip.channels) {
                if (track.interpolation==ca::Interpolation::TransformCurves)
                    std::cout<<" transformKeys="<<ca::validateTransformCurves(track.curves,track.times.back());
                if (track.interpolation==ca::Interpolation::WeightCurves) {
                    const auto width=track.property==ca::Property::Parameter ? 1u :
                                     uint32_t(actor->rig().restWeights(track.node).size());
                    std::cout<<" weightKeys="<<ca::validateWeightCurves(track.curves,width,track.times.back());
                }
            }
        }
        if (separateSkin) {
            require(peakRange>100000 && vertices.comparisons==skinInputs.comparisons,
                    "Expected the full large-range pose sweep");
            std::cout<<" peakInput="<<skinInputs.peak<<" peakSource="<<peakSource<<" peakRange="<<peakRange;
        }
        if (peakLinePosition || peakLineMatrix || peakLineDot)
            std::cout<<" peakLinePosition="<<peakLinePosition<<" peakLineMatrix="<<peakLineMatrix
                     <<" peakLineDot="<<peakLineDot;
        std::cout<<'\n';
    }
};

// Compare source property values independently of the converter and
// ensure that an unwatched branch can opt out of inherited visibility.
void compareVisibility(const ufbx_scene& source,const fs::path& project) {
    constexpr auto hidden=cosmic::scene::Object::hidden;
    const auto* original=ufbx_find_node(&source,"Curtain");
    require(original && source.anim_stacks.count==1,"Missing source visibility");
    const auto* take=source.anim_stacks.data[0]->anim;
    const auto library=cc::Loader(1).open(project/"Game.library.json");
    const auto actor=cc::Character::fromLibrary(library);
    require(actor && actor->rig().clips().size()==1,"A visibility-only animation was discarded");
    const auto packed=project/"Visibility";
    actor->saveNew(packed);
    const auto replay=cc::Character::openPacked(packed);
    require(actor->clipDigest(0)==replay->clipDigest(0),"Packed visibility changed the clip identity");
    for (const auto* asset:{actor.get(),replay.get()}) {
        const auto& rig=asset->rig();
        require(rig.hasNodeFlags() && rig.parameters().size()==1 &&
                rig.parameters().front().target==ca::TargetProperty::VisibilityWeight,
                "Missing visibility parameter");
        const auto slot=[&](std::string_view name) {
            const auto nodes=rig.nodes();
            auto at=std::ranges::find(nodes,name,&ca::Node::name);
            require(at!=nodes.end(),"A required visibility node was omitted");
            return size_t(at-nodes.begin());
        };
        const auto gate=slot("Curtain"),follower=slot("Follower"),free=slot("Behind");
        ca::Pose pose(rig);
        require(pose.nodeFlags(gate)==hidden && pose.nodeFlags(follower)==hidden &&
                !pose.nodeFlags(free),"Incorrect rest visibility");
        for (int tick=0;tick<=360;++tick) {
            const double t=double(tick)/240;
            pose.sample({0,t});
            const auto v=ufbx_evaluate_prop(take,&original->element,UFBX_Visibility,take->time_begin+t).value_real;
            const auto display=v==0 ? hidden : 0;
            require(std::abs(pose.parameter(0).apply(0.f)-v)<2.e-6,"Changed authored FBX visibility weight");
            require(pose.nodeFlags(gate)==display && pose.nodeFlags(follower)==display &&
                    !pose.nodeFlags(free),"Incorrect visibility propagation");
        }
    }
    const auto scene=cosmic::scene::Document::load(project/"Game.scene.json");
    bool off=false,independent=false;
    for (const auto& item:scene.objects) {
        if (item.name=="Latch") off=item.nodeFlags==hidden;
        if (item.name=="Override")
            independent=item.nodeFlags==cosmic::scene::Object::independentVisibility;
    }
    require(off && independent,"Scene persistence lost the static visibility rules");
    std::cout<<"361 native visibility samples passed in both editable and packed playback\n";
}
} // namespace

#ifdef _WIN32
int wmain(int argc,wchar_t** argv) try {
#else
int main(int argc,char** argv) try {
#endif
    require(argc==3 || argc==4,"Usage: CosmicFbxMorphReference SOURCE.fbx MODEL_FOLDER [BLENDER.json|--separate-skin|--visibility]");
    const auto scene=input(argv[1]);
    if (argc==4 && fs::path(argv[3])=="--visibility") {
        compareVisibility(*scene,argv[2]);
        return 0;
    }
    Blender blender;
    const bool separate=argc==4 && fs::path(argv[3])=="--separate-skin";
    if (argc==4 && !separate) blender.read(argv[3]);
    Study study(*scene,blender,argv[2]);
    study.separateSkin=separate;
    study.run(argv[1]);
    study.report();
    return 0;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}

#pragma once

#include "AssetCatalog.hpp"
#include "Prefab.hpp"

#include <array>
#include <functional>

namespace cosmic::scene {

struct Revision {
    uint64_t generation{}, edit{};
    bool operator==(const Revision&) const = default;
};

struct PrefabAssetMap { AssetKind kind; AssetId source,target; };
struct PrefabAssetField { AssetId script; uint32_t field; AssetKind kind; };
enum class PrefabProperty : uint32_t { Structure, Name, Local, Mesh, Material, Camera, Light, Body, Scripts, Field, Particles };
enum class PrefabPolicy : uint32_t { Preview, Abort, KeepInstance, TakeSource };
struct PrefabConflict {
    ObjectId root,object;
    AssetId script;
    uint32_t field;
    PrefabProperty property;
};
struct PrefabChanges { uint32_t objects{},conflicts{}; bool applied{}; };

// Batch indices resolve only inside this creation command. An authored
// ObjectReference always uses a persistent ID, never a draft index.
struct DraftReference {
    AssetId script{};
    uint32_t field{}, targetIndex{};
};

// Use transform.parent for an existing object or parentIndex for an
// object in this batch. The latter is a zero-based index in input order.
struct Creation {
    Object object;
    std::optional<uint32_t> parentIndex;
    std::vector<DraftReference> references;
};

// Visibility affects meshes and lights on a branch during play. It has
// no effect on simulation, cameras or the editable document.
struct VisibilityEdit {
    Entity entity;
    bool visible;
};

// A reserve includes the template itself. The template and its copies
// exist only as dormant branches until gameplay gives them a lifetime.
// Slots and copy ordinals are valid for one play generation.
struct PlayReserve {
    Entity root;
    uint32_t capacity;
};

struct PlayInstance {
    ObjectId prototype;
    uint32_t rootSlot, ordinal;
};

struct BodyEdit {
    Entity entity;
    BodyComponent body; // An empty value removes the body.
};

struct VisualEdit {
    Entity entity;
    std::optional<Mesh> mesh;
    std::optional<Camera> camera;
    std::optional<PointLight> light;
    // Unspecified preserves particles when a legacy visual edit is applied.
    std::optional<ParticleComponent> particles;
};

struct ScriptFieldEdit {
    Entity entity;
    AssetId script{};
    std::span<const ScriptField> fields;
};

struct ScriptFieldPatch {
    Entity entity;
    AssetId script{};
    std::span<const ScriptField> fields;
    std::span<const uint32_t> reset;
};

// A script marker (field zero) followed by its saved fields, ordered by
// (script, field, former kind). Current fields sort before their former
// types. A nonzero target maps one old ID and type to a current field on
// the same script. Only current numeric fields supply limits.
struct ScriptRule {
    enum class Kind : uint32_t { Script, Boolean, Integer, Float, Vector3, Reference, Text };
    AssetId script{};
    uint32_t field{};
    Kind kind{};
    double minimum{}, maximum{};
    uint32_t target{};
};

struct ScriptMigration {
    uint64_t objects{}, fields{}; // Changed in the active document
    uint64_t historyValues{};    // Values changed in retained undo records
    uint64_t states{};           // Reachable documents given a new identity
    bool operator==(const ScriptMigration&) const = default;
};

struct ScriptIssue {
    enum class Reason : uint32_t { MissingScript, MissingField, IncompatibleValue, LossyMigration, ConflictingValues };
    ObjectId object;
    AssetId script;
    uint32_t field;
    uint32_t action; // One-based retained command index. Zero denotes the current document.
    Reason reason;
};

// Construct on a worker from a session's immutable catalog. A superset
// with unchanged slot counts cannot invalidate existing scene or history
// references. Other replacements still go through full validation.
class CatalogChange final {
public:
    CatalogChange(std::shared_ptr<const AssetCatalog> previous, AssetCatalog replacement);
    bool preservesBindings() const noexcept { return covers; }
private:
    friend class Session;
    std::shared_ptr<const AssetCatalog> before, after;
    bool covers;
};

// Owner-thread commands for an editor or a transport adapter. Inspect the
// revision, then submit it with the operation. Structural changes publish
// a new generation atomically. Undo stores changed objects only.
class Session final {
public:
    static constexpr size_t defaultHistoryBudget = 64*1024*1024;
    static constexpr uint32_t defaultHistoryActions = 128;
    explicit Session(Document scene, size_t historyBudget = defaultHistoryBudget);
    static Session load(const std::filesystem::path& path, size_t historyBudget = defaultHistoryBudget);
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // Object data for the current graph. The editable document stays
    // intact while a play session uses a larger, temporary population.
    const Document& document() const noexcept {
        if (display && display->components) return *display->components;
        return expanded() ? display->pool->scene : authored;
    }
    // Copies retain the source object's identity, independent of their
    // temporary object IDs and the order in which the graph was expanded.
    const Object& playSource(Entity entity) const;
    ObjectId authoredLastId() const noexcept { return authored.lastId; }
    // Persist the validated edit world. Use SceneCopy for paged capture
    // during play or when writing away from the session's owning thread.
    void saveNew(Revision expected, const std::filesystem::path& path) const;
    // Frozen geometry, lights and cameras from the current edit or play
    // world. Omit scripts so rendering the copy cannot advance gameplay.
    Document snapshot() const;
    const TransformGraph& world() const noexcept { return simulation ? *simulation : *editing; }
    Revision revision() const noexcept { return {world().generation(),sequence}; }
    uint64_t componentRevision() const noexcept { return components; }
    uint32_t bodyCount() const noexcept { return expanded() ? display->pool->bodies : bodies; }
    // A client rebuilding a hierarchy needs only names, parent links,
    // component kinds and membership. Transform motion, play ticks,
    // selection and saved property values leave this version alone.
    uint64_t outlineRevision() const noexcept { return outline; }
    // Consecutive in-place changes can be applied without re-enumerating
    // every object. Zero means no usable row list. A client may still
    // request the most recent contiguous edit with outlineRange().
    static constexpr size_t maxOutlineChanges = 64;
    size_t outlineChanges(uint64_t since, std::span<uint32_t> slots) const noexcept;
    struct OutlineRange { uint32_t first{}, removed{}, inserted{}; };
    bool outlineRange(uint64_t since, OutlineRange& output) const noexcept;
    // Coalesce recent changes into sorted edits relative to the final
    // document. Apply each edit in order, reading inserted rows from
    // the current document. A count of zero means edits canceled out.
    // An empty optional means the reader needs a full refresh.
    static constexpr size_t maxOutlinePatches = 128;
    std::optional<size_t> outlinePatch(uint64_t since, std::span<OutlineRange> output) const noexcept;
    // Returns to its previous value on undo. Combine with lastId to
    // detect newly allocated IDs retained across undo of an insertion.
    uint64_t documentState() const noexcept { return content; }
    ScriptMigration scriptMigration() const noexcept { return lastMigration; }
    ObjectId selection() const noexcept { return selected; }
    // Owners of scripts or saved bodies, in persistent ID order. A slot
    // belongs to the current world generation. Membership is fixed in play.
    std::vector<uint32_t> playSlots() const;
    void playSlots(std::pmr::vector<uint32_t>& destination) const;
    bool playing() const noexcept { return bool(simulation); }
    // World-local fixed clock. Detached play worlds begin at zero even if
    // the game has already spent ticks in another level.
    uint64_t fixedTick() const noexcept { return display ? display->tick : 0; }
    void finishTick(uint64_t tick);
    uint64_t activationTick(uint32_t slot) const noexcept;
    // A pooled override cannot spend the capacity needed to restore its source.
    uint64_t particleCost(Entity entity,const ParticleComponent& component) const;
    ParticleBudget particleBudget() const noexcept { return display ? display->particles : authoredParticles; }
    bool canUndo() const noexcept { return !playing() && cursor != 0; }
    bool canRedo() const noexcept { return !playing() && cursor < history.size(); }
    size_t historyBytes() const noexcept { return retained; }
    size_t historyLimit() const noexcept { return budget; }
    struct History {
        size_t bytes, byteLimit;
        uint32_t undo, redo, actionLimit;
        bool operator==(const History&) const = default;
    };
    History historyStatus() const noexcept {
        return {retained,budget,uint32_t(cursor),uint32_t(history.size()-cursor),actionLimit};
    }
    // Shrinking retains a contiguous window around the current state.
    // A caller must explicitly allow the loss of older entries.
    History previewHistory(Revision expected, uint32_t actions, size_t bytes) const;
    History configureHistory(Revision expected, uint32_t actions, size_t bytes, bool allowDiscard=false);

    // Optional strict mesh/material validation. Installing a catalog is
    // an edit-mode operation. Existing undo and redo must remain valid.
    const AssetCatalog* catalog() const noexcept { return library.get(); }
    std::shared_ptr<const AssetCatalog> shareCatalog() const noexcept { return library; }
    std::shared_ptr<const AssetCatalog> setCatalog(Revision expected, AssetCatalog catalog);
    // If provided, publish the prepared files while the old scene is still
    // current. Throw on failure. Only nonthrowing state changes follow a
    // successful return. Recursive edits from this callback are rejected.
    void installCatalog(Revision expected, const CatalogChange& change,
                        const std::function<void()>& publish = {});

    // Validate live attachments and both sides of all retained commands
    // before publishing a script revision. Explicit former fields migrate
    // matching overrides atomically. No caller-owned rules are retained.
    void refreshScripts(Revision expected, std::span<const ScriptRule> rules);
    // Review without changing a value, a revision, or the active script assembly.
    // Count all conflicts even when the caller requests a small diagnostic page.
    struct ScriptReview { uint64_t current{}, historical{}, written{}, formerValues{}; };
    ScriptReview reviewScripts(Revision expected,std::span<const ScriptRule> rules,bool includeHistory,
                               uint64_t offset,std::span<ScriptIssue> issues) const;

    void select(Revision expected, Entity entity);
    void rename(Revision expected, Entity entity, std::string_view name);
    void transform(Revision expected, std::span<const Transform> replacements);
    // One validation boundary and one history entry for spatial edits,
    // component replacements and optional environment changes. Null
    // environment preserves the current settings. An empty value resets.
    void editVisuals(Revision expected, std::span<const Transform> transforms,
                     std::vector<VisualEdit> parts, const std::optional<EnvironmentSettings>* environment);
    void setPhysics(Revision expected, std::optional<PhysicsSettings> settings);
    void setEnvironment(Revision expected, std::optional<EnvironmentSettings> settings);
    // Each body and its collider form one component. The group is one
    // history entry. Duplicate, stale or nonrigid targets reject the group.
    void setBodies(Revision expected, std::span<const BodyEdit> changes);
    // Omit fields to retain overrides for scripts that remain attached.
    // An explicit block replaces attachments and values in one history entry.
    void setScripts(Revision expected, Entity entity, std::span<const AssetId> scripts,
                    const ScriptFields* fields = nullptr);
    // Replace just one attached script's authored values. Empty restores
    // its initializers. Unrelated scripts and their field values survive.
    void setScriptFields(Revision expected, Entity entity, AssetId script, std::span<const ScriptField> fields);
    // One replacement per object and script. All fields are borrowed
    // only for this call. One invalid edit rejects the entire batch.
    void setScriptFieldsBatch(Revision expected, std::span<const ScriptFieldEdit> edits);
    // Each patch names one script and 1 to 64 distinct fields. Preserve
    // unmentioned overrides and restore initializers for the reset IDs.
    void patchScriptFieldsBatch(Revision expected, std::span<const ScriptFieldPatch> patches);
    // Replace these three optional components atomically. Empty optionals
    // remove components. The transform, name and scripts remain intact.
    void setParticles(Revision expected, Entity entity, ParticleComponent component);
    void setComponents(Revision expected, Entity entity, std::optional<Mesh> mesh,
                       std::optional<Camera> camera, std::optional<PointLight> light);
    // Supply a new object with ID zero. A successful creation assigns the
    // next persistent ID, even after undo or a branch in the edit history.
    ObjectId create(Revision expected, Object object);
    // One generation and history entry. IDs are consecutive, in
    // input order. Return and select the first ID. Forward links are valid.
    ObjectId createBatch(Revision expected, std::vector<Creation> objects);
    // Recover previously allocated, currently missing identities from a
    // document-bound baseline. All references use persistent object IDs.
    void restoreObjects(Revision expected, std::vector<Creation> objects,
                        std::span<const ObjectId> ids);
    // Make a new scene root for disjoint branches, optionally with a body.
    // The pivot is a world transform. Default to the first object's world
    // origin and identity axes. Check the resulting poses before publication.
    ObjectId group(Revision expected, std::span<const Entity> members, std::string_view name,
                   std::optional<glm::mat4> pivot = {}, BodyComponent body = {});
    // Clone an entire hierarchy as one action. Its root keeps its parent.
    ObjectId duplicate(Revision expected, Entity subtree);
    // Disjoint roots. Preserve links between separate selected branches.
    // A copy returns its new roots in selection order, a deletion returns none.
    std::vector<ObjectId> editBranches(Revision expected, std::span<const Entity> roots, bool copy);
    // Capture never changes selection, history or the authored scene.
    Prefab capturePrefab(Revision expected, Entity subtree, PrefabInfo info) const;
    // Cross-project transfer is explicit even for numerically identical
    // keys. The returned asset is detached and the source is unchanged.
    Prefab remapPrefab(Revision expected,const Prefab& source,PrefabInfo::Id project,PrefabInfo::Id identity,
                       std::span<const PrefabAssetMap> mappings,std::span<const PrefabAssetField> assets,
                       std::span<const ScriptRule> schema) const;
    // Match selected instances by the original contiguous placement IDs.
    // Structural ambiguity rejects every policy, including TakeSource.
    PrefabChanges updatePrefabs(Revision expected,const Prefab& before,const Prefab& after,
                       std::span<const ObjectId> roots,std::span<const ObjectId> inputs,
                       PrefabPolicy policy,std::span<PrefabConflict> conflicts,std::span<const ScriptRule> schema);
    // Create independent copies in one undoable edit. IDs advance in
    // placement order, then by local ID. An engaged schema (even empty)
    // validates all saved scripts and migrates only the new objects.
    struct Instances {
        ObjectId first{};
        uint32_t count{}, stride{};
        ScriptMigration migration{};
    };
    Instances instantiate(Revision expected, const Prefab& prefab, std::span<const PrefabPlacement> placements,
                          std::optional<std::span<const ScriptRule>> rules = {}, AssetId imageLight=0);
    void erase(Revision expected, Entity subtree);
    void undo(Revision expected);
    void redo(Revision expected);

    void enterPlay(Revision expected);
    // Capacity is fixed before any callback. Requests are disjoint roots.
    // The logical budget includes all reserved branches, their membership
    // table, and the extra document rows. Graph, script, physics and GPU
    // allocations are separate. A failed reservation leaves edit state intact.
    static constexpr size_t defaultReserveBudget = 256*1024*1024;
    void enterPlay(Revision expected, std::span<const PlayReserve> requests,
                   size_t byteLimit = defaultReserveBudget);
    static constexpr uint32_t ordinarySlot = UINT32_MAX;
    std::span<const PlayInstance> playInstances() const noexcept {
        return hasPool() ? std::span<const PlayInstance>(display->pool->instances) : std::span<const PlayInstance>{};
    }
    // One instance index per graph slot, or ordinarySlot for a nonmember.
    // Empty when no template has been reserved.
    std::span<const uint32_t> playMembership() const noexcept {
        return hasPool() ? std::span<const uint32_t>(display->pool->members) : std::span<const uint32_t>{};
    }
    size_t playReserveBytes() const noexcept { return hasPool() ? display->pool->bytes : 0; }
    class RetiredWorld;
    // Leave the old simulation storage in an empty retirement object
    // when a worker will reclaim it after a scene transition.
    void leavePlay(Revision expected, RetiredWorld* retired = nullptr);
    // Simulation updates affect only the play world. Never retained in undo.
    // A bad transform or visibility edit rejects both sets. One edit
    // of each kind per object. Parent changes apply before inheritance.
    void simulate(std::span<const TransformEdit> batch, WorkBatch* workers = nullptr,
                  std::span<const VisibilityEdit> visibility = {},std::span<VisualEdit> visuals = {},
                  std::optional<uint64_t> tick = {});

    static constexpr uint8_t hiddenSelf=1, hiddenAncestor=2;
    bool visible(Entity entity) const;
    bool localVisible(Entity entity) const;
    // Borrowed by slot for this generation. Empty outside play. Zero
    // means visible. A parent cannot override a child's own hidden flag.
    std::span<const uint8_t> visibilityFlags() const noexcept {
        return display ? std::span<const uint8_t>(display->flags) : std::span<const uint8_t>{};
    }
    uint64_t visibilityRevision() const noexcept { return display ? display->version : 0; }
    // May include unchanged descendants. Consume only after one revision.
    std::span<const uint32_t> visibilityChanges() const noexcept {
        return display ? std::span<const uint32_t>(display->affected) : std::span<const uint32_t>{};
    }

private:
    friend class SceneCopy;
    friend class SceneLoad;
    friend class LevelLoad;
    friend struct PoseStream;
    friend class PoseBindings;
    template<class Slots> void collectPlaySlots(Slots& result) const;
    void eraseSlots(std::vector<uint32_t> slots);
    Session(Document scene, size_t historyBudget, std::shared_ptr<std::pmr::memory_resource> storage);
    void enterLevel(Revision expected, std::span<const PlayReserve> requests, size_t byteLimit,
                    uint32_t objectLimit, std::stop_token cancel);
    struct Saved { uint32_t slot; Object object; };
    struct FieldChange { ObjectId object; ScriptFields before, after; };
    struct BodyChange { ObjectId object; uint32_t slot; BodyComponent before, after; };
    template<class T> struct SettingsChange { std::optional<T> before, after; };
    struct NameChange { ObjectId object; std::string before, after; };
    enum class Kind { Visual, Insert, Erase, Scripts, Components, Fields, Bodies, Group, Name, Physics, Environment, Replace };
    struct Entry {
        Kind kind;
        ObjectId previous{}, next{};
        std::vector<Transform> before, after;
        std::vector<Saved> records;
        ObjectId scriptTarget{};
        AssetIds oldScripts, newScripts;
        ScriptFields oldFields, newFields;
        std::vector<FieldChange> fieldChanges;
        std::unique_ptr<NameChange> name;
        std::unique_ptr<SettingsChange<PhysicsSettings>> physics;
        std::unique_ptr<SettingsChange<EnvironmentSettings>> environment;
        std::vector<BodyChange> bodyChanges;
        uint32_t bodyRecords{};
        uint64_t previousContent{}, nextContent{};
        size_t bytes{};
    };
    Document authored;
    ParticleBudget authoredParticles;
    std::shared_ptr<std::pmr::memory_resource> graphStorage;
    std::unique_ptr<TransformGraph> editing, simulation;
    struct Population {
        Document scene;
        std::vector<PlayInstance> instances;
        std::vector<uint32_t> members;
        std::vector<uint32_t> copySources;
        std::vector<uint64_t> activated;
        uint32_t bodies{};
        size_t bytes{};
    };
    struct PlayDisplay {
        std::unique_ptr<Population> pool;
        // Lazily detach ordinary scenes when gameplay first changes a
        // visual. Expanded worlds already have a private document.
        std::unique_ptr<Document> components;
        std::vector<uint8_t> flags;
        std::vector<uint32_t> affected;
        uint64_t version{};
        uint32_t hidden{};
        uint64_t tick{};
        ParticleBudget particles;
        bool hierarchyChanged{},visualsChanged{};
    };
    std::unique_ptr<PlayDisplay> display;
    bool hasPool() const noexcept { return display && display->pool; }
    bool expanded() const noexcept { return hasPool() && !display->pool->scene.objects.empty(); }
    std::unique_ptr<TransformGraph> preparePopulation(PlayDisplay& state, std::span<const PlayReserve> requests,
                                                     size_t byteLimit, uint32_t objectLimit,
                                                     std::stop_token cancel);
    void inheritVisibility(std::span<const TransformEdit> poses, std::span<const VisibilityEdit> visibility,
                           bool reparented,uint64_t tick) noexcept;
    void simulateRows(std::span<const TransformEdit> batch,WorkBatch* workers,
                      std::span<const VisibilityEdit> visibility,uint64_t tick);
    struct RowFlags { uint64_t references{}, actors{}; };
    std::vector<RowFlags> rowIndex;
    std::shared_ptr<const AssetCatalog> library;
    std::vector<Entry> history;
    template<class Item,class Visitor> static void visitScriptRecords(Item& entry,Visitor visit);
    size_t budget;
    uint32_t actionLimit{defaultHistoryActions};
    size_t cursor{}, retained{};
    uint64_t sequence{}, components{}, outline{}, content{}, contentSerial{};
    ScriptMigration lastMigration{};
    uint32_t bodies{};
    bool publishingCatalog{}, retiredLevel{};
    std::array<uint32_t,maxOutlineChanges> recentSlots{};
    OutlineRange lastRange{};
    struct OutlineEdit { uint64_t version; OutlineRange range; };
    std::array<OutlineEdit,maxOutlinePatches> outlineLog{};
    uint64_t unavailableThrough{};
    size_t outlineCursor{};
    void touchOutline() noexcept;
    void recordOutline(uint32_t slot, OutlineRange range, const Entry& edit, bool forward) noexcept;
    ObjectId selected{};

    void require(Revision expected, bool play = false) const;
    ObjectId insert(Revision expected, std::span<Creation> objects);
    static ScriptMigration preparePrefab(std::span<const Object> source, ObjectId first,
        std::span<const ScriptRule> rules, std::vector<ScriptFields>& updated);
    template<class Edit> void changeScriptFields(Revision expected, std::span<const Edit> edits);
    void commit(Entry action);
    void execute(const Entry& action, bool forward);
    void validateBodyChanges(std::span<const BodyChange> edits,bool forward) const;
    void indexReferences(uint32_t slot) noexcept;
    void indexActor(uint32_t slot) noexcept;
    void rebuildIndices() noexcept;
    void shiftIndex(const SlotSet& rows, bool inserting) noexcept;
    void changeGroup(const Entry& action, bool adding);
    void replaceRows(const Entry& action,bool forward);
    void changeRows(const Entry& action, bool inserting, const SlotSet& rows);
    OutlineRange changeMembership(const Entry& action, bool inserting);
};

// A retired level can outlive the source load and the original session.
// Release its graph before releasing the allocator that backs it.
class Session::RetiredWorld final {
public:
    RetiredWorld() = default;
    RetiredWorld(const RetiredWorld&) = delete;
    RetiredWorld& operator=(const RetiredWorld&) = delete;
    bool empty() const noexcept { return !simulation; }
private:
    friend class Session;
    std::shared_ptr<std::pmr::memory_resource> graphStorage;
    std::unique_ptr<TransformGraph> simulation;
    std::unique_ptr<PlayDisplay> display;
    std::vector<Object> objects;
};

} // namespace cosmic::scene

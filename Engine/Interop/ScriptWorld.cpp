#include "ScriptWorld.hpp"
#include "PoolRule.hpp"
#include <Core/Telemetry.hpp>
#include "FieldBridge.h"
#include <Core/Utf8.h>
#include <Scene/PoseStream.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <stdexcept>
#include <thread>

namespace cosmic::managed {
static_assert(sizeof(CosmicCallbackMetrics)==120 && offsetof(CosmicCallbackMetrics,slowPhase)==80);
static_assert(sizeof(CosmicTickSample)==200 && offsetof(CosmicTickSample,callbacks)==80);
static_assert(sizeof(CosmicStartup)==16 && offsetof(CosmicCall,startup)==192);
static_assert(sizeof(CosmicCall) == 200 && sizeof(CosmicInput) == 8);
static_assert(sizeof(CosmicPoolRule)==16 && sizeof(CosmicSpawnEntry)==16 && sizeof(CosmicSpawnTable)==24);
static_assert(offsetof(CosmicCall,spawns)==184 && offsetof(CosmicSpawnTable,count)==16);
static_assert(sizeof(CosmicRowVisibility)==2 && offsetof(CosmicCall,visibility)==176);
static_assert(scene::Session::hiddenSelf==COSMIC_HIDDEN_SELF && scene::Session::hiddenAncestor==COSMIC_HIDDEN_ANCESTOR);
static_assert(sizeof(CosmicRowUpdates)==16 && offsetof(CosmicCall,updates)==152);
static_assert(sizeof(CosmicScenePhysics)==40 && offsetof(CosmicCall,physics)==144);
static_assert(sizeof(CosmicInitialBody)==96 && offsetof(CosmicCall,bodies)==128);
static_assert(offsetof(CosmicCall,journal) == 112 && sizeof(CosmicJournal) == 16);
static_assert(sizeof(CosmicMatrix) == sizeof(glm::mat4) && sizeof(CosmicRow) == 136 && sizeof(CosmicBinding) == 16);
static_assert(LogRecord::categoryCapacity==COSMIC_LOG_CATEGORY && LogRecord::messageCapacity==COSMIC_LOG_MESSAGE);
static_assert(uint32_t(Severity::Info)==COSMIC_LOG_INFO && uint32_t(Severity::Warning)==COSMIC_LOG_WARNING &&
              uint32_t(Severity::Error)==COSMIC_LOG_ERROR);
static_assert(uint32_t(LogPhase::None)==COSMIC_LOG_GENERAL && uint32_t(LogPhase::Bind)==COSMIC_LOG_BIND &&
              uint32_t(LogPhase::Start)==COSMIC_LOG_START && uint32_t(LogPhase::Ready)==COSMIC_LOG_READY &&
              uint32_t(LogPhase::FixedUpdate)==COSMIC_LOG_FIXED && uint32_t(LogPhase::Stop)==COSMIC_LOG_STOP &&
              uint32_t(LogPhase::Dispose)==COSMIC_LOG_DISPOSE && uint32_t(LogPhase::Commit)==COSMIC_LOG_COMMIT &&
              uint32_t(LogPhase::Physics)==COSMIC_LOG_PHYSICS && uint32_t(LogPhase::AfterPhysics)==COSMIC_LOG_AFTER_PHYSICS &&
              uint32_t(LogPhase::GameUI)==COSMIC_LOG_GAME_UI);

// This token lives on the dispatch stack. Bindings, phase and object
// identity are host-owned. A writable script row cannot spoof its ID in
// the log. Logging cannot reenter the scene API or retain any user data.
struct ScriptWorld::Journal {
    ScriptWorld& owner;
    uint32_t phase;
    bool reported{};

    bool accepts(uint32_t stage) const noexcept {
        if (phase==0) return stage==COSMIC_LOG_BIND || stage==COSMIC_LOG_START || stage==COSMIC_LOG_READY ||
                             stage==COSMIC_LOG_PHYSICS || stage==COSMIC_LOG_GAME_UI;
        if (phase==1) return stage==COSMIC_LOG_FIXED || stage==COSMIC_LOG_PHYSICS ||
                             stage==COSMIC_LOG_AFTER_PHYSICS || stage==COSMIC_LOG_GAME_UI;
        return stage==COSMIC_LOG_STOP || stage==COSMIC_LOG_DISPOSE;
    }

    static int32_t write(void* ctx, uint32_t binding, uint32_t stage, uint32_t severity,
                         const char* text, uint32_t bytes, uint32_t flags) noexcept {
        constexpr auto allowed = uint32_t(COSMIC_LOG_TRUNCATED | COSMIC_LOG_FAILURE);
        if (!ctx || !text || bytes>COSMIC_LOG_MESSAGE || severity>COSMIC_LOG_ERROR ||
            (flags & ~allowed) || ((flags & COSMIC_LOG_FAILURE) && severity!=COSMIC_LOG_ERROR)) return 1;
        auto& sink = *static_cast<Journal*>(ctx);
        auto& world = sink.owner;
        const std::string_view message{text,bytes};
        if (!sink.accepts(stage) || !validUtf8(message)) return 1;
        LogSource source{world.generation,world.last.tick,0,0,LogPhase(stage),(flags & COSMIC_LOG_FAILURE)!=0};
        if (binding==UINT32_MAX) {
            if (!(flags & COSMIC_LOG_FAILURE)) return 1;
        } else if (binding&COSMIC_BODY_SOURCE) {
            const auto row=binding&~COSMIC_BODY_SOURCE;
            if (!(flags&COSMIC_LOG_FAILURE) || stage!=COSMIC_LOG_PHYSICS || row>=world.writable) return 1;
            const auto& object=world.session.document().objects[world.slots[row]];
            if (!object.body) return 1;
            source.object=object.transform.id;
        } else {
            if (binding>=world.bindings.size() || stage==COSMIC_LOG_DISPOSE) return 1;
            const auto& item = world.bindings[binding];
            const auto& graph = world.session.world();
            if (graph.generation()!=world.generation) return 1;
            source.object = graph.objectIds()[world.slots[item.row]];
            source.script = item.script;
        }
        try {
            world.log->write(Severity(severity),"script",message,source,(flags & COSMIC_LOG_TRUNCATED)!=0);
            if (flags & COSMIC_LOG_FAILURE) sink.reported = true;
            return 0;
        } catch (...) { return 1; }
    }

    void failure(LogPhase stage, std::string_view text, uint64_t object=0) noexcept {
        if (!owner.log || reported) return;
        try {
            owner.log->write(Severity::Error,"script",text,{owner.generation,owner.last.tick,object,0,stage,true});
        } catch (...) {} // Never replace a simulation failure with a reporting failure.
    }
};

std::vector<scene::PlayReserve> ScriptWorld::plan(const scene::Session& scene,
                                                  std::span<const CosmicPoolRule> rules) {
    std::vector<scene::PlayReserve> result;
    if (rules.empty()) return result;
    if (scene.playing() || rules.size()>scene::Document::maxObjects)
        throw std::invalid_argument("Invalid play reserve request");
    validatePoolRules(rules);
    const auto& objects=scene.document().objects;
    for (const auto slot : scene.playSlots()) {
        const auto capacity=templateCapacity(objects[slot],rules);
        if (capacity) result.push_back({scene.world().at(slot),capacity});
    }
    // Export plans the same reserves as a real launch, before creating any
    // script instances. Account for emitters on unscripted descendants too.
    auto particles=scene.particleBudget();
    if (particles.emitters) for (const auto& item:result) {
        if (scene.world().parent(item.root)) throw std::invalid_argument("A pool needs a unique root template");
        if (item.capacity>1) scene.world().visitSubtree(item.root,[&](uint32_t slot) {
            particles.reserve(objects[slot].particles.capacity(),item.capacity-1);
        });
    }
    return result;
}

ScriptWorld::ScriptWorld(scene::Session& scene, uint32_t limit, std::pmr::memory_resource& memory)
    : session(scene), storage(&memory), authored(scene.revision()), workerLimit(limit) {
    if (!limit || limit>64) throw std::invalid_argument("Invalid script worker limit");
}

ScriptWorld::ScriptWorld(scene::LevelLoad& prepared, uint32_t limit, std::pmr::memory_resource& memory,
                         std::stop_token cancel)
    : ScriptWorld(prepared.world(),limit,memory) {
    prepareRows(cancel);
}

ScriptWorld::ScriptWorld(scene::Session& scene, CosmicDispatch callback, void* user, uint32_t limit,
                         DiagnosticLog* diagnostics, std::span<const CosmicPoolRule> rules)
    : ScriptWorld(scene,limit,*std::pmr::get_default_resource()) {
    if (!callback || scene.playing()) throw std::invalid_argument("Invalid script host");
    dispatch=callback;
    context=user;
    log=diagnostics;
    reserves=plan(scene,rules);
    // Unexpanded scenes can prepare in the normal loading phase. A
    // template owner needs its own row for each copy, before any binding.
    if (reserves.empty()) prepareRows();
}

void ScriptWorld::prepareRows(std::stop_token cancel) {
    const auto check=[&] {
        if (cancel.stop_requested()) throw std::runtime_error("Script preparation cancelled");
    };
    check();
    const auto& scene=session;
    const auto& objects = session.document().objects;
    size_t bindingCount{}, fieldCount{}, plainBodies{};
    scene.playSlots(slots);
    check();
    for (auto slot : slots) {
        const auto& object = objects[slot];
        bindingCount += object.scripts.size();
        if (object.scripts.empty() && object.body) ++plainBodies;
        fieldCount += object.scriptFields.all().size();
    }
    check();
    bodies.reserve(scene.bodyCount());
    bindings.reserve(bindingCount);
    fields.reserve(fieldCount);
    writable = uint32_t(slots.size());
    edits.reserve(slots.size());
    displayEdits.reserve(slots.size()-plainBodies);
    // A single scripted parent can move the whole scene. Create the pool
    // at startup for large scripted worlds. Sparse edits leave it asleep.
    // Managed callbacks stay ordered on the thread advancing the world.
    const auto count = std::min(workerLimit,std::thread::hardware_concurrency());
    // With only independent roots, ordered script results publish on
    // this thread. Any later hierarchy change can still run serially.
    if (count > 1 && !slots.empty() && objects.size() >= 2048 && !scene.world().allRoots())
        workers = std::make_unique<WorkBatch>(count);
    // Resolve links once at play construction. Include only the referenced
    // targets, even when the document contains hundreds of thousands of
    // static objects. Script execution order stays independent of links.
    std::pmr::vector<uint32_t> rowForSlot{storage};
    const auto resolve = [&](scene::ObjectId id) {
        if (rowForSlot.empty()) {
            rowForSlot.resize(objects.size(),UINT32_MAX);
            for (uint32_t i = 0; i < writable; ++i) rowForSlot[slots[i]] = i;
        }
        const auto entity = scene.world().find(id);
        if (!entity) throw std::logic_error("Missing script target");
        auto& row = rowForSlot[entity.slot];
        if (row == UINT32_MAX) {
            row = uint32_t(slots.size());
            slots.push_back(entity.slot);
        }
        return row;
    };
    for (uint32_t row = 0; row < writable; ++row) {
        if (!(row&255)) check();
        const auto& object = objects[slots[row]];
        if (object.body) bodies.push_back({row,0,*object.body});
        for (auto id : object.scripts) {
            const auto overrides = object.scripts.size() == 1 || object.scriptFields.empty()
                ? object.scriptFields.all() : object.scriptFields.forScript(id);
            if (overrides.size()>UINT16_MAX) throw std::length_error("Too many script field overrides");
            bindings.push_back({id,row,uint16_t(overrides.size()),uint16_t(object.transform.parent!=0)});
            for (const auto& field : overrides) {
                auto value = writeField(field);
                if (value.kind == COSMIC_REFERENCE && value.value.reference.id)
                    value.value.reference.row = resolve(value.value.reference.id);
                fields.push_back(value);
            }
        }
    }
    // Small scenes stay linear. Pure script scenes may track writable
    // access even when every object has a binding. Only hierarchies need
    // a reverse map to include inherited changes on the next tick.
    const bool scriptOnly=writable>=256 && bodies.empty() && scene.playInstances().empty();
    if (scriptOnly || (plainBodies >= 64 && plainBodies*4 >= writable) ||
        (writable>=64 && !scene.playInstances().empty())) {
        changed.resize((writable+63u)/64);
        scripted.resize(changed.size());
        for (const auto& binding : bindings)
            scripted[binding.row/64] |= uint64_t{1} << (binding.row%64);
    }
    if (!scene.playInstances().empty()) {
        const auto members=scene.playMembership();
        membership.reserve(slots.size());
        for (auto slot : slots) membership.push_back(members[slot]);
        spawns.reserve(scene.playInstances().size());
        for (const auto& item : scene.playInstances()) {
            const auto row=resolve(scene.world().objectIds()[item.rootSlot]);
            if (row>=writable) throw std::logic_error("A play template has no script owner");
            spawns.push_back({item.prototype,row,item.ordinal});
        }
    }
    if (scriptOnly && !scene.world().allRoots()) {
        if (rowForSlot.empty()) {
            rowForSlot.resize(objects.size(),UINT32_MAX);
            for (uint32_t row=0; row<writable; ++row) rowForSlot[slots[row]]=row;
        }
        rowBySlot=std::move(rowForSlot);
    }
    check();
    rows.resize(slots.size());
    visibility.resize(slots.size());
    check();
}

namespace {
// Both worker preparation and normal callbacks take their data from
// the same graph columns. The owner never supplies a transform index.
struct InputColumns {
    std::span<const scene::ObjectId> ids;
    std::span<const glm::mat4> locals, worlds;
    std::span<const uint8_t> hidden;

    explicit InputColumns(const scene::Session& scene)
        : ids(scene.world().objectIds()), locals(scene.world().localMatrices()), worlds(scene.world().matrices()),
          hidden(scene.visibilityFlags()) {}

    void read(uint32_t slot, CosmicRow& pose, CosmicRowVisibility& display) const noexcept {
        pose={ids[slot],std::bit_cast<CosmicMatrix>(locals[slot]),std::bit_cast<CosmicMatrix>(worlds[slot])};
        display={hidden[slot],uint8_t(!(hidden[slot]&COSMIC_HIDDEN_SELF))};
    }
};
} // namespace

CosmicLevelInputs ScriptWorld::levelInputs(std::stop_token cancel) {
    if (dispatch || generation || !session.playing() || session.revision()!=authored)
        throw std::logic_error("No level startup data");
    const auto& graph=session.world();
    if (!preparedRows || graph.revision()!=rowRevision || session.visibilityRevision()!=displayRevision) {
        const InputColumns input(session);
        preparedRows=false;
        for (uint32_t i=0;i<slots.size();++i) {
            if (!(i&255) && cancel.stop_requested()) throw std::runtime_error("Script preparation cancelled");
            input.read(slots[i],rows[i],visibility[i]);
        }
        rowRevision=graph.revision();
        displayRevision=session.visibilityRevision();
        preparedRows=true;
    }
    CosmicSpawnTable table{};
    if (!spawns.empty()) table={spawns.data(),membership.data(),uint32_t(spawns.size()),0};
    return {graph.generation(),rows.data(),visibility.data(),bindings.data(),fields.data(),bodies.data(),
            session.document().physics ? &session.document().physics->get() : nullptr,table,
            uint32_t(slots.size()),uint32_t(bindings.size()),uint32_t(fields.size()),uint32_t(bodies.size()),
            changed.empty() ? 0u : writable,0};
}

void ScriptWorld::activate(CosmicDispatch callback, void* user, DiagnosticLog& diagnostics, uint64_t held) {
    if (!callback || dispatch || !session.playing() || session.revision()!=authored)
        throw std::logic_error("No matching prepared script session");
    dispatch=callback;
    context=user;
    log=&diagnostics;
    startPrepared(held);
}

void ScriptWorld::start() {
    if (!dispatch) throw std::logic_error("Missing script host");
    session.enterPlay(authored,reserves);
    if (!reserves.empty()) {
        try { prepareRows(); }
        catch (...) {
            // No dispatch has happened. In particular there is no CLR
            // state for stop to release if allocating a row fails.
            session.leavePlay(session.revision());
            throw;
        }
    }
    startPrepared(0);
}

void ScriptWorld::startPrepared(uint64_t held) {
    generation = session.world().generation();
    last = {0,0,1.0/120};
    previousButtons = held;
    try {
        invoke(0,{});
        // The script instances own their settings after binding.
        decltype(fields){storage}.swap(fields);
        decltype(bodies){storage}.swap(bodies);
        std::vector<scene::PlayReserve>{}.swap(reserves);
        decltype(spawns){storage}.swap(spawns);
        decltype(membership){storage}.swap(membership);
    }
    catch (...) {
        try { stop(); } catch (...) {} // Keep the original initialization error.
        throw;
    }
}

void ScriptWorld::fixedUpdate(FixedTime time, CosmicInput input, ActionSample buttons, CosmicTickSample* sample) {
    if (!generation || time.tick != last.tick+1 || time.deltaSeconds != 1.0/120)
        throw std::logic_error("Invalid script tick sequence");
    last = time;
    const auto actions = ActionState::advance(previousButtons,buttons);
    previousButtons = actions.held;
    auto observation = trace::current();
    observation.ids.world = generation;
    observation.ids.tick = time.tick;
    trace::Binding binding(observation);
    trace::Span gameplayTrace(trace::Kind::Gameplay);
    // Detailed tracing can reuse an existing tick capture or request just
    // the phase metrics for this tick without enabling per-script timers.
    const auto key = trace::ticket();
    if (!key) {
        invoke(1,input,actions,sample);
        session.finishTick(time.tick);
        return;
    }
    CosmicTickSample temporary{};
    if (!sample) {
        temporary.mode = COSMIC_PROFILE_PHASES;
        sample = &temporary;
    }
    invoke(1,input,actions,sample);
    session.finishTick(time.tick);
    if (sample->callbacks.flags & COSMIC_PROFILE_MANAGED)
        observation.recorder->resolve(key,trace::Kind::ManagedAllocation,sample->callbacks.managedBytes);
}

void ScriptWorld::stop(scene::Session::RetiredWorld* retired) {
    if (!generation || generation != session.world().generation())
        throw std::logic_error("No matching script session");
    try { invoke(2,{}); }
    catch (...) {
        generation = 0;
        session.leavePlay(session.revision(),retired);
        throw;
    }
    generation = 0;
    session.leavePlay(session.revision(),retired);
}

namespace {
// Mark the current stage before executing it. If a callback or pose
// validation throws, the destructor closes just that interval and leaves
// the failure stage in the sample. With profiling off no timer is read.
class TickTimer final {
    using Clock = std::chrono::steady_clock;
    CosmicTickSample* sample;
    Clock::time_point last{};
    uint64_t* elapsed{};

    void close() noexcept {
        const auto now=Clock::now();
        *elapsed=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(now-last).count());
        last=now;
    }
public:
    explicit TickTimer(CosmicTickSample* record) noexcept : sample(record) {
        if (sample) {
            sample->failedStage=COSMIC_STAGE_PREPARE;
            elapsed=&sample->prepareNs;
            last=Clock::now();
        }
    }

    void mark(uint32_t stage, uint64_t& duration) noexcept {
        close();
        sample->failedStage=stage;
        elapsed=&duration;
    }

    void complete() noexcept {
        if (sample) sample->failedStage=COSMIC_STAGE_COMPLETE;
    }

    ~TickTimer() { if (elapsed) close(); }
};
} // namespace

void ScriptWorld::invoke(uint32_t phase, CosmicInput input, ActionState buttons, CosmicTickSample* sample) {
    TickTimer timer(sample);
    if (sample) {
        sample->generation=generation;
        sample->tick=last.tick;
        sample->rows=uint32_t(slots.size());
        sample->bindings=uint32_t(bindings.size());
    }
    const auto& graph = session.world();
    if (generation != graph.generation()) throw std::logic_error("Stale script generation");
    // The owner has already advanced the fixed clock and input edges.
    // An observed tick still crosses the ABI and reports its real costs.
    if (phase==1 && idleFixed && !sample) return;
    if (phase==2 && stopHeader) {
        Journal journal{*this,phase};
        CosmicCall final{};
        final.version=COSMIC_SCRIPT_VERSION;
        final.phase=phase;
        final.generation=generation;
        final.tick=last.tick;
        final.seconds=last.seconds;
        final.delta=last.deltaSeconds;
        if (log) final.journal={&journal,Journal::write};
        if (dispatch(context,&final)) {
            journal.failure(LogPhase::Stop,"Script batch failed");
            throw std::runtime_error("Managed script callback failed");
        }
        return;
    }
    auto confirm=[&](Journal& journal) {
        if (sample) timer.mark(COSMIC_STAGE_CHECKPOINT,sample->checkpointNs);
        // Do this even on a tick with no pose edits. Never pass any
        // borrowed data or let the observer submit a second batch.
        CosmicCall confirmed{};
        confirmed.version=COSMIC_SCRIPT_VERSION;
        confirmed.phase=COSMIC_COMMITTED;
        confirmed.generation=generation;
        confirmed.tick=last.tick;
        confirmed.seconds=last.seconds;
        confirmed.delta=last.deltaSeconds;
        if (dispatch(context,&confirmed)) {
            journal.failure(LogPhase::Commit,"Post-commit notification failed");
            throw std::runtime_error("Managed commit notification failed");
        }
    };
    if (phase == 1 && slots.empty()) {
        if (everyCommit) {
            Journal journal{*this,phase};
            confirm(journal);
        }
        timer.complete();
        return;
    }
    const InputColumns columns(session);
    const auto ids=columns.ids;
    const auto locals=columns.locals;
    const auto hidden=columns.hidden;
    const auto refresh = [&](uint32_t row) {
        columns.read(slots[row],rows[row],visibility[row]);
    };
    // Visit in stable row order. A full word stays linear during large
    // bursts. The mandatory set is empty for tracked script writes.
    const auto visit = [&]<bool includeScripts=true>(auto&& function,uint32_t first=0,uint32_t end=UINT32_MAX) {
        end=std::min(end,uint32_t(changed.size()));
        for (auto i=first; i<end; ++i) {
            uint64_t mask = changed[i];
            if constexpr (includeScripts) mask |= scripted[i];
            if (mask==UINT64_MAX) {
                for (uint32_t j=0; j<64; ++j) function(i*64+j);
            } else {
                while (mask) {
                    function(i*64+std::countr_zero(mask));
                    mask &= mask-1;
                }
            }
        }
    };
    const bool selective = phase==1 && tracking;
    // A native client may edit or reparent the play graph between ticks.
    // Once that happens, continue to refresh the entire input because a
    // previously independent root may now inherit its parent's motion.
    if (selective && graph.revision()!=rowRevision) reuseRows=false;
    // Visibility can also change independently between ticks. Refresh once
    // in that case, including body roots that have no pending motion.
    const auto previousDisplay=session.visibilityRevision();
    if (selective && reuseRows && last.tick>1 && displayRevision==previousDisplay) {
        if (sample) sample->sparse=1;
        // Workers only copy disjoint input rows. The caller joins them
        // before clearing the mask or running any script callbacks.
        const bool parallel=[&] {
            if (!workers || tracking!=COSMIC_TRACK_SCRIPTS || writable<4096) return false;
            uint32_t touched{};
            for (auto mask : changed) {
                touched+=std::popcount(mask);
                if (touched>=4096) return true;
            }
            return false;
        }();
        if (parallel) {
            constexpr uint32_t words=16;
            workers->run((changed.size()+words-1)/words,[&](size_t block) {
                const auto first=uint32_t(block*words);
                visit.template operator()<false>(refresh,first,first+words);
            });
        } else visit(refresh);
        for (uint32_t row=writable; row<slots.size(); ++row) refresh(row);
    } else if (phase!=0 || !preparedRows || rowRevision!=graph.revision() || displayRevision!=previousDisplay) {
        for (uint32_t row=0; row<slots.size(); ++row) refresh(row);
    }
    const bool offer = phase==0 && !changed.empty();
    if (selective || offer) std::fill(changed.begin(),changed.end(),0);
    CosmicStartup startup{offer ? changed.data() : nullptr,writable,0};
    CosmicRowUpdates updates{selective ? changed.data() : nullptr,writable,selective ? tracking : 0u};
    const auto before = graph.revision();
    // A throwing or rejected dispatch can leave arbitrary mask contents.
    // Never consume those bits on a later tick, even during recovery.
    const bool reusable = reuseRows;
    reuseRows = false;
    Journal journal{*this,phase};
    const CosmicSpawnTable table{spawns.data(),membership.data(),uint32_t(spawns.size()),0};
    const CosmicCall call{COSMIC_SCRIPT_VERSION,phase,generation,last.tick,last.seconds,last.deltaSeconds,
                          uint32_t(slots.size()),uint32_t(bindings.size()),rows.data(),bindings.data(),input,
                          phase == 0 ? fields.data() : nullptr,phase == 0 ? uint32_t(fields.size()) : 0u,0,
                          buttons.held,buttons.pressed,buttons.released,
                          log ? CosmicJournal{&journal,Journal::write} : CosmicJournal{},
                          phase==0 && !bodies.empty() ? bodies.data() : nullptr,
                          phase==0 ? uint32_t(bodies.size()) : 0u,0,
                          phase==0 && session.document().physics ? &session.document().physics->get() : nullptr,
                          offer || selective ? &updates : nullptr, sample ? &sample->callbacks : nullptr,
                          sample ? sample->mode : 0u,0,phase==2 ? nullptr : visibility.data(),
                          !phase && !spawns.empty() ? &table : nullptr,phase==0 ? &startup : nullptr};
    if (sample) timer.mark(COSMIC_STAGE_DISPATCH,sample->dispatchNs);
    const auto result=[&] {
        Gameplay::Activation active(gameplay,phase!=2,slots,writable,bindings,rows,visibility,changed,workers,workerLimit,last.tick);
        return dispatch(context,&call);
    }();
    const bool notify=phase==1 && result==COSMIC_NOTIFY_COMMIT;
    if (result && !notify) {
        journal.failure(phase==0 ? LogPhase::Start : phase==1 ? LogPhase::FixedUpdate : LogPhase::Stop,
                        "Script batch failed");
        throw std::runtime_error("Managed script callback failed");
    }
    if (phase == 2) return;
    if (sample) timer.mark(COSMIC_STAGE_COMMIT,sample->commitNs);
    if (generation != session.world().generation()) throw std::logic_error("Changed script generation");
    const bool sparseStart=phase==0 && (startup.flags&COSMIC_START_WRITES);
    if (phase==0) {
        constexpr auto valid=uint32_t(COSMIC_START_WRITES | COSMIC_STOP_HEADER | COSMIC_EVERY_COMMIT | COSMIC_IDLE_FIXED);
        const bool idle=(startup.flags&COSMIC_IDLE_FIXED)!=0;
        if (startup.rows!=writable || (startup.flags & ~valid) ||
            (idle && (!(startup.flags&COSMIC_STOP_HEADER) || (startup.flags&COSMIC_EVERY_COMMIT) ||
                      !bodies.empty() || !spawns.empty())) ||
            startup.words!=(offer ? changed.data() : nullptr) || (sparseStart && !offer) ||
            (offer && writable%64 && (changed.back()>>(writable%64)))) {
            journal.failure(LogPhase::Commit,"Invalid startup tracking");
            throw std::runtime_error("Invalid startup tracking");
        }
        stopHeader=(startup.flags&COSMIC_STOP_HEADER)!=0;
        everyCommit=(startup.flags&COSMIC_EVERY_COMMIT)!=0;
        idleFixed=idle;
    }
    if ((offer && (updates.words || updates.rows!=writable || updates.enabled>COSMIC_TRACK_SCRIPTS ||
                   (updates.enabled==COSMIC_TRACK_POOLS && spawns.empty()) ||
                   (updates.enabled==COSMIC_TRACK_SCRIPTS && (!spawns.empty() || !bodies.empty())))) ||
        (selective && (updates.words!=changed.data() || updates.rows!=writable || updates.enabled!=tracking ||
                       (writable%64 && (changed.back()>>(writable%64)))))) {
        journal.failure(LogPhase::Commit,"Invalid script write mask");
        throw std::runtime_error("Invalid script write mask");
    }
    if (offer) {
        tracking=updates.enabled;
        if (tracking==COSMIC_TRACK_SCRIPTS) {
            std::fill(scripted.begin(),scripted.end(),0);
        } else if (tracking==COSMIC_TRACK_POOLS) {
            // Frozen membership lasts the whole play. Script owners outside
            // pools stay in the mandatory mask. Members come from the
            // active/transition words supplied by the dispatcher.
            for (uint32_t row=0; row<writable; ++row)
                if (membership[row]!=scene::Session::ordinarySlot)
                    scripted[row/64]&=~(uint64_t{1}<<(row%64));
        }
    }
    const bool trustedRows = tracking && (offer || reusable) && graph.revision()==before &&
                             previousDisplay==session.visibilityRevision();
    // An initially flat script-only scene gains inherited change tracking
    // on its first live reparent. Build the map before publishing edits.
    if (trustedRows && tracking==COSMIC_TRACK_SCRIPTS && gameplay.reparents() && rowBySlot.empty()) {
        rowBySlot.resize(graph.size(),UINT32_MAX);
        for (uint32_t row=0;row<writable;++row) rowBySlot[slots[row]]=row;
    }
    // Resolve every write against the host mapping. Never use a callback's
    // copy of the object ID, hidden flags or binding to grant write access.
    edits.clear();
    displayEdits.clear();
    const auto collect = [&](uint32_t row) {
        const auto slot = slots[row];
        const auto proposed=std::bit_cast<glm::mat4>(rows[row].local);
        if (!gameplay.empty() && (gameplay.parent(slot) || gameplay.worldPose(slot)))
            edits.push_back({{generation,slot},proposed,gameplay.parent(slot)});
        else if (!scene::PoseStream::equal(locals[slot],proposed))
            edits.push_back({{generation,slot},proposed,{}});
        const auto show=visibility[row].localVisible;
        if (show!=uint8_t(!(hidden[slot]&COSMIC_HIDDEN_SELF))) {
            if (show>1 || (session.document().objects[slot].scripts.empty() && !gameplay.visibilityWrite(slot))) {
                journal.failure(LogPhase::Commit,"Invalid script visibility",ids[slot]);
                throw std::invalid_argument("Invalid script visibility");
            }
            displayEdits.push_back({{generation,slot},show!=0});
        }
    };
    // Only the native slot map chooses destinations. At high write density
    // use the row buffer directly. Mixed visibility and pose edits still
    // need the ordinary transaction, including visibility validation.
    const bool useStream=[&] {
        if (!selective || !trustedRows || !gameplay.empty() || tracking!=COSMIC_TRACK_SCRIPTS ||
            rowBySlot.empty() || writable<4096 || graph.revision()==UINT64_MAX ||
            previousDisplay==UINT64_MAX) return false;
        uint32_t touched{};
        for (auto mask : changed) touched+=std::popcount(mask);
        if (touched<graph.size()/8) return false;
        bool same=true;
        visit([&](uint32_t row) {
            same &= visibility[row].localVisible==uint8_t(!(hidden[slots[row]]&COSMIC_HIDDEN_SELF));
        });
        return same;
    }();
    uint32_t poseChanges{};
    if (!useStream) {
        if (selective) visit(collect);
        else if (sparseStart) visit.operator()<false>(collect);
        else for (uint32_t row=0; row<writable; ++row) collect(row);
    }
    try {
        if (useStream) {
            const scene::PoseStream poses{rowBySlot,changed,std::as_bytes(std::span(rows)),
                sizeof(CosmicRow),offsetof(CosmicRow,local),writable};
            poseChanges=poses.apply(session,generation,workers.get());
        } else {
            if (!gameplay.empty()) gameplay.append(edits,displayEdits);
            poseChanges=uint32_t(edits.size());
            if (poseChanges || !displayEdits.empty() || !gameplay.components().empty())
                session.simulate(edits,workers.get(),displayEdits,gameplay.components(),last.tick);
        }
    } catch (const std::exception& error) {
        // The rejected graph is unchanged. Recover the exact edit count
        // and a sole offending owner for the same diagnostics as sparse play.
        if (useStream) visit(collect);
        if (sample) sample->changes=uint32_t(edits.size());
        journal.failure(LogPhase::Commit,error.what(),edits.size()==1 ? ids[edits[0].entity.slot] : 0);
        throw;
    }
    if (sample) sample->changes=poseChanges;
    // Record inherited changes only after validating and publishing the
    // entire write set. A changed ancestor can move or hide a script
    // without that script ever asking for writable access. The graph's
    // last change list survives an empty edit, so check both revisions.
    if (trustedRows && tracking==COSMIC_TRACK_SCRIPTS && !rowBySlot.empty()) {
        const auto mark = [&](std::span<const uint32_t> affected) {
            if (affected.size()>=writable) {
                std::fill(changed.begin(),changed.end(),UINT64_MAX);
                if (writable%64) changed.back()=(uint64_t{1}<<(writable%64))-1;
                return;
            }
            for (auto slot : affected) {
                const auto row=rowBySlot[slot];
                if (row<writable) changed[row/64]|=uint64_t{1}<<(row%64);
            }
        };
        if (graph.revision()!=before && (!gameplay.empty() || graph.affected().size()>poseChanges))
            mark(graph.affected());
        if (session.visibilityRevision()!=previousDisplay)
            mark(session.visibilityChanges());
    }
    reuseRows=trustedRows;
    rowRevision=graph.revision();
    displayRevision=session.visibilityRevision();
    if (notify || (phase==1 && everyCommit)) confirm(journal);
    timer.complete();
}

} // namespace cosmic::managed

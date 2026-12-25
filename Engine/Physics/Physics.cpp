#include "Physics.h"
#include "Collision.hpp"
#include "Assembly.hpp"
#include "SphereBox.hpp"
#include "ShapeQueries.hpp"
#include "StepBuffers.hpp"
#include "CapsuleMotion.hpp"
#include "SweptSensors.hpp"

#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>

#include <array>
#include <bit>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <numeric>
#include <span>

namespace cosmic::physics {

thread_local char error[512]{};
thread_local uint64_t errorObject{};
thread_local uint32_t errorCommand{UINT32_MAX};
thread_local CosmicPhysicsBudgetInfo errorBudget{};

template<class Operation>
int32_t checked(Operation&& op) noexcept {
    error[0] = 0;
    errorObject = 0;
    errorCommand = UINT32_MAX;
    errorBudget = {};
    try { op(); return COSMIC_PHYSICS_OK; }
    catch (const Failure& failure) {
        errorObject = failure.object;
        if (failure.object)
            std::snprintf(error,sizeof(error),"Object %llu. %s",static_cast<unsigned long long>(failure.object),failure.text);
        else std::snprintf(error,sizeof(error),"%s",failure.text);
        errorBudget=failure.budget;
        if (errorBudget.exhausted) {
            const size_t size=std::strlen(error);
            const auto tick=static_cast<unsigned long long>(errorBudget.tick);
            const auto needed=static_cast<unsigned long long>(errorBudget.required);
            const auto* state=errorBudget.terminal ? " World stopped." : "";
            if (needed)
                std::snprintf(error+size,sizeof(error)-size,". Tick %llu. Capacity %u, needed at least %llu.%s",
                              tick,errorBudget.capacity,needed,state);
            else
                std::snprintf(error+size,sizeof(error)-size,". Tick %llu. Capacity %u.%s",
                              tick,errorBudget.capacity,state);
        }
        return failure.code;
    }
    catch (const std::exception& failure) { std::snprintf(error,sizeof(error),"%s",failure.what()); }
    catch (...) { std::snprintf(error,sizeof(error),"Unknown physics error"); }
    return COSMIC_PHYSICS_FAILED;
}

void trace(const char* format, ...) {
    va_list arguments;
    va_start(arguments,format);
    std::vfprintf(stderr,format,arguments);
    va_end(arguments);
    std::fputc('\n',stderr);
}

#ifdef COSMIC_PHYSICS_PROBE
void instrumentAllocator();
#endif

// Jolt's type registration belongs to the module, not an individual
// world. Worlds can overlap. No per-world thread is stored in this object.
struct Runtime {
    std::atomic<uint64_t> next{1};
    Runtime() {
        JPH::RegisterDefaultAllocator();
#ifdef COSMIC_PHYSICS_PROBE
        instrumentAllocator();
#endif
        StepBuffers::install();
        JPH::Trace = trace;
#ifdef JPH_ENABLE_ASSERTS
        JPH::AssertFailed = [](const char* test, const char* message, const char* file, JPH::uint line) {
            trace("Jolt assertion at %s(%u). %s %s",file,line,test,message ? message : "");
            return true;
        };
#endif
        auto factory = std::make_unique<JPH::Factory>();
        JPH::Factory::sInstance = factory.get();
        try {
            JPH::RegisterTypes();
            installSphereBox();
        }
        catch (...) { JPH::Factory::sInstance = nullptr; throw; }
        factory.release();
    }
    ~Runtime() {
        JPH::UnregisterTypes();
        delete JPH::Factory::sInstance;
        JPH::Factory::sInstance = nullptr;
    }
    static uint64_t issue() {
        static Runtime runtime;
        auto id = runtime.next.load(std::memory_order_relaxed);
        for (;;) {
            if (id == UINT64_MAX) throw Failure{COSMIC_PHYSICS_FAILED,"Physics world identities exhausted"};
            if (runtime.next.compare_exchange_weak(id,id+1,std::memory_order_relaxed)) return id;
        }
    }
};

// Jolt orders these calls through task dependencies. The fixed allocator
// alone terminates on exhaustion. Fall back explicitly and surface both
// the peak and the cumulative number of fallback requests.
class Scratch final : public JPH::TempAllocator {
    JPH::TempAllocatorImpl arena;
    JPH::TempAllocatorMalloc extra;
public:
    uint64_t fallbacks{};
    uint32_t peak{};
    explicit Scratch(uint32_t size) : arena(size) {}
    void* Allocate(JPH::uint size) override {
        if (!arena.CanAllocate(size)) {
            ++fallbacks;
            return extra.Allocate(size);
        }
        auto memory = arena.Allocate(size);
        peak = std::max(peak,uint32_t(arena.GetUsage()));
        return memory;
    }
    void Free(void* memory, JPH::uint size) override {
        if (!memory) return;
        if (arena.OwnsMemory(memory)) arena.Free(memory,size);
        else extra.Free(memory,size);
    }
    bool empty() const { return arena.IsEmpty(); }
};

std::unique_ptr<JPH::JobSystem> jobs(uint32_t workers, StepBuffers& buffers) {
    if (workers == 1) {
        auto system = std::make_unique<JPH::JobSystemSingleThreaded>(JPH::cMaxPhysicsJobs);
        // Single-threaded queues allocate the job page lazily. Request it
        // here while opening the world, before the first simulation tick.
        system->CreateJob("Initialize",JPH::Color::sBlack,[] {},0);
        return system;
    }
    auto system = std::make_unique<JPH::JobSystemThreadPool>();
    system->SetThreadInitFunction([&buffers](int) { buffers.enterWorker(); });
    system->SetThreadExitFunction([](int) { StepBuffers::leaveWorker(); });
    system->Init(JPH::cMaxPhysicsJobs,JPH::cMaxPhysicsBarriers,int(workers)-1);
    return system;
}

JPH::RefConst<JPH::Shape> shape(const CosmicBody& desc) {
    const auto size = desc.size;
    if (desc.shape == COSMIC_BOX) {
        return new JPH::BoxShape(vector(size),boxBevel(size));
    }
    if (desc.shape == COSMIC_SPHERE) return new JPH::SphereShape(size.x);
    return new JPH::CapsuleShape(size.y,size.x);
}

// Bodies own their material, sensor, motion and identity. The primitive
// shapes only contain immutable geometry, so equal shapes may share one
// reference inside a world. Bound the scratch space even on scenes with
// a different size on every object. A collision simply replaces an entry.
class PrimitiveCache final {
    struct Entry {
        uint32_t type{};
        CosmicVector3 size{};
        JPH::RefConst<JPH::Shape> value;
    };
    std::array<Entry,64> entries{};
public:
    const JPH::Shape* find(const CosmicBody& desc) {
        const auto size = desc.size;
        const uint32_t hash = std::bit_cast<uint32_t>(size.x) ^
                              std::rotl(std::bit_cast<uint32_t>(size.y),11) ^
                              std::rotl(std::bit_cast<uint32_t>(size.z),22) ^ desc.shape;
        auto& entry = entries[(hash*0x9E3779B9u)>>26];
        if (!entry.value || entry.type != desc.shape || entry.size.x != size.x ||
            entry.size.y != size.y || entry.size.z != size.z) {
            entry.type = desc.shape;
            entry.size = size;
            entry.value = shape(desc);
        }
        return entry.value;
    }
};

JPH::BodyCreationSettings definition(const CosmicBody& b,PrimitiveCache& shapes,const Layers& layers) {
    constexpr JPH::EMotionType motions[]{JPH::EMotionType::Static,JPH::EMotionType::Kinematic,JPH::EMotionType::Dynamic};
    JPH::RefConst<JPH::Shape> complex;
    if (b.shape>COSMIC_CAPSULE) complex=buildGeometry(b,shapes);
    const auto* geometry=complex ? complex.GetPtr() : shapes.find(b);
    JPH::BodyCreationSettings s(geometry,vector(b.position),rotation(b.rotation),motions[b.motion],layers.encode(b));
    s.mUserData = b.object;
    s.mFriction = b.friction;
    s.mRestitution = b.restitution;
    s.mIsSensor = (b.flags & COSMIC_SENSOR) != 0;
    s.mCollideKinematicVsNonDynamic = b.motion == COSMIC_KINEMATIC;
    s.mMaxLinearVelocity = maxLinear;
    s.mMaxAngularVelocity = maxAngular;
    if (b.motion == COSMIC_DYNAMIC) {
        s.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        s.mMassPropertiesOverride.mMass = b.mass;
        s.mLinearVelocity = vector(b.linear);
        s.mAngularVelocity = vector(b.angular);
        s.mLinearDamping = b.linearDamping;
        s.mAngularDamping = b.angularDamping;
        s.mGravityFactor = b.gravityFactor;
        s.mAllowSleeping = !(b.flags & COSMIC_NO_SLEEP);
        if ((b.flags & COSMIC_CONTINUOUS) && !s.mIsSensor) s.mMotionQuality = JPH::EMotionQuality::LinearCast;
        if (b.flags & COSMIC_LOCK_ROTATION)
            s.mAllowedDOFs = JPH::EAllowedDOFs::TranslationX | JPH::EAllowedDOFs::TranslationY | JPH::EAllowedDOFs::TranslationZ;
    }
    return s;
}

enum class Pending : uint8_t { None, Motion, Suspend, Resume, Drive, Restore, RestoreMotion, Release };
struct Slot {
    JPH::Body* body{};
    uint32_t flags{};
    bool dynamic{};
    Pending pending{};
    // Only read while validating this batch. The caller owns the commands.
    const CosmicPhysicsCommand* placement{};
    void clear() { pending=Pending::None; placement=nullptr; }
};

// A shape can overlap many edits in the same tick. Gather each sleeping
// neighbour just once. The ID order below is independent of query order.
class Neighbours final : public JPH::CollideShapeBodyCollector {
    const JPH::PhysicsSystem& solver;
    std::vector<uint64_t> found;
    static uint64_t bit(const JPH::BodyID& id) { return uint64_t{1} << (id.GetIndex()%64); }
public:
    std::vector<JPH::BodyID> ids;
    Neighbours(const JPH::PhysicsSystem& system, uint32_t capacity) :
        solver(system), found((capacity+63)/64) {}

    void AddHit(const JPH::BodyID& id) override {
        auto& bits = found[id.GetIndex()/64];
        if ((bits & bit(id)) || solver.GetBodyLockInterfaceNoLock().TryGetBody(id)->IsActive()) return;
        bits |= bit(id);
        ids.push_back(id);
    }
    void wake(JPH::BodyInterface& bodies) {
        if (ids.empty()) return;
        std::sort(ids.begin(),ids.end());
        bodies.ActivateBodies(ids.data(),int(ids.size()));
        for (auto id : ids) found[id.GetIndex()/64] = 0;
        ids.clear();
    }
};

// The pinned broad phase allows roughly 4/3 nodes per configured body.
// During recycling an older tree can coexist with both a batch insert
// and a rebuild. Budget two nodes per registered slot plus room for
// layer roots. Never create extra bodies or expose these as user slots.
constexpr uint32_t capacityFor(uint32_t count) { return count + (count+1)/2 + 16; }

class Simulation {
    CosmicPhysicsSettings settings;
    Layers layers;
    Contacts contacts;
    Scratch scratch;
    StepBuffers buffers;  // outlives the solver and all of its worker threads
    StepBuffers::BodyStore fixed, moving;
    std::unique_ptr<JPH::JobSystem> pool;
    JPH::PhysicsSystem solver;
    std::vector<Slot> slots;
    JointTable joints;
    SweptSensors sensors;
    bool refreshJoints{};
    Neighbours nearby;
    std::vector<JPH::BodyID> batch;
    uint32_t presentMovers{}, retired{};
    // Scratch in two disjoint phases. Membership command offsets before
    // Update, then body indices for the immediate step_delta copy. Neither
    // the frame nor any subsequent query retains this list.
    std::vector<uint32_t> changed;
    std::vector<uint32_t> kinematic;
    std::vector<CosmicBodyPose> poses;
    bool failed{};

    // The per-world mutex excludes mutation during Update. Bodies keep
    // stable storage until close, including while outside the broad phase.
    void sample(uint32_t index) {
        const auto& body = *slots[index].body;
        auto& dst = poses[index];
        dst = {body.GetUserData(),unpack(body.GetPosition()),unpack(body.GetRotation()),
               unpack(body.GetLinearVelocity()),unpack(body.GetAngularVelocity()),
               uint16_t(body.IsActive()),uint16_t(!body.IsInBroadPhase())};
        if (!bounded(dst.position,100000) || !unit(dst.rotation) ||
            !bounded(dst.linear,1.0e8f) || !bounded(dst.angular,1.0e8f))
            throw Failure{COSMIC_PHYSICS_FAILED,"Solver produced an invalid or out-of-range pose",dst.object};
    }

    // Validate a shadow state in the original slot, without copying or
    // clearing a world-sized table per step. Record a command only after
    // all its checks pass. On rejection clear just the validated prefix.
    void validateCommand(const CosmicPhysicsCommand& c) {
        require(c.slot < slots.size(),"Unknown physics body slot");
        auto& entry = slots[c.slot];
        const auto& body = *entry.body;
        const auto id = body.GetUserData();
        if (c.op == COSMIC_SUSPEND || c.op == COSMIC_RESUME) {
            require(entry.pending == Pending::None,"A membership change must be the first command on the body",id);
            const bool suspend = c.op == COSMIC_SUSPEND;
            require(suspend == body.IsInBroadPhase(),"Body is already in the requested state",id);
            require(bounded(c.value,100000) && unit(c.rotation),"Invalid body placement",id);
            entry.pending = suspend ? Pending::Suspend : Pending::Resume;
            entry.placement = &c;
            return;
        }
        require(entry.pending != Pending::Suspend &&
                (entry.placement || body.IsInBroadPhase()),"Body is suspended",id);
        if (c.op == COSMIC_RESTORE_DRIVE || c.op==COSMIC_RESTORE_MOTION) {
            require(entry.dynamic && entry.pending==Pending::Resume,
                    "Restore velocities immediately after resuming a dynamic body",id);
            const CosmicVector3 angular{c.rotation.x,c.rotation.y,c.rotation.z};
            require(speed(c.value,maxLinear) && speed(angular,maxAngular) && c.rotation.w==0 &&
                    (!(entry.flags&COSMIC_LOCK_ROTATION) || cosmic::body::stationary(angular)),"Invalid saved velocity",id);
            entry.pending=c.op==COSMIC_RESTORE_DRIVE ? Pending::Restore : Pending::RestoreMotion;
            return;
        }
        if (c.op == COSMIC_RELEASE_DYNAMIC) {
            require(entry.dynamic && ((entry.pending==Pending::None && body.IsKinematic()) ||
                    entry.pending==Pending::Restore),"Release a driven dynamic slot before applying other commands",id);
            require(cosmic::body::stationary(c.value) && c.rotation.x==0 && c.rotation.y==0 &&
                    c.rotation.z==0 && c.rotation.w==0,"A drive release takes no target",id);
            entry.pending=Pending::Release;
            return;
        }
        if (c.op == COSMIC_KINEMATIC_TARGET || c.op==COSMIC_DRIVE_KINEMATIC) {
            const bool drive=c.op==COSMIC_DRIVE_KINEMATIC;
            if (drive) {
                require(entry.dynamic && (entry.pending==Pending::None || entry.pending==Pending::Resume ||
                        entry.pending==Pending::Restore || entry.pending==Pending::RestoreMotion),"Drive an uncommanded dynamic slot",id);
            } else {
                require(!entry.placement,"Move a resumed kinematic body on the following tick",id);
                require(!entry.dynamic && body.IsKinematic(),"MoveKinematic requires a kinematic body",id);
            }
            require(bounded(c.value,100000) && unit(c.rotation),"Invalid kinematic target",id);
            const auto prior=entry.placement ? rotation(entry.placement->rotation) : body.GetRotation();
            const auto origin=entry.placement ? vector(entry.placement->value) : body.GetPosition();
            const auto offset=body.GetShape()->GetCenterOfMass();
            const auto target=rotation(c.rotation);
            const auto displacement=(vector(c.value)-origin)+(target*offset-prior*offset);
            const auto turn=target*prior.Conjugated();
            const auto angle=2*std::atan2(turn.GetXYZ().Length(),std::abs(turn.GetW()));
            require(!(entry.flags&COSMIC_LOCK_ROTATION) || angle<=1e-6f,"Rotation is locked",id);
            require(displacement.Length() <= maxLinear*settings.deltaSeconds &&
                    angle <= maxAngular*settings.deltaSeconds,"Kinematic target exceeds the speed limit",id);
            entry.pending=drive ? Pending::Drive : Pending::Motion;
            return;
        }
        const bool atPoint=c.op==COSMIC_FORCE_AT || c.op==COSMIC_IMPULSE_AT;
        require(((c.op >= COSMIC_FORCE && c.op <= COSMIC_ANGULAR_VELOCITY) || atPoint) && entry.dynamic &&
                (entry.pending==Pending::Release ||
                    (body.IsDynamic() && entry.pending!=Pending::Drive && entry.pending!=Pending::Restore)),
                "Expected a supported command on a released dynamic body",id);
        require(!(entry.flags & COSMIC_LOCK_ROTATION) ||
                (c.op != COSMIC_TORQUE && c.op != COSMIC_ANGULAR_IMPULSE && c.op != COSMIC_ANGULAR_VELOCITY),
                "Rotation is locked",id);
        if (atPoint)
            require(bounded({c.rotation.x,c.rotation.y,c.rotation.z},cosmic::body::maxPosition) && c.rotation.w==0,
                    "Invalid world application point",id);
        if (c.op == COSMIC_LINEAR_VELOCITY) require(speed(c.value,maxLinear),"Invalid linear velocity",id);
        else if (c.op == COSMIC_ANGULAR_VELOCITY) require(speed(c.value,maxAngular),"Invalid angular velocity",id);
        else require(bounded(c.value,1.0e8f),"Invalid force or impulse",id);
        if (entry.pending != Pending::Release) entry.pending = Pending::Motion;
    }

    // A sleeping stack must wake when its support is removed or when a
    // new solid appears. Wait for all queries to finish before activating.
    void collectNear(const JPH::Body& body) {
        if (!layers.mask(body.GetObjectLayer())) return;
        auto bounds = body.GetWorldSpaceBounds();
        bounds.ExpandBy(JPH::Vec3::sReplicate(solver.GetPhysicsSettings().mSpeculativeContactDistance));
        nearby.Reset();
        solver.GetBroadPhaseQuery().CollideAABox(bounds,nearby,
            JPH::SpecifiedBroadPhaseLayerFilter(JPH::BroadPhaseLayer(1)),
            solver.GetDefaultLayerFilter(body.GetObjectLayer()));
    }

    // The calling thread owns the world and processes one chunk. Only
    // disjoint ranges of detached bodies are touched by workers. Join
    // before notifying contacts, mutating the broad phase or returning.
    template<class Operation>
    void runRanges(uint32_t count,uint32_t chunks,const Operation& operation) {
        struct Join {
            JPH::JobSystem& jobs;
            JPH::JobSystem::Barrier* barrier;
            ~Join() {
                jobs.WaitForJobs(barrier);
                jobs.DestroyBarrier(barrier);
            }
        };
        static_assert(noexcept(operation(0,0)));
        auto* barrier=pool->CreateBarrier();
        if (!barrier) {
            operation(0,count);
            return;
        }
        Join join{*pool,barrier};
        uint32_t first=0;
        for (uint32_t i=1;i<chunks;++i) {
            const auto last=uint32_t(uint64_t(count)*i/chunks);
            auto job=pool->CreateJob("Prepare bodies",JPH::Color::sBlue,
                [&operation,first,last]() noexcept { operation(first,last); });
            barrier->AddJob(job);
            first=last;
        }
        operation(first,count);
    }

    // One removal and one bulk insertion per tick, independent of how
    // commands on different slots were interleaved. Adding bodies one at
    // a time can build a pathologically deep tree and exhaust Jolt nodes.
    void membership(std::span<const CosmicPhysicsCommand> commands,uint32_t removes,uint32_t adds) {
        auto& bodies = solver.GetBodyInterfaceNoLock();
        if (removes) {
            bodies.RemoveBodies(batch.data(),int(removes));
            retired += removes;
            frame.suspended += removes;
        }
        frame.membershipChanges=adds+removes;
        // Only bodies that stayed in the tree can need a wake-up.
        const bool asleep = presentMovers > solver.GetNumActiveBodies(JPH::EBodyType::RigidBody);
        nearby.ids.clear();
        // Validation recorded exactly one command per detached body.
        // Match work by number of placements rather than by raw command
        // count. Games can also queue forces after all of the activations.
        auto place=[&](uint32_t slot) noexcept {
            const auto& c=commands[slot];
            bodies.SetPositionRotationAndVelocity(slots[c.slot].body->GetID(),vector(c.value),rotation(c.rotation),
                                                  JPH::Vec3::sZero(),JPH::Vec3::sZero());
        };
        if (asleep) {
            // Departing supports use their old bounds. Arrivals use the
            // new bounds. Only this serial path writes the wake list.
            for (auto index : changed) {
                const auto& c=commands[index];
                const auto& body=*slots[c.slot].body;
                if (c.op==COSMIC_SUSPEND) collectNear(body);
                place(index);
                if (c.op==COSMIC_RESUME) collectNear(body);
            }
        } else {
            const auto chunks=std::min(settings.workers,(adds+removes)/1024);
            auto prepare=[&](uint32_t first,uint32_t last) noexcept {
                for (uint32_t i=first;i<last;++i) place(changed[i]);
            };
            if (chunks>1) runRanges(adds+removes,chunks,prepare);
            else prepare(0,adds+removes);
        }
        nearby.wake(bodies);
        if (adds) {
            // Deletions can leave empty branches in an idle layer. Cap
            // accumulated holes at a quarter of the registered bodies
            // before inserting. A full rebuild also releases the old tree.
            if (retired > slots.size()/4) {
                solver.OptimizeBroadPhase();
                retired = 0;
            }
            frame.suspended-=adds;
            auto* incoming=batch.data()+(batch.size()-adds);
            // IDs were stored from the end back. Preserve original command
            // order for the tree builder and the activation callbacks.
            std::reverse(incoming,incoming+adds);
            const auto pending=bodies.AddBodiesPrepare(incoming,int(adds));
            bodies.AddBodiesFinalize(incoming,int(adds),pending,JPH::EActivation::Activate);
        }
        contacts.membershipChanged();
    }

    // Motion properties and mass stay installed. Switching type, as opposed
    // to teleporting the shape, lets contacts see both target velocities.
    void drive(uint32_t index,bool enabled) {
        auto& slot=slots[index];
        auto& body=*slot.body;
        if (enabled==body.IsKinematic()) return;
        refreshJoints=true;
        auto& bodies=solver.GetBodyInterfaceNoLock();
        const auto id=body.GetID();
        if (enabled && (slot.flags&COSMIC_CONTINUOUS) && !body.IsSensor())
            bodies.SetMotionQuality(id,JPH::EMotionQuality::Discrete);
        bodies.SetMotionType(id,enabled ? JPH::EMotionType::Kinematic : JPH::EMotionType::Dynamic,
                             body.IsInBroadPhase() ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
        body.SetCollideKinematicVsNonDynamic(enabled);
        if (!enabled && (slot.flags&COSMIC_CONTINUOUS) && !body.IsSensor())
            bodies.SetMotionQuality(id,JPH::EMotionQuality::LinearCast);
    }

    void apply(const CosmicPhysicsCommand& c) {
        auto& bodies=solver.GetBodyInterfaceNoLock();
        auto& entry=slots[c.slot];
        if ((c.op==COSMIC_KINEMATIC_TARGET && entry.pending!=Pending::None) || c.op==COSMIC_DRIVE_KINEMATIC)
            kinematic.push_back(c.slot);
        const auto id=entry.body->GetID();
        const auto v = vector(c.value);
        switch (c.op) {
            case COSMIC_DRIVE_KINEMATIC:
                drive(c.slot,true);
                bodies.MoveKinematic(id,v,rotation(c.rotation),settings.deltaSeconds);
                break;
            case COSMIC_RELEASE_DYNAMIC:
                drive(c.slot,false);
                break;
            case COSMIC_RESTORE_MOTION:
                if (entry.pending!=Pending::Drive)
                    bodies.SetLinearAndAngularVelocity(id,v,{c.rotation.x,c.rotation.y,c.rotation.z});
                break;
            case COSMIC_RESTORE_DRIVE:
                // A resumed slot starts at rest. Its saved velocities only
                // affect an immediate handoff. A new target supersedes both.
                if (entry.pending==Pending::Release)
                    bodies.SetLinearAndAngularVelocity(id,v,{c.rotation.x,c.rotation.y,c.rotation.z});
                else if (entry.pending==Pending::Restore) drive(c.slot,true);
                break;
            case COSMIC_SUSPEND:
                if (entry.dynamic) drive(c.slot,false);
                [[fallthrough]];
            case COSMIC_RESUME:
                // Also publish static changes and bodies that were asleep.
                contacts.mark(c.slot);
                break;
            case COSMIC_FORCE_AT: bodies.AddForce(id,v,JPH::RVec3(c.rotation.x,c.rotation.y,c.rotation.z)); break;
            case COSMIC_IMPULSE_AT: bodies.AddImpulse(id,v,JPH::RVec3(c.rotation.x,c.rotation.y,c.rotation.z)); break;
            case COSMIC_FORCE: bodies.AddForce(id,v); break;
            case COSMIC_IMPULSE: bodies.AddImpulse(id,v); break;
            case COSMIC_TORQUE: bodies.AddTorque(id,v); break;
            case COSMIC_ANGULAR_IMPULSE: bodies.AddAngularImpulse(id,v); break;
            case COSMIC_LINEAR_VELOCITY: bodies.SetLinearVelocity(id,v); break;
            case COSMIC_ANGULAR_VELOCITY: bodies.SetAngularVelocity(id,v); break;
            case COSMIC_KINEMATIC_TARGET: bodies.MoveKinematic(id,v,rotation(c.rotation),settings.deltaSeconds); break;
        }
        // Keep the final validated state through membership and restoration.
        if (c.op!=COSMIC_RESUME && c.op!=COSMIC_RESTORE_DRIVE) entry.clear();
        else if (entry.pending==Pending::Resume || (c.op==COSMIC_RESTORE_DRIVE && entry.pending==Pending::Restore))
            entry.clear();
    }

public:
    CosmicPhysicsFrame frame{};
    Simulation(const CosmicPhysicsSettings& config, uint32_t count, uint64_t serial) :
        settings(config), contacts(config.maxEvents,count,config.maxPairs), scratch(config.scratchBytes),
        buffers(count,capacityFor(count)), pool(jobs(config.workers,buffers)), slots(count),
        nearby(solver,capacityFor(count)), poses(count) {
        frame.stamp.world = serial;
        frame.bodies = count;
        nearby.ids.reserve(count);
        batch.resize(count);
        changed.reserve(count);
        const StepBuffers::Scope reserve(buffers,StepBuffers::Phase::Open);
        solver.Init(capacityFor(count),0,settings.maxPairs,settings.maxConstraints,layers,layers,layers);
        // The default 20 mm of tolerated interpenetration exceeds the
        // minimum collider radius. Leave a small contact margin for
        // stable stacks and keep speculative detection independent.
        auto tuning = solver.GetPhysicsSettings();
        tuning.mPenetrationSlop = 0.001f;
        solver.SetPhysicsSettings(tuning);
        solver.SetGravity(vector(settings.gravity));
        solver.SetContactListener(&contacts);
        solver.SetBodyActivationListener(&contacts);
    }

    void install(std::span<const CosmicBody> definitions, std::span<const uint32_t> order) {
        auto& bodies = solver.GetBodyInterface();
        layers.prepare(definitions);
        auto& installed = nearby.ids;
        // Jolt 5.7 stores the motion properties immediately after a
        // non-static rigid body. Shape creation stays outside this scope.
        const auto stationary = size_t(std::ranges::count(definitions,COSMIC_STATIC,&CosmicBody::motion));
        fixed.prepare(stationary,sizeof(JPH::Body));
        moving.prepare(definitions.size()-stationary,sizeof(JPH::Body)+sizeof(JPH::MotionProperties));
        kinematic.reserve(definitions.size()-stationary);
        PrimitiveCache shapes;
        for (auto index : order) {
            const auto& desc = definitions[index];
            const auto create = definition(desc,shapes,layers);
            auto* body = [&] {
                const StepBuffers::BodyStore::Scope request(desc.motion==COSMIC_STATIC ? fixed : moving);
                return bodies.CreateBody(create);
            }();
            if (!body) throw exhausted(COSMIC_BUDGET_BODIES,"Physics body creation failed",
                                        uint32_t(slots.size()),0,desc.object);
            slots[index] = {body,desc.flags,desc.motion==COSMIC_DYNAMIC};
            if (desc.flags&COSMIC_RESTORE_DRIVEN) {
                drive(index,true);
                kinematic.push_back(index);
            }
            if (!(desc.flags & COSMIC_START_SUSPENDED)) {
                installed.push_back(body->GetID());
                if (!body->IsStatic()) ++presentMovers;
            }
            else ++frame.suspended;
            contacts.install(*body,index,desc.shape>COSMIC_CAPSULE,continuousSensor(desc.flags));
        }
#ifdef COSMIC_PHYSICS_PROBE
        if (!fixed.full() || !moving.full())
            throw Failure{COSMIC_PHYSICS_FAILED,"Unexpected Jolt rigid body layout"};
#endif
        if (!installed.empty()) {
            // The broad phase may permute its ID list. Script slots retain
            // the caller's original order independently of that list.
            const StepBuffers::Scope reserve(buffers,StepBuffers::Phase::Open);
            const auto count = int(installed.size());
            const auto pending = bodies.AddBodiesPrepare(installed.data(),count);
            bodies.AddBodiesFinalize(installed.data(),count,pending,JPH::EActivation::Activate);
            // Build both broad-phase layers before tick one. Further
            // rebuilds can take more node pages from the reserved arena.
            solver.OptimizeBroadPhase();
        }
        joints.install(solver,contacts,slots,definitions,order);
        sensors.install(solver,slots,settings);
        for (auto index : order) sample(index);
        frame.active = solver.GetNumActiveBodies(JPH::EBodyType::RigidBody);
    }

    ~Simulation() {
        solver.SetBodyActivationListener(nullptr);
        solver.SetContactListener(nullptr);
        sensors.remove(solver);
        joints.remove(solver);
        auto& bodies = solver.GetBodyInterface();
        // Installation may have failed part-way. Always ask each retained
        // body whether it joined the solver, including after a failed tick.
        auto& ids = nearby.ids;
        ids.clear();
        for (const auto& entry : slots)
            if (entry.body && entry.body->IsInBroadPhase()) ids.push_back(entry.body->GetID());
        if (!ids.empty()) bodies.RemoveBodies(ids.data(),int(ids.size()));
        ids.clear();
        for (const auto& entry : slots) if (entry.body) ids.push_back(entry.body->GetID());
        if (!ids.empty()) bodies.DestroyBodies(ids.data(),int(ids.size()));
    }

    bool stopped() const { return failed; }
    void expect(CosmicPhysicsStamp stamp) const {
        if (failed) throw Failure{COSMIC_PHYSICS_CLOSED,"Discard the failed physics world"};
        if (frame.stamp.world != stamp.world || frame.stamp.tick != stamp.tick)
            throw Failure{COSMIC_PHYSICS_STALE,"Stale physics world or tick"};
    }

    void checkOutput(CosmicBodyPose* output, uint32_t capacity) const {
        require((output || poses.empty()) && capacity >= poses.size(),"Pose buffer too small");
    }
    void copy(CosmicBodyPose* output) const {
        if (!poses.empty()) std::copy(poses.begin(),poses.end(),output);
    }
    uint32_t copyUpdated(CosmicBodyPose* output, uint32_t* updated) const noexcept {
        if (changed.empty()) return 0;
        if (changed.size()==poses.size()) copy(output);
        else for (auto index : changed) output[index] = poses[index];
        std::copy(changed.begin(),changed.end(),updated);
        return uint32_t(changed.size());
    }
    void read(CosmicContact* output, uint32_t capacity) const { contacts.read(output,capacity); }

    void step(std::span<const CosmicPhysicsCommand> commands) {
        require(frame.stamp.tick != UINT64_MAX,"Physics tick counter exhausted");
        // Finish validating before touching a single body. Failures after
        // this boundary quarantine the entire world until close.
        size_t command = 0;
        // At most one membership command per slot. The two ranges
        // cannot overlap, even when all slots change at capacity.
        uint32_t removes=0,adds=0,leaving=0,entering=0;
        changed.clear();
        try {
            for (; command<commands.size(); ++command) {
                const auto& c = commands[command];
                validateCommand(c);
                if (c.op == COSMIC_SUSPEND) {
                    const auto& body = *slots[c.slot].body;
                    changed.push_back(uint32_t(command));
                    batch[removes++]=body.GetID();
                    if (!body.IsStatic()) ++leaving;
                } else if (c.op == COSMIC_RESUME) {
                    const auto& body = *slots[c.slot].body;
                    changed.push_back(uint32_t(command));
                    ++adds;
                    batch[batch.size()-adds]=body.GetID();
                    if (!body.IsStatic()) ++entering;
                }
            }
        } catch (const Failure&) {
            errorCommand = uint32_t(command);
            for (const auto& c : commands.first(command)) slots[c.slot].clear();
            throw;
        }
        failed = true;
        const StepBuffers::Scope use(buffers);
        contacts.begin();
        for (const auto index : kinematic) {
            const auto& body = *slots[index].body;
            if (body.IsInBroadPhase() && slots[index].pending!=Pending::Release)
                solver.GetBodyInterfaceNoLock().SetLinearAndAngularVelocity(
                    body.GetID(),JPH::Vec3::sZero(),JPH::Vec3::sZero());
        }
        kinematic.clear();
        frame.membershipChanges = 0;
        if (adds || removes) {
            presentMovers -= leaving;
            membership(commands,removes,adds);
            presentMovers += entering;
        }
        for (const auto& c : commands) apply(c);
        if (adds || removes || refreshJoints) {
            joints.synchronize(solver.GetBodyInterfaceNoLock());
            refreshJoints=false;
        }
        sensors.begin();
        auto result = solver.Update(settings.deltaSeconds,int(settings.steps),&scratch,pool.get());
        if (result != JPH::EPhysicsUpdateError::None) {
            using Code = JPH::EPhysicsUpdateError;
            uint32_t flags=0;
            if ((result & Code::BodyPairCacheFull)!=Code::None) flags|=COSMIC_BUDGET_BODY_PAIRS;
            if ((result & Code::ManifoldCacheFull)!=Code::None) flags|=COSMIC_BUDGET_MANIFOLDS;
            if ((result & Code::ContactConstraintsFull)!=Code::None) flags|=COSMIC_BUDGET_CONSTRAINTS;
            const bool pairs=(flags&COSMIC_BUDGET_BODY_PAIRS)!=0;
            const bool manifolds=(flags&COSMIC_BUDGET_MANIFOLDS)!=0;
            const bool constraints=(flags&COSMIC_BUDGET_CONSTRAINTS)!=0;
            const char* message=pairs && (manifolds || constraints) ?
                "Physics pair and contact caches full. Increase maxPairs and maxConstraints" :
                pairs ? "Physics pair cache full. Increase maxPairs" :
                manifolds && constraints ? "Manifold cache and contact constraints full. Increase maxConstraints" :
                manifolds ? "Manifold cache full. Increase maxConstraints" :
                "Physics contact constraints full. Increase maxConstraints";
            auto failure=exhausted(flags,message,pairs ? settings.maxPairs : settings.maxConstraints);
            failure.budget.pairLimit=settings.maxPairs;
            failure.budget.constraintLimit=settings.maxConstraints;
            throw failure;
        }
        if (!scratch.empty()) throw Failure{COSMIC_PHYSICS_FAILED,"Physics scratch was not released"};
        sensors.finish(solver,layers,contacts);
        frame.events = contacts.finish(solver.GetPhysicsSettings().mSpeculativeContactDistance);
        changed.clear();
        contacts.sampleChanged([this](uint32_t index) {
            sample(index);
            changed.push_back(index);
            return poses[index].active!=0;
        });

        frame.active = solver.GetNumActiveBodies(JPH::EBodyType::RigidBody);
        frame.scratchFallbacks = scratch.fallbacks;
        frame.bufferFallbacks = buffers.fallbacks();
        frame.scratchPeak = scratch.peak;
        ++frame.stamp.tick;
        failed = false;
    }

    uint32_t query(const CosmicShapeQuery& q, std::span<CosmicShapeHit> output, bool closest) const {
        return queries::query(solver.GetNarrowPhaseQueryNoLock(),layers,q,output,closest);
    }

    CosmicCapsuleResult testMove(const CosmicCapsuleMove& move) {
        const auto result=motion::test(solver,layers,buffers,scratch,settings.deltaSeconds,move);
        if (!scratch.empty()) throw Failure{COSMIC_PHYSICS_FAILED,"Character scratch was not released"};
        return result;
    }

    CosmicRayHit cast(const CosmicRay& query) const {
        const JPH::RRayCast ray(vector(query.origin),vector(query.displacement));
        JPH::RayCastResult result;
        const QueryFilter filter(query,layers);
        if (!solver.GetNarrowPhaseQueryNoLock().CastRay(ray,result,{},{},filter)) return {};
        const auto* body = solver.GetBodyLockInterfaceNoLock().TryGetBody(result.mBodyID);
        if (!body) throw Failure{COSMIC_PHYSICS_FAILED,"Ray hit a missing physics body"};
        const auto point = ray.GetPointOnRay(result.mFraction);
        const auto normal = result.mFraction > 0 ? body->GetWorldSpaceSurfaceNormal(result.mSubShapeID2,point)
                                                : JPH::Vec3::sZero();
        return {body->GetUserData(),result.mFraction,unpack(point),unpack(normal),uint32_t(body->IsSensor())};
    }
};

} // namespace cosmic::physics

struct CosmicPhysics {
    std::mutex gate;
    cosmic::physics::Simulation scene;
    CosmicPhysics(const CosmicPhysicsSettings& config, uint32_t count, uint64_t serial) : scene(config,count,serial) {}
};

namespace cosmic::physics {

template<class Operation>
int32_t access(CosmicPhysics* world, CosmicPhysicsStamp expected, Operation&& op) noexcept {
    return checked([&] {
        require(world,"Missing physics world");
        std::lock_guard lock(world->gate);
        world->scene.expect(expected);
        try { op(world->scene); }
        catch (Failure& failure) {
            if (failure.budget.exhausted) {
                failure.budget.terminal=uint32_t(world->scene.stopped());
                failure.budget.tick=expected.tick+failure.budget.terminal;
            }
            throw;
        }
    });
}

} // namespace cosmic::physics

using namespace cosmic::physics;

uint32_t cosmic_physics_version() { return COSMIC_PHYSICS_VERSION; }
const char* cosmic_physics_error() { return error; }
uint64_t cosmic_physics_error_object() { return errorObject; }
uint32_t cosmic_physics_error_command() { return errorCommand; }
void cosmic_physics_error_budget(CosmicPhysicsBudgetInfo* result) {
    if (result) *result=errorBudget;
}

int32_t cosmic_physics_open(const CosmicPhysicsSettings* settings, const CosmicBody* bodies, uint32_t count,
                            CosmicPhysics** world, CosmicPhysicsFrame* initial) {
    return checked([&] {
        require(world,"Missing physics destination");
        *world = nullptr;
        require(settings && initial && (!count || bodies),"Missing physics settings, bodies or initial frame");
        validate(*settings,count);
        const std::span input(bodies,count);
        for (const auto& b : input) validate(b);
        std::vector<uint32_t> order(count);
        std::iota(order.begin(),order.end(),0u);
        std::sort(order.begin(),order.end(),[&](uint32_t a, uint32_t b) { return bodies[a].object < bodies[b].object; });
        for (size_t i=1; i<order.size(); ++i)
            require(bodies[order[i]].object != bodies[order[i-1]].object,
                    "Duplicate physics object",bodies[order[i]].object);
        auto result = std::make_unique<CosmicPhysics>(*settings,count,Runtime::issue());
        result->scene.install(input,order);
        *initial = result->scene.frame;
        *world = result.release();
    });
}

void cosmic_physics_close(CosmicPhysics* world) { delete world; }

int32_t cosmic_physics_step(CosmicPhysics* world, CosmicPhysicsStamp expected,
                            const CosmicPhysicsCommand* commands, uint32_t count,
                            CosmicBodyPose* poses, uint32_t capacity, CosmicPhysicsFrame* frame) {
    return access(world,expected,[&](Simulation& scene) {
        validateBatch(commands,count,frame);
        scene.checkOutput(poses,capacity);
        scene.step({commands,count});
        scene.copy(poses);
        *frame = scene.frame;
    });
}

int32_t cosmic_physics_step_delta(CosmicPhysics* world, CosmicPhysicsStamp expected,
                                  const CosmicPhysicsCommand* commands, uint32_t count,
                                  CosmicBodyPose* poses, uint32_t* updated, uint32_t capacity,
                                  uint32_t* updateCount, CosmicPhysicsFrame* frame) {
    return access(world,expected,[&](Simulation& scene) {
        validateBatch(commands,count,frame);
        scene.checkOutput(poses,capacity);
        const auto n = scene.frame.bodies;
        require(updateCount && (!n || updated),"Missing pose update destination");
        require(separate(poses,n,updated,n) && separate(poses,n,updateCount,1) && separate(poses,n,frame,1) &&
                separate(updated,n,updateCount,1) && separate(updated,n,frame,1) && separate(updateCount,1,frame,1),
                "Overlapping pose update outputs");
        scene.step({commands,count});
        *updateCount = scene.copyUpdated(poses,updated);
        *frame = scene.frame;
    });
}

int32_t cosmic_physics_poses(CosmicPhysics* world, CosmicPhysicsStamp expected,
                             CosmicBodyPose* poses, uint32_t capacity) {
    return access(world,expected,[&](Simulation& scene) {
        scene.checkOutput(poses,capacity);
        scene.copy(poses);
    });
}

int32_t cosmic_physics_contacts(CosmicPhysics* world, CosmicPhysicsStamp expected,
                                CosmicContact* contacts, uint32_t capacity) {
    return access(world,expected,[&](Simulation& scene) { scene.read(contacts,capacity); });
}

int32_t cosmic_physics_ray(CosmicPhysics* world, CosmicPhysicsStamp expected,
                           const CosmicRay* ray, CosmicRayHit* hit) {
    return cosmic_physics_rays(world,expected,ray,1,hit,1);
}

int32_t cosmic_physics_rays(CosmicPhysics* world, CosmicPhysicsStamp expected, const CosmicRay* rays,
                            uint32_t count, CosmicRayHit* hits, uint32_t capacity) {
    return access(world,expected,[&](Simulation& scene) {
        require(count<=65536 && capacity>=count && (!count || (rays && hits)),"Invalid ray batch");
        require(separate(rays,count,hits,count),"Overlapping ray input and output arrays");
        for (uint32_t i=0; i<count; ++i) validate(rays[i]);
        for (uint32_t i=0; i<count; ++i) hits[i] = scene.cast(rays[i]);
    });
}


int32_t cosmic_physics_query_shapes(CosmicPhysics* world, CosmicPhysicsStamp expected,
                                    const CosmicShapeQuery* queries, uint32_t count,
                                    CosmicShapeHit* hits, uint32_t capacity) {
    return access(world,expected,[&](Simulation& scene) {
        require(count<=maxBodies && capacity>=count && (!count || (queries && hits)),
                "Invalid shape query batch");
        require(separate(queries,count,hits,count),"Overlapping query input and output arrays");
        for (uint32_t i=0; i<count; ++i) validate(queries[i]);
        for (uint32_t i=0; i<count; ++i) {
            CosmicShapeHit nearest{};
            scene.query(queries[i],{&nearest,1},true);
            hits[i]=nearest;
        }
    });
}

int32_t cosmic_physics_query_all(CosmicPhysics* world, CosmicPhysicsStamp expected, const CosmicShapeQuery* query,
                                 CosmicShapeHit* hits, uint32_t capacity, uint32_t* total) {
    return access(world,expected,[&](Simulation& scene) {
        require(query && total && capacity<=maxBodies && (!capacity || hits),"Invalid shape hit buffer");
        require(separate(query,1,hits,capacity) && separate(query,1,total,1) && separate(hits,capacity,total,1),
                "Overlapping shape query data");
        validate(*query);
        *total = scene.query(*query,{hits,capacity},false);
    });
}
int32_t cosmic_physics_test_move(CosmicPhysics* world, CosmicPhysicsStamp expected,
                                 const CosmicCapsuleMove* move, CosmicCapsuleResult* result) {
    return access(world,expected,[&](Simulation& scene) {
        require(move && result && separate(move,1,result,1),"Invalid character query buffers");
        validate(*move);
        *result=scene.testMove(*move);
    });
}

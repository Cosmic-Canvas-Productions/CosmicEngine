// Private comparison implementations of the exact Switchyard C contract.
// The sample and its DLL remain the independent reference under test.
// Preserve its validation, tick arithmetic, actor IDs and checkpoint format.
#include "Switchyard.h"
#ifdef SY_QUERY
#include <flecs.h>
#endif

#include <array>
#include <bit>
#include <cstddef>
#include <memory>
#include <mutex>
#include <stdexcept>

static_assert(sizeof(SyCheckpoint) == 40 && sizeof(SyCart) == 16);
static_assert(sizeof(SyFrame) == 256 && offsetof(SyFrame,carts) == 64);

namespace {
constexpr uint64_t origin = (uint64_t{1} << 53) + 17;
constexpr uint32_t crossing = 2, departure = 4;
constexpr uint32_t duration = SY_CARS-1+departure;
constexpr uint32_t kinds = 3;
static_assert(SY_SLOTS == kinds*departure);

// Serialize lifecycle for the same contract as the game.
std::mutex lifecycle;

struct Family { uint32_t target, firstSlot; };
constexpr std::array<Family,kinds> families{{{SY_UP,0},{SY_CENTER,4},{SY_DOWN,8}}};
constexpr std::array<uint32_t,SY_CARS> manifest{0,2,1,2,0,1,0,2,1,0,1,2};
uint32_t kind(uint32_t order, uint32_t pattern) {
    const auto value = manifest[order];
    return ((pattern < kinds ? value : kinds-1-value) + pattern) % kinds;
}

struct Cargo { uint64_t actor; uint32_t order, family, slot; };
struct Flight { uint32_t age; };
struct Branch { uint32_t route; };

uint32_t choice(const SyCheckpoint& s, uint32_t i) { return (s.routes >> (2*i)) & 3; }
bool valid(const SyCheckpoint& s) {
    if (s.version != SY_VERSION || s.period < 60 || s.period > 300 || s.pattern >= 6 ||
        s.elapsed > duration*s.period || s.tick < s.elapsed || s.gate < SY_UP || s.gate > SY_DOWN ||
        s.first < origin || s.first > UINT64_MAX-SY_CARS || (s.first-origin)%SY_CARS ||
        s.routes >> (SY_CARS*2)) return false;
    // Each previous set of IDs consumed at least one tick outside this
    // round. Reset takes a whole tick. A direct restart on Start requires
    // a completed previous round, even if it advances the new one at once.
    if ((s.first-origin)/SY_CARS > s.tick-s.elapsed) return false;
    if (!s.tick && s.gate != SY_CENTER) return false;
    for (uint32_t i=0; i<SY_CARS; ++i) {
        const auto boundary = (i+crossing)*s.period;
        if (bool(choice(s,i)) != (s.elapsed >= boundary)) return false;
        if (s.elapsed == boundary && choice(s,i) != s.gate) return false;
    }
    return true;
}
} // namespace

struct SySession {
    SyCheckpoint state;
    uint32_t delivered{}, matched{};
    bool failed{};
#ifdef SY_QUERY
    flecs::world world;
    std::array<flecs::entity_t,SY_SLOTS> slots{};
    flecs::query<const Cargo,Flight,const Branch*> rows;
#else
    struct Row {
        Cargo info;
        Flight move;
        Branch branch;
    };
    std::array<Row,SY_SLOTS> slots{};
#endif

    explicit SySession(const SyCheckpoint& start) : state{} {
#ifdef SY_QUERY
        rows = world.query_builder<const Cargo,Flight,const Branch*>().cached().build();
        // Prepopulate both tables and the cached query at peak activity.
        state.first = origin;
        state.period = 60;
        state.gate = SY_CENTER;
        state.routes = SY_UP | (SY_DOWN<<2);
        for (uint32_t i=0; i<departure; ++i) spawn(i,(departure-i)*state.period-1);
        advance();
        clear();
#endif
        state = start;
        for (uint32_t i=0; i<SY_CARS; ++i) {
            if (state.elapsed < i*state.period) break;
            auto age = state.elapsed-i*state.period;
            if (age >= departure*state.period) deliver(i,kind(i,state.pattern),choice(state,i));
            else spawn(i,age);
        }
    }

    void deliver(uint32_t order, uint32_t family, uint32_t route) {
        ++delivered;
        if (families[family].target == route) matched |= 1u << order;
    }
    void spawn(uint32_t order, uint32_t age) {
        const auto family = kind(order,state.pattern);
        const auto slot = families[family].firstSlot + order%departure;
#ifdef SY_QUERY
        if (slots[slot]) throw std::logic_error("Occupied dispatch slot");
        auto cart = world.entity().set(Cargo{state.first+order,order,family,slot}).set(Flight{age});
        if (const auto route = choice(state,order)) cart.set(Branch{route});
        slots[slot] = cart.id();
#else
        if (slots[slot].info.actor) throw std::logic_error("Occupied dispatch slot");
        slots[slot]={{state.first+order,order,family,slot},{age},{choice(state,order)}};
#endif
    }
    void clear() {
#ifdef SY_QUERY
        for (auto& owner : slots) {
            if (owner) world.entity(owner).destruct();
            owner = 0;
        }
#else
        slots.fill({});
#endif
        delivered = matched = 0;
    }
    void advance() {
        // Both stores update the same three pieces of state. Structural
        // changes occur after iteration, before a new cart reuses a slot.
        const auto turn=crossing*state.period, end=departure*state.period;
#ifdef SY_QUERY
        // One dispatch per period. At most one cart can branch and at
        // most one can retire in a tick. Do both after leaving the query.
        uint32_t turnSlot=SY_SLOTS,endSlot=SY_SLOTS;
        rows.each([&](const Cargo& info,Flight& move,const Branch* branch) {
            ++move.age;
            if (move.age==turn) {
                state.routes |= state.gate << (info.order*2);
                turnSlot=info.slot;
            } else if (move.age==end) {
                deliver(info.order,info.family,branch->route);
                endSlot=info.slot;
            }
        });
        if (turnSlot!=SY_SLOTS) world.entity(slots[turnSlot]).set(Branch{state.gate});
        if (endSlot!=SY_SLOTS) {
            world.entity(slots[endSlot]).destruct();
            slots[endSlot]=0;
        }
#else
        for (auto& row : slots) {
            const auto& info=row.info;
            if (!info.actor) continue;
            ++row.move.age;
            if (row.move.age==turn) {
                state.routes |= state.gate << (info.order*2);
                row.branch.route=state.gate;
            } else if (row.move.age==end) {
                deliver(info.order,info.family,row.branch.route);
                row={};
            }
        }
#endif
    }
    void restart() {
        clear();
        state.first += SY_CARS;
        state.elapsed = state.routes = 0;
        spawn(0,0);
    }
    void step(uint32_t gate, uint32_t pressed) {
        ++state.tick;
        state.gate = gate;
        const bool ended = state.elapsed == duration*state.period;
        if ((pressed & SY_RESET) || (ended && (pressed & SY_START))) restart();
        if ((pressed & SY_RESET) || (!state.elapsed && !(pressed & SY_START)) ||
            state.elapsed == duration*state.period) return;
        ++state.elapsed;
        advance();
        const auto order = state.elapsed/state.period;
        if (order < SY_CARS && state.elapsed%state.period == 0) spawn(order,0);
    }
    SyFrame read() {
        SyFrame out{};
        out.state = state;
        out.phase = !state.elapsed ? SY_WAITING : delivered == SY_CARS ? SY_COMPLETE : SY_RUNNING;
        out.delivered = delivered;
        out.matched = matched;
        out.score = uint32_t(std::popcount(matched));
        auto publish=[&](const Cargo& info,const Flight& move,const Branch* branch) {
            out.carts[info.slot] = {info.actor,move.age,branch ? branch->route : 0u};
            if (branch) return;
            const auto time = crossing*state.period-move.age;
            if (!out.countdown || time < out.countdown) {
                out.countdown = time;
                out.next = families[info.family].target;
            }
        };
#ifdef SY_QUERY
        rows.each([&](const Cargo& info,Flight& move,const Branch* branch) { publish(info,move,branch); });
#else
        for (const auto& row : slots) if (row.info.actor)
            publish(row.info,row.move,row.branch.route ? &row.branch : nullptr);
#endif
        return out;
    }
};

extern "C" {

uint32_t sy_version() { return SY_VERSION; }

uint32_t sy_open(uint32_t period, uint32_t pattern, SySession** out, SyFrame* frame) {
    const SyCheckpoint start{0,origin,SY_VERSION,period,pattern,0,SY_CENTER,0};
    return sy_restore(&start,out,frame);
}

uint32_t sy_restore(const SyCheckpoint* state, SySession** out, SyFrame* frame) {
    if (!out) return SY_INVALID;
    *out = nullptr;
    if (!state || !frame || !valid(*state)) return SY_INVALID;
    try {
        std::scoped_lock lock(lifecycle);
        auto game = std::make_unique<SySession>(*state);
        *frame = game->read();
        *out = game.release();
        return SY_OK;
    } catch (...) { return SY_FAILED; }
}

uint32_t sy_step(SySession* game, uint64_t nextTick, uint32_t gate, uint32_t pressed, SyFrame* frame) {
    if (!game || !frame || gate < SY_UP || gate > SY_DOWN || (pressed & ~uint32_t(SY_START | SY_RESET)))
        return SY_INVALID;
    if (game->failed) return SY_FAILED;
    const auto& s = game->state;
    if (s.tick == UINT64_MAX || nextTick != s.tick+1) return SY_STALE;
    if (s.first > UINT64_MAX-2*SY_CARS &&
        ((pressed & SY_RESET) || ((pressed & SY_START) && s.elapsed == duration*s.period))) return SY_INVALID;
    try {
        game->step(gate,pressed);
        *frame = game->read();
        return SY_OK;
    } catch (...) {
        // A failed native tick ends the play session. Never expose a
        // partially mutated state as a successful retry.
        game->failed = true;
        return SY_FAILED;
    }
}

void sy_close(SySession* game) {
    std::scoped_lock lock(lifecycle);
    delete game;
}

} // extern "C"

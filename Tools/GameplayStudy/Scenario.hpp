#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace study {

// A parcel yard on a wrapping integer grid. One update is one 120 Hz
// tick. Integer math keeps the result independent of table and job order.
enum class Mode { Dense, Sparse, Variants, Churn };
constexpr std::array names{"dense","sparse","variants","churn"};
constexpr uint32_t families = COSMIC_GAMEPLAY_FAMILIES;
static_assert(families == 1 || families == 64 || families == 1024);
constexpr uint64_t base = (uint64_t{1} << 53) + 1; // Exercise exact scene IDs beyond binary64.

inline void check(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

struct Key {
    uint64_t id;
    uint32_t slot, family;
    bool operator==(const Key&) const = default;
};
struct Position {
    uint32_t x, z;
    bool operator==(const Position&) const = default;
};
struct Motor {
    uint32_t dx, dz;
    bool operator==(const Motor&) const = default;
};
struct Cell {
    uint32_t charge, heat;
    bool operator==(const Cell&) const = default;
};
struct Cargo {
    uint32_t progress, delivered;
    bool operator==(const Cargo&) const = default;
};
struct Tune {
    uint32_t speed, drain, cooling;
    bool operator==(const Tune&) const = default;
};
struct Docked {};
using Models = std::array<Tune,families>;

struct Packet {
    uint64_t id;
    float x, z;
    bool operator==(const Packet&) const = default;
};

inline Packet packet(const Key& key, const Position& position) {
    return {key.id,float(position.x)*(1.f/256.f),float(position.z)*(1.f/256.f)};
}

inline void move(Position& position, const Motor& motor, Cell& cell, const Tune& tune) {
    if (cell.charge < tune.drain || cell.heat > 92) return;
    position.x = (position.x + motor.dx*tune.speed) & 65535;
    position.z = (position.z + motor.dz*tune.speed) & 65535;
    cell.charge -= tune.drain;
    cell.heat += 3;
}

inline void cool(Cell& cell, const Tune& tune) {
    cell.heat -= std::min(tune.cooling,cell.heat);
    cell.charge = std::min(512u,cell.charge + (cell.heat < 64 ? 5u : 2u));
}

inline void sortCargo(Cargo& cargo, const Position& position, const Cell& cell) {
    // A cart also processes its conveyor while docked.
    cargo.progress += 1 + ((position.x ^ position.z) & 7) + (cell.charge >> 6);
    cargo.delivered += cargo.progress >> 8;
    cargo.progress &= 255;
}

inline uint32_t mix(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    return x ^ (x >> 16);
}

inline Tune settings(uint32_t seed) {
    const auto h = mix(seed);
    return {1u+(h&15),2u+((h>>8)&3),1u+((h>>16)&3)};
}

// The independent row representation doubles as the durable checkpoint.
// No Flecs entity, query, native pointer or worker index is persisted.
struct Unit {
    Key key{};
    Position position{};
    std::optional<Motor> motor;
    std::optional<Cell> cell;
    std::optional<Cargo> cargo;
    std::optional<Tune> custom;
    bool docked{};
    bool operator==(const Unit&) const = default;
};

inline Unit spawn(Mode mode, uint32_t slot, uint64_t id) {
    const auto seed = mix(uint32_t(id)+17);
    Unit item{};
    item.key = {id,slot,(seed>>13)&(families-1)};
    item.position = {seed&65535,seed>>16};
    const bool mobile = mode == Mode::Sparse ? (slot&63) == ((17*(slot>>6)+33)&63) :
                        mode != Mode::Variants || !(slot&1);
    if (mobile) {
        item.motor = Motor{1u+(seed&3),1u+((seed>>2)&3)};
        item.cell = Cell{256u+(seed&255),(seed>>18)&63};
        if (mode == Mode::Dense || (seed&16)) item.cargo = Cargo{(seed>>20)&255,0};
        item.docked = mode != Mode::Dense && !(seed&0x380);
    }
    if (mode != Mode::Dense && !(seed&0x1c00)) item.custom = settings(seed);
    return item;
}

struct Snapshot {
    Models models;
    std::vector<Unit> rows;
    uint64_t last{};
    uint32_t tick{};
    bool operator==(const Snapshot&) const = default;
};

inline Snapshot make(Mode mode, uint32_t count) {
    Snapshot data{};
    data.last = base+families-1;
    for (uint32_t i = 0; i < families; ++i) data.models[i] = settings(i);
    data.rows.reserve(count);
    for (uint32_t i = 0; i < count; ++i) data.rows.push_back(spawn(mode,i,++data.last));
    return data;
}

// Slots are a publication index only. A replacement has a new stable
// identity. Every command happens at the same boundary, before movement.
struct SkipPublish { void operator()(const Key&) const {} };

template<class Store, class OnReplace = SkipPublish>
void changes(Store& store, Mode mode, uint32_t count, uint32_t tick, uint64_t& last, OnReplace changed = {}) {
    // Both the original power-of-two sizes and decimal scale populations
    // are coprime to this stride. Modulo preserves the old permutation.
    const auto slot = [=](uint32_t i) { return (tick*1009u+i*7919u)%count; };
    if (mode == Mode::Variants) {
        for (uint32_t i = 0; i < std::min(families,4u); ++i)
            store.retune((tick*4+i)%families,settings(4*tick+i+1024));
        for (uint32_t i = 0; i < count/64; ++i) store.overrideTune(slot(i),settings(i+tick));
    } else if (mode == Mode::Churn) {
        for (uint32_t i = 0; i < count/128; ++i) store.dock(slot(i));
        for (uint32_t i = 0; i < count/256; ++i) store.conveyor(slot(i+count/128));
        for (uint32_t i = 0; i < count/1024; ++i) {
            const auto index = slot(i+count/64);
            const auto next = spawn(mode,index,++last);
            store.replace(next);
            changed(next.key);
        }
    }
}

struct Reference {
    Snapshot data;
    void retune(uint32_t i, Tune value) { data.models[i] = value; }
    void overrideTune(uint32_t i, Tune value) {
        if (data.rows[i].custom) data.rows[i].custom.reset();
        else data.rows[i].custom = value;
    }
    void dock(uint32_t i) { data.rows[i].docked = !data.rows[i].docked; }
    void conveyor(uint32_t i) {
        if (data.rows[i].cargo) data.rows[i].cargo.reset();
        else data.rows[i].cargo = Cargo{};
    }
    void replace(const Unit& item) { data.rows[item.key.slot] = item; }
    void step(Mode mode) {
        changes(*this,mode,uint32_t(data.rows.size()),++data.tick,data.last);
        // Deliberately run all operations per object, independently of
        // how the candidate schedules stages and gathers its components.
        for (auto& item : data.rows) {
            if (!item.cell) continue;
            const auto tune = item.custom.value_or(data.models[item.key.family]);
            if (!item.docked) move(item.position,*item.motor,*item.cell,tune);
            cool(*item.cell,tune);
            if (item.cargo) sortCargo(*item.cargo,item.position,*item.cell);
        }
    }
};

inline void checkPackets(const Snapshot& expected, std::span<const Packet> packets) {
    check(expected.rows.size() == packets.size(),"Wrong publication size");
    for (const auto& item : expected.rows) {
        const auto value = item.motor ? packet(item.key,item.position) : Packet{};
        check(value == packets[item.key.slot],"Incorrect published position or stable ID");
    }
}
} // namespace study

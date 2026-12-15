#pragma once

#include "Scenario.hpp"
#include <Core/WorkBatch.hpp>
#include <memory>

namespace study {

// Deliberately limited comparison. One slot per published object, two
// always-present arrays, optional components in packed sparse sets. No
// reflection, external handles, observer API or generic scheduler.
template<class T>
struct Pool {
    static constexpr uint32_t missing = UINT32_MAX;
    std::vector<uint32_t> indices, slots;
    std::vector<T> values;
    explicit Pool(size_t count) : indices(count,missing) {}
    void reserve(size_t count) {
        slots.reserve(count);
        values.reserve(count);
    }
    T* get(uint32_t slot) {
        const auto i = indices[slot];
        return i == missing ? nullptr : &values[i];
    }
    T& at(uint32_t slot) { return values[indices[slot]]; }
    void add(uint32_t slot, T value) {
        check(indices[slot] == missing,"Duplicate pool entry");
        const auto index = uint32_t(values.size());
        values.push_back(value);
        slots.push_back(slot);
        indices[slot] = index;
    }
    void remove(uint32_t slot) {
        const auto index = indices[slot];
        if (index == missing) return;
        const auto moved = slots.back();
        values[index] = values.back();
        slots[index] = moved;
        indices[moved] = index;
        indices[slot] = missing;
        values.pop_back();
        slots.pop_back();
    }
};

template<bool parallel>
class Pools final {
    Models models;
    std::vector<Key> keys;
    std::vector<Position> positions;
    std::vector<uint8_t> docked;
    Pool<Motor> motors;
    Pool<Cell> cells;
    Pool<Cargo> cargo;
    Pool<Tune> custom;
    std::unique_ptr<cosmic::WorkBatch> workers;

    void add(const Unit& unit) {
        const auto i = unit.key.slot;
        keys[i] = unit.key;
        positions[i] = unit.position;
        docked[i] = unit.docked;
        if (unit.motor) motors.add(i,*unit.motor);
        if (unit.cell) cells.add(i,*unit.cell);
        if (unit.cargo) cargo.add(i,*unit.cargo);
        if (unit.custom) custom.add(i,*unit.custom);
    }
    const Tune& tune(uint32_t i) {
        if (const auto* local = custom.get(i)) return *local;
        return models[keys[i].family];
    }
    template<class F>
    void batch(size_t count, F operation) {
        if constexpr (parallel) {
            // Fixed independent ranges, one per thread, including caller.
            workers->run(4,[&operation,count](size_t k) {
                operation(count*k/4,count*(k+1)/4);
            });
        } else operation(0,count);
    }
public:
    static constexpr bool threaded = parallel;
    cosmic::WorkBatch* sharedWorkers() const noexcept { return workers.get(); }
    explicit Pools(const Snapshot& start, bool /*individual*/)
        : models(start.models), keys(start.rows.size()), positions(keys.size()), docked(keys.size()),
          motors(keys.size()), cells(keys.size()), cargo(keys.size()), custom(keys.size()) {
        size_t active{}, loaded{}, local{};
        for (const auto& unit : start.rows) {
            active += unit.motor.has_value();
            loaded += unit.cargo.has_value();
            local += unit.custom.has_value();
        }
        motors.reserve(active);
        cells.reserve(active);
        cargo.reserve(loaded);
        custom.reserve(local);
        for (const auto& unit : start.rows) add(unit);
        if constexpr (parallel) workers = std::make_unique<cosmic::WorkBatch>(4);
    }

    void retune(uint32_t i, Tune value) { models[i] = value; }
    void overrideTune(uint32_t i, Tune value) {
        if (custom.get(i)) custom.remove(i);
        else custom.add(i,value);
    }
    void dock(uint32_t i) { docked[i] ^= 1; }
    void conveyor(uint32_t i) {
        if (cargo.get(i)) cargo.remove(i);
        else cargo.add(i,Cargo{});
    }
    void replace(const Unit& unit) {
        const auto i = unit.key.slot;
        motors.remove(i);
        cells.remove(i);
        cargo.remove(i);
        custom.remove(i);
        add(unit);
    }
    void update() {
        batch(motors.slots.size(),[this](size_t first, size_t end) {
            for (size_t j = first; j < end; ++j) {
                const auto i = motors.slots[j];
                if (!docked[i]) move(positions[i],motors.values[j],cells.at(i),tune(i));
            }
        });
        batch(cells.slots.size(),[this](size_t first, size_t end) {
            for (size_t j = first; j < end; ++j) cool(cells.values[j],tune(cells.slots[j]));
        });
        batch(cargo.slots.size(),[this](size_t first, size_t end) {
            for (size_t j = first; j < end; ++j) {
                const auto i = cargo.slots[j];
                sortCargo(cargo.values[j],positions[i],cells.at(i));
            }
        });
    }
    void publish(std::span<Packet> out) {
        for (auto i : motors.slots) out[i] = packet(keys[i],positions[i]);
    }
    uint32_t tableCount() const { return 0; }
    int64_t flecsAllocations() const { return 0; }
    void read(Snapshot& snapshot) {
        snapshot.models = models;
        snapshot.rows.resize(keys.size());
        for (uint32_t i = 0; i < keys.size(); ++i) {
            Unit item{};
            item.key = keys[i];
            item.position = positions[i];
            item.docked = docked[i] != 0;
            if (const auto* value = motors.get(i)) item.motor = *value;
            if (const auto* value = cells.get(i)) item.cell = *value;
            if (const auto* value = cargo.get(i)) item.cargo = *value;
            if (const auto* value = custom.get(i)) item.custom = *value;
            snapshot.rows[i] = item;
        }
    }
};

} // namespace study

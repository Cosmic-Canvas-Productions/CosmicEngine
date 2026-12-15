#pragma once

#include <flecs.h>
#include "Scenario.hpp"
#include <numeric>

namespace study {

// Collect rows by the actual set of owned types (and by the IsA pair
// when present). A stable counting pass keeps document order within each
// table. Packing the scratch columns is included in startup and restore.
template<bool inherit>
void populate(flecs::world& world, const Snapshot& start,
              std::span<const flecs::entity_t> prefabs, std::span<flecs::entity_t> ids) {
    constexpr uint32_t groups = 16*(inherit ? families : 1);
    const auto bucket = [](const Unit& unit) {
        return (inherit ? unit.key.family*16 : 0u) +
               (unit.motor ? 8u : 0u) + (unit.cargo ? 4u : 0u) +
               (unit.custom ? 2u : 0u) + (unit.docked ? 1u : 0u);
    };
    std::vector<uint32_t> end(groups+1);
    for (const auto& unit : start.rows) ++end[1+bucket(unit)];
    std::partial_sum(end.begin(),end.end(),end.begin());
    std::vector<const Unit*> order(start.rows.size());
    for (const auto& unit : start.rows) order[end[bucket(unit)]++] = &unit;

    std::vector<Key> keys;
    std::vector<Position> positions;
    std::vector<Motor> motors;
    std::vector<Cell> cells;
    std::vector<Cargo> cargo;
    std::vector<Tune> custom;
    uint32_t first = 0;
    for (uint32_t group = 0; group < groups; ++group) {
        const auto count = end[group]-first;
        if (!count) continue;
        const auto rows = std::span(order).subspan(first,count);
        first += count;
        const auto& pattern = *rows.front();
        keys.resize(count);
        positions.resize(count);
        if (pattern.motor) {
            motors.resize(count);
            cells.resize(count);
        }
        if (pattern.cargo) cargo.resize(count);
        if (pattern.custom) custom.resize(count);
        for (size_t i = 0; i < count; ++i) {
            const auto& unit = *rows[i];
            keys[i] = unit.key;
            positions[i] = unit.position;
            if (unit.motor) {
                motors[i] = *unit.motor;
                cells[i] = *unit.cell;
            }
            if (unit.cargo) cargo[i] = *unit.cargo;
            if (unit.custom) custom[i] = *unit.custom;
        }

        ecs_bulk_desc_t desc{};
        static_assert(FLECS_ID_DESC_MAX >= 9); // Eight components and the terminator.
        void* columns[FLECS_ID_DESC_MAX]{};
        desc.data = columns;
        desc.count = int32_t(count);
        size_t n = 0;
        const auto add = [&](ecs_id_t id, void* data) {
            desc.ids[n] = id;
            columns[n++] = data;
        };
        add(world.id<Key>(),keys.data());
        add(world.id<Position>(),positions.data());
        if (pattern.motor) {
            add(world.id<Motor>(),motors.data());
            add(world.id<Cell>(),cells.data());
        }
        if (pattern.cargo) add(world.id<Cargo>(),cargo.data());
        if (pattern.docked) add(world.id<Docked>(),nullptr);
        if constexpr (inherit) add(ecs_pair(EcsIsA,prefabs[pattern.key.family]),nullptr);
        if (pattern.custom) add(world.id<Tune>(),custom.data());
        const auto* entities = ecs_bulk_init(world.c_ptr(),&desc);
        check(entities != nullptr,"Flecs bulk insertion failed");
        // The returned span is borrowed only until the next ECS operation.
        for (size_t i = 0; i < count; ++i) ids[rows[i]->key.slot] = entities[i];
    }
    check(first == start.rows.size(),"Incomplete initial population");
}
} // namespace study

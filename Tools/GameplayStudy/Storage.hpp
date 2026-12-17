#pragma once

#include <flecs.h>
#include "Pools.hpp"
#include "Spawn.hpp"

namespace study {

// In one version each instance has an IsA relation and the ECS resolves
// inherited data. The other version keeps a Cosmic family index with each
// stable object. Flecs stores and queries only explicit Tune overrides.
template<bool inherit, bool parallel>
class Registry final {
    flecs::world world;
    Models models;
    std::array<flecs::entity_t,families> prefabs{};
    std::vector<flecs::entity_t> ids;
    flecs::query<const Key,const Position> publication;

    flecs::entity entity(uint32_t slot) { return world.entity(ids[slot]); }
    void add(const Unit& unit) {
        auto object = world.entity().set(unit.key).set(unit.position);
        if (unit.motor) object.set(*unit.motor);
        if (unit.cell) object.set(*unit.cell);
        if (unit.cargo) object.set(*unit.cargo);
        if (unit.docked) object.add<Docked>();
        if constexpr (inherit) object.is_a(prefabs[unit.key.family]);
        if (unit.custom) object.set(*unit.custom);
        ids[unit.key.slot] = object.id();
    }
    void systems() {
        if constexpr (inherit) {
            world.system<Position,const Motor,Cell,const Tune>()
                .without<Docked>().multi_threaded(parallel)
                .each([](Position& p, const Motor& m, Cell& c, const Tune& t) { move(p,m,c,t); });
            world.system<Cell,const Tune>().multi_threaded(parallel)
                .each([](Cell& c, const Tune& t) { cool(c,t); });
        } else {
            world.system<Position,const Motor,Cell,const Key,const Tune*>()
                .without<Docked>().multi_threaded(parallel)
                .each([this](Position& p, const Motor& m, Cell& c, const Key& key, const Tune* t) {
                    move(p,m,c,t ? *t : models[key.family]);
                });
            world.system<Cell,const Key,const Tune*>().multi_threaded(parallel)
                .each([this](Cell& c, const Key& key, const Tune* t) {
                    cool(c,t ? *t : models[key.family]);
                });
        }
        world.system<Cargo,const Position,const Cell>().multi_threaded(parallel)
            .each([](Cargo& cargo, const Position& p, const Cell& c) { sortCargo(cargo,p,c); });
        publication = world.query_builder<const Key,const Position>().with<Motor>().cached().build();
    }
public:
    static constexpr bool threaded = parallel;
    flecs::world& runtime() noexcept { return world; }
    cosmic::WorkBatch* sharedWorkers() const noexcept { return nullptr; }
    explicit Registry(const Snapshot& start, bool individual) : models(start.models), ids(start.rows.size()) {
        if constexpr (inherit) {
            world.component<Tune>().add(flecs::OnInstantiate,flecs::Inherit);
            for (size_t i = 0; i < families; ++i)
                prefabs[i] = world.prefab().set(models[i]).id();
        }
        if (individual) {
            for (const auto& unit : start.rows) add(unit);
        } else populate<inherit>(world,start,prefabs,ids);
        systems();
        if constexpr (parallel) world.set_threads(4);
    }
    Registry(const Registry&) = delete;
    Registry& operator=(const Registry&) = delete;

    void retune(uint32_t i, Tune value) {
        if constexpr (inherit) world.entity(prefabs[i]).set(value);
        else models[i] = value;
    }
    void overrideTune(uint32_t i, Tune value) {
        auto object = entity(i);
        if (object.owns<Tune>()) object.remove<Tune>();
        else object.set(value);
    }
    void dock(uint32_t i) {
        auto object = entity(i);
        if (object.has<Docked>()) object.remove<Docked>();
        else object.add<Docked>();
    }
    void conveyor(uint32_t i) {
        auto object = entity(i);
        if (object.has<Cargo>()) object.remove<Cargo>();
        else object.set(Cargo{});
    }
    void replace(const Unit& unit) {
        entity(unit.key.slot).destruct();
        add(unit);
    }
    void update() {
        check(world.progress(1.f/120.f),"ECS requested exit");
    }
    void publish(std::span<Packet> out) {
        publication.each([out](const Key& key, const Position& p) { out[key.slot] = packet(key,p); });
    }
    uint32_t tableCount() const { return uint32_t(ecs_get_world_info(world.c_ptr())->table_count); }
    int64_t flecsAllocations() const {
        return ecs_os_api_malloc_count + ecs_os_api_realloc_count + ecs_os_api_calloc_count;
    }
    void read(Snapshot& snapshot) {
        if constexpr (inherit) {
            for (uint32_t i = 0; i < families; ++i)
                snapshot.models[i] = world.entity(prefabs[i]).get<Tune>();
        } else snapshot.models = models;
        snapshot.rows.resize(ids.size());
        for (uint32_t i = 0; i < ids.size(); ++i) {
            auto object = entity(i);
            check(object.is_alive(),"Stale runtime entity");
            Unit item{};
            item.key = object.get<Key>();
            item.position = object.get<Position>();
            item.docked = object.has<Docked>();
            if (const auto* value = object.try_get<Motor>()) item.motor = *value;
            if (const auto* value = object.try_get<Cell>()) item.cell = *value;
            if (const auto* value = object.try_get<Cargo>()) item.cargo = *value;
            if (object.owns<Tune>()) item.custom = object.get<Tune>();
            if constexpr (inherit) {
                check(object.target(flecs::IsA).id() == prefabs[item.key.family],"Lost prototype");
                check(object.get<Tune>() == item.custom.value_or(snapshot.models[item.key.family]),
                      "Incorrect inherited value");
            }
            snapshot.rows[i] = item;
        }
    }
};

} // namespace study

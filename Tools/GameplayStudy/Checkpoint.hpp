#pragma once

#include <Scene/Document.hpp>
#include "Scenario.hpp"
#include <cmath>
#include <string>

namespace study::checkpoint {
namespace sc = cosmic::scene;

// Private schema for the experiment. Keep stable object references in a
// real Cosmic document. The C# player has no dependency on these numbers.
constexpr sc::AssetId clockScript = 9200, modelScript = 9201, unitScript = 9202;

inline glm::vec3 pack(Tune t) { return {float(t.speed),float(t.drain),float(t.cooling)}; }
inline uint32_t whole(float n, uint32_t maximum) {
    check(n >= 0 && n <= float(maximum) && n == std::trunc(n),"Non-integral checkpoint value");
    return uint32_t(n);
}
inline Tune tune(glm::vec3 v) {
    return {whole(v.x,16),whole(v.y,5),whole(v.z,4)};
}

inline std::string encode(const Snapshot& data) {
    sc::Document doc;
    doc.lastId = data.last;
    doc.objects.reserve(1+families+data.rows.size());
    const auto add = [&](uint64_t id, const char* name, sc::AssetId script) -> sc::Object& {
        auto& object = doc.objects.emplace_back();
        object.transform.id = id;
        object.name = name;
        object.scripts.push_back(script);
        return object;
    };
    add(1,"Clock",clockScript).scriptFields = sc::ScriptFields({{clockScript,1,int32_t(data.tick)}});
    for (uint32_t i = 0; i < families; ++i)
        add(base+i,"Model",modelScript).scriptFields = sc::ScriptFields({{modelScript,1,pack(data.models[i])}});
    for (const auto& unit : data.rows) {
        auto& object = add(unit.key.id,"Cart",unitScript);
        const auto output = packet(unit.key,unit.position);
        object.transform.local[3] = {output.x,0,output.z,1};
        std::vector<sc::ScriptField> fields;
        fields.reserve(7);
        fields.push_back({unitScript,1,int32_t(unit.key.slot)});
        fields.push_back({unitScript,2,sc::ObjectReference{base+unit.key.family}});
        if (unit.custom) fields.push_back({unitScript,3,pack(*unit.custom)});
        if (unit.motor) {
            fields.push_back({unitScript,4,glm::vec3(unit.motor->dx,unit.motor->dz,0)});
            fields.push_back({unitScript,5,glm::vec3(unit.cell->charge,unit.cell->heat,0)});
        }
        if (unit.cargo)
            fields.push_back({unitScript,6,glm::vec3(unit.cargo->progress,unit.cargo->delivered,0)});
        if (unit.docked) fields.push_back({unitScript,7,true});
        object.scriptFields = sc::ScriptFields(std::move(fields));
    }
    return doc.encode();
}

struct Values {
    std::span<const sc::ScriptField> remaining;
    Values(const sc::Object& object, sc::AssetId script) : remaining(object.scriptFields.all()) {
        check(!object.transform.parent && object.scripts.size() == 1 && object.scripts[0] == script,
              "Wrong checkpoint schema");
    }
    bool has(uint32_t key) const { return !remaining.empty() && remaining.front().id == key; }
    template<class T>
    T take(uint32_t key) {
        check(has(key),"Missing checkpoint property");
        const auto result = std::get<T>(remaining.front().value);
        remaining = remaining.subspan(1);
        return result;
    }
    void end() const { check(remaining.empty(),"Unknown checkpoint property"); }
};

inline Snapshot decode(std::string_view input) {
    auto doc = sc::Document::decode(input);
    check(doc.objects.size() > 1+families && doc.objects[0].transform.id == 1,"Missing yard");
    Snapshot result{};
    result.last = doc.lastId;
    Values clock(doc.objects[0],clockScript);
    result.tick = uint32_t(clock.take<int32_t>(1));
    clock.end();
    for (uint32_t i = 0; i < families; ++i) {
        const auto& object = doc.objects[1+i];
        check(object.transform.id == base+i,"Unexpected model key");
        Values values(object,modelScript);
        result.models[i] = tune(values.take<glm::vec3>(1));
        values.end();
    }
    result.rows.resize(doc.objects.size()-(1+families));
    for (const auto& object : std::span(doc.objects).subspan(1+families)) {
        Values values(object,unitScript);
        const auto i = uint32_t(values.take<int32_t>(1));
        const auto model = values.take<sc::ObjectReference>(2).id;
        check(i < result.rows.size() && !result.rows[i].key.id && model >= base && model-base < families,
              "Invalid slot or model reference");
        auto& item = result.rows[i];
        item.key = {object.transform.id,i,uint32_t(model-base)};
        const auto& translation = object.transform.local[3];
        item.position = {whole(translation.x*256,65535),whole(translation.z*256,65535)};
        if (values.has(3)) item.custom = tune(values.take<glm::vec3>(3));
        if (values.has(4)) {
            const auto m = values.take<glm::vec3>(4), c = values.take<glm::vec3>(5);
            item.motor = Motor{whole(m.x,4),whole(m.y,4)};
            item.cell = Cell{whole(c.x,512),whole(c.y,95)};
        }
        if (values.has(6)) {
            const auto c = values.take<glm::vec3>(6);
            item.cargo = Cargo{whole(c.x,255),whole(c.y,1u<<24)};
        }
        if (values.has(7)) item.docked = values.take<bool>(7);
        check(item.cell || (!item.cargo && !item.docked),"Orphan cart component");
        values.end();
    }
    return result;
}
} // namespace study::checkpoint

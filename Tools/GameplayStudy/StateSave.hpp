#pragma once

#include "Checkpoint.hpp"
#include <Storage/SaveArchive.hpp>

// Game-specific payloads. Storage only knows record IDs, schema versions
// and integrity. Neither the file nor the upgrade path uses a Flecs ID.
namespace study::saved {
namespace archive = cosmic::storage;
using archive::BinaryInput;
using archive::BinaryOutput;
using B=std::byte;
constexpr archive::GameId game{B{0xe4},B{0xa6},B{0x78},B{0x23},B{0x1d},B{0xa9},B{0x41},B{0x86},
                               B{0xb3},B{0xc6},B{0xf6},B{0x24},B{0x17},B{0xdf},B{0xef},B{0x1b}};
constexpr archive::SaveKey clockKey{checkpoint::clockScript,0};
constexpr archive::SaveKey modelKey{checkpoint::modelScript,0};
constexpr archive::SaveKey unitsKey{checkpoint::unitScript,0};
constexpr archive::SaveLimits limits{3,2u<<20};
constexpr uint32_t clockBytes=17;
constexpr uint32_t modelBytes=3*families;
constexpr uint32_t maxActors=65536;
constexpr uint64_t first=base+families;
constexpr uint8_t drive=1,conveyor=2,overrideModel=4,parked=8;

inline void verifyCount(size_t count) {
    check(count>=1024 && count<=maxActors && std::has_single_bit(count),"Invalid publication capacity");
}

// At each replacement, slot = 1009*tick + 7919*(ordinal+N/64) mod N.
// 1009 is invertible for every supported power of two. In the scaled slot
// space each replacement moves by one per tick. The next offset in that
// circular order tells us which replacement most recently visited a slot.
// This verifies every durable ID, including retirements, without replaying
// a potentially very long session or allocating a table of retired actors.
class Lifetimes {
    static constexpr uint32_t inverse=[] {
        uint32_t x=1;
        for (int i=0;i<5;++i) x*=2u-1009u*x;
        return x;
    }();
    static_assert(inverse*1009u==1u);
    struct Offset { uint32_t phase,ordinal; };
    std::array<Offset,maxActors/1024> schedule{};
    uint32_t slots,stamp,rate;
public:
    Lifetimes(Mode mode,uint32_t count,uint32_t tick)
        : slots(count),stamp(tick),rate(mode==Mode::Churn ? slots/1024 : 0) {
        verifyCount(slots);
        for (uint32_t j=0;j<rate;++j)
            schedule[j]={((j+slots/64)*7919u*inverse)&(slots-1),j};
        std::ranges::sort(std::span(schedule).first(rate),{},&Offset::phase);
    }
    uint64_t last() const { return first-1+slots+uint64_t(stamp)*rate; }
    uint64_t owner(uint32_t slot) const {
        if (!rate) return first+slot;
        const auto phase=(slot*inverse-stamp)&(slots-1);
        const auto runs=std::span(schedule).first(rate);
        const auto next=std::ranges::lower_bound(runs,phase,{},&Offset::phase);
        const auto [offset,ordinal]=next==runs.end() ? runs.front() : *next;
        const auto age=(offset-phase)&(slots-1);
        if (age>=stamp) return first+slot;
        return first+slots+uint64_t(stamp-age-1)*rate+ordinal;
    }
};

inline void validate(Tune tune) {
    check(tune.speed>=1 && tune.speed<=16 && tune.drain>=2 && tune.drain<=5 &&
          tune.cooling>=1 && tune.cooling<=4,"Invalid model values");
}

inline size_t actorBytes(Mode mode,const Snapshot& state) {
    verifyCount(state.rows.size());
    check(uint32_t(mode)<names.size(),"Invalid schedule");
    check(state.tick<UINT32_MAX,"Simulation tick exhausted");
    Lifetimes lifetime(mode,uint32_t(state.rows.size()),state.tick);
    check(state.last==lifetime.last(),"Incorrect actor high-water mark");
    for (auto model:state.models) validate(model);
    size_t result{};
    for (uint32_t i=0;i<state.rows.size();++i) {
        const auto& row=state.rows[i];
        check(row.key.slot==i && row.key.id==lifetime.owner(i) && row.key.family<families,
              "Retired actor, wrong slot or invalid model reference");
        check(row.position.x<65536 && row.position.z<65536,"Invalid grid position");
        const auto initial=spawn(mode,i,row.key.id);
        check(row.key.family==initial.key.family && row.motor==initial.motor &&
              bool(row.cell)==bool(row.motor) && (row.cell || (!row.cargo && !row.docked)),
              "Actor components do not match this schedule");
        if (mode!=Mode::Churn)
            check(row.docked==initial.docked && bool(row.cargo)==bool(initial.cargo),"Unexpected component change");
        if (row.cell) check(row.cell->charge<=512 && row.cell->heat<=95,"Invalid cell data");
        if (row.cargo) check(row.cargo->progress<=255 && row.cargo->delivered<=1+state.tick/16,
                             "Invalid delivery data");
        if (row.custom) validate(*row.custom);
        result+=15+(row.custom ? 3 : 0)+(row.motor ? 5 : 0)+(row.cargo ? 5 : 0);
    }
    return result;
}

inline void put(BinaryOutput& out,Tune tune) {
    out.put(uint8_t(tune.speed));
    out.put(uint8_t(tune.drain));
    out.put(uint8_t(tune.cooling));
}
inline Tune tune(BinaryInput& in) {
    return {in.get<uint8_t>(),in.get<uint8_t>(),in.get<uint8_t>()};
}

inline std::vector<B> encode(Mode mode,const Snapshot& state,uint32_t slot,uint64_t serial) {
    const auto bodyBytes=actorBytes(mode,state);
    std::vector<B> bytes(archive::saveBytes(3,clockBytes+modelBytes+bodyBytes,limits));
    archive::SaveWriter writer(bytes,{game,serial,state.tick,slot},3,limits);
    writer.record(clockKey,1,clockBytes,[&](BinaryOutput& out){
        out.put(uint8_t(mode));
        out.put(uint32_t(state.rows.size()));
        out.put(families);
        out.put(state.last);
    });
    writer.record(modelKey,1,modelBytes,[&](BinaryOutput& out){
        for (auto model:state.models) put(out,model);
    });
    writer.record(unitsKey,1,bodyBytes,[&](BinaryOutput& out){
        for (const auto& unit:state.rows) {
            out.put(unit.key.id);
            out.put(uint16_t(unit.key.family));
            out.put(uint16_t(unit.position.x));
            out.put(uint16_t(unit.position.z));
            out.put(uint8_t((unit.motor ? drive : 0) | (unit.cargo ? conveyor : 0) |
                            (unit.custom ? overrideModel : 0) | (unit.docked ? parked : 0)));
            if (unit.custom) put(out,*unit.custom);
            if (unit.motor) {
                out.put(uint8_t(unit.motor->dx));
                out.put(uint8_t(unit.motor->dz));
                out.put(uint16_t(unit.cell->charge));
                out.put(uint8_t(unit.cell->heat));
            }
            if (unit.cargo) {
                out.put(uint8_t(unit.cargo->progress));
                out.put(unit.cargo->delivered);
            }
        }
    });
    (void)writer.finish();
    return bytes;
}

inline Snapshot decode(Mode expected,archive::Bytes bytes,uint32_t slot,uint64_t serial) {
    const archive::SaveView file(bytes,limits);
    const auto info=file.info();
    check(info.game==game && info.slot==slot && info.serial==serial && info.tick<UINT32_MAX &&
          file.size()==3,"Wrong game, slot, serial, tick or record count");
    const auto record=[&](archive::SaveKey key){
        auto row=file.find(key);
        check(row && row->version==1,"Unknown or missing gameplay record");
        return BinaryInput(row->payload);
    };
    Snapshot state{};
    state.tick=uint32_t(info.tick);
    auto clock=record(clockKey);
    check(clock.get<uint8_t>()==uint32_t(expected),"Wrong simulation schedule");
    const auto count=clock.get<uint32_t>();
    verifyCount(count);
    check(clock.get<uint32_t>()==families,"Wrong model library");
    state.last=clock.get<uint64_t>();
    clock.requireEnd();
    auto models=record(modelKey);
    for (auto& model:state.models) model=tune(models);
    models.requireEnd();
    auto units=record(unitsKey);
    check(units.remaining()>=size_t(count)*15 && units.remaining()<=size_t(count)*28,"Invalid actor byte count");
    state.rows.resize(count);
    for (uint32_t i=0;i<count;++i) {
        auto& row=state.rows[i];
        row.key={units.get<uint64_t>(),i,units.get<uint16_t>()};
        row.position={units.get<uint16_t>(),units.get<uint16_t>()};
        const auto flags=units.get<uint8_t>();
        check(!(flags&0xf0),"Unknown actor flags");
        if (flags&overrideModel) row.custom=tune(units);
        if (flags&drive) {
            row.motor=Motor{units.get<uint8_t>(),units.get<uint8_t>()};
            row.cell=Cell{units.get<uint16_t>(),units.get<uint8_t>()};
        }
        if (flags&conveyor) row.cargo=Cargo{units.get<uint8_t>(),units.get<uint32_t>()};
        row.docked=(flags&parked)!=0;
    }
    units.requireEnd();
    (void)actorBytes(expected,state);
    return state;
}

// A legacy file contains no game or schedule identifier. Only accept it
// through the explicit migration path with a known scenario. Check the
// complete old representation before emitting a separate new file.
inline std::vector<B> migrate(Mode mode,std::string_view text,uint32_t slot,uint64_t serial) {
    auto state=checkpoint::decode(text);
    check(state.tick<=INT32_MAX && checkpoint::encode(state)==text,"Not a canonical legacy checkpoint");
    return encode(mode,state,slot,serial);
}

} // namespace study::saved

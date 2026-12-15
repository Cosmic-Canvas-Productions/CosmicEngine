#include "Level.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace cosmic::scene {
namespace {
void check(std::stop_token stop) {
    if (stop.stop_requested()) throw std::runtime_error("Level preparation cancelled");
}
} // namespace

LevelLoad::LevelLoad(const Session& active,Revision revision,const LevelLimits& maximum,Origin from)
    : expected(revision), limits(maximum), source(from), catalog(active.shareCatalog()),
      graphs(std::make_shared<TrackingResource>(limits.graphBytes)) {
    if (source!=Origin::Playing && source!=Origin::Editing) throw std::invalid_argument("Invalid level origin");
    active.require(expected,source==Origin::Playing);
    if (!limits.objects || limits.objects>Document::maxObjects || !limits.inputBytes ||
        limits.inputBytes>64*1024*1024)
        throw std::invalid_argument("Invalid level limits");
}

void LevelLoad::prepare(std::string_view bytes,std::span<const ScriptRule> rules,std::stop_token cancel) {
    if (attempted) throw std::logic_error("Level preparation already attempted");
    attempted=true;
    check(cancel);
    auto doc=Document::parseLevel(bytes,limits,usage,cancel);
    check(cancel);
    if (catalog) {
        size_t ordinal{};
        for (const auto& object : doc.objects) {
            if (!(ordinal++&255)) check(cancel);
            if (object.mesh) catalog->validate(*object.mesh);
        }
    }
    check(cancel);
    auto scene=std::unique_ptr<Session>(new Session(std::move(doc),0,graphs));
    scene->library=catalog;
    check(cancel);
    // Unlike a data-only editor load, every attached script must exist
    // and every saved override must be compatible before play can start.
    scene->refreshScripts(scene->revision(),rules);
    check(cancel);
    // Conversions can change the storage of a saved field. Apply the
    // document budget to the final representation as well as the input.
    if (scene->scriptMigration().fields) {
        usage.documentBytes=0;
        for (const auto& object : scene->authored.objects) {
            const size_t charge=object.storageBytes();
            if (charge>limits.documentBytes-usage.documentBytes)
                throw std::length_error("Upgraded level exceeds the document budget");
            usage.documentBytes+=charge;
        }
    }
    pending=std::move(scene);
}

const Session& LevelLoad::candidate() const {
    if (!pending || ready) throw std::logic_error("No pending level");
    return *pending;
}

void LevelLoad::prime(std::span<const PlayReserve> requests,std::stop_token cancel) {
    const auto revision=candidate().revision();
    check(cancel);
    pending->enterLevel(revision,requests,limits.reserveBytes,limits.objects,cancel);
    try {
        check(cancel);
        auto memory=graphs->stats();
        usage.graphBytes=memory.bytes;
        usage.graphPeak=memory.peakBytes;
        usage.objects=pending->world().size();
        usage.bodies=pending->bodyCount();
        usage.instances=uint32_t(pending->playInstances().size());
        usage.reserveBytes=pending->playReserveBytes();
        usage.indexBytes=sizeof(Session::RowFlags)*pending->rowIndex.capacity()+
                         pending->display->flags.capacity()+
                         sizeof(uint32_t)*pending->display->affected.capacity();
        ready=true;
    } catch (...) {
        pending.reset();
        throw;
    }
}

const LevelCost& LevelLoad::cost() const {
    if (!ready) throw std::logic_error("Level has not been primed");
    return usage;
}

bool LevelLoad::matches(const Session& active) const noexcept {
    return ready && pending->playing() && (source==Origin::Playing)==active.playing() &&
           expected==active.revision() &&
           catalog==active.shareCatalog();
}

void LevelLoad::commitStart(Session& editor) {
    if (source!=Origin::Editing || !matches(editor)) throw std::logic_error("Stale initial level");
    editor.require(expected,false);
    ++editor.sequence;
}

Session& LevelLoad::world() {
    if (!ready || !pending->playing()) throw std::logic_error("No prepared world");
    return *pending;
}

} // namespace cosmic::scene

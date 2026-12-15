#include "SaveSlot.hpp"
#include "ArchiveCheck.h"
#include "LocalFiles.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <string>

namespace cosmic::storage {
namespace {
using local::Path;
using local::File;
using local::Access;
constexpr size_t historyLimit=16;
constexpr char hex[]="0123456789abcdef";

std::string gameName(GameId id) {
    std::string name;
    name.reserve(32);
    for (const auto value:id) {
        name.push_back(hex[uint8_t(value)>>4]);
        name.push_back(hex[uint8_t(value)&15]);
    }
    return name;
}

std::string generation(uint64_t number) {
    std::string name="save-0000000000000000.csave";
    for (size_t i=21;i>5;number>>=4) name[--i]=hex[number&15];
    return name;
}

[[noreturn]] void layout() {
    throw SlotError(SlotFailure::layout,"Invalid or ambiguous save generation name");
}

[[noreturn]] void incompatible() {
    throw SlotError(SlotFailure::incompatible,"Unknown format, game, slot or save generation");
}

[[noreturn]] void stale() {
    throw SlotError(SlotFailure::stale,"Save slot changed since it was read");
}

struct Entry { uint64_t serial{}; Path path; bool retire{}; };

struct Generations {
    std::array<Entry,historyLimit> entries{};
    size_t count{};

    explicit Generations(const Path& folder) {
        size_t seen{};
        for (const auto& entry:std::filesystem::directory_iterator(folder)) {
            if (++seen>256) throw SlotError(SlotFailure::limit,"Save directory contains too many files");
            const auto leaf=entry.path().filename().u8string();
            std::string_view name(reinterpret_cast<const char*>(leaf.data()),leaf.size());
            if (!name.starts_with("save-") && !name.ends_with(".csave")) continue;
            if (name.size()!=27) layout();
            uint64_t value{};
            const auto end=name.data()+21;
            const auto parsed=std::from_chars(name.data()+5,end,value,16);
            if (parsed.ec!=std::errc{} || parsed.ptr!=end || !value || name!=generation(value)) layout();
            if (count==entries.size()) throw SlotError(SlotFailure::limit,"Too many save generations");
            entries[count++]={value,entry.path()};
        }
        auto active=rows();
        std::ranges::sort(active,std::greater<>{},&Entry::serial);
        for (size_t i=1;i<count;++i) if (active[i].serial==active[i-1].serial) layout();
    }

    std::span<Entry> rows() noexcept { return std::span(entries).first(count); }
};

struct Image {
    std::unique_ptr<std::byte[]> buffer;
    size_t capacity{},length{};
    SlotRevision revision{};
    bool damaged{};
    std::optional<SaveView> verified;

    Bytes load(const Path& path,SaveLimits limits,std::stop_token stop) {
        local::check(stop);
        File file(path,Access::read);
        const auto size=file.size();
        if (size>limits.bytes) throw SlotError(SlotFailure::limit,"Stored file exceeds the byte limit");
        if (size>capacity) {
            buffer.reset();
            buffer=std::make_unique_for_overwrite<std::byte[]>(size_t(size));
            capacity=size_t(size);
        }
        length=size_t(size);
        Buffer bytes(buffer.get(),length);
        file.read(bytes,stop);
        if (file.size()!=length) stale();
        return bytes;
    }

    // Reuse a single allocation when checking the previous generation
    // and planning cleanup. Read-only calls keep the first valid image.
    void select(Generations& files,GameId game,uint32_t slot,SaveLimits limits,
                bool cleanup,std::stop_token stop) {
        if (!files.count) return;
        revision.latest=files.entries.front().serial;
        for (auto& entry:files.rows()) {
            const auto bytes=load(entry.path,limits,stop);
            std::optional<SaveView> view;
            try {
                view.emplace(bytes);
            } catch (const std::logic_error&) {
                if (!detail::damagedImage(bytes)) incompatible();
                damaged=true;
                continue;
            }
            const auto info=view->info();
            if (info.game!=game || info.slot!=slot || info.serial!=entry.serial) incompatible();
            if (view->size()>limits.records) throw SlotError(SlotFailure::limit,"Stored file exceeds the record limit");
            if (!revision.selected) {
                revision.selected=entry.serial;
                revision.digest=view->digest();
                if (!cleanup) {
                    verified=view;
                    return;
                }
            } else {
                entry.retire=true;
            }
        }
        if (!revision.selected) throw SlotError(SlotFailure::corrupt,"No intact save generation remains");
    }
};

bool prepare(const Path& folder,bool create) {
    const auto game=folder.parent_path();
    if (!local::directory(game.parent_path(),false))
        throw SlotError(SlotFailure::layout,"Save root does not exist");
    return local::directory(game,create) && local::directory(folder,create);
}

} // namespace

uint64_t SlotRevision::next() const {
    if (latest==UINT64_MAX) throw SlotError(SlotFailure::limit,"Save slot serial exhausted");
    return latest+1;
}

SaveSlot::SaveSlot(const Path& root,GameId id,uint32_t index,SaveLimits bounds)
    : game(id),slot(index),limits{std::min(bounds.records,SaveLimits::maxRecords),
                                std::min(bounds.bytes,SaveLimits::maxBytes)} {
    if (root.empty() || root.native().find(Path::value_type{})!=Path::string_type::npos || game==GameId{})
        throw std::invalid_argument("Provide a local save root and game identity");
    (void)saveBytes(0,0,limits);
    folder=std::filesystem::absolute(root)/gameName(id)/("slot-"+std::to_string(index));
}

SlotImage SaveSlot::read(std::stop_token stop) const {
    local::check(stop);
    if (!prepare(folder,false)) return {};
    File lease(folder/"slot.lock",Access::lease);
    Generations files(folder);
    Image selected;
    selected.select(files,game,slot,limits,false,stop);
    local::check(stop);
    SlotImage result;
    result.stamp=selected.revision;
    result.verified=selected.verified;
    result.buffer=std::move(selected.buffer);
    result.count=selected.length;
    return result;
}

SlotCommit SaveSlot::commit(SlotRevision expected,Bytes bytes,std::stop_token stop) const {
    local::check(stop);
    const SaveView candidate(bytes,limits);
    const auto info=candidate.info();
    if (info.game!=game || info.slot!=slot || info.serial!=expected.next()) incompatible();
    SlotCommit receipt{{info.serial,info.serial,candidate.digest()}};
    const auto target=folder/generation(info.serial);
    prepare(folder,true);
    File lease(folder/"slot.lock",Access::lease);
    Generations files(folder);
    if (expected.latest!=(files.count ? files.entries.front().serial : 0)) stale();
    if (files.count==historyLimit) throw SlotError(SlotFailure::limit,"Preserve and inspect the old save files");
    {
        Image current;
        current.select(files,game,slot,limits,true,stop);
        if (expected!=current.revision) stale();
        receipt.cleanupPending=current.damaged;
    }

    local::check(stop);
    local::Pending staged(folder);
    staged.write(bytes,stop);
    local::check(stop);
    staged.publish(target,receipt);

    // From here on the caller must receive the new revision. Delete only
    // validated, superseded files, and never the last known-good image.
    if (receipt.syncPending) {
        receipt.cleanupPending=true;
    } else {
        for (const auto& entry:files.rows()) {
            if (entry.retire && !local::removeFile(entry.path)) receipt.cleanupPending=true;
        }
    }
    return receipt;
}

} // namespace cosmic::storage

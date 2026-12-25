#include "Session.hpp"

#include <algorithm>
#include <array>

namespace cosmic::scene {

void Session::touchOutline() noexcept {
    lastRange={};
    recentSlots[outline%recentSlots.size()]=UINT32_MAX;
    // A replacement document has no relation to the old slot order.
    unavailableThrough=++outline;
}

void Session::recordOutline(uint32_t slot, OutlineRange range, const Entry& edit, bool forward) noexcept {
    lastRange=range;
    recentSlots[outline%recentSlots.size()]=slot;
    ++outline;
    const auto record=[&](OutlineRange change) {
        auto& next=outlineLog[outlineCursor];
        unavailableThrough=std::max(unavailableThrough,next.version);
        next={outline,change};
        outlineCursor=(outlineCursor+1)%maxOutlinePatches;
    };
    if (slot!=UINT32_MAX) return record({slot,1,1});
    if (range.removed || range.inserted) return record(range);

    // Every group here has one revision. Dropping even one part of it
    // invalidates the entire group for older readers.
    size_t saved=0;
    if (edit.kind==Kind::Group) {
        if (edit.after.size()>=maxOutlinePatches) { unavailableThrough=outline; return; }
        // The last row is new. Its children keep their existing slots,
        // but each acquired or lost a parent link in this same revision.
        record({edit.records.front().slot,forward ? 0u : 1u,forward ? 1u : 0u});
        for (const auto& child : edit.after) record({editing->find(child.id).slot,1,1});
        return;
    }
    if (edit.kind==Kind::Bodies) {
        if (edit.bodyChanges.size()>maxOutlinePatches) { unavailableThrough=outline; return; }
        for (const auto& change : edit.bodyChanges) record({change.slot,1,1});
        return;
    }
    if (edit.kind==Kind::Visual || edit.kind==Kind::Replace) {
        for (size_t i=0;i<edit.records.size();i+=2) {
            if (++saved>maxOutlinePatches) { unavailableThrough=outline; return; }
            record({edit.records[i].slot,1,1});
        }
        for (size_t i=0;i<edit.after.size();++i) {
            if (edit.before[i].parent==edit.after[i].parent) continue;
            auto changed=editing->find(edit.after[i].id).slot;
            if (std::ranges::binary_search(edit.records,changed,{},&Saved::slot)) continue;
            if (++saved>maxOutlinePatches) { unavailableThrough=outline; return; }
            record({changed,1,1});
        }
        return;
    }
    const auto& rows=edit.records;
    if (forward==(edit.kind==Kind::Insert)) {
        // Restore from the front. Each remaining index refers to a slot
        // in the document after the preceding ranges have been restored.
        for (size_t i=0;i<rows.size();) {
            if (++saved>maxOutlinePatches) { unavailableThrough=outline; return; }
            const auto begin=i++;
            while (i<rows.size() && rows[i].slot==rows[i-1].slot+1) ++i;
            record({rows[begin].slot,0,uint32_t(i-begin)});
        }
    } else {
        // Remove from the back so the pending removals keep their indices.
        for (size_t i=rows.size();i;) {
            if (++saved>maxOutlinePatches) { unavailableThrough=outline; return; }
            const auto end=i--;
            while (i && rows[i].slot==rows[i-1].slot+1) --i;
            record({rows[i].slot,uint32_t(end-i),0});
        }
    }
}

size_t Session::outlineChanges(uint64_t since, std::span<uint32_t> slots) const noexcept {
    if (since>=outline || outline-since>recentSlots.size() || outline-since>slots.size()) return 0;
    size_t used=0;
    for (auto v=since;v<outline;++v) {
        const auto slot=recentSlots[v%recentSlots.size()];
        if (slot==UINT32_MAX) return 0;
        slots[used++]=slot;
    }
    return used;
}

bool Session::outlineRange(uint64_t since, OutlineRange& output) const noexcept {
    if (since>=outline || outline-since!=1 || (!lastRange.inserted && !lastRange.removed)) return false;
    output=lastRange;
    return true;
}

std::optional<size_t> Session::outlinePatch(uint64_t since, std::span<OutlineRange> output) const noexcept {
    if (since>=outline || since<unavailableThrough || outline-since>maxOutlinePatches) return {};
    // Walk backward to recover the previous size. There can be several
    // disjoint ranges for one command, including an undo.
    size_t edits=0;
    uint32_t before=editing->size();
    auto recent=[&](size_t back) -> const OutlineEdit& {
        return outlineLog[(outlineCursor+maxOutlinePatches-back)%maxOutlinePatches];
    };
    while (edits<maxOutlinePatches && recent(edits+1).version>since) {
        const auto change=recent(++edits).range;
        before=before-change.inserted+change.removed;
    }
    if (!edits) return {};

    // A piece refers to an interval of retained rows from the old view,
    // or to rows that must be fetched from the final document. Splitting
    // the two ends of a replacement adds at most two pieces per edit.
    // These fixed arrays never scale with the number of scene objects.
    struct Piece { uint32_t source,length; };
    static constexpr uint32_t fresh=UINT32_MAX;
    std::array<Piece,2*maxOutlinePatches+1> pieces;
    size_t count=0;
    if (before) pieces[count++]={0,before};
    auto split=[&](uint32_t at) {
        size_t i=0;
        while (i<count && at) {
            auto& part=pieces[i++];
            if (at>=part.length) {
                at-=part.length;
                continue;
            }
            std::move_backward(pieces.begin()+i,pieces.begin()+count,pieces.begin()+count+1);
            ++count;
            pieces[i]={part.source==fresh ? fresh : part.source+at,part.length-at};
            part.length=at;
            break;
        }
        return i;
    };
    for (size_t i=edits;i>0;--i) {
        const auto [first,removed,inserted]=recent(i).range;
        const auto lo=split(first);
        const auto hi=split(first+removed);
        const auto next=lo+size_t(inserted!=0);
        if (next>hi) std::move_backward(pieces.begin()+hi,pieces.begin()+count,pieces.begin()+count+1);
        else if (next<hi) std::move(pieces.begin()+hi,pieces.begin()+count,pieces.begin()+next);
        if (inserted) pieces[lo]={fresh,inserted};
        count=count-hi+next;
    }
    // Merge adjacent holes and omit inserts that were already undone or
    // deleted. Ranges are sorted, nonoverlapping and in final coordinates.
    size_t used=0;
    uint32_t old=0,position=0,added=0;
    for (size_t i=0;i<=count;++i) {
        const auto part=i<count ? pieces[i] : Piece{before,0};
        if (part.source==fresh) { added+=part.length; continue; }
        if (part.source!=old || added) {
            if (used==output.size()) return {};
            output[used++]={position,part.source-old,added};
        }
        old=part.source+part.length;
        position+=added+part.length;
        added=0;
    }
    return used;
}

} // namespace cosmic::scene

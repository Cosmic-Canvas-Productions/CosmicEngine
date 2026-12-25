#include "TransformGraph.hpp"
#include "SlotSet.hpp"
#include "PoseStream.h"
#include "PoseBindings.hpp"
#include "Session.hpp"

#include <Core/WorkBatch.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <type_traits>
#include <numeric>
#include <stdexcept>
#if (defined(__SSE2__) || defined(_M_X64)) && !defined(COSMIC_SCALAR_TRANSFORMS)
#include <emmintrin.h>
#define COSMIC_MATRIX_SSE2
#endif

namespace cosmic::scene {
namespace {
constexpr uint32_t blockSize = 512;

template<class T=TransformGraph>
uint64_t nextGeneration() {
    static std::atomic_uint64_t serial{};
    auto old = serial.load(std::memory_order_relaxed);
    do {
        if (old == UINT64_MAX) throw std::overflow_error("Scene generation exhausted");
    } while (!serial.compare_exchange_weak(old,old+1,std::memory_order_relaxed));
    return old+1;
}

std::pmr::memory_resource* requireStorage(std::pmr::memory_resource* memory) {
    if (!memory) throw std::invalid_argument("Null scene memory resource");
    return memory;
}

glm::mat4 compose(const glm::mat4& parent, const glm::mat4& local) {
#ifdef COSMIC_MATRIX_SSE2
    // Keep the four rows together. Preserve GLM's column-wise sequence,
    // including the homogeneous term, for exact replay of existing poses.
    const auto x = std::bit_cast<__m128>(parent[0]);
    const auto y = std::bit_cast<__m128>(parent[1]);
    const auto z = std::bit_cast<__m128>(parent[2]);
    const auto w = std::bit_cast<__m128>(parent[3]);
    const auto column = [&](const glm::vec4& v) {
        auto value = _mm_mul_ps(x,_mm_set1_ps(v.x));
        value = _mm_add_ps(value,_mm_mul_ps(y,_mm_set1_ps(v.y)));
        value = _mm_add_ps(value,_mm_mul_ps(z,_mm_set1_ps(v.z)));
        value = _mm_add_ps(value,_mm_mul_ps(w,_mm_set1_ps(v.w)));
        return std::bit_cast<glm::vec4>(value);
    };
    return {column(local[0]),column(local[1]),column(local[2]),column(local[3])};
#else
    return parent*local;
#endif
}

void validate(const glm::mat4& pose) {
#ifdef COSMIC_MATRIX_SSE2
    // The affine row admits either sign of zero. Compare it numerically.
    const auto row = _mm_set_ps(pose[3].w,pose[2].w,pose[1].w,pose[0].w);
    if (_mm_movemask_ps(_mm_cmpeq_ps(row,_mm_set_ps(1,0,0,0))) != 15)
        throw std::invalid_argument("Non-affine scene transform");
    // NaN and infinity are exactly the binary32 values with every
    // exponent bit set. Inspect every lane of each affine matrix.
    const auto invalid = [](const glm::vec4& v) {
        const auto exponent = _mm_set1_epi32(0x7f800000);
        const auto bits = std::bit_cast<__m128i>(v);
        return _mm_cmpeq_epi32(_mm_and_si128(bits,exponent),exponent);
    };
    const auto a = _mm_or_si128(invalid(pose[0]),invalid(pose[1]));
    const auto b = _mm_or_si128(invalid(pose[2]),invalid(pose[3]));
    if (_mm_movemask_epi8(_mm_or_si128(a,b)) != 0)
        throw std::invalid_argument("Nonfinite scene transform");
#else
    if (pose[0].w != 0 || pose[1].w != 0 || pose[2].w != 0 || pose[3].w != 1)
        throw std::invalid_argument("Non-affine scene transform");
    // Keep component selection constant. Checked GLM indexing can turn
    // a pair of short loops into a branch for every matrix element.
    const auto finite = [](const glm::vec4& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    };
    if (!finite(pose[0]) || !finite(pose[1]) || !finite(pose[2]) || !finite(pose[3]))
        throw std::invalid_argument("Nonfinite scene transform");
#endif
    // This graph composes forward maps. Validate the composed entries,
    // not their volume. Even a well-conditioned change of units can have
    // a determinant outside the float range. Inverse users validate
    // invertibility separately, and a zero scale is a legal forward map.
}
} // namespace

TransformGraph::TransformGraph(std::pmr::memory_resource& memory)
    // Use the throwing size constructor even for empty arrays. An allocator-
    // only vector constructor is noexcept, yet MSVC's checked iterators can
    // allocate a proxy from the supplied resource during construction.
    : token(nextGeneration()), ids(0,&memory), ordered(0,&memory), links(0,&memory),
      locals(0,&memory), worlds(0,&memory), staged(0,&memory), visits(0,&memory),
      pending(0,&memory), published(0,&memory), path(0,&memory), boundaries(0,&memory), traversal(0,&memory) {}

TransformGraph::TransformGraph(std::span<const Transform> objects, std::pmr::memory_resource* memory,
                               uint32_t reserveSlots)
    : TransformGraph(*requireStorage(memory)) {
    if (objects.size() >= none) throw std::length_error("Too many scene objects");
    const auto count = uint32_t(objects.size());
    roots = count;
    capacity = std::max(count,reserveSlots);
    if (capacity == none) throw std::length_error("Too many reserved slots");
    ids.reserve(capacity);
    locals.reserve(capacity);
    ordered.reserve(capacity);
    links.reserve(capacity);
    worlds.reserve(capacity);
    staged.reserve(capacity);
    visits.reserve(capacity);
    ordered.resize(count);
    links.resize(count);
    worlds.resize(count);
    staged.resize(count);
    visits.resize(count);
    pending.reserve(capacity);
    published.reserve(capacity);
    path.reserve(capacity);
    boundaries.reserve(capacity/blockSize+2);
    traversal.reserve(capacity);
    for (const auto& object : objects) {
        if (!object.id) throw std::invalid_argument("Zero scene object ID");
        validate(object.local);
        ids.push_back(object.id);
        locals.push_back(object.local);
    }
    std::iota(ordered.begin(),ordered.end(),0u);
    auto byId = [&](uint32_t slot) { return ids[slot]; };
    if (!std::ranges::is_sorted(ordered,{},byId)) std::ranges::sort(ordered,{},byId);
    for (uint32_t i = 0; i < count; ++i) {
        if (i && byId(ordered[i]) == byId(ordered[i-1])) throw std::invalid_argument("Duplicate scene object ID");
        if (objects[i].parent) {
            const auto parent = find(objects[i].parent);
            if (!parent) throw std::invalid_argument("Missing scene parent");
            attach(i,parent.slot);
        }
        include(i);
    }
    evaluate({});
    // Prepare stable hierarchies at load. Only a later reparent needs to
    // rebuild this plan on the next dense update.
    if (backEdges || count >= blockSize*4) compileRanges();
    worlds.swap(staged);
    clearScratch();
    published.swap(pending);
}

// Editing and simulation have distinct generations, matrices, topology
// and published change lists. Only the active graph needs write scratch.
// Session excludes editing commands until this storage is returned.
void TransformGraph::exchangeScratch(TransformGraph& other) noexcept {
    staged.swap(other.staged);
    visits.swap(other.visits);
    pending.swap(other.pending);
    path.swap(other.path);
}

std::unique_ptr<TransformGraph> TransformGraph::forkPlay() {
    // All document changes have already passed Session's validation.
    // Copy the compiled values directly, without building a Transform[]
    // or re-evaluating the tree at the play boundary.
    auto game=std::unique_ptr<TransformGraph>(new TransformGraph(*ids.get_allocator().resource()));
    game->capacity=size();
    game->ids=ids;
    game->ordered=ordered;
    game->locals=locals;
    // The front and back arrays can trade places on any dense update.
    // Either may become editing scratch after the last tick, so both
    // must keep the original capacity for future insertions and undo.
    game->worlds.reserve(capacity);
    game->worlds.insert(game->worlds.end(),worlds.begin(),worlds.end());
    game->published.reserve(capacity);
    game->published.resize(size());
    std::iota(game->published.begin(),game->published.end(),0u);

    game->boundaries.reserve(size()/blockSize+2);
    game->traversal.reserve(size());
    // Reuse a valid plan even if the file put children before parents.
    // These arrays contain slots only. They are never shared with play.
    if (!unorderedPairs) {
        game->links=links;
        game->roots=roots;
        game->backEdges=backEdges;
        if (!boundaries.empty()) {
            game->boundaries=boundaries;
            game->traversal=traversal;
            game->layered=layered;
        }
    } else {
        // Preserve the same sibling order as a fresh document load,
        // irrespective of the order in which the user reparented rows.
        game->roots=size();
        game->links.resize(size());
        for (uint32_t slot=0;slot<size();++slot)
            game->attach(slot,links[slot].parent);
    }

    // All swaps use the same resource. Keep the edit graph usable even
    // if construction of a future traversal plan can fail.
    exchangeScratch(*game);
    try {
        if (game->boundaries.empty() && (game->backEdges || (!game->allRoots() && size()>=blockSize*4)))
            game->compileRanges();
    } catch (...) {
        exchangeScratch(*game);
        path.clear();
        throw;
    }
    return game;
}

// Prepared edit worlds can grow into reserved storage. These operations
// are private to Session. Play graphs never change membership. Retained
// slots always get a new generation, including after an undo or a redo.
void TransformGraph::finishMembership(uint64_t fresh) noexcept {
    const auto intact = version == 0 ? std::min(uint32_t(published.size()),size()) : 0u;
    published.resize(size());
    std::iota(published.begin()+intact,published.end(),intact);
    boundaries.clear();
    traversal.clear();
    layered = false;
    version = 0;
    token = fresh;
}

void TransformGraph::insertRows(const SlotSet& rows, std::span<const Transform> items) {
    const auto before = size(), first = rows.first;
    if (first > before || items.size() != rows.count || items.empty() || items.size() > capacity-before)
        throw std::logic_error("Invalid graph insertion range");
    const auto count = uint32_t(items.size()), after = before+count;

    // Stage at the end, even for an undo that will reopen a gap in the
    // middle. None of the published arrays can reallocate. No existing
    // child list or world matrix is changed until all checks succeed.
    const auto fresh = nextGeneration();
    pending.clear();
    path.clear();
    try {
        for (const auto& item : items) {
            if (!item.id) throw std::invalid_argument("Zero scene object ID");
            validate(item.local);
            pending.push_back(size());
            ids.push_back(item.id);
            locals.push_back(item.local);
        }
        auto byId = [&](uint32_t slot) { return ids[slot]; };
        if (!std::ranges::is_sorted(pending,{},byId)) std::ranges::sort(pending,{},byId);
        for (uint32_t i = 0; i < count; ++i) {
            const auto key = byId(pending[i]);
            if ((i && byId(pending[i-1]) == key) ||
                (!ordered.empty() && key <= byId(ordered.back()) && std::ranges::binary_search(ordered,key,{},byId)))
                throw std::invalid_argument("Duplicate scene object ID");
        }

        links.resize(after);
        visits.resize(after);
        worlds.resize(after);
        staged.resize(after);
        for (uint32_t i = 0; i < count; ++i) {
            const auto slot = before+i;
            visits[slot].state = State::Pending;
            if (const auto parent = items[i].parent) {
                // Appended hierarchies normally have consecutive IDs.
                // All IDs have been checked for uniqueness, including
                // against retained rows. Forward references still go
                // through evaluate() for cycle and overflow checks.
                const auto base=items.front().id;
                if (parent>=base && parent-base<count && items[size_t(parent-base)].id==parent)
                    links[slot].parent=before+uint32_t(parent-base);
                else if (const auto existing = find(parent)) links[slot].parent = existing.slot;
                else {
                    const auto it = std::ranges::lower_bound(pending,parent,{},byId);
                    if (it == pending.end() || byId(*it) != parent)
                        throw std::invalid_argument("Missing scene parent");
                    links[slot].parent = *it;
                }
            }
        }
        // Handles forward edges, cycles and overflow using the same
        // transform calculation as a full compilation.
        evaluate({});
    } catch (...) {
        ids.resize(before);
        locals.resize(before);
        links.resize(before);
        visits.resize(before);
        staged.resize(before);
        worlds.resize(before);
        path.clear();
        pending.clear();
        throw;
    }

    // Merge the two sorted ID indices backwards before moving any poses.
    // New IDs normally follow every retained ID, making this O(count).
    ordered.resize(after);
    uint32_t left = before, right = count, out = after;
    while (right) {
        if (left && ids[ordered[left-1]] > ids[pending[right-1]]) ordered[--out] = ordered[--left];
        else ordered[--out] = pending[--right];
    }
    clearScratch();
    if (first == before) {
        roots += count;
        for (uint32_t slot = before; slot < after; ++slot) {
            worlds[slot] = staged[slot];
            const auto parent = links[slot].parent;
            links[slot].parent = none;
            attach(slot,parent);
        }
    } else {
        // Only restored objects need new matrices. All retained parents
        // and children shift together and keep their original worlds.
        // For dispersed rows map both retained and staged slots into
        // their final positions. Reuse the preallocated traversal stack.
        if (!rows.adjacent()) {
            path.resize(after);
            uint32_t retained=0, added=0;
            for (uint32_t slot=0; slot<after; ++slot) {
                if (added<count && rows[added]==slot) path[before+added++]=slot;
                else path[retained++]=slot;
            }
        }
        const auto move = [&](uint32_t slot) {
            if (slot < first || slot == none) return slot;
            if (!rows.adjacent()) return path[slot];
            return slot < before ? slot+count : first+(slot-before);
        };
        for (auto& slot : ordered) slot = move(slot);
        pending.clear();
        for (uint32_t slot=before; slot<after; ++slot) pending.push_back(links[slot].parent);
        rows.open(ids);
        rows.open(locals);
        rows.open(worlds);
        rows.open(links);
        for (uint32_t i = 0; i < count; ++i) {
            const auto slot=rows[i];
            ids[slot] = items[i].id;
            locals[slot] = items[i].local;
            worlds[slot] = staged[before+i];
            links[slot].parent = pending[i];
        }
        // Recreate sibling order exactly as the constructor does. An
        // insert near the start can change links even on an earlier root.
        for (auto& node : links) {
            node.parent = move(node.parent);
            node.first = node.next = node.previous = none;
        }
        roots = after;
        backEdges = 0;
        unorderedPairs = 0;
        for (uint32_t slot = 0; slot < after; ++slot) attach(slot,links[slot].parent);
    }
    path.clear();
    pending.clear();
    finishMembership(fresh);
}

void TransformGraph::eraseRows(const SlotSet& rows) {
    const auto before = size(), first = rows.first, count = rows.count;
    if (!count || first >= before || count > before-first)
        throw std::logic_error("Invalid graph removal range");
    const auto limit = first+count, after = before-count;
    for (uint32_t i=0; i<count; ++i)
        for (auto child=links[rows[i]].first; child!=none; child=links[child].next)
            if (!rows.contains(child)) throw std::logic_error("Kept a child of a removed object");
    const auto fresh = nextGeneration();
    if (!rows.adjacent()) {
        path.resize(before);
        uint32_t removed=0;
        for (uint32_t slot=0; slot<before; ++slot) {
            if (removed<count && rows[removed]==slot) {
                path[slot]=none;
                ++removed;
            } else path[slot]=slot-removed;
        }
    }
    for (uint32_t i=0; i<count; ++i) detach(rows[i]);
    roots -= count;

    // A suffix of slots is usually a suffix of IDs too. Restoring an
    // old scene can give them an arbitrary placement in the sorted index.
    const bool sortedTail = limit == before &&
        std::all_of(ordered.begin()+after,ordered.end(),[first](uint32_t slot) { return slot >= first; });
    if (!rows.adjacent()) {
        uint32_t to=0;
        for (const auto slot : ordered) if (path[slot]!=none) ordered[to++]=path[slot];
    } else if (!sortedTail) {
        uint32_t to = 0;
        for (const auto slot : ordered) {
            if (slot < first) ordered[to++] = slot;
            else if (slot >= limit) ordered[to++] = slot-count;
        }
    }
    ordered.resize(after);
    rows.close(ids);
    rows.close(locals);
    rows.close(worlds);
    rows.close(links);
    if (limit != before) {
        auto shift = [&](uint32_t& slot) {
            if (slot == none || slot < first) return;
            slot = rows.adjacent() ? slot-count : path[slot];
        };
        for (auto& link : links) {
            shift(link.parent);
            shift(link.first);
            shift(link.previous);
            shift(link.next);
        }
    }
    visits.resize(after);
    staged.resize(after);
    pending.clear();
    path.clear();
    finishMembership(fresh);
}

// A group is always one new root at the end of both the slot and ID
// arrays. Existing subtrees keep their slots. Walking from all requested
// roots also detects overlap without repeatedly walking a deep ancestry.
void TransformGraph::changeGroup(const Transform& root, std::span<const Transform> children, bool adding) {
    if (children.empty() || !root.id || root.parent) throw std::logic_error("Invalid scene group");
    const auto slot = adding ? size() : size()-1;
    if (adding) {
        if (slot>=capacity || (!ordered.empty() && ids[ordered.back()]>=root.id))
            throw std::logic_error("No space for a new group at the end of the scene");
        validate(root.local);
    } else {
        if (!size() || ids.back()!=root.id || ordered.back()!=slot || links.back().parent!=none)
            throw std::logic_error("Missing group root");
        size_t count{};
        for (auto i=links.back().first; i!=none; i=links[i].next) ++count;
        if (count!=children.size()) throw std::logic_error("Unexpected group membership");
    }

    const auto fresh=nextGeneration();
    pending.clear();
    try {
        for (uint32_t i=0; i<children.size(); ++i) {
            const auto& child=children[i];
            const auto target=find(child.id);
            if (!target || target.slot>=slot) throw std::logic_error("Missing scene group member");
            if (visits[target.slot].edit!=none) throw std::invalid_argument("Duplicate scene group member");
            if (adding ? child.parent!=root.id : links[target.slot].parent!=slot || child.parent==root.id)
                throw std::logic_error("Inconsistent scene group links");
            include(target.slot);
            visits[target.slot].edit=i;
        }
        // Collect each descendant once, parent before child. All members
        // move together. No proposed link is published during validation.
        for (size_t i=0; i<pending.size(); ++i) {
            for (auto child=links[pending[i]].first; child!=none; child=links[child].next) {
                if (visits[child].edit!=none)
                    throw std::invalid_argument("A group cannot list both an ancestor and its descendant");
                include(child);
            }
        }
        for (auto current : pending) {
            const auto index=visits[current].edit;
            if (index==none) staged[current]=compose(staged[links[current].parent],locals[current]);
            else {
                const auto& child=children[index];
                validate(child.local);
                if (adding) staged[current]=compose(root.local,child.local);
                else if (child.parent) {
                    const auto parent=find(child.parent);
                    if (!parent || visits[parent.slot].state!=State::Clean)
                        throw std::logic_error("Missing original group parent");
                    staged[current]=compose(worlds[parent.slot],child.local);
                } else staged[current]=child.local;
            }
            validate(staged[current]);
            if (adding) {
                // Inverting a poor pivot or moving very far from the origin
                // can lose a child's translation even when its parent is
                // accurate. Check the actual float composition at every depth.
                for (int c=0; c<4; ++c) for (int r=0; r<3; ++r) {
                    const float prior=worlds[current][c][r];
                    if (std::abs(staged[current][c][r]-prior)>0.000002f*std::max(1.f,std::abs(prior)))
                        throw std::invalid_argument("Group pivot loses precision. Choose a closer pivot or the world origin");
                }
            }
        }
    } catch (...) {
        clearScratch();
        throw;
    }

    // All buffers were reserved at graph construction. Commit the links,
    // poses and membership in one nonthrowing step and publish once.
    if (adding) {
        ids.push_back(root.id);
        ordered.push_back(slot);
        links.emplace_back();
        visits.emplace_back();
        locals.push_back(root.local);
        worlds.push_back(root.local);
        staged.emplace_back(1.f);
        ++roots;
    }
    for (uint32_t i=0; i<children.size(); ++i) {
        const auto current=pending[i];
        const auto& child=children[i];
        const auto parent=adding ? slot : child.parent ? find(child.parent).slot : none;
        detach(current);
        attach(current,parent);
        locals[current]=child.local;
    }
    for (auto current : pending) worlds[current]=staged[current];
    clearScratch();
    pending.clear();
    if (!adding) {
        --roots;
        ids.pop_back();
        ordered.pop_back();
        links.pop_back();
        visits.pop_back();
        locals.pop_back();
        worlds.pop_back();
        staged.pop_back();
    }
    finishMembership(fresh);
}

Entity TransformGraph::find(ObjectId id) const noexcept {
    // Dense IDs keep their rank even when the file is in a different
    // order. Always check the ID before using this shortcut after erasure.
    if (id && id <= ids.size()) {
        if (ids[id-1]==id) return {token,uint32_t(id-1)};
        if (id<=ordered.size() && ids[ordered[id-1]]==id) return {token,ordered[id-1]};
    }
    const auto it = std::ranges::lower_bound(ordered,id,{},[&](uint32_t slot) { return ids[slot]; });
    return it != ordered.end() && ids[*it] == id ? Entity{token,*it} : Entity{};
}

bool TransformGraph::contains(Entity entity) const noexcept {
    return entity.generation == token && entity.slot < size();
}

uint32_t TransformGraph::partition(Entity entity,std::span<SubtreePart> parts,uint32_t minimum) const {
    const auto root=require(entity);
    if (parts.empty() || parts.size()>UINT32_MAX)
        throw std::invalid_argument("Invalid scene partition capacity");
    const auto stride=std::max(minimum,1+(size()-1)/uint32_t(parts.size()));
    const bool linear=roots==1 && links[root].parent==none;
    uint32_t count=0;
    auto slot=linear ? 0u : root;
    while (slot!=none) {
        auto& part=parts[count++];
        part.root=entity;
        part.revision=version;
        part.first=slot;
        part.linear=linear;
        if (linear) {
            part.count=std::min(stride,size()-slot);
            slot+=part.count;
            if (slot==size()) break;
        } else {
            part.count=0;
            do {
                ++part.count;
                slot=nextInBranch(root,slot);
            } while (slot!=none && part.count<stride);
        }
    }
    return count;
}

uint32_t TransformGraph::require(Entity entity) const {
    if (!contains(entity)) throw std::invalid_argument("Stale or foreign scene handle");
    return entity.slot;
}

Entity TransformGraph::at(uint32_t slot) const {
    if (slot >= size()) throw std::out_of_range("Scene slot out of range");
    return {token,slot};
}

ObjectId TransformGraph::id(Entity entity) const { return ids[require(entity)]; }
const glm::mat4& TransformGraph::local(Entity entity) const { return locals[require(entity)]; }
const glm::mat4& TransformGraph::world(Entity entity) const { return worlds[require(entity)]; }

Entity TransformGraph::parent(Entity entity) const {
    const auto slot = links[require(entity)].parent;
    return slot == none ? Entity{} : Entity{token,slot};
}

std::vector<uint32_t> TransformGraph::subtree(Entity entity) const {
    std::vector<uint32_t> result{require(entity)};
    for (size_t i = 0; i < result.size(); ++i) {
        const auto first=result.size();
        for (auto child = links[result[i]].first; child != none; child = links[child].next) result.push_back(child);
        // attach() prepends for constant-time hierarchy edits. Copies and
        // prefabs must follow the document's sibling order, also after
        // a reparent places an older slot at the head of the linked list.
        if (result.size()-first<2) continue;
        auto siblings=std::span(result).subspan(first);
        std::ranges::reverse(siblings);
        if (unorderedPairs && !std::ranges::is_sorted(siblings)) std::ranges::sort(siblings);
    }
    return result;
}

void TransformGraph::detach(uint32_t slot) noexcept {
    auto& link = links[slot];
    if (link.parent == none) return;
    ++roots;
    boundaries.clear();
    traversal.clear();
    if (link.parent >= slot) --backEdges;
    // Remove both old adjacencies, then account for the pair joining
    // across this slot. Compaction preserves all retained comparisons.
    if (link.previous!=none && link.previous<slot) --unorderedPairs;
    if (link.next!=none && slot<link.next) --unorderedPairs;
    if (link.previous!=none && link.next!=none && link.previous<link.next) ++unorderedPairs;
    if (link.previous != none) links[link.previous].next = link.next;
    else links[link.parent].first = link.next;
    if (link.next != none) links[link.next].previous = link.previous;
    link.parent = link.previous = link.next = none;
}

void TransformGraph::attach(uint32_t slot, uint32_t parent) noexcept {
    if (parent == none) return;
    --roots;
    boundaries.clear();
    traversal.clear();
    if (parent >= slot) ++backEdges;
    auto& link = links[slot];
    link.parent = parent;
    link.next = links[parent].first;
    if (link.next != none) {
        if (slot<link.next) ++unorderedPairs;
        links[link.next].previous = slot;
    }
    links[parent].first = slot;
}

void TransformGraph::include(uint32_t slot) {
    if (visits[slot].state != State::Clean) return;
    pending.push_back(slot);
    visits[slot].state = State::Pending;
}

void TransformGraph::clearScratch() noexcept {
    if (pending.size() == size()) std::ranges::fill(visits,Visit{});
    else for (auto slot : pending) visits[slot] = {};
    path.clear();
}

bool TransformGraph::compileLayers() {
    // Broad trees often share a single organizing parent. Independent
    // siblings can still run together after the previous depth has joined.
    // Bound the number of barriers and use the existing path scratch.
    constexpr uint32_t maxLevels = 8;
    if (size() < blockSize*maxLevels) return false;
    std::array<uint32_t,maxLevels> counts{};
    path.resize(size());
    for (uint32_t i = 0; i < size(); ++i) {
        const auto slot = traversal.empty() ? i : traversal[i];
        const auto parent = links[slot].parent;
        const uint32_t depth = parent == none ? 0u : path[parent]+1;
        if (depth >= maxLevels) {
            path.clear();
            return false;
        }
        ++counts[depth];
        path[slot] = depth;
    }

    // Counting sort by depth, keeping slot order within each level. This
    // gives workers adjacent writes even for shuffled source documents.
    boundaries.clear();
    uint32_t first{};
    for (auto& count : counts) {
        if (!count) break;
        boundaries.push_back(first);
        const auto start = first;
        first += count;
        count = start;
    }
    boundaries.push_back(size());
    traversal.resize(size());
    for (uint32_t slot = 0; slot < size(); ++slot) traversal[counts[path[slot]]++] = slot;
    path.clear();
    layered = true;
    return true;
}

void TransformGraph::compileRanges() {
    layered = false;
    const auto unbalanced = [&] {
        const auto limit = std::max(2*blockSize,size()/4);
        for (size_t i = 1; i < boundaries.size(); ++i)
            if (boundaries[i]-boundaries[i-1] > limit) return true;
        return false;
    };
    // Use contiguous slots directly when the input already groups trees.
    // A reference to an earlier tree removes every boundary it crosses.
    if (!backEdges) {
        bool merged = false;
        boundaries.push_back(0);
        for (uint32_t slot = 0; slot < size(); ++slot) {
            const auto parent = links[slot].parent;
            if (parent == none) {
                if (slot-boundaries.back() >= blockSize) boundaries.push_back(slot);
            } else while (parent < boundaries.back()) {
                boundaries.pop_back();
                merged = true;
            }
        }
        boundaries.push_back(size());
        if (!unbalanced() || compileLayers() || !merged) return;
        boundaries.clear();
    }

    // Children may precede parents, or all the roots may be grouped
    // together before their descendants. Cache a separate traversal of
    // complete trees. Slots, external handles and published order stay
    // unchanged. Follow sibling links iteratively even for a deep chain.
    boundaries.push_back(0);
    for (uint32_t root = 0; root < size(); ++root) {
        if (links[root].parent != none) continue;
        if (traversal.size()-boundaries.back() >= blockSize) boundaries.push_back(uint32_t(traversal.size()));
        // attach() prepends children, so consuming them from a stack
        // restores forward slot order among siblings on initial load.
        // Keep the traversal in scratch storage even on very deep trees.
        path.push_back(root);
        while (!path.empty()) {
            const auto cursor = path.back();
            path.pop_back();
            traversal.push_back(cursor);
            for (auto child = links[cursor].first; child != none; child = links[child].next)
                path.push_back(child);
        }
    }
    boundaries.push_back(size());
    // A shuffled depth-first walk can scatter writes across almost every
    // page. Prefer depth ranges for such layouts when the tree is shallow.
    uint32_t jumps{};
    for (size_t i = 1; i < traversal.size(); ++i) {
        const auto a = traversal[i-1], b = traversal[i];
        if (std::max(a,b)-std::min(a,b) >= 64) ++jumps;
    }
    if (unbalanced() || jumps > size()/4) compileLayers();
}

template<class Process>
void TransformGraph::orderedRanges(WorkBatch* workers,Process&& process) {
    const bool parallel = workers && workers->concurrency() > 1 && size() >= blockSize*4;
    if ((backEdges || parallel) && boundaries.empty()) compileRanges();
    auto compute = [&]<bool indexed>(uint32_t first, uint32_t end) {
        for (auto index = first; index < end; ++index) {
            const auto slot = indexed ? traversal[index] : index;
            process(slot);
        }
    };
    auto range = [&](uint32_t first, uint32_t end) {
        if (traversal.empty()) compute.template operator()<false>(first,end);
        else compute.template operator()<true>(first,end);
    };
    if (parallel && layered) {
        for (size_t level = 1; level < boundaries.size(); ++level) {
            const auto first = boundaries[level-1], end = boundaries[level];
            if (end-first < blockSize*2) range(first,end);
            else workers->run(1+(end-first-1)/blockSize,[&range,first,end](size_t block) {
                const auto begin = first+uint32_t(block*blockSize);
                range(begin,begin+std::min(blockSize,end-begin));
            });
        }
    } else if (parallel && boundaries.size() > 2)
        workers->run(boundaries.size()-1,[&](size_t i) { range(boundaries[i],boundaries[i+1]); });
    else range(0,size());
}

template<bool allRootsMoving>
void TransformGraph::evaluateOrdered(std::span<const TransformEdit> batch, WorkBatch* workers) {
    // Every range writes a complete slice of the back buffer. Static roots
    // (often a camera or a light) must not serialize all moving hierarchies.
    // When all roots moved the compiler removes the dirty checks entirely.
    orderedRanges(workers,[&](uint32_t slot) {
        const auto update = visits[slot].edit;
        const auto parent = links[slot].parent;
        if constexpr (!allRootsMoving) {
            if (update == none && (parent == none || visits[parent].state == State::Clean)) {
                staged[slot] = worlds[slot];
                return;
            }
            visits[slot].state = State::Pending;
        }
        const auto& local = update == none ? locals[slot] : *batch[update].local;
        // Validate at the point of use, while this worker owns the
        // range. No public matrices change until every worker joins.
        if (update != none) validate(local);
        if (parent == none) staged[slot] = local;
        else {
            staged[slot] = compose(staged[parent],local);
            validate(staged[slot]);
        }
    });
    if constexpr (allRootsMoving) {
        pending.resize(size());
        std::iota(pending.begin(),pending.end(),0u);
    } else {
        // Compact after the join so workers never append to a shared vector.
        pending.clear();
        for (uint32_t slot = 0; slot < size(); ++slot)
            if (visits[slot].state != State::Clean) pending.push_back(slot);
    }
}

// Dense script output is already indexed by graph slot. Evaluate it in
// place without constructing an array of optional transform and parent edits.
uint32_t PoseStream::apply(Session& session,uint64_t generation,WorkBatch* workers) const {
    static_assert(std::is_trivially_copyable_v<glm::mat4> && sizeof(glm::mat4)==64);
    if (!session.simulation || session.simulation->generation()!=generation)
        throw std::logic_error("Stale local pose generation");
    auto& graph=*session.simulation;
    if (rowBySlot.size()!=graph.size() || writable>graph.size() ||
        written.size()!=(size_t(writable)+63)/64 || stride<sizeof(glm::mat4) ||
        offset>stride-sizeof(glm::mat4) || writable>rows.size()/stride)
        throw std::invalid_argument("Invalid local pose mapping");
    using Write=TransformGraph::Write;
    return graph.applyRows(rowBySlot,[&](uint32_t row) noexcept {
        return row<writable && (written[row/64]&(uint64_t{1}<<(row%64))) ? Write::Compare : Write::Skip;
    },[&](uint32_t row,const glm::mat4&) noexcept {
        glm::mat4 value;
        std::memcpy(&value,rows.data()+row*stride+offset,sizeof(value));
        return value;
    },workers);
}

// The bridge and native gameplay use the same validated staging kernel.
// Selection may reject stale identities. Loading an already selected row
// must be nonthrowing since child locals are read again during commit.
template<class Select, class Load>
uint32_t TransformGraph::applyRows(std::span<const uint32_t> rowBySlot, Select&& select, Load&& load,
                                   WorkBatch* workers) {
    static_assert(std::is_nothrow_invocable_r_v<glm::mat4,Load,uint32_t,const glm::mat4&>);
    if (version==UINT64_MAX) throw std::overflow_error("Scene revision exhausted");
    try {
        orderedRanges(workers,[&](uint32_t slot) {
            const auto row=rowBySlot[slot];
            const auto parent=links[slot].parent;
            auto& visit=visits[slot];
            const auto& original=locals[slot];
            const auto operation=row==none ? Write::Skip : select(row);
            const auto proposed=operation==Write::Skip ? original : load(row,original);
            if (operation==Write::Replace || (operation==Write::Compare && !PoseStream::equal(original,proposed))) {
                validate(proposed);
                visit.edit=row;
            }
            if (visit.edit==none && (parent==none || visits[parent].state==State::Clean)) {
                staged[slot]=worlds[slot];
                return;
            }
            visit.state=State::Pending;
            const auto& local=visit.edit==none ? original : proposed;
            if (parent==none) staged[slot]=local;
            else {
                staged[slot]=compose(staged[parent],local);
                validate(staged[slot]);
            }
        });
    } catch (...) {
        // A worker can reject a descendant after a sibling finished.
        // Leave the previous matrices and change list entirely intact.
        std::ranges::fill(visits,TransformGraph::Visit{});
        throw;
    }

    // The pending list is preallocated for the complete generation.
    // The old public state remains untouched until every worker joined.
    pending.clear();
    uint32_t count{};
    for (uint32_t slot=0;slot<size();++slot) {
        auto& visit=visits[slot];
        if (visit.state==State::Clean) continue;
        pending.push_back(slot);
        if (visit.edit!=none) {
            ++count;
            locals[slot]=links[slot].parent==none ? staged[slot] : load(visit.edit,locals[slot]);
        }
        visit={};
    }
    if (count) {
        worlds.swap(staged);
        publishChanges();
    }
    return count;
}

void TransformGraph::evaluate(std::span<const TransformEdit> batch) {
    auto parentOf = [&](uint32_t slot) {
        const auto i = visits[slot].edit;
        if (i == none || !batch[i].parent) return links[slot].parent;
        const auto destination = *batch[i].parent;
        return destination ? destination.slot : none;
    };

    // The affected set follows old child links, but dependencies follow the
    // proposed links. Every moved subtree root is already in the set. This
    // also accepts edits whose intermediate order would have formed a cycle.
    for (auto slot : pending) {
        if (visits[slot].state == State::Ready) continue;
        auto cursor = slot;
        while (cursor != none && visits[cursor].state == State::Pending) {
            visits[cursor].state = State::Visiting;
            path.push_back(cursor);
            cursor = parentOf(cursor);
        }
        if (cursor != none && visits[cursor].state == State::Visiting)
            throw std::invalid_argument("Cycle in scene hierarchy");
        while (!path.empty()) {
            const auto current = path.back();
            path.pop_back();
            auto& visit = visits[current];
            const bool replaced = visit.edit != none && batch[visit.edit].local;
            const auto& local = replaced ? *batch[visit.edit].local : locals[current];
            if (replaced) validate(local);
            if (cursor == none) staged[current] = local;
            else {
                const auto& parent = visits[cursor].state == State::Clean ? worlds[cursor] : staged[cursor];
                staged[current] = compose(parent,local);
                validate(staged[current]);
            }
            visit.state = State::Ready;
            cursor = current;
        }
    }
}

// Independent roots have no descendants and world equals local. Strictly
// increasing slots prove uniqueness without marking the visit array.
// Reordered batches check for duplicates in the reserved visit table.
bool TransformGraph::applyRoots(std::span<const TransformEdit> batch) {
    bool ascending = true;
    uint32_t next{};
    for (const auto& edit : batch) {
        if (edit.parent || !edit.local) return false;
        const auto slot = require(edit.entity);
        ascending &= slot >= next;
        next = slot+1;
        validate(*edit.local);
    }
    if (!ascending) {
        pending.clear();
        for (const auto& edit : batch) include(edit.entity.slot);
        clearScratch();
        if (pending.size() != batch.size()) throw std::invalid_argument("Repeated transform edit");
    }

    // Both slot lists have reserved capacity for this entire generation.
    // No thread can observe a matrix until the whole batch has passed.
    pending.resize(batch.size());
    for (uint32_t i=0; i<batch.size(); ++i) {
        const auto& edit=batch[i];
        const auto slot=edit.entity.slot;
        pending[i]=slot;
        locals[slot]=worlds[slot]=*edit.local;
    }
    publishChanges();
    return true;
}

void TransformGraph::publishChanges() noexcept {
    // Preserve the last successful list before trading the two buffers.
    // Membership changes restart version at zero with a fresh generation.
    if (version) {
        auto& tick=recent[version%recent.size()];
        tick.count=none;
        if (published.size()<=tick.slots.size()) {
            tick.count=uint32_t(published.size());
            std::ranges::copy(published,tick.slots.begin());
        }
    }
    published.swap(pending);
    ++version;
}

void TransformGraph::apply(std::span<const TransformEdit> batch, std::optional<uint64_t> expectedRevision,
                           WorkBatch* workers) {
    if (expectedRevision && *expectedRevision != version) throw std::logic_error("Stale scene revision");
    if (batch.empty()) return;
    if (batch.size() > size()) throw std::invalid_argument("Too many transform edits");
    if (version == UINT64_MAX) throw std::overflow_error("Scene revision exhausted");

    if (allRoots() && applyRoots(batch)) return;
    pending.clear();
    bool completeBuffer = false;
    try {
        bool topology = false;
        uint32_t editedRoots{};
        for (uint32_t i = 0; i < batch.size(); ++i) {
            const auto& edit = batch[i];
            const auto slot = require(edit.entity);
            if (links[slot].parent == none) ++editedRoots;
            if (visits[slot].edit != none) throw std::invalid_argument("Repeated transform edit");
            if (!edit.local && !edit.parent) throw std::invalid_argument("Empty transform edit");
            if (edit.parent && *edit.parent != Entity{}) require(*edit.parent);
            topology |= edit.parent.has_value();
            include(slot);
            visits[slot].edit = i;
        }
        completeBuffer = !topology && (editedRoots == roots || batch.size() >= size()/16);
        // A handful of parent edits can move most of the world. Switch
        // paths once the affected set has grown large, even if the input
        // batch was sparse. A topology change always needs cycle checks.
        if (!completeBuffer) {
            for (size_t i = 0; i < pending.size(); ++i) {
                for (auto child = links[pending[i]].first; child != none; child = links[child].next) include(child);
                if (!topology && size() >= blockSize*4 && pending.size() >= size()/8) {
                    completeBuffer = true;
                    break;
                }
            }
        }
        if (!completeBuffer) evaluate(batch);
        else if (editedRoots == roots) evaluateOrdered<true>(batch,workers);
        else evaluateOrdered<false>(batch,workers);
    } catch (...) {
        // An ordered worker may have marked descendants before a sibling
        // failed. WorkBatch joins all workers before it propagates an error.
        if (completeBuffer) std::ranges::fill(visits,Visit{});
        else clearScratch();
        throw;
    }

    // Only nonthrowing operations remain. All scratch arrays were reserved
    // at compilation. Only sparse updates need a final per-slot copy.
    for (const auto& edit : batch) {
        const auto slot = edit.entity.slot;
        if (edit.local) locals[slot] = *edit.local;
        if (edit.parent) {
            detach(slot);
            attach(slot,*edit.parent ? edit.parent->slot : none);
            lastReparent=version+1;
        }
    }
    if (completeBuffer || pending.size() == size()) worlds.swap(staged);
    else for (auto slot : pending) worlds[slot] = staged[slot];
    clearScratch();
    publishChanges();
}

PoseBindings::PoseBindings(const TransformGraph& graph, uint32_t rowCount, std::span<const Binding> bindings)
    : token(nextGeneration<PoseBindings>()), generation(graph.generation()) {
    if (bindings.size()>rowCount || rowCount>graph.size())
        throw std::invalid_argument("Invalid pose binding capacity");
    rows.resize(rowCount);
    active.reserve(bindings.size());
    replacements.reserve(bindings.size());
    bySlot.assign(graph.size(),UINT32_MAX);
    for (const auto& entry : bindings) {
        if (entry.row>=rowCount || !entry.actor || !graph.contains(entry.target))
            throw std::invalid_argument("Invalid pose binding");
        const auto slot=entry.target.slot;
        auto& row=rows[entry.row];
        if (row.expected || bySlot[slot]!=UINT32_MAX)
            throw std::invalid_argument("Repeated pose target or source row");
        row={entry.actor,entry.actor,slot,false};
        bySlot[slot]=entry.row;
        active.push_back(entry.row);
    }
    // Mapping a small subset should not force a full graph walk. The
    // ordinary edit path already expands affected descendants efficiently.
    if (active.size()<=graph.size()/8) {
        std::vector<uint32_t>{}.swap(bySlot);
        edits.reserve(active.size());
    } else std::vector<uint32_t>{}.swap(active);
}

PoseBindings::Stamp PoseBindings::stamp(const TransformGraph& graph) const {
    if (generation!=graph.generation()) throw std::logic_error("Stale pose world");
    return {token,generation,graph.revision()};
}

ObjectId PoseBindings::published(uint32_t row) const {
    if (row>=rows.size() || !rows[row].expected) throw std::invalid_argument("Unmapped pose row");
    return rows[row].visible;
}

void PoseBindings::replace(uint32_t row, ObjectId expected, ObjectId next) {
    if (!expected || !next || expected==next || row>=rows.size() || rows[row].expected!=expected)
        throw std::invalid_argument("Invalid pose actor replacement");
    token=nextGeneration<PoseBindings>();
    auto& binding=rows[row];
    if (!binding.pending) replacements.push_back(row);
    binding.pending=true;
    binding.expected=next;
}

uint64_t PoseBindings::reservedBytes() const noexcept {
    return rows.capacity()*sizeof(Row)+edits.capacity()*sizeof(TransformEdit)+
           (bySlot.capacity()+active.capacity()+replacements.capacity())*sizeof(uint32_t);
}

template<class T>
uint32_t PoseBindings::submit(TransformGraph& graph, Stamp expected, std::span<const T> values,
                              WorkBatch* workers) {
    if (stamp(graph)!=expected) throw std::logic_error("Stale pose publication");
    if (values.size()!=rows.size()) throw std::invalid_argument("Wrong pose row count");
    using Write=TransformGraph::Write;
    const auto select=[&](uint32_t i) {
        const auto& row=rows[i];
        if (values[i].actor!=row.expected) throw std::invalid_argument("Stale gameplay actor");
        return row.pending ? Write::Replace : Write::Compare;
    };
    const auto load=[&](uint32_t i,[[maybe_unused]] const glm::mat4& original) noexcept {
        if constexpr (std::is_same_v<T,Translation>) {
            auto result=original;
            result[3]=glm::vec4(values[i].local,1);
            return result;
        } else return values[i].local;
    };
    uint32_t count{};
    if (bySlot.empty()) {
        edits.clear();
        for (auto i : active) {
            const auto operation=select(i);
            const auto slot=rows[i].target;
            const auto& original=graph.locals[slot];
            if constexpr (std::is_same_v<T,Translation>) {
                if (operation==Write::Compare && glm::vec3(original[3])==values[i].local) continue;
            } else if (operation==Write::Compare && PoseStream::equal(original,values[i].local)) continue;
            edits.push_back({{generation,slot},load(i,original),{}});
        }
        graph.apply(edits,expected.revision,workers);
        count=uint32_t(edits.size());
    } else count=graph.applyRows(bySlot,select,load,workers);
    for (auto i : replacements) {
        auto& row=rows[i];
        row.visible=row.expected;
        row.pending=false;
    }
    replacements.clear();
    return count;
}

uint32_t PoseBindings::publish(TransformGraph& graph, Stamp expected, std::span<const Translation> values,
                               WorkBatch* workers) {
    return submit(graph,expected,values,workers);
}

uint32_t PoseBindings::publish(TransformGraph& graph, Stamp expected, std::span<const Matrix> values,
                               WorkBatch* workers) {
    return submit(graph,expected,values,workers);
}

uint32_t PoseBindings::publish(Session& play, Stamp expected, std::span<const Translation> values,
                               WorkBatch* workers) {
    if (!play.simulation) throw std::logic_error("No play session for poses");
    return submit(*play.simulation,expected,values,workers);
}

uint32_t PoseBindings::publish(Session& play, Stamp expected, std::span<const Matrix> values,
                               WorkBatch* workers) {
    if (!play.simulation) throw std::logic_error("No play session for poses");
    return submit(*play.simulation,expected,values,workers);
}

} // namespace cosmic::scene

#include "RenderGraph.hpp"

#include <algorithm>
#include <functional>
#include <queue>
#include <stdexcept>
#include <utility>

namespace cosmic::rg {
namespace {
bool writes(Access access) {
    return access == Access::DepthWrite || access == Access::ColorWrite ||
           access == Access::ComputeWrite || access == Access::ComputeReadWrite || access == Access::CopyDestination ||
           access == Access::AccelerationBuild || access == Access::StorageImageWrite;
}

bool compatible(Kind kind, Access access) {
    switch (access) {
    case Access::Acquired:
    case Access::Present:         return kind == Kind::BackBuffer;
    case Access::ColorWrite:      return kind == Kind::Color || kind == Kind::BackBuffer;
    case Access::StorageImageWrite: return kind == Kind::Color;
    case Access::DepthReadSampled:
    case Access::DepthWrite:      return kind == Kind::Depth;
    case Access::RasterSample:
    case Access::ShaderSample:
    case Access::Sampled:         return kind == Kind::Color || kind == Kind::Depth;
    case Access::CopySource:      return kind == Kind::Color || kind == Kind::BackBuffer || kind == Kind::Buffer;
    case Access::AccelerationBuild:
    case Access::RayRead:
    case Access::StorageRead:
    case Access::CopyDestination:
    case Access::ComputeReadWrite:
    case Access::ComputeWrite:
    case Access::IndirectRead:
    case Access::HostRead:        return kind == Kind::Buffer;
    case Access::Undefined:       return kind != Kind::BackBuffer;
    }
    return false;
}

bool terminal(Access access) {
    return access == Access::HostRead || access == Access::Present;
}
} // namespace

Graph::Resource Graph::add(std::string name, Kind kind, Access initial, bool imported) {
    if (name.empty() || std::ranges::any_of(storage, [&](const auto& s) { return s.info.name == name; }))
        throw std::invalid_argument("Empty or duplicate graph resource: " + name);
    if (!compatible(kind, initial) || terminal(initial) ||
        (kind == Kind::BackBuffer && initial != Access::Acquired))
        throw std::invalid_argument("Invalid initial state for " + name);
    storage.push_back({{std::move(name), kind, imported, unused, unused, initial}, {Version{}}});
    return {this, storage.size() - 1, 0};
}

Graph::Resource Graph::transient(std::string name, Kind kind) {
    return add(std::move(name), kind, Access::Undefined, false);
}

Graph::Resource Graph::external(std::string name, Kind kind, Access initial) {
    return add(std::move(name), kind, initial, true);
}

Graph::Pass Graph::pass(std::string name, bool sideEffect) {
    if (name.empty() || std::ranges::any_of(nodes, [&](const auto& n) { return n.name == name; }))
        throw std::invalid_argument("Empty or duplicate graph pass: " + name);
    nodes.push_back({std::move(name), sideEffect, {}});
    return {this, nodes.size() - 1};
}

Graph::Storage& Graph::validate(Pass p, Resource r, Access access, bool writing) {
    if (p.owner != this || p.index >= nodes.size() || r.owner != this || r.index >= storage.size())
        throw std::invalid_argument("Invalid or foreign render graph handle");
    auto& s = storage[r.index];
    const auto& node = nodes[p.index];
    const auto fail = [&](const char* reason) {
        throw std::invalid_argument(node.name + " / " + s.info.name + ": " + reason);
    };
    if (r.version >= s.versions.size())
        fail("unknown resource version");
    if (writes(access) != writing || access == Access::Undefined || access == Access::Acquired ||
        !compatible(s.info.kind, access) || (terminal(access) && !s.info.imported))
        fail("incompatible access");
    if (writing && r.version != s.versions.size() - 1)
        fail("write branches from a stale version");
    if ((!writing || access == Access::ComputeReadWrite) && !r.version &&
        (s.info.finalState == Access::Undefined || s.info.finalState == Access::Acquired))
        fail("read before initialization");
    if (std::ranges::any_of(node.uses, [r](const auto& use) { return use.resource == r.index; }))
        fail("conflicting uses in one pass");
    return s;
}

Graph::Resource Graph::write(Pass p, Resource previous, Access access) {
    auto& s = validate(p, previous, access, true);
    s.versions.push_back({p.index, {}});
    ++previous.version;
    nodes[p.index].uses.push_back({previous.index, previous.version, access});
    return previous;
}

void Graph::read(Pass p, Resource input, Access access) {
    auto& s = validate(p, input, access, false);
    s.versions[input.version].readers.emplace_back(p.index, access);
    nodes[p.index].uses.push_back({input.index, input.version, access});
    nodes[p.index].root |= terminal(access);
}

Plan Graph::compile() const {
    // Only data dependencies keep producers alive. A discarded write to
    // the same allocation must not resurrect an otherwise dead pass.
    std::vector<bool> live(nodes.size());
    std::vector<size_t> work;
    for (size_t i = 0; i < nodes.size(); ++i)
        if (nodes[i].root) work.push_back(i);
    if (work.empty()) throw std::invalid_argument("Render graph has no output or side effect");
    while (!work.empty()) {
        const auto i = work.back();
        work.pop_back();
        if (live[i]) continue;
        live[i] = true;
        for (const auto& use : nodes[i].uses) {
            const bool update = use.access == Access::ComputeReadWrite;
            if (writes(use.access) && !update) continue;
            const auto producer = storage[use.resource].versions[use.version - size_t(update)].writer;
            if (producer != unused) work.push_back(producer);
        }
    }

    std::vector<std::vector<size_t>> successors(nodes.size());
    std::vector<size_t> incoming(nodes.size());
    auto edge = [&](size_t from, size_t to) {
        if (from == unused) return;
        successors[from].push_back(to);
        ++incoming[to];
    };
    Plan result;
    for (const auto& s : storage) {
        result.resources.push_back(s.info);
        size_t writer = unused, end = unused;
        std::vector<size_t> readers;
        for (const auto& version : s.versions) {
            if (version.writer != unused && live[version.writer]) {
                if (end != unused)
                    throw std::invalid_argument("Overwrite after export: " + s.info.name);
                edge(writer, version.writer);
                for (auto reader : readers) edge(reader, version.writer);
                writer = version.writer;
                readers.clear();
            }
            for (const auto& [reader, access] : version.readers) {
                if (!live[reader]) continue;
                edge(writer, reader);
                if (terminal(access)) {
                    if (end != unused)
                        throw std::invalid_argument("Duplicate export: " + s.info.name);
                    end = reader;
                } else {
                    readers.push_back(reader);
                }
            }
        }
        // Capture and other consumers must finish before ownership leaves the graph.
        if (end != unused)
            for (auto reader : readers) edge(reader, end);
        if (s.info.kind == Kind::BackBuffer && writer != unused && end == unused)
            throw std::invalid_argument("Missing presentation: " + s.info.name);
    }

    // Break ties by declaration order for reproducible captures.
    std::vector<Access> lastWrite(storage.size(), Access::Undefined);
    std::priority_queue<size_t, std::vector<size_t>, std::greater<>> ready;
    for (size_t i = 0; i < nodes.size(); ++i)
        if (live[i] && !incoming[i]) ready.push(i);
    while (!ready.empty()) {
        const size_t i = ready.top();
        ready.pop();
        auto& step = result.steps.emplace_back(Step{i, nodes[i].name, {}});
        for (const auto& use : nodes[i].uses) {
            auto& resource = result.resources[use.resource];
            resource.last = result.steps.size() - 1;
            if (resource.first == unused) resource.first = resource.last;
            const auto before = resource.finalState;
            if (writes(before)) lastWrite[use.resource] = before;
            if (before != use.access || writes(use.access)) {
                const bool anotherReader = resource.kind == Kind::Buffer && !writes(before) && !writes(use.access);
                step.barriers.push_back({use.resource, before, use.access,
                    anotherReader ? lastWrite[use.resource] : Access::Undefined});
            }
            resource.finalState = use.access;
        }
        for (auto next : successors[i])
            if (--incoming[next] == 0) ready.push(next);
    }
    for (size_t i = 0; i < nodes.size(); ++i)
        if (incoming[i])
            throw std::invalid_argument("Render graph dependency cycle involving " + nodes[i].name);
    return result;
}
} // namespace cosmic::rg

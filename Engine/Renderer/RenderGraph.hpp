#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace cosmic::rg {

// One graphics queue. Each use covers one whole buffer or a single-mip,
// single-layer image. Only ComputeReadWrite preserves prior buffer contents.
enum class Kind { Color, Depth, BackBuffer, Buffer };
enum class Access {
    Undefined, Acquired, ColorWrite, DepthWrite, DepthReadSampled, Sampled, CopySource,
    CopyDestination, ComputeWrite, IndirectRead, HostRead, Present, AccelerationBuild, RayRead, StorageRead,
    StorageImageWrite, ComputeReadWrite,
    RasterSample, // vertex and fragment sampling in one graphics pass
    ShaderSample // sampled by compute and/or graphics on a compute-capable queue
};

inline constexpr size_t unused = static_cast<size_t>(-1);

struct Lifetime {
    std::string name;
    Kind kind;
    bool imported;
    size_t first = unused, last = unused; // Inclusive schedule indices.
    Access finalState;
};

struct Barrier {
    size_t resource;
    Access before, after;
    // Consecutive buffer readers can execute at different pipeline stages.
    // Retain the producer so each stage can see the original write.
    Access producer = Access::Undefined;
};

struct Step {
    size_t pass;
    std::string name;
    std::vector<Barrier> barriers;
};

struct Plan {
    std::vector<Step> steps;
    std::vector<Lifetime> resources;
};

class Graph {
public:
    Graph() = default;
    Graph(const Graph&) = delete;
    Graph& operator=(const Graph&) = delete;

    struct Resource {
        const Graph* owner{};
        size_t index = unused;
        size_t version{};
    };
    struct Pass {
        const Graph* owner{};
        size_t index = unused;
    };

    Resource transient(std::string name, Kind kind);
    Resource external(std::string name, Kind kind, Access initial);
    Pass pass(std::string name, bool sideEffect = false);

    // Keep the handle returned by write. Readers may request an older
    // version, in which case they must run before the next live overwrite.
    [[nodiscard]] Resource write(Pass pass, Resource previous, Access access);
    void read(Pass pass, Resource input, Access access);

    // Presentation, host reads and explicitly declared side effects are roots.
    // The returned plan owns its data and is independent of frame bindings.
    [[nodiscard]] Plan compile() const;

private:
    struct Version {
        size_t writer = unused;
        std::vector<std::pair<size_t, Access>> readers;
    };
    struct Storage {
        Lifetime info;
        std::vector<Version> versions;
    };
    struct Use {
        size_t resource, version;
        Access access;
    };
    struct Node {
        std::string name;
        bool root;
        std::vector<Use> uses;
    };
    Resource add(std::string name, Kind kind, Access initial, bool imported);
    Storage& validate(Pass pass, Resource resource, Access access, bool writing);
    std::vector<Storage> storage;
    std::vector<Node> nodes;
};

} // namespace cosmic::rg

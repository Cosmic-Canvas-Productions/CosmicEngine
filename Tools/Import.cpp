#include <Content/Character.hpp>
#include <Core/Paths.hpp>

#include <charconv>
#include <chrono>
#include <iostream>
#include <random>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#endif

namespace {
using namespace cosmic;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
constexpr auto usage =
    "CosmicImport create SOURCE.gltf|SOURCE.glb NEW_FOLDER [--scene INDEX] [--mesh NAME ...] [--size N] [--density N] [--approximate]\n"
    "    [--model PROJECT_ID MODEL_ID NAME] [--cache TRUSTED_FOLDER]  IDs are 32 lowercase hexadecimal digits\n"
    "CosmicImport add Game.library.json PROJECT_RELATIVE_MODEL NEW.library.json [--scene INDEX] [--mesh NAME ...]\n"
    "CosmicImport check-add Game.library.json EXTERNAL_MODEL [--scene INDEX] [--mesh NAME ...]\n"
    "CosmicImport check Game.library.json [--cache TRUSTED_FOLDER] | Game.cpack\n"
    "CosmicImport cook Game.library.json NEW_FILE.cpack\n"
    "CosmicImport character SOURCE.gltf|SOURCE.glb NEW_FOLDER [--scenery] [--node INDEX] [--scene INDEX] [--size N] [--density N] [--approximate] [--motion-mib N]\n"
    "CosmicImport check-character FOLDER [--motion-mib N]\n"
    "All modes accept --workers 1..8, --repeat 1..100 and --details";

template<class T> T number(std::string_view text) {
    T value{};
    const auto end = text.data()+text.size();
    const auto result = std::from_chars(text.data(),end,value);
    if (result.ec != std::errc{} || result.ptr != end) throw std::invalid_argument("Invalid number");
    return value;
}

// The high-water mark includes the previous revision, validation,
// temporary buffers and the process itself. It is cumulative per launch.
uint64_t peakWorkingSet() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS counters{};
    counters.cb = sizeof(counters);
    if (GetProcessMemoryInfo(GetCurrentProcess(),&counters,sizeof(counters)))
        return counters.PeakWorkingSetSize;
#endif
    return 0;
}

const char* cacheState(content::CacheState state) {
    using enum content::CacheState;
    switch (state) {
    case Empty: return "empty";
    case Hit: return "hit";
    case Changed: return "changed";
    case Rejected: return "rejected";
    case Unavailable: return "unavailable";
    case Disabled: return "disabled";
    }
    return "unknown";
}

void report(const content::Library& library, Clock::time_point start, bool details) {
    const auto ms = std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    const auto& stats = library.stats();
    uint64_t vertices{}, triangles{};
    for (const auto& mesh : library.meshes()) {
        vertices += mesh.data->vertices.size();
        triangles += mesh.data->indices.size()/3;
    }
    std::cout << (stats.packed ? "Pack" : "Sources") << " ms=" << ms << " meshes=" << library.meshes().size()
              << " vertices=" << vertices << " triangles=" << triangles << " materials=" << library.materials().size()
              << " textureSize=" << library.textureSize() << " files=" << library.files().size()
              << " bytesRead=" << stats.bytesRead << " hashOnlyBytes=" << stats.hashOnlyBytes
              << " reusedMeshes=" << stats.meshesReused
              << " reusedMaterials=" << stats.materialsReused << " imagesDecoded=" << stats.imagesDecoded
              << " chartsBaked=" << stats.chartsBaked << " chartBytes=" << stats.chartBytes
              << " chartScratchPeak=" << stats.chartScratchPeak
              << " imageScratchPeak=" << stats.imageScratchPeak
              << " cookedBytes=" << stats.cookedBytes
              << " payloadBytes=" << stats.payloadBytes << " geometryStreams=" << stats.geometryStreams
              << " pixelStreams=" << stats.pixelStreams
              << " peakWorkingSet=" << peakWorkingSet()
              << " blake3=" << library.digest().hex();
    const auto& cache = stats.cache;
    if (cache.state != content::CacheState::Disabled)
        std::cout << " cache=" << cacheState(cache.state) << " acceptedBytes=" << cache.acceptedBytes
                  << " writtenBytes=" << cache.writtenBytes << " writeFailed=" << cache.writeFailed;
    std::cout << '\n';
    for (const auto& warning : library.warnings()) std::cout << "Warning: " << warning << '\n';
    if (!details) return;
    for (const auto& file : library.files())
        std::cout << file.digest.hex() << ' ' << file.size << ' ' << file.path << '\n';
    for (const auto& entry : library.catalog().entries()) {
        const auto mesh = entry.kind == scene::AssetKind::Mesh;
        const auto& origin = mesh ? library.mesh(entry.id)->origin : library.material(entry.id)->origin;
        std::cout << (mesh ? "Mesh " : "Material ") << entry.id << ' ' << entry.name << ' ' << origin.inputs.hex();
        if (mesh) {
            const auto& model = *library.mesh(entry.id);
            std::cout << " triangles=" << model.data->indices.size()/3 << " bytes=" << model.cookedBytes()
                      << " bounds=" << model.bounds.lower.x << ',' << model.bounds.lower.y << ',' << model.bounds.lower.z
                      << ".." << model.bounds.upper.x << ',' << model.bounds.upper.y << ',' << model.bounds.upper.z;
        } else std::cout << " bytes=" << library.material(entry.id)->data->bytes();
        for (auto file : origin.files) std::cout << "  " << library.files()[file].path;
        std::cout << '\n';
    }
}

// Validate an external addition against one accepted revision. Each
// repetition includes copying the selected files, hashing the prior
// dependencies, composing the recipe and building the imported instances.
// Opening the existing library and deleting the private copies are separate.
void checkAddition(content::Loader& loader, const fs::path& input, const fs::path& model,
                   const content::SourceSelection& selection, unsigned repeat, bool details) {
    auto before = loader.open(input);
    const auto temp = fs::temp_directory_path()/("Cosmic-CheckAdd-"+std::to_string(std::random_device{}()));
    if (!fs::create_directory(temp)) throw std::runtime_error("Cannot stage the source check");
    struct Cleanup {
        const fs::path& directory;
        ~Cleanup() {
            std::error_code ignored;
            fs::remove_all(directory,ignored);
        }
    } cleanup{temp};
    std::string name = "Addition";
    for (uint32_t i = 1; fs::exists(input.parent_path()/name); ++i) {
        if (i > 16384) throw std::runtime_error("Too many existing source folders");
        name = "Addition-"+std::to_string(i);
    }
    const auto stage = temp/name;
    content::Digest fingerprint{};
    for (unsigned i = 0; i < repeat; ++i) {
        const auto start = Clock::now();
        auto plan = loader.stageSource(input,before,model,stage,selection);
        report(*plan.library,start,details && !i);
        if (i && plan.library->digest() != fingerprint)
            throw std::runtime_error("A repeated source check produced a different revision");
        fingerprint = plan.library->digest();
        std::cout << "Addition objects=" << plan.scene.objects.size()
                  << " meshes=" << plan.library->meshes().size()-before->meshes().size()
                  << " materials=" << plan.library->materials().size()-before->materials().size()
                  << " copiedFiles=" << plan.library->files().size()-before->files().size() << '\n';
        fs::remove_all(stage);
    }
}

int character(std::span<const std::string> args) {
    const bool create=args[0]=="character";
    const size_t first=create ? 3 : 2;
    if (args.size()<first) throw std::invalid_argument(usage);
    const auto source=pathFromUtf8(args[1]);
    const auto folder=create ? pathFromUtf8(args[2]) : source;
    content::CharacterOptions options;
    unsigned repeat=1;
    bool details{};
    for (size_t i=first;i<args.size();++i) {
        const auto value=[&] {
            if (++i==args.size()) throw std::invalid_argument("Missing character option value");
            return number<uint32_t>(args[i]);
        };
        if (create && args[i]=="--node" && !options.node) options.node=value();
        else if (create && args[i]=="--scene" && !options.scene) options.scene=value();
        else if (create && args[i]=="--size") options.textureSize=value();
        else if (create && args[i]=="--density" && i+1<args.size()) options.chartDensity=number<float>(args[++i]);
        else if (create && args[i]=="--scenery" && !options.withScenery) options.withScenery=true;
        else if (create && args[i]=="--approximate") options.approximate=true;
        else if (args[i]=="--workers") options.workers=value();
        else if (args[i]=="--details") details=true;
        else if (args[i]=="--repeat") repeat=value();
        else if (args[i]=="--motion-mib") {
            const auto mib=value();
            if (!mib || mib>2048) throw std::invalid_argument("Use a motion limit of 1..2048 MiB");
            options.motionLimitBytes=uint64_t(mib)<<20;
        } else throw std::invalid_argument(usage);
    }
    if (!repeat || repeat>100 || !options.workers || options.workers>8) throw std::invalid_argument(usage);
    if (create) {
        const auto start=Clock::now();
        auto actor=content::Character::open(source,options);
        actor->saveNew(folder);
        report(*actor->library(),start,details);
    }
    for (unsigned i=0;i<repeat;++i) {
        const auto start=Clock::now();
        auto actor=content::Character::openPacked(folder,options.motionLimitBytes,options.workers);
        report(*actor->library(),start,details && !create && i==0);
        const auto& rig=actor->rig();
        std::cout << "Character node=" << actor->node() << " nodes=" << rig.nodes().size()
                  << " joints=" << rig.joints().size() << " clips=" << rig.clips().size()
                  << " vertices=" << actor->influences().size() << " motionBytes=" << actor->motionBytes() << '\n';
        if (details && !i) {
            for (uint32_t j=0;j<rig.clips().size();++j)
                std::cout << "Clip " << j << " channels=" << rig.clips()[j].channels.size()
                          << " duration=" << rig.duration(j) << " seconds\n";
        }
    }
    return 0;
}

int run(std::span<const std::string> args) {
    if (args.size() == 1 && args[0] == "--help") {
        std::cout << usage << '\n';
        return 0;
    }
    if (args.size() < 2) throw std::invalid_argument(usage);
    if (args[0]=="character" || args[0]=="check-character") return character(args);
    const bool create = args[0] == "create", cook = args[0] == "cook", add = args[0] == "add";
    const bool trial = args[0] == "check-add";
    const size_t positional = add ? 4 : create || cook || trial ? 3 : 2;
    if (args.size() < positional || (positional == 2 && args[0] != "check")) throw std::invalid_argument(usage);
    content::ImportOptions options;
    bool details{};
    std::optional<fs::path> cache;
    unsigned repeat = 1;
    auto input = pathFromUtf8(args[1]);
    const auto output = positional > 2 ? pathFromUtf8(args[positional-1]) : fs::path{};
    for (size_t i = positional; i < args.size(); ++i) {
        auto value = [&]() -> const std::string& {
            if (++i == args.size()) throw std::invalid_argument("Missing option value");
            return args[i];
        };
        if (args[i] == "--workers") options.workers = number<unsigned>(value());
        else if (args[i] == "--repeat") repeat = number<unsigned>(value());
        else if (args[i] == "--details") details = true;
        else if ((create || args[0] == "check") && args[i] == "--cache" && !cache) {
            cache = pathFromUtf8(value());
            if (cache->empty()) throw std::invalid_argument(usage);
        }
        else if ((create || add || trial) && args[i] == "--mesh") options.selection.meshes.push_back(value());
        else if ((create || add || trial) && args[i] == "--scene" && !options.selection.scene)
            options.selection.scene = number<uint32_t>(value());
        else if (create && args[i] == "--model" && !options.selection.model) {
            // Each argument advances the cursor. Read them in file order.
            const auto project = scene::PrefabInfo::parseId(value());
            const auto id = scene::PrefabInfo::parseId(value());
            options.selection.model = scene::PrefabInfo{project,id,value()};
            options.selection.model->validate();
        }
        else if (create && args[i] == "--size") options.textureSize = number<uint32_t>(value());
        else if (create && args[i] == "--density") options.chartDensity = number<float>(value());
        else if (create && args[i] == "--approximate") options.approximate = true;
        else throw std::invalid_argument(usage);
    }
    if (!repeat || repeat > 100 || !options.workers || options.workers > 8) throw std::invalid_argument(usage);
    content::LibraryPtr library;
    content::Loader loader(options.workers);
    if (trial) {
        checkAddition(loader,input,output,options.selection,repeat,details);
        return 0;
    }
    for (unsigned i = 0; i < repeat; ++i) {
        const auto start = Clock::now();
        if (create && !i) {
            library = content::createProject(input,output,options);
            input = output/"Game.library.json";
            if (cache) {
                try {
                    const auto bytes = library->saveCacheNew(input,*cache);
                    std::cout << "Cache writtenBytes=" << bytes << '\n';
                } catch (const std::exception& e) {
                    // The project has already been published. A read-only
                    // or occupied cache folder should not undo its creation.
                    std::cout << "Warning: Could not prime the content cache. " << e.what() << '\n';
                }
            }
        } else if (add && !i) {
            library = loader.addSource(input,pathFromUtf8(args[2]),output,options.selection);
            input = output;
        } else if (cache) {
            library.reset();
            library = loader.openCached(input,*cache);
        } else library = loader.open(input,library);
        report(*library,start,details && !i);
    }
    if (cook) {
        library->saveNew(output);
        const auto start = Clock::now();
        const auto pack = loader.open(output);
        if (!pack->sameLayout(*library) || pack->digest() != library->digest() ||
            pack->stats().chartsBaked || pack->stats().chartBytes != library->stats().chartBytes ||
            pack->stats().cookedBytes != library->stats().cookedBytes ||
            pack->stats().payloadBytes != library->stats().payloadBytes ||
            pack->stats().geometryStreams != library->stats().geometryStreams ||
            pack->stats().pixelStreams != library->stats().pixelStreams)
            throw std::runtime_error("Cooked resource verification failed");
        report(*pack,start,false);
    }
    return 0;
}
} // namespace

#if defined(_WIN32)
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
        std::vector<std::string> args;
        for (int i = 1; i < argc; ++i) args.push_back(cosmic::pathToUtf8(argv[i]));
        return run(args);
    } catch (const std::exception& e) {
        std::cerr << "CosmicImport: " << e.what() << '\n';
        return 1;
    }
}

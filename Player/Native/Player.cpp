#define SDL_MAIN_HANDLED
#include <SDL3/SDL_main.h>
#include <SDL3/SDL.h>
#include <Application/Application.hpp>
#include <Content/CharacterScene.hpp>
#include <Content/RenderAssets.hpp>
#include <Core/Paths.hpp>
#include <Platform/PublishFile.hpp>
#include <Interop/ScriptWorld.hpp>
#include <Interop/GameView.hpp>
#include "PlayerScene.hpp"
#include "PlayerStream.hpp"
#include <Interop/TickProfiler.hpp>
#include <Interop/GameOverlay.hpp>
#include <Scene/Publication.hpp>

#include "../Recording/Film.hpp"
#include <Diagnostics/Benchmark.hpp>
#include <Content/GalleryBindings.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <utility>

namespace {
using namespace cosmic;
namespace sc = cosmic::scene;

struct PlayerProfile {
    uint32_t mode, capacity;
    CosmicTickSample* ticks;
    CosmicProfilePage page;
};
enum class RunPhase : uint32_t { Start, Step, Stop, InspectNext, Poll };
using PlayerDrive = int32_t (*)(void*,RunPhase,const CosmicTickInput*,uint64_t*);
using MotionReader = int32_t (*)(void*,content::CharacterFrame*,uint32_t);
struct MotionSettings {
    const char* file;
    const sc::AssetId* types;
    MotionReader read;
    uint32_t typeCount, slots, motionMiB, solverMiB, uploadMiB, gpuMiB;

    std::span<const sc::AssetId> scripts() const { return {types,typeCount}; }

    void validate(bool runtime,bool imported,bool inspecting,bool authored,bool streaming) const {
        if (typeCount>sc::Document::maxObjects || bool(typeCount)!=bool(types) ||
            (typeCount && (!types[0] || !std::ranges::is_sorted(scripts()) ||
                           std::ranges::adjacent_find(scripts())!=scripts().end())))
            throw std::invalid_argument("Invalid animation script list");
        if (!file) {
            if (read || slots || motionMiB || solverMiB || uploadMiB || gpuMiB)
                throw std::invalid_argument("Animation settings require a motion file");
            return;
        }
        auto valid=[](uint32_t mib) { return mib && mib<=65536; };
        if (!runtime || !imported || authored || streaming || bool(read)==inspecting || !*file ||
            !valid(motionMiB) || !valid(solverMiB) || !valid(uploadMiB) || !valid(gpuMiB) || slots>4096)
            throw std::invalid_argument("Invalid character motion settings");
    }

    void requireRigid(const sc::Document& scene) const {
        if (file || !typeCount) return;
        for (const auto& entry:scene.objects)
            for (auto script:entry.scripts)
                if (std::ranges::binary_search(scripts(),script))
                    throw std::invalid_argument("An animation controller is attached. Supply the matching --motion file");
    }
};
static_assert(sizeof(MotionSettings)==48 && offsetof(MotionSettings,typeCount)==24);
static_assert(sizeof(content::CharacterFrame)==48 && offsetof(content::CharacterFrame,firstClip)==32 &&
              offsetof(content::CharacterFrame,mix)==44);

struct Settings {
    uint32_t width, height, frames, flags, reloadFrame, inputTicks;
    const CosmicTickInput* inputs;
    const char* reloadSource;
    const ActionBinding* bindings;
    uint32_t bindingCount, recordingCapacity;
    CosmicTickInput* recording;
    const char* title; // UTF-8 for the duration of a packaged game.
    PlayerProfile* profile;
    const CosmicPoolRule* pools;
    uint32_t poolCount, quality;
    CosmicRuntime* runtime;
    PlayerDrive drive;
    const MotionSettings* motion;
    managed::GameOverlay::Read readUi;
    int32_t (*hitUi)(void*,int32_t,int32_t,float,float);
    int32_t tapX,tapY;
    const player::FilmSettings* film;
    const char* application;
    uint64_t gameOrigin; // Application ticks already span levels, but start at zero on restore.
    enum : uint32_t { Validate = 1, Raster = 2, WindowCheck = 4, Diagnostics = 8, Library = 16, ApplyAt = 32,
                      Inspect = 64, HasSolver = 128, Authored = 256, LiveReplay = 512, Reference = 1024, PreferVolume = 2048 };
};
struct Report {
    uint64_t frames{}, ticks{}, retries{}, dropped{}, digest{};
};
static_assert(sizeof(PlayerProfile) == 56 && offsetof(PlayerProfile,page) == 16);
static_assert(sizeof(Settings) == 168 && offsetof(Settings,gameOrigin)==160 && offsetof(Settings,application)==152 && offsetof(Settings,film)==144 && offsetof(Settings,tapX)==136 && offsetof(Settings,readUi)==120 && offsetof(Settings,motion)==112 && offsetof(Settings,runtime)==96 && offsetof(Settings,pools)==80 && sizeof(Report) == 40 && sizeof(CosmicInput) == 8);
static_assert(sizeof(CosmicTickInput) == 24 && sizeof(ActionBinding) == 4);
using Clock = std::chrono::steady_clock;
using Ms = std::chrono::duration<double,std::milli>;
constexpr auto gameTitle = "Cosmic Player    F5 reload assets    F7 pause    F6 step    Esc exit";
constexpr auto orbitTitle = "Cosmic | Orbit    A/D spin    W/S lift    F7 pause    F6 step    Esc exit";

std::filesystem::path fromUtf8(const char* path) {
    if (!path || !*path) throw std::invalid_argument("Missing player path");
    return pathFromUtf8(path);
}

uint64_t worldDigest(const sc::Session& scene) {
    uint64_t hash = 14695981039346656037ull;
    // Preserve every all-visible recording. Mix a tagged word after
    // each hidden pose so a visibility-only replay mismatch is detected.
    const auto flags=scene.visibilityFlags();
    const auto poses=scene.world().matrices();
    for (size_t i=0;i<poses.size();++i) {
        for (auto bits : std::bit_cast<std::array<uint32_t,16>>(poses[i]))
            hash = (hash^bits)*1099511628211ull;
        if (!flags.empty() && flags[i]) hash=(hash^(0x56495300u|flags[i]))*1099511628211ull;
    }
    return hash;
}

void pushKey(SDL_Window* window, SDL_Scancode code, bool down) {
    SDL_Event event{};
    event.key.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    event.key.windowID = SDL_GetWindowID(window);
    event.key.scancode = code;
    event.key.down = down;
    if (!SDL_PushEvent(&event)) throw std::runtime_error(SDL_GetError());
}

// A hidden test window takes the same pointer route as a real click.
// Specify a pixel in the requested output, then send SDL window coordinates.
void checkPointer(SDL_Window* window,const Settings& settings) {
    int w{},h{};
    if (!SDL_GetWindowSize(window,&w,&h) || w<=0 || h<=0)
        throw std::runtime_error("No test window for the UI tap");
    SDL_Event event{};
    event.button.windowID=SDL_GetWindowID(window);
    event.button.button=SDL_BUTTON_LEFT;
    event.button.clicks=1;
    event.button.x=(float(settings.tapX)+.5f)*float(w)/float(settings.width);
    event.button.y=(float(settings.tapY)+.5f)*float(h)/float(settings.height);
    for (bool down:{true,false}) {
        event.button.type=down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
        event.button.down=down;
        if (!SDL_PushEvent(&event)) throw std::runtime_error(SDL_GetError());
    }
}

// Exercise the same SDL, action and script input path as a keyboard user.
// After frame zero, pause, step one tick, resume, then release both axes.
void checkInput(SDL_Window* window, uint64_t frame, bool spaceBound) {
    if (frame == 4) {
        pushKey(window,SDL_SCANCODE_D,false);
        pushKey(window,SDL_SCANCODE_W,false);
        if (spaceBound) {
            pushKey(window,SDL_SCANCODE_SPACE,true);
            pushKey(window,SDL_SCANCODE_SPACE,false);
        }
    } else if (frame <= 2) {
        const auto key = frame == 1 ? SDL_SCANCODE_F6 : spaceBound ? SDL_SCANCODE_F7 : SDL_SCANCODE_SPACE;
        pushKey(window,key,true);
        pushKey(window,key,false);
    }
}

// Procedural, imported and indexed art share one simulation and render loop.
struct PlayerAssets {
    std::unique_ptr<content::RenderAssets> imported;
    std::optional<standard::Model> gallery;
    std::unique_ptr<sc::Publication> publication;
    std::unique_ptr<RenderScene> procedural;
    managed::PlayerStream* stream;
    std::optional<content::LevelUpload> staged;

    const MotionSettings* motion;
    std::unique_ptr<content::CharacterScene> characters;
    std::vector<content::CharacterFrame> frames;
    std::unique_ptr<WorkBatch> workers;
    uint64_t checkedGeneration{},checkedComponents{};

    void rigid(const sc::Session& scene) {
        if (!motion || motion->file || (checkedGeneration==scene.world().generation() &&
                                       checkedComponents==scene.componentRevision())) return;
        motion->requireRigid(scene.document());
        checkedGeneration=scene.world().generation();
        checkedComponents=scene.componentRevision();
    }

    PlayerAssets(sc::Session& scene, const std::filesystem::path& path, bool library,
                 content::LibraryPtr initial={}, managed::PlayerStream* streaming=nullptr,
                 const MotionSettings* animation=nullptr,bool diagnostics=false,
                 content::CharacterPtr body={})
        : stream(streaming),motion(animation) {
        rigid(scene);
        if (stream) {
            if (!library || initial) throw std::invalid_argument("Invalid indexed asset provider");
            staged.emplace(stream->initial());
            return;
        }
        if (motion && motion->file) {
            if (!body || body->library()!=initial || body->motionBytes()>(uint64_t(motion->motionMiB)<<20))
                throw std::invalid_argument("Character motion does not match the game library or memory limit");
            const content::CharacterBudget budget{uint64_t(motion->uploadMiB)<<20,uint64_t(motion->solverMiB)<<20};
            characters=std::make_unique<content::CharacterScene>(*body,scene,motion->scripts(),motion->slots,budget);
            frames.resize(characters->slots());
            if (characters->slots()>=8) workers=std::make_unique<WorkBatch>(4);
            if (diagnostics) {
                const auto charge=content::CharacterView::required(*body,characters->slots());
                std::cout << "Character ready controllers=" << characters->controllers()
                          << " slots=" << characters->slots() << " clips=" << body->rig().clips().size()
                          << " joints=" << body->rig().joints().size() << " motionBytes=" << body->motionBytes()
                          << " uploadBytes=" << charge.uploadBytes << " solverBytes=" << charge.solverBytes << std::endl;
            }
        } else if (library) {
            imported = std::make_unique<content::RenderAssets>(scene,scene.revision(),path,4,std::move(initial));
            for (const auto& warning : imported->library().warnings()) std::cerr << "Import warning: " << warning << '\n';
        } else {
            auto catalog = sc::AssetCatalog::load(path);
            gallery.emplace(cosmic::gallery::createModel());
            const auto slots = cosmic::gallery::meshSlots(*gallery);
            publication = sc::Publication::bind(scene,scene.revision(),std::move(catalog),slots,cosmic::gallery::materialSources);
            procedural = gallery->createScene();
            publication->publish(scene,*procedural);
        }
        if (lights().size() > 64) throw std::invalid_argument("The player supports up to 64 local lights");
    }

    ~PlayerAssets() { if (stream) stream->detach(); }

    Geometry geometry() const {
        if (characters) return characters->geometry();
        if (staged) return staged->geometry();
        return imported ? imported->geometry() : gallery->geometry();
    }
    void releaseUpload() {
        if (characters) characters->releaseUpload();
        else if (imported) imported->releaseUpload();
        else gallery.reset();
    }
    void attach(Renderer& renderer, sc::Session& scene, bool diagnostics, const char* capture) {
        if (stream) {
            stream->attach(renderer,scene,*staged,diagnostics,capture);
            staged.reset();
        } else releaseUpload();
    }
    RenderScene& target() {
        if (characters) return characters->target();
        if (stream) return stream->binding().target();
        return imported ? imported->target() : *procedural;
    }
    std::span<const PointLight> lights() const {
        if (characters) return characters->lights();
        if (stream) return stream->binding().lights();
        return imported ? imported->lights() : publication->lights();
    }
    void publish(const sc::Session& scene) {
        rigid(scene);
        if (characters) characters->publish(scene,workers.get());
        else if (stream) stream->binding().publish(scene);
        else if (imported) imported->publish(scene);
        else publication->publish(scene,*procedural);
    }
    void animate(void* context) {
        if (!characters) return;
        const auto count=motion->read(context,frames.data(),uint32_t(frames.size()));
        if (count<0 || uint32_t(count)!=characters->controllers())
            throw std::runtime_error("Missing or stale animation state");
        characters->sample(std::span(frames).first(size_t(count)),120,workers.get());
    }
};

const char* reportReload(const content::ReloadResult& result, uint64_t frame) {
    using enum content::ReloadState;
    const char* state = result.state == Replaced ? "replaced" : result.state == Patched ? "patched" :
                        result.state == Unchanged ? "unchanged" : result.state == Stale ? "stale" : "failed";
    std::cout << "Asset reload " << state << " request=" << result.request << " frame=" << frame
              << " prepareMs=" << Ms(result.preparation).count() << " installMs=" << Ms(result.installation).count()
              << " layers=" << result.patchedLayers << " bytes=" << result.patchedBytes
              << " reusedMeshes=" << result.stats.meshesReused << " reusedMaterials=" << result.stats.materialsReused
              << " imagesDecoded=" << result.stats.imagesDecoded << " chartsBaked=" << result.stats.chartsBaked
              << std::endl;
    if (result.error) {
        try { std::rethrow_exception(result.error); }
        catch (const std::exception& error) { std::cerr << "Kept the current assets. " << error.what() << '\n'; }
    }
    if (result.state == Failed) return "Cosmic Player    Reload failed, previous assets active    F5 retry";
    if (result.state == Stale) return "Cosmic Player    Scene changed during reload    F5 retry";
    if (result.state == Unchanged) return "Cosmic Player    Assets unchanged    F5 reload assets";
    return "Cosmic Player    Assets updated    F5 reload assets    F7 pause    F6 step    Esc exit";
}

Report play(const char* source, const char* catalog, const char* capture, const char* cache, const char* csv,
            Settings settings, CosmicDispatch callback, void* context, managed::TickProfiler& profiler) {
    const auto opened = Clock::now();
    const bool check = (settings.flags & Settings::WindowCheck) != 0;
    const bool library = (settings.flags & Settings::Library) != 0;
    const bool applyAt = (settings.flags & Settings::ApplyAt) != 0;
    const bool diagnostics = (settings.flags & Settings::Diagnostics) != 0;
    const bool authored = (settings.flags & Settings::Authored) != 0;
    const bool reference=(settings.flags & Settings::Reference) != 0;
    if (reference && (settings.flags & Settings::PreferVolume))
        throw std::invalid_argument("Indirect lighting preferences apply only to real-time rendering");
    if (reference && (!authored || (settings.flags & Settings::Raster)))
        throw std::invalid_argument("Path tracing requires an authored capture with rays enabled");
    const bool liveReplay = (settings.flags & Settings::LiveReplay) != 0;
    const auto* film=settings.film;
    if (film) {
        film->validate(settings.width,settings.height,settings.frames);
        if (liveReplay || authored || check || capture || csv || settings.reloadFrame ||
            settings.reloadSource || (settings.flags&Settings::Inspect))
            throw std::invalid_argument("Film capture requires offscreen gameplay");
    }
    const uint32_t frameTicks=film ? film->step : 4u;
    const uint32_t maxFrames=film ? 65536u : 16384u;
    if (liveReplay && (check || !settings.inputTicks || csv || settings.reloadFrame || settings.reloadSource ||
                       settings.recording || (settings.flags & Settings::Inspect)))
        throw std::invalid_argument("Invalid live replay settings");
    if (bool(settings.readUi)!=bool(settings.hitUi) ||
        (settings.readUi && (!context || authored || (settings.flags&Settings::Inspect))))
        throw std::invalid_argument("Invalid game UI settings");
    const bool tap=settings.tapX!=-1 || settings.tapY!=-1;
    if (tap && (!check || !settings.hitUi || uint32_t(settings.tapX)>=settings.width ||
                uint32_t(settings.tapY)>=settings.height))
        throw std::invalid_argument("A window tap needs a game UI and a point inside the test window");
    if (authored) {
        // Only the saved scene and its asset provider participate. This
        // route cannot create a script world, step physics or activate pools.
        constexpr uint32_t allowed = Settings::Validate | Settings::Raster | Settings::Diagnostics |
                                     Settings::Library | Settings::Authored | Settings::Reference | Settings::PreferVolume;
        if ((settings.flags & ~allowed) || !capture || !settings.frames || csv || callback || context ||
            settings.inputTicks || settings.inputs || settings.reloadFrame || settings.reloadSource ||
            settings.bindings || settings.bindingCount || settings.recording || settings.recordingCapacity ||
            settings.title || settings.profile || settings.pools || settings.poolCount || settings.gameOrigin)
            throw std::invalid_argument("Invalid authored scene capture");
    }
    if (!settings.width || !settings.height || settings.width > 8192 || settings.height > 8192 ||
        ((applyAt || settings.reloadSource) && (check || !settings.reloadFrame)) ||
        (settings.reloadFrame && (!library || settings.reloadFrame > settings.frames ||
                                  (!applyAt && settings.reloadFrame == settings.frames))) ||
        settings.frames > maxFrames || (settings.inputTicks && (!settings.inputs || check ||
             settings.inputTicks>65536 || settings.inputTicks > settings.frames*frameTicks ||
             (settings.inputTicks+frameTicks-1)/frameTicks != settings.frames)) ||
        (film && !settings.inputTicks && settings.frames*frameTicks>65536) ||
        bool(settings.recordingCapacity) != bool(settings.recording) ||
        settings.recordingCapacity > 65536 ||
        (settings.recording && settings.recordingCapacity < settings.frames*frameTicks) ||
        (settings.flags & ~4095u) || settings.bindingCount > 68*16 ||
        (settings.bindingCount && !settings.bindings) ||
        (check && settings.frames < 6) || (capture && !settings.frames))
        throw std::invalid_argument("Incorrect player settings");
    auto alternative = settings.reloadSource ? fromUtf8(settings.reloadSource) : std::filesystem::path{};
    if (settings.poolCount>sc::Document::maxObjects ||
        bool(settings.pools)!=bool(settings.poolCount))
        throw std::invalid_argument("Invalid player spawn configuration");
    const std::span<const CosmicPoolRule> pools(settings.pools,settings.poolCount);
    const auto runtime=settings.runtime;
    if (bool(settings.drive)!=bool(runtime) ||
        (runtime && (!context || callback || (settings.poolCount && !(settings.flags & Settings::Inspect)) || authored ||
                     settings.reloadFrame || settings.reloadSource)))
        throw std::invalid_argument("Invalid game driver");
    // Only the authored session survives a managed crossing. Never keep
    // references to its replacements across a fixed update or shutdown.
    std::unique_ptr<sc::Session> owned;
    if (!runtime) owned.reset(new sc::Session(sc::Session::load(fromUtf8(source))));
    auto current=[&]() -> sc::Session& {
        return runtime ? managed::playerScene(*runtime) : *owned;
    };
    auto& scene=current();
    (void)managed::playerCamera(scene.document());
    auto* stream=runtime ? managed::playerStream(*runtime) : nullptr;
    if (settings.motion) {
        settings.motion->validate(bool(runtime),library,bool(settings.flags&Settings::Inspect),authored,bool(stream));
        settings.motion->requireRigid(scene.document());
    }
    if (settings.flags & Settings::Inspect) {
        // Check the installed provider against every staged scene. No
        // script callbacks, window or Vulkan device participate.
        std::optional<PlayerAssets> assets;
        std::optional<content::LevelUpload> inspected;
        uint32_t ordinal{};
        if (!stream) {
            assets.emplace(scene,fromUtf8(catalog),library,runtime ? managed::playerLibrary(*runtime) : nullptr,
                           nullptr,settings.motion,diagnostics,runtime ? managed::playerCharacter(*runtime) : nullptr);
            assets->releaseUpload();
        }
        Report result{.digest=worldDigest(scene)};
        for (;;) {
            if (settings.motion) settings.motion->requireRigid(scene.document());
            if (scene.bodyCount() && !(settings.flags & Settings::HasSolver))
                throw std::invalid_argument("The game has rigid bodies but the player has no physics module");
            const auto reserves=managed::ScriptWorld::plan(scene,pools);
            if (stream) stream->inspect(scene,ordinal++,inspected);
            else assets->publish(scene);
            if (!reserves.empty()) {
                scene.enterPlay(scene.revision(),reserves);
                (void)managed::playerCamera(scene.document());
                if (stream) inspected->checkScene(scene);
                else assets->publish(scene);
                scene.leavePlay(scene.revision());
            }
            if (!runtime) break;
            auto digest=worldDigest(scene);
            const auto status=settings.drive(context,RunPhase::InspectNext,nullptr,&digest);
            if (!status) break;
            if (status!=2) throw std::runtime_error("Game level inspection failed");
            (void)managed::playerCamera(scene.document());
        }
        if (stream) stream->finishInspection(ordinal);
        return result;
    }
    // Both replay modes supply a frame count to validate the input buffer.
    // Live playback ends when its last tick settles, on a visible swapchain.
    const uint32_t frameLimit = liveReplay ? 0u : settings.frames;
    const auto mode = check ? WindowMode::Hidden : frameLimit ? WindowMode::Offscreen : WindowMode::Interactive;
    Controls controls(std::span(settings.bindings,settings.bindingCount));
    const bool spaceBound = controls.bound(SDL_SCANCODE_SPACE);
    SDL_SetMainReady();
    const char* title = runtime ? "Cosmic Player    F7 pause    F6 step    Esc exit" :
                        (library ? gameTitle : orbitTitle);
    Application app({.title = settings.title ? settings.title : title,
                     .width = int(settings.width),.height = int(settings.height),.mode = mode,
                     .schedule = {{120,12,settings.inputTicks ? settings.inputTicks : settings.recordingCapacity},
                                  frameLimit ? frameTicks : 0u},
                     .frameLimit = frameLimit,
                     .gamepad = mode == WindowMode::Interactive && !liveReplay});
    std::optional<player::FilmWriter> writer;
    if (film) writer.emplace(*film,settings.width,settings.height,settings.frames);
    const auto loading = Clock::now();
    PlayerAssets assets(scene,fromUtf8(catalog),library,runtime ? managed::playerLibrary(*runtime) : nullptr,
                        stream,settings.motion,diagnostics,runtime ? managed::playerCharacter(*runtime) : nullptr);
    std::optional<managed::ScriptWorld> scripts;
    if (!authored && !runtime) scripts.emplace(scene,callback,context,4,&app.log(),pools);
    const auto prepared = Clock::now();
    if (assets.imported && diagnostics) {
        const auto& initial = assets.imported->library().stats();
        std::cout << "Library ready digest=" << assets.imported->library().digest().hex()
                  << " prepareMs=" << Ms(prepared-loading).count()
                  << " imagesDecoded=" << initial.imagesDecoded << " chartsBaked=" << initial.chartsBaked
                  << " chartBytes=" << initial.chartBytes << " cookedBytes=" << initial.cookedBytes
                  << " chartScratchPeak=" << initial.chartScratchPeak
                  << " imageScratchPeak=" << initial.imageScratchPeak << std::endl;
    }
    cosmic::diagnostics::Benchmark timing(csv ? settings.frames : 0);
    RendererOptions options;
    cosmic::gallery::configure(options,settings.quality);
    options.setEffects(cosmic::gallery::effects(scene.document().environment.value_or(sc::EnvironmentSettings{})));
    // Fixed captures never switch levels and can release their original
    // panorama when the authored sky is atmospheric.
    options.liveEffects=runtime!=nullptr;
    options.pathTrace=reference;
    if (settings.application) options.applicationDirectory=fromUtf8(settings.application);
    if (stream) options.allocationLimit=stream->deviceLimit();
    if (assets.characters) options.allocationLimit=uint64_t(settings.motion->gpuMiB)<<20;
    if (csv) options.onTimings = [&](auto passes) { timing.gpu(passes); };
    // On a windowed benchmark, separate CPU submission cadence from the
    // compositor's progress. Keep ordinary Play and offscreen jobs unchanged.
    options.presentTiming = csv && diagnostics && mode!=WindowMode::Offscreen;
    options.validate = (settings.flags & Settings::Validate) != 0;
    if (settings.flags & Settings::Raster) options.rays = RayMode::Off;
    if (settings.flags & Settings::PreferVolume) options.gi = GlobalIllumination::PreferVolume;
    if (cache) options.pipelineCacheDirectory = fromUtf8(cache);
    auto createRenderer = [&] {
        const auto geometry = assets.geometry();
        auto shaders = standard::shaders(geometry);
        // A managed game with a fixed library never enters the reference
        // integrator. Keep the ray-query / software lighting paths. Streamed
        // games and reloadable previews can install other libraries later.
        if (runtime && !stream && !options.pathTrace) {
            shaders.rays.reference = {};
            shaders.software.reference = {};
        }
        auto candidate = app.window()
            ? std::make_unique<Renderer>(*app.window(),geometry,shaders,options)
            : std::make_unique<Renderer>(OffscreenTarget{settings.width,settings.height},geometry,shaders,options);
        assets.attach(*candidate,scene,diagnostics,writer ? ".png" : capture);
        return candidate;
    };
    std::unique_ptr<Renderer> renderer;
    try { renderer=createRenderer(); }
    catch (const AllocationLimitExceeded&) {
        // Optional preloading cannot prevent a level that would fit
        // by itself from starting. Release both temporary copies first.
        if (!stream || !stream->reduce(scene)) throw;
        assets.staged.reset();
        assets.staged.emplace(stream->initial());
        if (diagnostics) std::cerr << "Initial GPU budget requires per-level loading\n";
        renderer=createRenderer();
    }
    if (diagnostics)
        std::cout << "Renderer ready initializationMs=" << Ms(Clock::now()-prepared).count() << std::endl;

    ApplicationCallbacks game;
    if (app.window() && !liveReplay) game.controls = &controls;
    managed::GameOverlay overlay;
    bool capturedTap=false;
    if (settings.hitUi && app.window() && !settings.inputTicks) game.capture=[&](const SDL_Event& event) {
        if (event.type!=SDL_EVENT_MOUSE_BUTTON_DOWN || event.button.button!=SDL_BUTTON_LEFT) return false;
        int w{},h{},pw{},ph{};
        if (!SDL_GetWindowSize(app.window(),&w,&h) || !SDL_GetWindowSizeInPixels(app.window(),&pw,&ph) ||
            w<=0 || h<=0 || pw<=0 || ph<=0) return false;
        const auto action=settings.hitUi(context,pw,ph,event.button.x*float(pw)/float(w),
                                         event.button.y*float(ph)/float(h));
        if (action<0 || action>64) throw std::runtime_error("Invalid UI pointer result");
        if (action) {
            controls.tap(unsigned(action));
            if (tap) {
                capturedTap=true;
                if (diagnostics) std::cout << "Window tap action=" << action << std::endl;
            }
        }
        return action!=0;
    };
    sc::Entity camera;
    uint64_t generation{};
    Report result;
    bool waiting=false;
    const auto drive=[&](RunPhase phase,const CosmicTickInput* input=nullptr) {
        const auto status=settings.drive(context,phase,input,&result.digest);
        if (stream) stream->checkDevice();
        if (status==2 && (liveReplay || !settings.frames) && (phase==RunPhase::Step || phase==RunPhase::Poll)) {
            // Keep the last complete generation drawable. Do not execute
            // another scheduled tick against it or consume a second sample.
            waiting=true;
            app.holdSimulation();
            return;
        }
        if (status) throw std::runtime_error("Managed game execution failed");
        if (phase==RunPhase::Poll) {
            waiting=false;
            app.resetElapsed();
        }
    };
    Clock::time_point begin;
    bool cut = true;
    bool restartLighting=false;
    bool reloaded = false;
    bool presentedLive = false;
    game.start = [&] {
        if (check) {
            pushKey(app.window(),SDL_SCANCODE_D,true);
            pushKey(app.window(),SDL_SCANCODE_W,true);
        }
        if (runtime) drive(RunPhase::Start);
        else if (scripts) scripts->start();
        // Startup can restore a different registered scene. Resolve
        // both the camera ID and generation from the committed world.
        auto& world=current();
        generation=world.revision().generation;
        camera=world.world().find(managed::playerCamera(world.document()));
    };
    game.stop = [&] {
        if (runtime) drive(RunPhase::Stop);
        else {
            result.digest = worldDigest(scene);
            if (scripts) scripts->stop();
        }
    };
    game.resize = [&] { renderer->resize(); };
    game.input = [&](const SDL_Event& event) {
        if (event.type == SDL_EVENT_KEY_DOWN && event.key.scancode == SDL_SCANCODE_ESCAPE) app.requestExit();
    };
    if (!authored) game.frame.begin = [&](const FrameTime& frame) {
        if (csv) begin = Clock::now();
        // Show tick zero before consuming input. A held frame excludes initial
        // swapchain and pipeline setup from the next simulation interval.
        if (liveReplay && frame.index==0) app.holdSimulation();
        if (waiting) drive(RunPhase::Poll);
        const auto& keys = app.keyboard();
        if (keys.pressed(SDL_SCANCODE_F7) || keys.pressed(SDL_SCANCODE_PAUSE) ||
            (!spaceBound && keys.pressed(SDL_SCANCODE_SPACE)))
            app.control(app.simulation().paused() ? SimulationCommand::Resume : SimulationCommand::Pause);
        if (keys.pressed(SDL_SCANCODE_F6) && app.simulation().paused() && !app.stepPending() &&
            !app.simulation().atTickLimit()) app.control(SimulationCommand::Step);
        if (auto* content = assets.imported.get(); content && !runtime && !liveReplay) {
            const bool scheduled = settings.reloadFrame && frame.index+1 == settings.reloadFrame;
            if (applyAt ? frame.index == 0 : (scheduled || (!settings.title && keys.pressed(SDL_SCANCODE_F5)))) {
                if (alternative.empty()) (void)content->requestReload();
                else (void)content->requestLibrary(std::move(alternative));
                if (app.window()) SDL_SetWindowTitle(app.window(),"Cosmic Player    Preparing assets...");
            }
            // Offline replay may pin the asset transition to one logical
            // frame. Keep interactive F5 and ordinary reloads nonblocking.
            std::optional<cosmic::content::ReloadResult> report;
            if (!applyAt) report = content->poll(*renderer);
            else if (scheduled) {
                report = content->waitForReload(*renderer,std::chrono::seconds(120));
                if (!report) throw std::runtime_error("Timed out preparing assets for the scheduled frame");
            }
            if (report) {
                const auto* message = reportReload(*report,frame.index+1);
                if (app.window()) SDL_SetWindowTitle(app.window(),message);
                using enum cosmic::content::ReloadState;
                reloaded = report->state != Failed && report->state != Stale;
                if (reloaded && diagnostics)
                    std::cout << "Library accepted digest=" << content->library().digest().hex() << std::endl;
                if (report->state == Replaced || report->state == Patched) {
                    cut = true;
                    if (report->state == Replaced) app.resetElapsed();
                }
            }
        }
        if (check) checkInput(app.window(),frame.index,spaceBound);
        if (tap && frame.index==3) checkPointer(app.window(),settings);
    };
    if (!authored) game.frame.fixedUpdate = [&](const FixedTime& time) {
        CosmicTickInput step;
        if (settings.inputTicks) {
            if (!time.tick || time.tick > settings.inputTicks) throw std::logic_error("Invalid replay tick");
            step = settings.inputs[time.tick-1];
        } else {
            const auto& input = controls.current();
            const auto sample = input.buttons.sample();
            step = {{input.horizontal,input.vertical},sample.held,sample.pulses};
        }
        if (runtime) drive(RunPhase::Step,&step);
        else scripts->fixedUpdate(time,step.move,{step.held,step.pulses},profiler.begin());
        if (settings.recording) {
            if (!time.tick || time.tick > settings.recordingCapacity) throw std::logic_error("Recording is full");
            settings.recording[time.tick-1] = step;
        }
    };
    game.frame.update = [&](const FrameTime&) {
        auto& world=current();
        if (world.revision().generation!=generation) {
            camera=world.world().find(managed::playerCamera(world.document()));
            generation=world.revision().generation;
            cut=true;
            restartLighting=true;
            if (stream) app.resetElapsed();
        }
        assets.publish(world);
        if (assets.characters) assets.animate(context);
        if (settings.readUi) {
            int width=int(settings.width),height=int(settings.height);
            if (app.window() && (!SDL_GetWindowSizeInPixels(app.window(),&width,&height) || width<1 || height<1)) {
                width=int(settings.width);
                height=int(settings.height);
            }
            overlay.read(settings.readUi,context,uint32_t(width),uint32_t(height));
        }
    };
    game.frame.render = [&](const FrameTime& frame) {
        auto viewContext = trace::current();
        viewContext.ids.world = generation;
        trace::Binding display(viewContext);
        if (stream) stream->pump(frame.index);
        View view{};
        view.setCamera(sc::cameraPose(current(),camera));
        const auto environment=current().document().environment.value_or(sc::EnvironmentSettings{});
        if (renderer->setEffects(cosmic::gallery::effects(environment))) cut=restartLighting=true;
        const double seconds=authored ? 0.0 : cosmic::gallery::gameSeconds(settings.gameOrigin,app.simulation().ticks());
        view.time=float(seconds);
        if (!authored) view.deltaSeconds=frameLimit ? float(frameTicks)/120.f :
            std::chrono::duration<float>(frame.elapsed).count();
        view.cut = cut;
        view.resetTransport=restartLighting;
        cosmic::gallery::illuminate(view,assets.lights(),environment,seconds);
        if (settings.readUi) overlay.attach(view);
        const bool finished=liveReplay ? app.simulation().atTickLimit() && !frame.held :
                                         frame.index+1==settings.frames;
        const char* path=finished ? capture : nullptr;
        const auto start = csv ? Clock::now() : Clock::time_point{};
        if (writer) {
            renderer->renderDisplay(view,assets.target(),writer->pixels());
            writer->submit(frame.index+1);
        } else if (!renderer->render(view,assets.target(),path)) return FrameResult::Retry;
        if (reference && finished && renderer->sceneStats().pathSamples!=settings.frames)
            throw std::runtime_error("Path accumulation was interrupted");
        if (liveReplay && !presentedLive) {
            auto* window = app.window();
            int width{}, height{};
            if (window && !(SDL_GetWindowFlags(window) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) &&
                SDL_GetWindowSizeInPixels(window,&width,&height) && width>0 && height>0) {
                presentedLive = true;
                if (diagnostics)
                    std::cout << "Live replay presented window size=" << width << "x" << height
                              << " tick=" << app.simulation().ticks() << std::endl;
            }
        }
        if (diagnostics && finished && stream) {
            // Exclude the journey hash. A direct restore can reach the same
            // poses and camera with a different process-local visit history.
            const auto& finalScene=current();
            std::cout << "Level view camera=" << finalScene.world().id(camera)
                      << " objects=" << finalScene.world().matrices().size()
                      << " poses=" << worldDigest(finalScene) << std::endl;
        }
        cut = false;
        restartLighting=false;
        if (diagnostics && !frame.index)
            std::cout << "First frame submitted elapsedMs=" << Ms(Clock::now()-opened).count() << std::endl;
        if (csv) {
            timing.submitted(Ms(Clock::now()-start).count(),Ms(start-begin).count(),view.cut,path != nullptr,*renderer);
            if (options.presentTiming) timing.collectPresentation(*renderer);
        }
        return FrameResult::Complete;
    };
    RunStats stats;
    try { stats = app.run(game); }
    catch (...) {
        if (diagnostics) {
            try { app.reportDiagnostics(std::cerr); }
            catch (...) {} // Preserve the play failure even on output errors.
        }
        throw;
    }
    renderer->waitIdle();
    if (options.presentTiming) timing.collectPresentation(*renderer,true);
    if (tap && !capturedTap) throw std::runtime_error("The window tap missed the game UI");
    if (settings.reloadFrame && (!reloaded || assets.imported->pending()))
        throw std::runtime_error("The scheduled asset reload failed or did not finish within the frame limit");
    if (csv) timing.report(fromUtf8(csv),mode == WindowMode::Offscreen);
    if (settings.flags & Settings::Diagnostics) app.report(std::cout,stats);
    if (liveReplay) {
        if (!presentedLive) throw std::runtime_error("Live replay did not present a visible frame");
        if (waiting || stats.fixedTicks!=settings.inputTicks || stats.droppedEvents)
            throw std::runtime_error("Live replay ended before the last input settled");
    } else if (settings.frames) {
        const auto expected = authored ? 0 : settings.inputTicks ? settings.inputTicks :
                              uint64_t(settings.frames)*frameTicks - (check ? 7 : 0);
        if (stats.frames != settings.frames || stats.fixedTicks != expected || stats.droppedTicks || stats.droppedEvents)
            throw std::runtime_error("Missed frames, ticks or input in the scripted player");
    }
    if (writer) {
        auto filmStats=writer->finish();
        if (diagnostics)
            std::cout << "Film frames=" << filmStats.frames << " step=" << frameTicks << " workers=" << film->workers
                      << " pngBytes=" << filmStats.bytes << " pixelBytes=" << filmStats.pixelBytes
                      << " encoderWaitNs=" << filmStats.waitNs << std::endl;
    }
    result.frames = stats.frames;
    result.ticks = stats.fixedTicks;
    result.retries = stats.retries;
    result.dropped = stats.droppedTicks;
    return result;
}
} // namespace

extern "C" __declspec(dllexport) uint32_t cosmic_player_version() { return COSMIC_SCRIPT_VERSION; }
extern "C" __declspec(dllexport) uint32_t cosmic_player_settings_size() { return sizeof(Settings); }
extern "C" __declspec(dllexport) uint32_t cosmic_player_ui_buffer_size() { return sizeof(cosmic::managed::UiBuffer); }

// No exceptions or ownership cross the native boundary. The managed entry
// point stays on the main thread for the lifetime of the SDL application.
static int32_t runPlayer(
        const char* source, const char* catalog, const char* capture, const char* cache, const char* csv,
        const Settings* settings,
        CosmicDispatch callback, void* context, Report* output, char* error, uint32_t length,
        const char* telemetryPath) noexcept {
    // The managed driver writes its own summary on return. Flush the
    // native streams first, including any shutdown diagnostics, so the
    // two runtimes cannot interleave partial lines in a redirected log.
    struct FlushOutput {
        ~FlushOutput() { std::fflush(stdout); std::fflush(stderr); }
    } flushOutput;
    auto fail = [&](const char* reason) {
        if (!error || !length) return;
        const auto n = std::min<size_t>(length-1,std::strlen(reason));
        std::memcpy(error,reason,n);
        error[n] = 0;
    };
    try {
        if (!settings || !output) throw std::invalid_argument("Missing player configuration");
        std::optional<trace::Recorder> standalone;
        const auto retained = settings->runtime ? managed::playerRecorder(*settings->runtime) : nullptr;
        auto& recorder = retained ? *retained : standalone.emplace(trace::Recorder::maxCapacity);
        trace::Binding bound(recorder);
        // Indexed players can start capture while opening the first model pages.
        if (telemetryPath && !recorder.enabled()) recorder.configure(0,true);
        managed::TickProfiler local(std::pmr::get_default_resource());
        auto& profiler=settings->runtime ? managed::playerProfiler(*settings->runtime) : local;
        auto* profile=settings->profile;
        if (profile) {
            if (!profile->mode || !profile->ticks || profile->capacity!=COSMIC_PROFILE_HISTORY ||
                (settings->flags & (Settings::Inspect | Settings::Authored)))
                throw std::invalid_argument("Invalid tick profiling request");
            profiler.configure(0,profile->mode,0);
        }
        // Keep all file I/O and the single copy back to the caller off
        // the tick path. A failed tick is useful evidence on early exit.
        const auto finish=[&] {
            if (profile) profile->page=profiler.read(0,{profile->ticks,profile->capacity});
            if (telemetryPath) {
                recorder.configure(1,false);
                platform::writeNew(fromUtf8(telemetryPath),trace::json(recorder,0,trace::Recorder::maxCapacity));
            }
        };
        try {
            trace::Span session(trace::Kind::PlayerRun);
            *output = play(source,catalog,capture,cache,csv,*settings,callback,context,profiler);
        } catch (...) {
            try { finish(); }
            catch (...) { std::fputs("Could not save final player diagnostics\n",stderr); }
            throw;
        }
        finish();
        if (Renderer::validationErrors()) throw std::runtime_error("Vulkan validation failed");
        return 0;
    } catch (const std::exception& e) { fail(e.what()); }
    catch (...) { fail("Unexpected native player failure"); }
    return 1;
}

// Keep the ordinary entry point and settings layout for existing hosts.
extern "C" __declspec(dllexport) int32_t cosmic_player_run(
        const char* source, const char* catalog, const char* capture, const char* cache, const char* csv,
        const Settings* settings, CosmicDispatch callback, void* context, Report* output,
        char* error, uint32_t length) noexcept {
    return runPlayer(source,catalog,capture,cache,csv,settings,callback,context,output,error,length,nullptr);
}

extern "C" __declspec(dllexport) int32_t cosmic_player_trace(
        const char* source, const char* catalog, const char* capture, const char* cache, const char* csv,
        const Settings* settings, CosmicDispatch callback, void* context, Report* output,
        char* error, uint32_t length, const char* telemetryPath) noexcept {
    return runPlayer(source,catalog,capture,cache,csv,settings,callback,context,output,error,length,telemetryPath);
}

#include "Gallery.hpp"
#include "Editing.hpp"
#include "StudioLayout.hpp"
#include <Diagnostics/Benchmark.hpp>
#include "../Common/Pointer.hpp"
#include "../Common/Inset.hpp"
#include <Application/Application.hpp>
#include <Diagnostics/RunTrace.hpp>
#include <Core/Paths.hpp>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace lightwell;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using cosmic::FrameResult;
using cosmic::SimulationCommand;
constexpr uint32_t scriptedHz = 30;
static_assert(Board::hertz % scriptedHz == 0);
constexpr auto ticksPerFrame = Board::hertz / scriptedHz;

struct Options {
    fs::path level, benchmarkFile, traceFile;
    std::string capture;
    cosmic::RendererOptions renderer;
    uint32_t width = 1280, height = 720, frames = 32, cycles{}, camera{};
    bool test{}, manualSize{}, selfTest{}, benchmark{}, frameLimit{}, replace{}, clickTest{}, inset{};
    uint32_t restartEvery{}, editChecks{}, runtimeChecks{};
    bool recoverDevice{}, manualPresent{}, edit{};
    Style style = Style::Classic;
};

unsigned positive(std::string_view text, unsigned limit) {
    unsigned result{};
    const auto end = text.data()+text.size();
    const auto parsed = std::from_chars(text.data(),end,result);
    if (parsed.ec != std::errc{} || parsed.ptr != end || result == 0 || result > limit)
        throw std::invalid_argument("Invalid positive integer");
    return result;
}

Options parse(int argc, char** argv) {
    Options opts;
    for (int i = 1; i < argc; ++i) {
        const std::string_view flag(argv[i]);
        auto next = [&]() -> const char* {
            if (++i >= argc) throw std::invalid_argument("Missing value after " + std::string(flag));
            return argv[i];
        };
        if (flag == "--smoke") opts.test = true;
        else if (flag == "--self-test") opts.selfTest = true;
        else if (flag == "--edit") opts.edit = true;
        else if (flag == "--edit-check") opts.editChecks = positive(next(),1000);
        else if (flag == "--runtime-check") opts.runtimeChecks = positive(next(),1000);
        else if (flag == "--replace") opts.replace = true;
        else if (flag == "--click-test") opts.clickTest = true;
        else if (flag == "--inset") opts.inset = true;
        else if (flag == "--style") {
            std::string_view value(next());
            if (value == "classic") opts.style = Style::Classic;
            else if (value == "carnelian") opts.style = Style::Carnelian;
            else throw std::invalid_argument("Choose classic or carnelian for --style");
        }
        else if (flag == "--cycles") opts.cycles = positive(next(),1000);
        else if (flag == "--camera") opts.camera = positive(next(),16)-1u;
        else if (flag == "--level") opts.level = cosmic::pathFromUtf8(next());
        else if (flag == "--frames") {
            opts.frames = positive(next(),65536);
            opts.frameLimit = true;
        } else if (flag == "--benchmark") opts.benchmark = true;
        else if (flag == "--trace" && opts.traceFile.empty()) {
            opts.traceFile = cosmic::pathFromUtf8(next());
            if (opts.traceFile.empty()) throw std::invalid_argument("Missing --trace destination");
        }
        else if (flag == "--benchmark-csv") {
            opts.benchmark = true;
            opts.benchmarkFile = cosmic::pathFromUtf8(next());
            if (opts.benchmarkFile.extension() != ".csv")
                throw std::invalid_argument("Provide a .csv path for --benchmark-csv");
        }
        else if (flag == "--present-timing") opts.benchmark = opts.renderer.presentTiming = true;
        else if (flag == "--present") {
            opts.manualPresent = true;
            const std::string_view value(next());
            if (value == "fifo") opts.renderer.present = cosmic::PresentMode::Fifo;
            else if (value == "immediate") opts.renderer.present = cosmic::PresentMode::Immediate;
            else if (value == "mailbox") opts.renderer.present = cosmic::PresentMode::Mailbox;
            else throw std::invalid_argument("Choose fifo, mailbox or immediate for --present");
        }
        else if (flag == "--capture") opts.capture = next();
        else if (flag == "--restart-every") opts.restartEvery = positive(next(),65536);
        else if (flag == "--recover-device") opts.recoverDevice = true;
        else if (flag == "--diagnostics") opts.renderer.diagnostics = true;
        else if (flag == "--validation") opts.renderer.validate = true;
        else if (flag == "--raster") opts.renderer.rays = cosmic::RayMode::Off;
        else if (flag == "--software") opts.renderer.rays = cosmic::RayMode::Software;
        else if (flag == "--path-trace") opts.renderer.pathTrace = true;
        else if (flag == "--cache") opts.renderer.gi = cosmic::GlobalIllumination::SurfaceCache;
        else if (flag == "--pipeline-cache") opts.renderer.pipelineCacheDirectory = cosmic::pathFromUtf8(next());
        else if (flag == "--size") {
            std::string_view size(next());
            auto pos = size.find('x');
            if (pos == size.npos) throw std::invalid_argument("Use --size WIDTHxHEIGHT");
            opts.width = positive(size.substr(0,pos),16384);
            opts.height = positive(size.substr(pos+1),16384);
            opts.manualSize = true;
        } else throw std::invalid_argument("Unknown Lightwell option " + std::string(flag));
    }
    // The distributed player can exercise edit and play on a driver-only
    // installation. Keep the existing developer tests validation-required.
    if (opts.runtimeChecks) {
        if (opts.test || opts.cycles || opts.frameLimit || opts.editChecks || opts.selfTest ||
            opts.renderer.pathTrace || !opts.level.empty() || opts.camera)
            throw std::invalid_argument("Run --runtime-check on the installed board separately from other tests");
        opts.cycles = opts.runtimeChecks;
        opts.inset = true;
    }
    opts.test = opts.test || opts.cycles;
    if (opts.clickTest) {
        if (opts.test || opts.selfTest || opts.replace || opts.benchmark || opts.frameLimit)
            throw std::invalid_argument("Run --click-test separately from other tests");
        opts.frames = 64;
        opts.frameLimit = opts.renderer.validate = true;
        if (!opts.manualSize) { opts.width = 480; opts.height = 270; }
    }
    if (opts.replace) {
        if (opts.test || opts.selfTest || opts.benchmark)
            throw std::invalid_argument("Run --replace separately from other tests");
        if (!opts.frameLimit) opts.frames = 36;
        if (opts.frames < 13) throw std::invalid_argument("Use at least 13 frames for --replace");
        opts.frameLimit = opts.renderer.validate = true;
        if (!opts.manualSize) { opts.width = 480; opts.height = 270; }
    }
    if (opts.benchmark) {
        if (opts.test || opts.selfTest) throw std::invalid_argument("Run --benchmark separately from lifecycle tests");
        if (!opts.frameLimit) opts.frames = 360;
        if (!opts.manualPresent) opts.renderer.present = cosmic::PresentMode::Immediate;
    }
    if (opts.test) {
        if (!opts.runtimeChecks) opts.renderer.validate = true;
        if (!opts.cycles) opts.cycles = 2;
        if (!opts.manualSize) { opts.width = 480; opts.height = 270; }
    }
    if (opts.restartEvery && (!opts.frameLimit || opts.restartEvery >= opts.frames ||
        opts.test || opts.selfTest || opts.replace || opts.benchmark || opts.clickTest))
        throw std::invalid_argument("Use --restart-every N with --frames greater than N, separately from other tests");
    if (opts.recoverDevice && (opts.frameLimit || opts.selfTest || opts.test || opts.benchmark || !opts.capture.empty()))
        throw std::invalid_argument("--recover-device is for interactive play");
    if (opts.edit && (opts.test || opts.selfTest || opts.replace || opts.benchmark || opts.clickTest))
        throw std::invalid_argument("Run --edit separately from game tests");
    if (opts.editChecks && (opts.edit || opts.test || opts.selfTest || opts.replace || opts.frameLimit ||
        opts.benchmark || opts.clickTest || opts.renderer.pathTrace || !opts.capture.empty()))
        throw std::invalid_argument("Run --edit-check separately from other tests");
    if (!opts.traceFile.empty() && (opts.editChecks || opts.selfTest))
        throw std::invalid_argument("Use --trace with the running application");
    return opts;
}

struct Session {
    Level level;
    Board board;
    Gallery gallery;
    size_t camera{};

    Session(const Session& active, const cosmic::standard::Model& model)
        : level(active.level), board(active.board), gallery(model,level), camera(active.camera) {
        gallery.update(level,board);
    }

    Session(const fs::path& path, const cosmic::standard::Model& model, size_t pose)
        : level(Level::load(path)), board(level), gallery(model,level), camera(pose) {
        if (camera >= level.cameras.size()) throw std::invalid_argument("No such camera in the level");
    }
};

void check(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

bool confirmDiscard(SDL_Window* window, const BoardEditor& editor) {
    if (!editor.modified()) return true;
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT,0,"Keep editing"},
        {0,1,"Discard changes"}
    };
    SDL_MessageBoxData dialog{SDL_MESSAGEBOX_WARNING,window,"Lightwell",
        "This board has unsaved edits. Return to editing and press Ctrl+S to save a new copy.",
        2,buttons,nullptr};
    int button = -1;
    return SDL_ShowMessageBox(&dialog,&button) && button == 1;
}

void showHelp(SDL_Window* window) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION,"Lightwell controls",
        "F2 or Enter switches between editing and play. Returning to the board resets the marble and restores the edit camera.\n\n"
        "Click the marble, a ring or a post in either camera. Click an empty spot to move it. Right-click clears selection.\n"
        "T adds a ring and B adds a post at the next empty spot. Delete removes a ring or post.\n"
        "Page Up and Page Down change ring order. Minus and plus resize a post.\n\n"
        "Ctrl+Z undoes an edit. Ctrl+Y redoes it. Ctrl+S saves a numbered copy beside the original. R reloads the last saved file.\n\n"
        "C changes camera. Tab shows the inset. Shift+Tab switches its camera. V swaps the artwork.\n"
        "In play, use WASD or click to move. Space pauses. F6 advances one tick while paused.",window);
}

bool editKey(BoardEditor& editor, Level& level, const SDL_KeyboardEvent& key) {
    if (key.mod & SDL_KMOD_CTRL) {
        if (key.key == SDLK_Y || (key.key == SDLK_Z && (key.mod & SDL_KMOD_SHIFT))) editor.redo(level);
        else if (key.key == SDLK_Z) editor.undo(level);
        else return false;
        return true;
    }
    switch (key.key) {
    case SDLK_T: editor.tool(BoardEditor::Tool::Ring); break;
    case SDLK_B: editor.tool(BoardEditor::Tool::Post); break;
    case SDLK_DELETE: editor.remove(level); break;
    case SDLK_PAGEUP: editor.reorder(level,-1); break;
    case SDLK_PAGEDOWN: editor.reorder(level,1); break;
    case SDLK_MINUS: case SDLK_KP_MINUS: editor.resize(level,-.02f); break;
    case SDLK_EQUALS: case SDLK_PLUS: case SDLK_KP_PLUS: editor.resize(level,.02f); break;
    default: return false;
    }
    return true;
}

void title(SDL_Window* window, const Session& game, bool paused, const BoardEditor& editor) {
    if (editor.active()) {
        SDL_SetWindowTitle(window,editor.status(game.level).c_str());
        return;
    }
    std::string status = game.board.reached == game.level.targets.size() ? "All targets reached" :
        "Reach the glowing ring    " + std::to_string(game.board.reached) + "/" +
        std::to_string(game.level.targets.size());
    const auto text = "Cosmic Engine  /  Lightwell     |     " + (paused ? "Paused" : status) +
                      (editor.preview() ? "    Enter stop play" : "    F2 edit") +
                      "    |    Click or WASD move    C camera    Tab inset    V style    Space pause    F1 help";
    SDL_SetWindowTitle(window,text.c_str());
}

void testSimulation(const Level& level) {
    Board board(level);
    for (unsigned i = 0; i < 7200; ++i) {
        float t = float(i)*.005f;
        board.tick(level,{std::sin(t),std::cos(t*3.f)});
        check(glm::all(glm::lessThanEqual(glm::abs(board.center)+marbleRadius,halfBoard+.0001f)),
              "Marble crossed a rail");
        for (auto post : level.posts)
            check(glm::distance(board.center,post.center) > post.radius+marbleRadius-.0001f,
                  "Marble passed through a post");
        check(std::abs(glm::length(board.rotation)-1.f) < 1e-5f,"Invalid rolling rotation");
    }
    Board finish(level);
    for (auto target : level.targets) {
        finish.center = target.center;
        finish.tick(level,{});
    }
    check(finish.reached == level.targets.size(),"Target sequence did not finish");
    std::cout << "Lightwell level, 7200 physics steps and ordered targets passed\n";
}

uint64_t allocated(const cosmic::MemoryStats& stats) {
    uint64_t bytes = 0;
    for (const auto& heap : stats.heaps) bytes += heap.allocated;
    return bytes;
}

// Exercise application errors before a real submission. Invalid project
// data must not signal a fence, consume a frame or poison the next view.
void checkRecovery(cosmic::Renderer& renderer, Session& game, const cosmic::standard::Model& model) {
    cosmic::RenderScene invalid({model.mesh(0)},{model.primitive(0)},{cosmic::standard::opaque(100000)});
    invalid.add(0,glm::mat4(1),std::array{0u});
    try {
        renderer.render(game.gallery.camera(game.level,0,0,true),invalid);
        throw std::runtime_error("Renderer accepted invalid material layer");
    } catch (const std::invalid_argument& error) {
        if (std::string_view(error.what()).find("texture layer") == std::string_view::npos) throw;
    }
    auto info = renderer.info();
    check(!info.device.empty() && info.path != cosmic::RenderPath::Automatic &&
          info.rays != cosmic::RayMode::Automatic && info.samples && info.maxTextureSide >= 512 &&
          info.surfaceCache == renderer.usesSurfaceCache() && info.pathTracingAvailable == renderer.canPathTrace(),
          "Unresolved renderer capabilities");
    if (!info.pathTracingAvailable) {
        try {
            renderer.setPathTracing(true);
            throw std::runtime_error("Unsupported path mode accepted");
        } catch (const std::invalid_argument&) {}
    }
}

// Inject failed cuts into an otherwise converging camera sequence. A
// rejected submission must leave the last accepted object state, frame
// identity, temporal phase and path-tracing sample index usable.
void checkFailedFrames(cosmic::Renderer& renderer, cosmic::RenderScene& world,
                       cosmic::RenderScene& other, cosmic::View current) {
    const auto previous = renderer.sceneStats();
    const auto sceneRevision = world.revision();
    current.cut = true;
    auto reject = [&](cosmic::View view, cosmic::RenderScene& scene, std::string_view expected) {
        try {
            renderer.render(view,scene);
            throw std::runtime_error("Renderer accepted invalid application data");
        } catch (const std::invalid_argument& error) {
            if (!std::string_view(error.what()).contains(expected)) throw;
        }
        const auto actual = renderer.sceneStats();
        check(actual.submissionId == previous.submissionId && actual.viewPhase == previous.viewPhase &&
              actual.pathSamples == previous.pathSamples && sceneRevision == world.revision(),
              "A rejected frame advanced scene or renderer history");
    };
    auto bad = current;
    bad.target = current.eye;
    reject(bad,world,"camera");
    bad = current;
    bad.time = std::numeric_limits<float>::quiet_NaN();
    reject(bad,world,"time");
    bad = current;
    bad.lighting.sunLux = -1;
    reject(bad,world,"illuminance");
    if (!current.lighting.points.empty()) {
        reject(current,other,"stale");
        bad = current;
        ++bad.lighting.emitterRevision;
        reject(bad,world,"stale");

        const auto bytes = allocated(renderer.memoryStats());
        const auto faces = current.lighting.triangles;
        check(!faces.empty(),"Missing fixture in invalid-frame test");
        std::vector<cosmic::LightTriangle> broken(faces.begin(),faces.end());
        broken.resize(3*faces.size());
        bad = current;
        bad.lighting.triangles = broken;
        broken.front().a.x = std::numeric_limits<float>::quiet_NaN();
        reject(bad,world,"emissive triangle");
        broken.front() = faces.front();
        broken.front().alternate = UINT32_MAX;
        reject(bad,world,"emissive triangle alias");
        broken.front() = faces.front();
        broken.front().threshold = -.5f;
        reject(bad,world,"emissive triangle alias");
        // Even a byte-identical triangle array needs a fresh check when
        // the range, source center or bounds change.
        bad = current;
        const auto sources = current.lighting.points;
        std::vector<cosmic::PointLight> moved(sources.begin(),sources.end());
        bad.lighting.points = moved;
        moved.front().mesh.area *= 2;
        if (!moved.front().mesh.guide.end.x) moved.front().mesh.guide.areas.w = moved.front().mesh.area;
        reject(bad,world,"emissive surface area");
        moved.front() = sources.front();
        moved.front().position.y += 1;
        reject(bad,world,"bounding sphere");
        check(allocated(renderer.memoryStats()) == bytes,"Invalid emitters grew GPU resources");
    }
}

void run(const Options& options) {
    const bool automated = options.test || options.frameLimit || options.benchmark || !options.capture.empty();
    constexpr unsigned cycle = 36;
    const auto limit = options.test ? options.cycles*cycle : options.frames;
    cosmic::Application app({
        .title = "Cosmic Engine  /  Lightwell", .width = int(options.width), .height = int(options.height),
        .mode = automated ? cosmic::WindowMode::Hidden : cosmic::WindowMode::Interactive,
        .schedule = {{Board::hertz, Board::hertz / 10}, automated ? ticksPerFrame : 0u},
        .frameLimit = automated ? limit : 0u
    });
    auto* window = app.window();
    const auto& simulation = app.simulation();

    using Model = cosmic::standard::Model;
    Style style = options.style;
    std::array<std::unique_ptr<Model>,2> libraries;
    auto modelFor = [&](Style which) -> const Model& {
        auto& slot = libraries[size_t(which)];
        if (!slot) slot = std::make_unique<Model>(createModel(which));
        return *slot;
    };
    auto geometryFor = [&](Style which) {
        auto streams = modelFor(which).geometry();
        streams.localLights = cosmic::LocalLights::Meshes;
        return streams;
    };
    const auto& model = modelFor(style);
    const auto geometry = geometryFor(style);
    auto game = std::make_unique<Session>(options.level,model,options.camera);
    cosmic::diagnostics::Benchmark timing(options.benchmark ? options.frames : 0);
    auto config = options.renderer;
    if (!automated || options.inset) config.viewportCapacity = 1;
    if (options.benchmark && options.inset)
        config.onViewportTimings = [&](auto,auto passes) { timing.inset(passes); };
    if (options.benchmark) config.onTimings = [&](auto passes) { timing.gpu(passes); };
    auto renderer = std::make_unique<cosmic::Renderer>(*window,geometry,cosmic::standard::shaders(geometry),std::move(config));
    auto empty = options.test ? model.createScene() : nullptr;
    if (options.test) checkRecovery(*renderer,*game,model);
    if (options.runtimeChecks) {
        const auto info = renderer->info();
        const auto backend = info.rays == cosmic::RayMode::Hardware ? "hardware" :
                             info.rays == cosmic::RayMode::Software ? "software" : "off";
        std::cout << "Player adapter " << info.device << " | " << info.driver << " | vendor " << info.vendorId
                  << " device " << info.deviceId << " version " << info.driverVersion
                  << "\nPlayer rays " << backend << ", surface cache " << info.surfaceCache
                  << ", path tracing " << info.pathTracingAvailable << ", picking " << info.pickingAvailable
                  << ", GPU timestamps " << info.timestamps << '\n' << std::flush;
    }
    if (options.renderer.rays == cosmic::RayMode::Off)
        check(renderer->info().rays == cosmic::RayMode::Off,"Raster request enabled ray tracing");
    if (options.renderer.rays == cosmic::RayMode::Software)
        check(renderer->info().rays == cosmic::RayMode::Software,"Software traversal was not selected");

    BoardEditor editor;
    auto activeFile = options.level;
    title(window,*game,false,editor);
    bool cut = true;
    uint64_t baseline = 0;
    cosmic::RendererInfo lastFrame{};
    const bool originalPath = renderer->info().pathTracingActive;
    sample::Pointer cursor;
    sample::Inset inset(options.inset,game->level.cameras.size()-1,1.5f);
    auto insetPose = [&] { return game->level.cameras[inset.camera()%game->level.cameras.size()]; };
    std::optional<glm::vec2> destination;
    auto picking = renderer->info().pickingAvailable;
    bool recoveryAvailable = options.recoverDevice;
    auto restart = [&] {
        const auto streams = geometryFor(style);
        const auto old = inset.handle();
        const cosmic::RendererRestartPlan plan(*renderer);
        cursor.cancel();
        renderer.reset(); // Release the old swapchain and all device memory first.
        auto restored = plan.create(*window,streams,cosmic::standard::shaders(streams));
        inset.rebind(restored);
        renderer = std::move(restored.renderer);
        const auto info = renderer->info();
        picking = info.pickingAvailable;
        check(!renderer->sceneStats().submissionId && !renderer->pollPick() && !info.surfaceRevision,
              "Old device state survived restart");
        if (old)
            check(inset.handle() != old && !renderer->viewportInfo(inset.handle()).ready,
                  "Old camera image survived restart");
        cut = true;
        app.resetElapsed();
        std::cout << "Restarted renderer after " << app.completed() << " presentations on " << info.device << '\n';
    };
    if (!picking && options.clickTest) throw std::runtime_error("Picking unavailable");
    auto publishEdit = [&] {
        cursor.cancel();
        destination.reset();
        game->board = Board(game->level);
        game->gallery.update(game->level,game->board,editor.highlight());
        title(window,*game,simulation.paused(),editor);
        app.control(SimulationCommand::Reset);
        cut = true;
    };
    if (options.edit) {
        if (!picking) throw std::runtime_error("Lightwell editing requires GPU picking");
        editor.toggle(game->level,game->board,game->camera);
        app.control(SimulationCommand::Pause);
        publishEdit();
    }
    auto reload = [&] {
        auto old = game->gallery.player();
        auto next = std::make_unique<Session>(activeFile,modelFor(style),options.camera);
        check(!next->gallery.scene().contains(old),"An instance survived across independent scenes");
        game.swap(next);
        const bool editing = editor.active();
        editor = {};
        if (editing) editor.toggle(game->level,game->board,game->camera);
        cut = true;
        cursor.cancel();
        destination.reset();
        app.control(SimulationCommand::Reset);
        title(window,*game,simulation.paused(),editor);
    };
    std::array<uint64_t,2> resourceBytes{};
    auto changeStyle = [&] {
        const auto candidate = style == Style::Classic ? Style::Carnelian : Style::Classic;
        auto next = std::make_unique<Session>(*game,modelFor(candidate));
        if (editor.active()) next->gallery.update(next->level,next->board,editor.highlight());
        const auto streams = geometryFor(candidate);
        const auto generation = renderer->info().geometryRevision;
        renderer->replaceGeometry(streams,cosmic::standard::shaders(streams));
        game.swap(next);
        cursor.cancel();
        destination.reset();
        style = candidate;
        cut = true;
        app.resetElapsed();
        title(window,*game,simulation.paused(),editor);
        if (options.replace) {
            check(renderer->info().geometryRevision == generation+1,"Missing geometry revision");
            try {
                auto old = next->gallery.camera(next->level,next->camera,float(simulation.seconds()),true);
                renderer->render(old,next->gallery.scene());
                throw std::runtime_error("Old geometry handles survived a library replacement");
            } catch (const std::invalid_argument& error) {
                if (!std::string_view(error.what()).contains("geometry library")) throw;
            }
            std::cout << "Activated geometry revision " << generation+1 << '\n';
        }
    };
    cosmic::ApplicationCallbacks hooks;
    hooks.canClose = [&] { return confirmDiscard(window,editor); };
    hooks.resize = [&] { renderer->resize(); };
    if (!automated) hooks.input = [&](const SDL_Event& event) {
        if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
            if (editor.active() && event.button.button == SDL_BUTTON_RIGHT) {
                editor.tool(BoardEditor::Tool::Select);
                publishEdit();
            } else if (picking && cursor.press(window,event.button)) destination.reset();
        }
        if (event.type != SDL_EVENT_KEY_DOWN) return;
        try {
            const auto key = event.key.key;
            if (key == SDLK_F1) {
                showHelp(window);
                app.resetElapsed();
                return;
            }
            if (key == SDLK_F2 || key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                if (!picking) throw std::runtime_error("Lightwell editing requires GPU picking");
                editor.toggle(game->level,game->board,game->camera);
                app.control(editor.active() ? SimulationCommand::Pause : SimulationCommand::Resume);
                publishEdit();
                return;
            }
            if (editor.active() && key == SDLK_S && (event.key.mod & SDL_KMOD_CTRL)) {
                cursor.cancel();
                activeFile = editor.saveCopy(game->level,options.level);
                auto message = "Lightwell    Saved " + cosmic::pathToUtf8(activeFile.filename()) + "    |    R reload    Enter play";
                SDL_SetWindowTitle(window,message.c_str());
                std::cout << "Saved board " << std::quoted(cosmic::pathToUtf8(activeFile)) << '\n';
                return;
            }
            if (editor.active() && editKey(editor,game->level,event.key)) {
                publishEdit();
                return;
            }
        } catch (const std::exception& e) {
            cursor.cancel();
            SDL_SetWindowTitle(window,e.what());
            return;
        }
        switch (event.key.key) {
        case SDLK_ESCAPE:
            if (confirmDiscard(window,editor)) app.requestExit();
            app.resetElapsed();
            break;
        case SDLK_SPACE:
            if (!editor.active()) {
                app.control(simulation.paused() ? SimulationCommand::Resume : SimulationCommand::Pause);
                title(window,*game,simulation.paused(),editor);
            }
            break;
        case SDLK_F6:
            if (!editor.active() && simulation.paused() && !app.stepPending()) {
                app.control(SimulationCommand::Step);
            }
            break;
        case SDLK_C: cursor.cancel(); game->camera = (game->camera+1) % game->level.cameras.size(); cut = true; break;
        case SDLK_U:
            sample::cycleRenderScale(*renderer,window,inset,(event.key.mod & SDL_KMOD_SHIFT) != 0);
            break;
        case SDLK_TAB:
            cursor.cancel();
            inset.change(*renderer,game->level.cameras.size(),(event.key.mod & SDL_KMOD_SHIFT) != 0);
            break;
        case SDLK_F8: restart(); break;
        case SDLK_V:
            try { changeStyle(); }
            catch (const cosmic::DeviceLost&) { throw; }
            catch (const std::exception& e) { SDL_SetWindowTitle(window,e.what()); }
            break;
        case SDLK_R:
            try { if (confirmDiscard(window,editor)) reload(); }
            catch (const std::exception& e) { SDL_SetWindowTitle(window,e.what()); }
            break;
        }
    };

    glm::vec2 input{};
    size_t reached{};
    Clock::time_point prepareStart;
    hooks.frame.begin = [&](const cosmic::FrameTime& frame) {
        prepareStart = Clock::now();
        const auto submitted = frame.index;
        const auto phase = submitted%cycle;
        if (options.restartEvery && submitted && submitted%options.restartEvery == 0)
            restart();
        if (options.benchmark && submitted && submitted%120 == 0) {
            game->camera = (game->camera+1) % game->level.cameras.size();
            cut = true;
        }
        if (options.replace) {
            if (submitted && submitted%12 == 0) changeStyle();
            if (submitted%12 == 6) {
                // Reach material validation after creating device resources.
                // Force different specialization settings to test rollback.
                auto bad = geometryFor(style);
                bad.localLights = cosmic::LocalLights::Spheres;
                bad.thinSheets = true;
                bad.surface.rgba = bad.surface.rgba.first(4);
                const auto generation = renderer->info().geometryRevision;
                const auto bytes = allocated(renderer->memoryStats());
                try {
                    renderer->replaceGeometry(bad,cosmic::standard::shaders(bad));
                    throw std::runtime_error("Corrupt geometry replacement accepted");
                } catch (const std::invalid_argument& error) {
                    if (!std::string_view(error.what()).contains("array size")) throw;
                }
                check(renderer->info().geometryRevision == generation &&
                      allocated(renderer->memoryStats()) == bytes,"Failed replacement altered live resources");
            }
        }
        if (options.test) {
            if (phase == 0 && submitted) reload();
            if (phase == 5 || phase == 12) {
                if (!SDL_SetWindowSize(window,int(options.width)+(phase == 5 ? 63 : 0),
                                       int(options.height)+(phase == 5 ? 37 : 0)))
                    throw std::runtime_error(SDL_GetError());
                SDL_SyncWindow(window);
                renderer->resize();
            }
            // Duplicate SDL notifications must preserve presentation and history.
            if (phase == 6 || phase == 13 || phase == 30) {
                renderer->resize();
                renderer->resize();
            }
            if ((phase == 14 || phase == 20) && renderer->canPathTrace())
                renderer->setPathTracing(phase == 14 ? !originalPath : originalPath);
            if (phase == 7 || phase == 22) {
                game->camera = (game->camera+1)%game->level.cameras.size();
                cut = true;
            }
            if (phase == 10 || phase == 16 || phase == 21) {
                auto& board = game->board;
                if (board.reached < game->level.targets.size()) {
                    auto old = game->gallery.beacon();
                    board.center = game->level.targets[board.reached].center;
                    board.velocity = {};
                    board.tick(game->level,{});
                    game->gallery.update(game->level,board);
                    check(!game->gallery.scene().contains(old),"A deleted marker remained live");
                    if (board.reached < game->level.targets.size()) {
                        auto next = game->gallery.beacon();
                        check(old.slot == next.slot && old.generation != next.generation,"Stale marker generation");
                    }
                }
            }
            if (phase == 24) reload();
            if (phase == 27) {
                renderer->recreateSurface();
                renderer->recreateSurface();
                renderer->resize();
            }
        }
        if (options.clickTest && submitted == 0) {
            const auto& gallery = game->gallery;
            const auto& marker = game->gallery.scene().instance(gallery.beacon());
            const auto area = inset.layout(window);
            const auto pose = inset.visible() ? insetPose() : game->level.cameras[game->camera];
            cosmic::CameraFrame camera(pose,inset.visible() && area.height ? float(area.width)/area.height :
                                       float(options.width)/options.height);
            const auto beacon = camera.project(glm::vec3(marker.world[3]));
            check(bool(beacon),"Beacon outside camera");
            cursor.point(inset.visible() && area.width ? area.window(beacon->uv) : beacon->uv);
        }
        if (!automated || options.clickTest) {
            auto result = cursor.poll(*renderer,game->gallery.scene());
            if (result && editor.active()) {
                try {
                    editor.pick(game->level,game->gallery.pickedObject(*result),game->gallery.pickedPosition(*result));
                    publishEdit();
                } catch (const std::exception& e) { SDL_SetWindowTitle(window,e.what()); }
            } else if (result && result->hit) {
                const auto object = game->gallery.pickedObject(*result);
                const auto picked = object ? game->level.targetIndex(*object) : std::nullopt;
                if (options.clickTest)
                    check(result->viewport == inset.handle() && result->hit->instance == game->gallery.beacon() &&
                          picked == game->board.reached,"Click missed the beacon, wrong target or wrong view");
                const auto p = result->hit->world;
                const auto target = picked ? game->level.targets.at(*picked).center : glm::vec2(p.x,p.z);
                if (p.y >= surfaceY-.01f && p.y < surfaceY+.6f && glm::all(glm::lessThan(glm::abs(target),halfBoard)))
                    destination = glm::clamp(target,-halfBoard+marbleRadius,halfBoard-marbleRadius);
            }
        }
        if (automated) {
            const bool active = !editor.active() && (options.clickTest || options.benchmark || (options.test && phase < 8));
            app.control(active ? SimulationCommand::Resume : SimulationCommand::Pause);
        }
        reached = game->board.reached;
        if (editor.active() || (simulation.paused() && !app.stepPending())) return;
        constexpr cosmic::KeyAxis horizontalKeys{{SDL_SCANCODE_A,SDL_SCANCODE_LEFT},{SDL_SCANCODE_D,SDL_SCANCODE_RIGHT}};
        constexpr cosmic::KeyAxis verticalKeys{{SDL_SCANCODE_W,SDL_SCANCODE_UP},{SDL_SCANCODE_S,SDL_SCANCODE_DOWN}};
        input = automated ? glm::vec2(.45f,-1) :
            glm::vec2(app.keyboard().axis(horizontalKeys),app.keyboard().axis(verticalKeys));
        if (options.benchmark) {
            const auto t = float(simulation.seconds());
            input = {std::cos(t*1.72f),-std::sin(t*2.83f)};
        } else if (options.clickTest) {
            input = {};
        } else if (!automated) {
            if (glm::dot(input,input) > 0) {
                destination.reset();
                cursor.cancel();
            }
            const auto& camera = game->level.cameras[game->camera];
            const auto d = camera.target-camera.eye;
            const auto horizontal = glm::normalize(glm::cross(glm::normalize(d),camera.up));
            glm::vec2 right{horizontal.x,horizontal.z};
            if (glm::dot(right,right) < 1e-8f) right = {-d.z,d.x};
            right = glm::normalize(right);
            input = right*input.x+glm::vec2(-right.y,right.x)*input.y;
        }
    };
    hooks.frame.fixedUpdate = [&](const cosmic::FixedTime&) {
        if (destination) {
            // Converge under the same acceleration and collisions as WASD.
            const auto delta = *destination-game->board.center;
            input = (5.f*delta-.65f*game->board.velocity)/3.4f;
            if (glm::length(delta) < .003f && glm::length(game->board.velocity) < .02f) destination.reset();
        }
        game->board.tick(game->level,input);
    };
    hooks.frame.update = [&](const cosmic::FrameTime& frame) {
        if (automated && !simulation.paused()) check(frame.steps.count == 4,"Incorrect scripted board tick count");
        if (!frame.steps.count) return;
        game->gallery.update(game->level,game->board);
        if (game->board.reached != reached) title(window,*game,simulation.paused(),editor);
    };
    hooks.frame.render = [&](const cosmic::FrameTime& frame) {
        auto submitted = frame.index;
        const auto phase = submitted%cycle;
        if (frame.attempt) prepareStart = Clock::now();
        const auto dt = std::min(.1,std::chrono::duration<double>(frame.elapsed).count());
        auto view = game->gallery.camera(game->level,game->camera,float(simulation.seconds()),cut);
        view.deltaSeconds = automated ? 1.f/scriptedHz : float(std::max(dt,.0001));
        const char* capture = submitted+1 == limit && !options.capture.empty() ? options.capture.c_str() : nullptr;
        // Start on an empty scene and cross both frame slots. Later
        // remove all visible objects by switching back to this scene.
        const bool blank = options.test && (phase < 2 || phase == 18 || phase == 19);
        auto& world = blank ? *empty : game->gallery.scene();
        if (blank) view.lighting = {};
        if (options.test && !frame.attempt && phase == 30)
            checkFailedFrames(*renderer,world,*empty,view);
        cursor.prepare(view);
        const auto start = Clock::now();
        bool presented;
        try {
            presented = inset.submit(*renderer,window,world,view,insetPose(),capture);
        } catch (const cosmic::DeviceLost& error) {
            if (!recoveryAvailable) throw;
            recoveryAvailable = false;
            app.log().write(cosmic::Severity::Warning,"renderer",error.what());
            std::cerr << error.what() << "\nAttempting one renderer restart\n";
            restart();
            return FrameResult::Retry;
        }
        if (!presented) return FrameResult::Retry;
        cursor.presented();
        if (options.benchmark)
            timing.submitted(std::chrono::duration<double,std::milli>(Clock::now()-start).count(),
                             std::chrono::duration<double,std::milli>(start-prepareStart).count(),cut,capture != nullptr,*renderer,inset.handle());
        if (options.renderer.presentTiming) timing.collectPresentation(*renderer);
        cut = false;
        ++submitted;
        if (options.test) {
            const auto stats = renderer->sceneStats();
            const auto curr = renderer->info();
            if (phase == 6 || phase == 13 || phase == 30) {
                check(curr.surfaceRevision == lastFrame.surfaceRevision &&
                      curr.targetRevision == lastFrame.targetRevision,
                      "Repeated resize notification rebuilt presentation or targets");
            }
            if ((phase == 14 || phase == 20) && renderer->canPathTrace()) {
                check(curr.surfaceRevision == lastFrame.surfaceRevision &&
                      curr.targetRevision == lastFrame.targetRevision+1 &&
                      curr.pathTracingActive != lastFrame.pathTracingActive && stats.viewPhase == 0,
                      "Changing ray mode did not preserve the swapchain and restart view history");
            }
            if (phase == 27)
                check(curr.surfaceReconnects == lastFrame.surfaceReconnects+1 &&
                      curr.surfaceRevision == lastFrame.surfaceRevision+1 &&
                      curr.targetRevision == lastFrame.targetRevision && stats.viewPhase == 3,
                      "Surface recovery dropped camera history or recreated working targets");
            lastFrame = curr;
            if (blank) check(!stats.surfaceTexels && !stats.instanceUploads,"Empty world retained live instances");
            if (phase == 30) check(stats.viewPhase == 6,"Rejected camera cut cleared temporal history");
        }
        if (options.replace) {
            const auto stats = renderer->sceneStats();
            check(stats.submissionId == submitted*(inset.visible() ? 2u : 1u) && stats.viewPhase == (submitted-1)%12,
                  "Geometry change lost submission IDs or kept stale history");
            if (submitted%12 == 11) {
                const auto bytes = allocated(renderer->memoryStats());
                auto& prior = resourceBytes[size_t(style)];
                if (prior) check(bytes == prior,"Switching libraries changed the active allocation count");
                prior = bytes;
                std::cout << "Resource checkpoint " << submitted << " active bytes " << bytes << '\n';
            }
        }
        // Sample the penultimate frame every cycle. The final readback has
        // its own staging buffer, which depends on size and file format.
        if (options.test && phase+2 == cycle) {
            const auto stats = renderer->sceneStats();
            check(stats.instanceUploads == 0 && stats.materialUploads == 0,"Unchanged scene reuploaded");
            check((stats.submission == cosmic::Submission::None) == renderer->info().pathTracingActive,
                  "Incorrect active submission path");
            const auto memory = renderer->memoryStats();
            check(memory.width == options.width && memory.height == options.height,"Resize failed to restore target");
            const auto bytes = allocated(memory);
            if (!baseline) baseline = bytes;
            if (bytes > baseline + (4u<<20)) throw std::runtime_error("Unbounded allocation growth after scene reload");
            std::cout << "Reload cycle " << (submitted+1)/cycle << " with " << bytes << " active bytes\n";
        }
        return FrameResult::Complete;
    };
    const auto runStats = app.run(hooks);
    if (options.renderer.diagnostics) app.report(std::cout,runStats);
    const auto submitted = runStats.frames;
    if (options.runtimeChecks)
        check(submitted == limit,"Player check interrupted before the final presentation");
    renderer->waitIdle();
    if (options.renderer.diagnostics) {
        const auto info = renderer->info();
        check(!info.diagnosticCheckpoints || info.checkpointCount > 0,"No checkpoint markers recorded");
        std::cout << "Queue checkpoints recorded " << info.checkpointCount << '\n';
    }
    if (options.clickTest) {
        check(game->board.reached == 1,"GPU-selected destination not reached");
        std::cout << "Click reached the first ring\n";
    }
    if (options.benchmark) {
        if (options.renderer.presentTiming) timing.collectPresentation(*renderer,true);
        timing.report(options.benchmarkFile);
        cosmic::diagnostics::Benchmark::reportMemory(renderer->memoryStats(),false);
    }
    std::cout << "Lightwell presented " << submitted << " frames\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc==2 && std::string_view(argv[1])=="--help") {
            std::cout<<"CosmicLightwell [--level BOARD.level] [--edit] [--raster]\n"
                       "CosmicLightwell --export-layout BOARD.level NEW_FOLDER\n"
                       "CosmicLightwell --apply-layout EXPORT_FOLDER EDITED.scene.json NEW.level\n"
                       "CosmicLightwell --check-layout BOARD.level\n";
            return 0;
        }
        auto path=[&](int i) {return cosmic::pathFromUtf8(argv[i]);};
        if (argc==4 && std::string_view(argv[1])=="--export-layout") {
            exportLayout(path(2),path(3));
            return 0;
        }
        if (argc==5 && std::string_view(argv[1])=="--apply-layout") {
            applyLayout(path(2),path(3),path(4));
            return 0;
        }
        if (argc==3 && std::string_view(argv[1])=="--check-layout") {
            checkLayout(path(2));
            return 0;
        }
        auto options = parse(argc,argv);
        if (options.level.empty()) {
            auto base = SDL_GetBasePath();
            if (!base) throw std::runtime_error(SDL_GetError());
            options.level = cosmic::pathFromUtf8(base)/"Assets"/"Gallery.level";
        }
        if (options.selfTest) { testSimulation(Level::load(options.level)); return 0; }
        if (options.runtimeChecks) {
            std::cout << "Runtime check with validation " << (options.renderer.validate ? "on" : "off") << std::endl;
            testSimulation(Level::load(options.level));
            checkEditing(options.level,options.renderer,options.runtimeChecks);
        }
        if (options.editChecks) {
            options.renderer.validate = true;
            checkEditing(options.level,options.renderer,options.editChecks);
            if (cosmic::Renderer::validationErrors()) throw std::runtime_error("Edit preview validation errors");
            std::cout << "Validation errors: 0\n";
            return 0;
        }
        cosmic::diagnostics::runWithTrace(options.traceFile,[&] { run(options); });
        if (options.renderer.validate) {
            const auto errors = cosmic::Renderer::validationErrors();
            std::cout << "Validation errors: " << errors << '\n';
            if (errors) return 1;
        }
        if (options.runtimeChecks) std::cout << "Runtime check passed " << options.runtimeChecks << " cycles\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Lightwell: " << e.what() << '\n';
        return 1;
    }
}

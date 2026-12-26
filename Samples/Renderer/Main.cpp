#include "Orrery.hpp"
#include <Application/Application.hpp>
#include <Core/Paths.hpp>
#include "Sponza.hpp"
#include <Renderer/Standard.hpp>
#include <Renderer/Lighting.hpp>
#include "WindMotion.hpp"
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include "ColumnDemo.hpp"
#include <Diagnostics/Benchmark.hpp>
#include <Diagnostics/RunTrace.hpp>
#include "SoakRun.hpp"
#include "../Common/Pointer.hpp"
#include "../Common/Inset.hpp"
#include <format>
#include <unordered_map>
#include "Shots.hpp"
#include "PhotoCamera.hpp"
#include "Daylight.hpp"
#include <chrono>

#include <algorithm>
#include <cmath>
#include <charconv>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string_view>

#include "studioVS.h"
#include "studioPS.h"
#include "luminancePS.h"

namespace {
constexpr std::string_view transforms[] = {"aces", "agx", "filmic", "neutral"};

struct Options {
    sponza::GardenOptions garden;
    sponza::Fabric fabric = sponza::Fabric::Off;
    float transmission = -1.f;
    bool authoredSky{};
    std::optional<cosmic::PickRequest> pick;
    bool meshLamps = true;
    std::vector<cosmic::PointLight> spots;
    std::optional<float> flashlight;
    cosmic::ThinPane pane;
    uint32_t glassLayers = 1;
    float decalOpacity = 0.55f;
    cosmic::ToneMap toneMap = cosmic::ToneMap::ACES;
    sponza::LightControls lights;
    glm::vec2 wind{}, breeze{};
    cosmic::RendererOptions renderer;
    cosmic::Fog fog;
    cosmic::WaterFilm film;
    cosmic::Lens lens;
    cosmic::ExposureMeter meter;
    const char* capture{};
    std::filesystem::path sequence;
    bool linearSequence{};
    CameraTrack track;
    bool offscreen{}, explicitPresentation{};
    int restartEvery{};
    bool recoverDevice{};
    bool benchmark{};
    std::filesystem::path benchmarkFile, soakFile, traceFile;
    unsigned soakInterval{};
    bool persistPipelines = true;
    bool indexedLayers = true;
    uint32_t textureBudgetMiB{}, halfMiB{}, uploadKiB = 2048;
    bool bc7{};
    bool waitForTextures{};
    bool smoke = false;
    bool luminance = false;
    bool inset{};
    bool column = false;
    bool animateColumn = false;
    std::optional<double> sceneTime;
    int view = 1;
    int captureFrames = 0;
    uint32_t firstFrame{};
    uint32_t subframes{};
    int width = 1280, height = 720;
    sponza::PhotoCamera camera;
#ifdef COSMIC_SPONZA
    bool orrery = false;
#else
    bool orrery = true;
#endif
};

Options parse(int argc, char** argv) {
    Options options;
    auto integer = [](std::string_view input, uint32_t minimum, uint32_t maximum) {
        uint32_t value{};
        const auto end = input.data() + input.size();
        const auto result = std::from_chars(input.data(), end, value);
        if (result.ec != std::errc{} || result.ptr != end || value < minimum || value > maximum)
            throw std::invalid_argument("Expected an integer in [" + std::to_string(minimum) + ", " + std::to_string(maximum) + "]");
        return value;
    };
    auto parseReal = []<class T>(std::string_view input, T value) {
        const auto end = input.data() + input.size();
        const auto result = std::from_chars(input.data(), end, value);
        if (result.ec != std::errc{} || result.ptr != end || !std::isfinite(value))
            throw std::invalid_argument("Expected a finite number");
        return value;
    };
    auto real = [&](std::string_view input) { return parseReal(input,0.f); };
    for (int i = 1; i < argc; ++i) {
        const std::string_view flag = argv[i];
        // Consume capture controls independently of the scene option chain.
        if (flag == "--trace") {
            if (i + 1 >= argc || !options.traceFile.empty())
                throw std::invalid_argument("Provide exactly one --trace destination");
            options.traceFile = cosmic::pathFromUtf8(argv[++i]);
            if (options.traceFile.empty()) throw std::invalid_argument("Missing --trace destination");
            continue;
        }
        if (flag == "--benchmark-csv" && i + 1 < argc) {
            options.benchmark = true;
            options.benchmarkFile = cosmic::pathFromUtf8(argv[++i]);
            if (options.benchmarkFile.extension() != ".csv")
                throw std::invalid_argument("Provide a .csv path for --benchmark-csv");
            continue;
        }
        if (flag == "--smoke")
            options.smoke = options.renderer.validate = true;
        else if (flag == "--restart-every" && i + 1 < argc)
            options.restartEvery = int(integer(argv[++i],1,65536));
        else if (flag == "--recover-device")
            options.recoverDevice = true;
        else if (flag == "--diagnostics")
            options.renderer.diagnostics = true;
        else if (flag == "--validation")
            options.renderer.validate = true;
        else if (flag == "--offscreen")
            options.offscreen = true;
        else if (flag == "--benchmark")
            options.benchmark = true;
        else if (flag == "--soak-csv" && i + 1 < argc) {
            options.benchmark = true;
            options.soakFile = cosmic::pathFromUtf8(argv[++i]);
            if (options.soakFile.extension() != ".csv")
                throw std::invalid_argument("Provide a .csv path for --soak-csv");
        }
        else if (flag == "--soak-interval" && i + 1 < argc)
            options.soakInterval = integer(argv[++i],1,60000);
        else if ((flag == "--pick" || flag == "--pick-glass") && i + 2 < argc) {
            glm::vec2 uv{real(argv[i+1]),real(argv[i+2])};
            if (uv.x < 0 || uv.y < 0 || uv.x >= 1 || uv.y >= 1)
                throw std::invalid_argument("Pick coordinates must be normalized in [0,1)");
            options.pick = cosmic::PickRequest{uv,1,flag == "--pick-glass"};
            i += 2;
        }
        else if (flag == "--tour")
            options.track.play = true;
        else if (flag == "--at" && i + 1 < argc)
            options.track.startSeconds = parseReal(argv[++i],0.0);
        else if (flag == "--fps" && i + 1 < argc)
            options.track.fps = integer(argv[++i], 1, 1000);
        else if (flag == "--fov" && i + 1 < argc)
            options.track.verticalDegrees = real(argv[++i]);
        else if ((flag == "--eye" || flag == "--target") && i + 3 < argc) {
            glm::vec3 vector{real(argv[i+1]), real(argv[i+2]), real(argv[i+3])};
            if (glm::any(glm::greaterThan(glm::abs(vector), glm::vec3(10000))))
                throw std::invalid_argument("Camera coordinates must be within 10000 meters");
            (flag == "--eye" ? options.track.eye : options.track.target) = vector;
            i += 3;
        }
        else if ((flag == "--sequence" || flag == "--sequence-exr") && i + 1 < argc) {
            if (!options.sequence.empty()) throw std::invalid_argument("Provide one sequence directory");
            options.linearSequence = flag == "--sequence-exr";
            options.sequence = cosmic::pathFromUtf8(argv[++i]);
            if (options.sequence.empty()) throw std::invalid_argument("Provide a sequence directory");
        }
        else if (flag == "--pipeline-workers" && i + 1 < argc)
            options.renderer.pipelineWorkers = integer(argv[++i],1,16);
        else if (flag == "--pipeline-cache" && i + 1 < argc) {
            options.renderer.pipelineCacheDirectory = cosmic::pathFromUtf8(argv[++i]);
            if (options.renderer.pipelineCacheDirectory.empty())
                throw std::invalid_argument("Provide a directory for --pipeline-cache");
        } else if (flag == "--no-pipeline-cache")
            options.persistPipelines = false;
        else if (flag == "--present-timing") {
            options.renderer.presentTiming = true;
            options.benchmark = true;
        }
        else if (flag == "--present" && i + 1 < argc) {
            options.explicitPresentation = true;
            const std::string_view mode(argv[++i]);
            if (mode == "fifo") options.renderer.present = cosmic::PresentMode::Fifo;
            else if (mode == "mailbox") options.renderer.present = cosmic::PresentMode::Mailbox;
            else if (mode == "immediate") options.renderer.present = cosmic::PresentMode::Immediate;
            else throw std::invalid_argument("Choose fifo, mailbox or immediate for --present");
        }
        else if (flag == "--no-target-reuse")
            options.renderer.reuseTargets = false;
        else if (flag == "--profile")
            options.renderer.profile = true;
        else if (flag == "--direct" || flag == "--fixed-indirect") {
            if (options.renderer.drawMode != cosmic::DrawMode::Automatic)
                throw std::invalid_argument("Choose one draw mode override");
            options.renderer.drawMode = flag == "--direct" ? cosmic::DrawMode::Direct : cosmic::DrawMode::Fixed;
        }
        else if (flag == "--forward" || flag == "--visibility" || flag == "--gbuffer") {
            using cosmic::RenderPath;
            if (options.renderer.path != RenderPath::Automatic)
                throw std::invalid_argument("Choose one render path");
            options.renderer.path = flag == "--forward" ? RenderPath::Forward :
                                    flag == "--visibility" ? RenderPath::Visibility : RenderPath::GBuffer;
        }
        else if (flag == "--gi" && i + 1 < argc) {
            using cosmic::GlobalIllumination;
            const std::string_view value = argv[++i];
            if (value == "off") options.renderer.gi = GlobalIllumination::Environment;
            else if (value == "auto") options.renderer.gi = GlobalIllumination::Automatic;
            else if (value == "cache") options.renderer.gi = GlobalIllumination::SurfaceCache;
            else if (value == "volume") options.renderer.gi = GlobalIllumination::Volume;
            else throw std::invalid_argument("Choose auto, off, cache or volume for --gi");
        }
        else if (flag == "--taa" && i + 1 < argc) {
            using cosmic::AntiAliasing;
            const std::string_view value = argv[++i];
            if (value == "off") options.renderer.antialiasing = AntiAliasing::Off;
            else if (value == "auto") options.renderer.antialiasing = AntiAliasing::Automatic;
            else if (value == "on") options.renderer.antialiasing = AntiAliasing::Temporal;
            else throw std::invalid_argument("Choose auto, on or off for --taa");
        }
        else if (flag == "--render-scale" && i + 1 < argc)
            options.renderer.renderScale = real(argv[++i]);
        else if (flag == "--card-layers" && i + 1 < argc) {
            const std::string_view mode = argv[++i];
            if (mode == "full") options.indexedLayers = false;
            else if (mode != "indexed") throw std::invalid_argument("Expected --card-layers indexed or full");
            else options.indexedLayers = true;
        }
        else if (flag == "--texture-format" && i + 1 < argc) {
            const std::string_view mode = argv[++i];
            if (mode == "bc7") options.bc7 = true;
            else if (mode == "rgba8") options.bc7 = false;
            else throw std::invalid_argument("Choose rgba8 or bc7 for --texture-format");
        }
        else if (flag == "--texture-priority" && i + 1 < argc) {
            const std::string_view mode = argv[++i];
            if (mode == "bounds") options.renderer.textureFeedback = false;
            else if (mode == "feedback") options.renderer.textureFeedback = true;
            else throw std::invalid_argument("Choose bounds or feedback for --texture-priority");
        }
        else if (flag == "--wait-textures") options.waitForTextures = true;
        else if (flag == "--texture-half-mib" && i + 1 < argc) options.halfMiB = integer(argv[++i],1,65536);
        else if (flag == "--texture-mib" && i + 1 < argc) options.textureBudgetMiB = integer(argv[++i],1,65536);
        else if (flag == "--upload-kib" && i + 1 < argc) options.uploadKiB = integer(argv[++i],8,65536);
        else if (flag == "--cache-mib" && i + 1 < argc) options.renderer.surfaceBudgetMiB = integer(argv[++i],1,8192);
        else if (flag == "--cpu-skinning") options.renderer.gpuSkinning = false;
        else if (flag == "--cache-update" && i + 1 < argc) {
            const std::string_view value = argv[++i];
            if (value == "local") options.renderer.localSurfaceUpdates = true;
            else if (value == "full") options.renderer.localSurfaceUpdates = false;
            else throw std::invalid_argument("Choose local or full for --cache-update");
        }
        else if (flag == "--gather" && i + 1 < argc) {
            using cosmic::GatherMode;
            const std::string_view value = argv[++i];
            if (value == "auto") options.renderer.gather = GatherMode::Automatic;
            else if (value == "fragment") options.renderer.gather = GatherMode::Fragment;
            else if (value == "grouped") options.renderer.gather = GatherMode::Grouped;
            else throw std::invalid_argument("Choose auto, fragment or grouped for --gather");
        }
        else if (flag == "--cut-sampling" && i + 1 < argc) {
            const std::string_view value = argv[++i];
            if (value == "uniform") options.renderer.adaptiveCuts = false;
            else if (value == "adaptive") options.renderer.adaptiveCuts = true;
            else throw std::invalid_argument("Choose uniform or adaptive for --cut-sampling");
        }
        else if (flag == "--bounce-sampling" && i + 1 < argc) {
            std::string_view value = argv[++i];
            if (value == "full") options.renderer.adaptiveBounces = false;
            else if (value == "adaptive") options.renderer.adaptiveBounces = true;
            else throw std::invalid_argument("Choose full or adaptive for --bounce-sampling");
        }
        else if (flag == "--sampling" && i + 1 < argc) {
            const std::string_view value = argv[++i];
            if (value == "fixed") options.renderer.adaptiveSampling = false;
            else if (value == "adaptive") options.renderer.adaptiveSampling = true;
            else throw std::invalid_argument("Choose fixed or adaptive for --sampling");
        }
        else if (flag == "--quality" && i + 1 < argc) {
            using cosmic::RayQuality;
            const std::string_view value = argv[++i];
            if (value == "balanced") options.renderer.quality = RayQuality::Balanced;
            else if (value == "high") options.renderer.quality = RayQuality::High;
            else if (value == "ultra") options.renderer.quality = RayQuality::Ultra;
            else throw std::invalid_argument("Choose balanced, high or ultra for --quality");
        }
        else if (flag == "--no-denoise")
            options.renderer.denoise = false;
        else if (flag == "--path-trace")
            options.renderer.pathTrace = true;
        else if (flag == "--spp" && i + 1 < argc)
            options.renderer.reference.samplesPerFrame = integer(argv[++i], 1, 8);
        else if (flag == "--first-frame" && i + 1 < argc)
            options.firstFrame = integer(argv[++i], 0, 1000000);
        else if (flag == "--subframes" && i + 1 < argc)
            options.subframes = integer(argv[++i], 1, 65536);
        else if (flag == "--sample-offset" && i + 1 < argc)
            options.renderer.reference.firstSample = integer(argv[++i], 0, UINT32_MAX);
        else if (flag == "--bounces" && i + 1 < argc)
            options.renderer.reference.bounces = integer(argv[++i], 0, 16);
        else if (flag == "--seed" && i + 1 < argc)
            options.renderer.reference.seed = integer(argv[++i], 0, UINT32_MAX);
        else if (flag == "--size" && i + 1 < argc) {
            const std::string_view value = argv[++i];
            const auto x = value.find('x');
            if (x == value.npos) throw std::invalid_argument("Specify --size WIDTHxHEIGHT");
            options.width = int(integer(value.substr(0, x), 64, 8192));
            options.height = int(integer(value.substr(x + 1), 64, 8192));
        }
        else if (flag == "--rays" && i + 1 < argc) {
            using cosmic::RayMode;
            const std::string_view value = argv[++i];
            if (value == "off") options.renderer.rays = RayMode::Off;
            else if (value == "auto") options.renderer.rays = RayMode::Automatic;
            else if (value == "hardware") options.renderer.rays = RayMode::Hardware;
            else if (value == "software") options.renderer.rays = RayMode::Software;
            else throw std::invalid_argument("Choose auto, off, hardware or software for --rays");
        }
        else if (flag == "--tonemap" && i + 1 < argc) {
            const std::string_view value = argv[++i];
            const auto found = std::ranges::find(transforms, value);
            if (found == std::end(transforms)) throw std::invalid_argument("Choose aces, agx, filmic or neutral");
            options.toneMap = cosmic::ToneMap(found - std::begin(transforms));
        }
        else if (flag == "--color-chart")
            options.renderer.colorChart = true;
        else if (flag == "--meter" && i + 1 < argc) {
            const std::string_view mode = argv[++i];
            if (mode == "auto") options.renderer.metering = true;
            else if (mode == "manual") options.renderer.metering = false;
            else throw std::invalid_argument("Meter mode must be auto or manual");
        }
        else if (flag == "--meter-key" && i + 1 < argc) options.meter.key = real(argv[++i]);
        else if (flag == "--meter-center" && i + 1 < argc) options.meter.centerWeight = real(argv[++i]);
        else if ((flag == "--meter-range" || flag == "--meter-percentiles" || flag == "--meter-speeds") && i + 2 < argc) {
            const float a = real(argv[i+1]), b = real(argv[i+2]);
            i += 2;
            if (flag == "--meter-range") { options.meter.minEV = a; options.meter.maxEV = b; }
            if (flag == "--meter-percentiles") { options.meter.lowPercentile = a; options.meter.highPercentile = b; }
            if (flag == "--meter-speeds") { options.meter.speedUp = a; options.meter.speedDown = b; }
        }
        else if (flag == "--local-exposure" && i + 1 < argc) {
            options.lens.localExposure = real(argv[++i]);
            options.renderer.localExposure = options.lens.localExposure != 0;
        }
        else if (flag == "--local-contrast" && i + 2 < argc) {
            options.lens.shadowContrast = real(argv[++i]);
            options.lens.highlightContrast = real(argv[++i]);
        }
        else if (flag == "--no-optics") options.renderer.optics = false;
        else if (flag == "--capture-lens") options.renderer.captureLens = true;
        else if ((flag == "--bloom" || flag == "--bloom-angle" || flag == "--vignette" ||
                  flag == "--sharpness" || flag == "--white-balance" || flag == "--tint") && i + 1 < argc) {
            const float value = real(argv[++i]);
            if (flag == "--bloom") options.lens.bloom = value;
            else if (flag == "--bloom-angle") options.lens.bloomAngle = value;
            else if (flag == "--vignette") options.lens.vignette = value;
            else if (flag == "--sharpness") options.lens.sharpness = value;
            else if (flag == "--white-balance") options.lens.whiteBalance = value;
            else options.lens.tint = value;
        }
        else if (flag == "--film-absorption" && i + 3 < argc) {
            options.film.absorption = {real(argv[i+1]), real(argv[i+2]), real(argv[i+3])};
            i += 3;
        }
        else if ((flag == "--wet" || flag == "--puddles" || flag == "--film-roughness" ||
                  flag == "--film-ior" || flag == "--film-mm" || flag == "--film-normal") && i + 1 < argc) {
            const float value = real(argv[++i]);
            if (flag == "--wet") options.film.coverage = value;
            else if (flag == "--puddles") options.film.pooling = value;
            else if (flag == "--film-roughness") options.film.roughness = value;
            else if (flag == "--film-normal") options.film.normalStrength = value;
            else if (flag == "--film-mm") options.film.thickness = value / 1000.f;
            else options.film.ior = value;
        }
        else if (flag == "--fog-center" && i + 3 < argc) {
            options.fog.center = {real(argv[i+1]), real(argv[i+2]), real(argv[i+3])};
            i += 3;
        }
        else if (flag == "--fog-albedo" && i + 3 < argc) {
            options.fog.albedo = {real(argv[i+1]), real(argv[i+2]), real(argv[i+3])};
            i += 3;
        }
        else if ((flag == "--fog" || flag == "--fog-base" || flag == "--fog-falloff" ||
                  flag == "--fog-g" || flag == "--fog-range") && i + 1 < argc) {
            float value = real(argv[++i]);
            if (flag == "--fog") options.fog.extinction = value;
            else if (flag == "--fog-base") options.fog.baseHeight = value;
            else if (flag == "--fog-falloff") options.fog.falloff = value;
            else if (flag == "--fog-g") options.fog.anisotropy = value;
            else options.fog.radius = value;
        }
        else if (flag == "--sun-time" && i + 1 < argc)
            options.lights.clock.start = sponza::parseUTC(argv[++i]);
        else if (flag == "--site" && i + 2 < argc) {
            options.lights.clock.site.latitude = parseReal(argv[++i],0.0);
            options.lights.clock.site.longitude = parseReal(argv[++i],0.0);
            options.lights.clock.configured = true;
        }
        else if ((flag == "--north" || flag == "--day-rate") && i + 1 < argc) {
            const auto value = parseReal(argv[++i],0.0);
            auto& clock = options.lights.clock;
            if (flag == "--north") clock.site.north = value;
            else clock.rate = value;
            clock.configured = true;
        }
        else if (flag == "--sky-update" && i + 1 < argc) {
            const std::string_view mode = argv[++i];
            if (mode == "auto") options.lights.air.clouds.temporal = true;
            else if (mode == "full") options.lights.air.clouds.temporal = false;
            else throw std::invalid_argument("Choose auto or full for --sky-update");
        }
        else if (flag == "--sky" && i + 1 < argc) {
            const std::string_view mode = argv[++i];
            options.authoredSky = mode == "panorama";
            if (mode == "atmosphere") options.lights.air.enabled = true;
            else if (mode == "panorama") options.lights.air.enabled = false;
            else throw std::invalid_argument("Choose atmosphere or panorama for --sky");
        }
        else if ((flag == "--clouds" || flag == "--cloud-base" || flag == "--cloud-depth" ||
                  flag == "--cloud-extinction") && i + 1 < argc) {
            auto& layer = options.lights.air.clouds;
            const auto value = real(argv[++i]);
            if (flag == "--clouds") layer.coverage = value;
            else if (flag == "--cloud-base") layer.base = value;
            else if (flag == "--cloud-depth") layer.depth = value;
            else layer.extinction = value;
            options.renderer.clouds = true;
        }
        else if (flag == "--breeze" && i + 2 < argc) {
            options.breeze = {real(argv[i+1]),real(argv[i+2])};
            i += 2;
            if (glm::length(options.breeze) > 12.f) throw std::invalid_argument("Courtyard breeze exceeds 12 m/s");
        }
        else if (flag == "--wind" && i + 2 < argc) {
            options.wind = {real(argv[i+1]),real(argv[i+2])};
            i += 2;
            if (glm::length(options.wind) > 120.f) throw std::invalid_argument("Wind speed exceeds 120 m/s");
        }
        else if (flag == "--cloud-offset" && i + 2 < argc) {
            options.lights.air.clouds.offset = {real(argv[i+1]),real(argv[i+2])};
            i += 2;
            options.renderer.clouds = true;
        }
        else if (flag == "--single-scatter") options.lights.air.multiple = false;
        else if (flag == "--ground-albedo" && i + 3 < argc) {
            options.lights.air.ground = {real(argv[i+1]),real(argv[i+2]),real(argv[i+3])};
            i += 3;
        }
        else if ((flag == "--aerosol" || flag == "--ozone" || flag == "--sky-altitude" ||
                  flag == "--aerosol-g" || flag == "--source-lux") && i + 1 < argc) {
            const auto value = real(argv[++i]);
            if (flag == "--aerosol") options.lights.air.aerosol = value;
            else if (flag == "--ozone") options.lights.air.ozone = value;
            else if (flag == "--sky-altitude") options.lights.air.altitude = value;
            else if (flag == "--aerosol-g") options.lights.air.anisotropy = value;
            else options.lights.spaceLux = value;
        }
        else if (flag == "--lighting" && i + 1 < argc) {
            const auto chosen = std::ranges::find(sponza::dayNames, std::string_view(argv[++i]));
            if (chosen == std::end(sponza::dayNames))
                throw std::invalid_argument("Choose noon, morning, golden, blue or night for --lighting");
            options.lights.settingIndex = unsigned(chosen - std::begin(sponza::dayNames));
        }
        else if (flag == "--sun-angle" && i + 2 < argc) {
            options.lights.angles = glm::vec2{real(argv[i+1]), real(argv[i+2])};
            i += 2;
        }
        else if (flag == "--blades" && i + 1 < argc)
            options.camera.iris.blades = integer(argv[++i],0,16);
        else if (flag == "--blade-angle" && i + 1 < argc)
            options.camera.iris.rotation = glm::radians(std::remainder(real(argv[++i]),360.f));
        else if (flag == "--iris-aspect" && i + 1 < argc)
            options.camera.iris.aspect = real(argv[++i]);
        else if (flag == "--sensor-mm" && i + 1 < argc)
            options.camera.sensorMm = real(argv[++i]);
        else if (flag == "--focal-mm" && i + 1 < argc)
            options.camera.focalMm = real(argv[++i]);
        else if (flag == "--f-stop" && i + 1 < argc)
            options.camera.fNumber = real(argv[++i]);
        else if (flag == "--shutter-angle" && i + 1 < argc)
            options.camera.angle = real(argv[++i]);
        else if (flag == "--shutter" && i + 1 < argc)
            options.camera.shutter = real(argv[++i]);
        else if (flag == "--iso" && i + 1 < argc)
            options.camera.iso = real(argv[++i]);
        else if (flag == "--rack-focus" && i + 2 < argc) {
            options.camera.endFocus = real(argv[++i]);
            options.camera.pullSeconds = real(argv[++i]);
            if (options.camera.pullSeconds <= 0)
                throw std::invalid_argument("Use --rack-focus meters positive-duration-in-seconds");
        }
        else if ((flag == "--ev100" || flag == "--exposure" || flag == "--sun-lux" ||
                  flag == "--sky-lux" || flag == "--lamp-scale" || flag == "--aperture-mm" || flag == "--focus" ||
                  flag == "--sun-kelvin" || flag == "--sky-kelvin" || flag == "--sky-rotation" || flag == "--sun-diameter") &&
                 i + 1 < argc) {
            const float number = real(argv[++i]);
            if (flag == "--ev100") options.lights.ev100 = number;
            else if (flag == "--exposure") options.lights.compensation = number;
            else if (flag == "--sun-lux") options.lights.sunLux = number;
            else if (flag == "--sky-lux") options.lights.skyLux = number;
            else if (flag == "--sun-kelvin") options.lights.sunK = number;
            else if (flag == "--sky-kelvin") options.lights.skyK = number;
            else if (flag == "--sky-rotation") options.lights.rotation = number;
            else if (flag == "--sun-diameter") options.lights.diameter = number;
            else if (flag == "--focus") options.camera.focus = number;
            else if (flag == "--aperture-mm") options.camera.apertureMm = number;
            else options.lights.lampScale = number;
        }
        else if (flag == "--ao" && i + 1 < argc) {
            const std::string_view value = argv[++i];
            using cosmic::AmbientMode;
            if (value == "off") options.renderer.ambient = AmbientMode::Off;
            else if (value == "spatial") options.renderer.ambient = AmbientMode::Spatial;
            else if (value == "temporal") options.renderer.ambient = AmbientMode::Temporal;
            else throw std::invalid_argument("Choose off, spatial or temporal for --ao");
        }
        else if (flag == "--ao-radius" && i + 1 < argc) {
            const std::string_view value = argv[++i];
            const auto result = std::from_chars(value.data(), value.data() + value.size(), options.renderer.ambientRadius);
            if (result.ec != std::errc{} || result.ptr != value.data() + value.size())
                throw std::invalid_argument("Provide the ambient radius in meters");
        }
        else if (flag == "--frames" && i + 1 < argc)
            options.captureFrames = int(integer(argv[++i], 1, 10000000));
        else if (flag == "--debug" && i + 1 < argc) {
            using cosmic::DebugView;
            const std::string_view value = argv[++i];
            struct Diagnostic { std::string_view name; DebugView view; };
            static constexpr Diagnostic diagnostics[]{
                {"ids",DebugView::TriangleIds},
                {"base",DebugView::Base},
                {"normal",DebugView::Normal},
                {"surface",DebugView::Surface},
                {"velocity",DebugView::Velocity},
                {"depth",DebugView::Depth},
                {"ao",DebugView::Ambient},
                {"ao-raw",DebugView::RawAmbient},
                {"edges",DebugView::Edges},
                {"hiz",DebugView::HiZ},
                {"history",DebugView::History},
                {"direct",DebugView::DirectLight},
                {"photometry",DebugView::Photometry},
                {"sun",DebugView::SunVisibility},
                {"ray-depth",DebugView::RayDistance},
                {"ray-normal",DebugView::RayNormal},
                {"ray-hit",DebugView::RayCoordinates},
                {"ray-ids",DebugView::RayIdentity},
                {"caster-hit",DebugView::CasterCoordinates},
                {"sky",DebugView::SkyRadiance},
                {"sky-diffuse",DebugView::SkyIrradiance},
                {"sky-reflection",DebugView::SkyReflection},
                {"cloud-shadow",DebugView::CloudShadow},
                {"furnace",DebugView::Furnace},
                {"reciprocity",DebugView::Reciprocity},
                {"sheet-furnace",DebugView::SheetFurnace},
                {"sheet-reciprocity",DebugView::SheetReciprocity},
                {"leaf-furnace",DebugView::LeafFurnace},
                {"leaf-reciprocity",DebugView::LeafReciprocity},
                {"leaf-optics",DebugView::LeafOptics},
                {"emitters",DebugView::EmitterChart},
                {"emitters-near",DebugView::NearEmitterChart},
                {"glass",DebugView::GlassChart},
                {"pane-hit",DebugView::PaneHit},
                {"lamps",DebugView::LampLight},
                {"coverage",DebugView::CacheCoverage},
                {"cache-albedo",DebugView::CacheAlbedo},
                {"cache-direct",DebugView::CacheDirect},
                {"cache-indirect",DebugView::CacheIndirect},
                {"cache",DebugView::CacheRadiance},
                {"diffuse",DebugView::DiffuseGI},
                {"reflections",DebugView::Reflections},
                {"light-history",DebugView::LightHistory},
                {"variance",DebugView::LightVariance},
                {"filtered-sun",DebugView::FilteredSun},
                {"sun-reference",DebugView::SunReference},
                {"ray-budget",DebugView::RayBudget},
                {"fog",DebugView::InScattering},
                {"transmittance",DebugView::Transmittance},
            };
            const auto entry = std::ranges::find(diagnostics,value,&Diagnostic::name);
            if (entry == std::end(diagnostics)) throw std::invalid_argument("Unknown diagnostic view");
            options.renderer.debug = entry->view;
        }
        else if (flag == "--inset")
            options.inset = true;
        else if (flag == "--luminance")
            options.luminance = true;
        else if (flag == "--column")
            options.column = true;
        else if (flag == "--animate-column")
            options.column = options.animateColumn = true;
        else if (flag == "--scene-time" && i + 1 < argc) {
            options.sceneTime = parseReal(argv[++i],0.0);
            if (*options.sceneTime < 0 || *options.sceneTime > 1e6)
                throw std::invalid_argument("Scene time must be in [0,1000000] seconds");
        }
        else if (flag == "--no-msaa")
            options.renderer.multisample = false;
        else if (flag == "--decal-opacity" && i + 1 < argc) {
            options.decalOpacity = real(argv[++i]);
            if (!(options.decalOpacity >= 0 && options.decalOpacity <= 1))
                throw std::invalid_argument("Decal opacity must be in [0,1]");
        }
        else if (flag == "--glass-layers" && i + 1 < argc) options.glassLayers = integer(argv[++i],1,3);
        else if (flag == "--glass-ior" && i + 1 < argc) options.pane.index = real(argv[++i]);
        else if (flag == "--glass-mm" && i + 1 < argc) options.pane.thickness = real(argv[++i]) / 1000.f;
        else if (flag == "--glass-absorption" && i + 1 < argc) options.pane.absorption = real(argv[++i]);
        else if (flag == "--raster-light-samples" && i + 1 < argc)
            options.renderer.rasterLightSamples = integer(argv[++i],0,512);
        else if (flag == "--flashlight" && i + 1 < argc) {
            options.flashlight = real(argv[++i]);
            if (!(*options.flashlight >= 0 && *options.flashlight <= 1e7f))
                throw std::invalid_argument("Flashlight flux must be 0..10000000 lumens");
        }
        else if (flag == "--spot" && i + 10 < argc) {
            const float lm = real(argv[i+1]);
            glm::vec3 origin{real(argv[i+2]),real(argv[i+3]),real(argv[i+4])};
            glm::vec3 target{real(argv[i+5]),real(argv[i+6]),real(argv[i+7])};
            cosmic::SpotCone cone{target-origin,glm::radians(real(argv[i+8])),glm::radians(real(argv[i+9]))};
            auto color = cosmic::blackbody(real(argv[i+10]));
            options.spots.push_back(cosmic::spotLight(origin,cone,lm,color,30.f,.044f));
            i += 10;
        }
        else if (flag == "--lamps" && i + 1 < argc) {
            const std::string_view mode = argv[++i];
            if (mode == "mesh") options.meshLamps = true;
            else if (mode == "sphere") options.meshLamps = false;
            else throw std::invalid_argument("Choose mesh or sphere for --lamps");
        }
        else if (flag == "--fabric-transmission" && i + 1 < argc) {
            options.transmission = real(argv[++i]);
            if (options.transmission < 0 || options.transmission > 1)
                throw std::invalid_argument("Fabric transmission must be in [0,1]");
        }
        else if (flag == "--leaf-thickness" && i + 1 < argc) {
            options.garden.thickness = real(argv[++i]);
            if (options.garden.thickness < 0.1f || options.garden.thickness > 8.f)
                throw std::invalid_argument("Leaf thickness must be in [0.1,8]");
        }
        else if (flag == "--garden" && i + 1 < argc) {
            const std::string_view value = argv[++i];
            using sponza::Garden;
            if (value == "off") options.garden.selection = Garden::Off;
            else if (value == "citrus") options.garden.selection = Garden::Citrus;
            else if (value == "ivy") options.garden.selection = Garden::Ivy;
            else if (value == "both") options.garden.selection = Garden::Both;
            else throw std::invalid_argument("Garden must be off, citrus, ivy or both");
        }
        else if (flag == "--fabric" && i + 1 < argc) {
            const std::string_view value = argv[++i];
            using sponza::Fabric;
            if (value == "off") options.fabric = Fabric::Off;
            else if (value == "banners") options.fabric = Fabric::Banners;
            else if (value == "shade") options.fabric = Fabric::Shade;
            else if (value == "both") options.fabric = Fabric::Both;
            else throw std::invalid_argument("Choose off, banners, shade or both for --fabric");
        }
        else if (flag == "--orrery")
            options.orrery = true;
        else if (flag == "--view" && i + 1 < argc) {
            std::string_view value = argv[++i];
            if (value.size() != 1 || value[0] < '1' || value[0] > '3')
                throw std::invalid_argument("Sponza view must be 1, 2 or 3");
            options.view = value[0] - '0';
        }
        else if (flag == "--capture" && i + 1 < argc)
            options.capture = argv[++i];
        else
            throw std::invalid_argument("Usage: CosmicSandbox [--offscreen] [--orrery] [--garden off|citrus|ivy|both] [--leaf-thickness scale] [--fabric off|banners|shade|both] [--fabric-transmission fraction] [--breeze X Z] [--view 1|2|3] [--validation] [--diagnostics] [--restart-every N] [--recover-device] [--forward|--visibility|--gbuffer] [--debug ids|base|normal|surface|velocity|depth|ao|ao-raw|edges|hiz|history|direct|photometry|sun|ray-depth|ray-normal|ray-hit|ray-ids|caster-hit|sky|sky-diffuse|sky-reflection|cloud-shadow|furnace|reciprocity|sheet-furnace|sheet-reciprocity|leaf-furnace|leaf-reciprocity|leaf-optics|emitters|glass|pane-hit|lamps|coverage|cache-albedo|cache-direct|cache-indirect|cache|diffuse|reflections|light-history|variance|filtered-sun|sun-reference|ray-budget|fog|transmittance] [--gi auto|off|cache|volume] [--sampling fixed|adaptive] [--cut-sampling uniform|adaptive] [--gather auto|grouped|fragment] [--no-denoise] [--taa auto|on|off] [--render-scale 0.5..1] [--quality balanced|high|ultra] [--bounce-sampling full|adaptive] [--cache-update local|full] [--card-layers indexed|full] [--texture-mib n] [--texture-half-mib n] [--texture-format rgba8|bc7] [--upload-kib n] [--texture-priority feedback|bounds] [--wait-textures] [--cache-mib n] [--cpu-skinning] [--rays auto|off|hardware|software] [--path-trace] [--spp n] [--subframes n] [--sample-offset n] [--bounces n] [--seed n] [--focus meters] [--rack-focus endMeters seconds] [--aperture-mm radius|--f-stop n] [--focal-mm n] [--sensor-mm height] [--shutter seconds|--shutter-angle degrees] [--iso n] [--blades count] [--blade-angle degrees] [--iris-aspect n] [--size WIDTHxHEIGHT] [--tour] [--at seconds] [--animate-column] [--scene-time seconds] [--fps n] [--eye X Y Z --target X Y Z] [--fov degrees] [--sequence directory|--sequence-exr directory] [--benchmark] [--trace file.json] [--benchmark-csv file | --soak-csv file [--soak-interval frames]] [--ao off|spatial|temporal] [--ao-radius meters] [--tonemap aces|agx|filmic|neutral] [--bloom fraction] [--bloom-angle degrees] [--vignette fraction] [--sharpness n] [--white-balance kelvin] [--tint n] [--capture-lens] [--no-optics] [--meter manual|auto] [--local-exposure strength] [--local-contrast shadows highlights] [--meter-key gray] [--meter-center weight] [--meter-percentiles low high] [--meter-range minEV maxEV] [--meter-speeds up down] [--ev100 n] [--exposure stops] [--wet coverage] [--puddles amount] [--film-roughness n] [--film-normal n] [--film-ior n] [--film-mm thickness] [--film-absorption R G B] [--fog extinction] [--fog-base m] [--fog-falloff n] [--fog-g n] [--fog-range radius] [--fog-center X Y Z] [--fog-albedo R G B] [--lighting noon|morning|golden|blue|night] [--sky panorama|atmosphere] [--sky-update auto|full] [--sun-time YYYY-MM-DDTHH:MM:SSZ] [--site latitude longitude] [--north degrees] [--day-rate scale] [--clouds coverage] [--cloud-base m] [--cloud-depth m] [--cloud-extinction sigma] [--cloud-offset X Z] [--wind X Z] [--aerosol scale] [--aerosol-g g] [--ozone DU] [--sky-altitude m] [--source-lux lx] [--ground-albedo R G B] [--single-scatter] [--sun-angle azimuth elevation] [--sun-diameter degrees] [--sun-kelvin n] [--sky-kelvin n] [--sky-rotation degrees] [--sun-lux n] [--sky-lux n] [--lamp-scale n] [--lamps mesh|sphere] [--flashlight lumens] [--spot lumens x y z tx ty tz innerDeg outerDeg kelvin] [--raster-light-samples 0..512] [--decal-opacity fraction] [--glass-layers 1|2|3] [--glass-ior n] [--glass-mm n] [--glass-absorption inverse-meters] [--color-chart] [--frames n] [--first-frame n] [--no-msaa] [--present fifo|mailbox|immediate] [--profile] [--no-target-reuse] [--pipeline-cache directory|--no-pipeline-cache] [--pipeline-workers n] [--direct|--fixed-indirect] [--column] [--luminance] [--inset] [--smoke] [--capture file.png|file.exr]");
    }
    if (options.wind != glm::vec2(0) && options.lights.air.clouds.coverage <= 0)
        throw std::invalid_argument("--wind requires a positive --clouds coverage");
    if (options.lights.clock.start) {
        if (options.authoredSky || options.lights.angles || options.lights.settingIndex != 0)
            throw std::invalid_argument("Use --sun-time with atmospheric daylight and without a preset or --sun-angle");
        options.lights.air.enabled = true;
    } else if (options.lights.clock.configured)
        throw std::invalid_argument("--site, --north and --day-rate require --sun-time");
    if (options.renderer.clouds) {
        if (options.authoredSky) throw std::invalid_argument("Clouds use the atmospheric sky");
        options.lights.air.enabled = true;
    }
    options.renderer.atmosphere = options.lights.air.enabled;
    if (options.renderer.atmosphere && (options.orrery || options.renderer.colorChart))
        throw std::invalid_argument("--sky atmosphere requires Sponza");
    if (!options.renderer.atmosphere && (options.lights.air != cosmic::Atmosphere{} || options.lights.spaceLux))
        throw std::invalid_argument("Atmospheric controls require --sky atmosphere");
    if (options.pick && (options.orrery || options.renderer.colorChart || options.benchmark))
        throw std::invalid_argument("Use --pick with Sponza outside benchmark or chart mode");
    options.film.validate();
    if (!options.persistPipelines && !options.renderer.pipelineCacheDirectory.empty())
        throw std::invalid_argument("Choose one of --pipeline-cache and --no-pipeline-cache");
    options.camera.configure(options.lights.ev100,options.track.verticalDegrees);
    if ((options.camera.finitePupil() || options.camera.movingExposure()) &&
        (options.orrery || options.renderer.colorChart || options.renderer.debug != cosmic::DebugView::Lit))
        throw std::invalid_argument("Depth of field and motion blur require a lit Sponza view");
    options.renderer.motionBlur = options.camera.movingExposure();
    options.renderer.depthOfField = options.camera.finitePupil();
    const auto lighting = options.lights.apply(true);
    if (lighting.ev100 < -10 || lighting.ev100 > 30 || std::abs(lighting.compensation) > 16 ||
        lighting.sunLux < 0 || lighting.sunLux > 1e6f || lighting.skyLux < 0 ||
        lighting.skyLux > 1e6f || lighting.emissionScale < 0 || lighting.emissionScale > 1000)
        throw std::invalid_argument("EV100 must be -10..30, compensation -16..16, lux 0..1000000, lamp scale 0..1000");
    if (options.lights.diameter && (*options.lights.diameter < 0.02f || *options.lights.diameter > 20.f))
        throw std::invalid_argument("Solar angular diameter must be 0.02..20 degrees");
    if (options.renderer.colorChart && (options.luminance || options.smoke || options.renderer.debug != cosmic::DebugView::Lit))
        throw std::invalid_argument("Use --color-chart on its own or with --capture");
    if (options.renderer.pathTrace && (options.orrery || options.renderer.colorChart || options.column && options.smoke ||
        options.renderer.debug != cosmic::DebugView::Lit))
        throw std::invalid_argument("Use --path-trace with lit Sponza and without the column smoke sequence");
    if (options.smoke && options.capture && std::string_view(options.capture).size() >= 4 &&
        SDL_strcasecmp(options.capture + std::string_view(options.capture).size() - 4, ".exr") == 0)
        throw std::invalid_argument("Smoke color checks require a PNG capture");
    if (options.renderer.captureLens && !options.linearSequence && (!options.capture || std::string_view(options.capture).size() < 4 ||
        SDL_strcasecmp(options.capture + std::string_view(options.capture).size() - 4, ".exr") != 0))
        throw std::invalid_argument("Use --capture-lens with --capture file.exr or --sequence-exr directory");
    options.renderer.volumetrics = options.fog.extinction != 0;
    options.track.validate();
    const bool sequence = !options.sequence.empty();
    if (options.offscreen && !options.smoke && !options.capture && !sequence && !options.benchmark)
        throw std::invalid_argument("Use --offscreen with a capture, sequence, smoke test or benchmark");
    if (options.offscreen && options.explicitPresentation)
        throw std::invalid_argument("--present requires a window");
    if (options.renderer.presentTiming && (options.offscreen || !options.soakFile.empty()))
        throw std::invalid_argument("Use --present-timing with a window outside soak mode");
    if (options.firstFrame && (options.smoke || (!sequence && !options.capture && !options.benchmark)))
        throw std::invalid_argument("Use --first-frame with a capture, sequence or benchmark");
    if (options.subframes && (!options.renderer.pathTrace || options.smoke || options.benchmark ||
                              (!sequence && !options.capture)))
        throw std::invalid_argument("Use --subframes with --path-trace and a capture or sequence");
    if (options.renderer.reference.firstSample && !options.renderer.pathTrace)
        throw std::invalid_argument("Use --sample-offset with --path-trace");
    if (options.subframes && uint64_t(options.renderer.reference.firstSample) +
        uint64_t(options.subframes)*options.renderer.reference.samplesPerFrame > (1ull<<32))
        throw std::invalid_argument("Reference sample range exceeds 32 bits");
    if (options.track.configured() && (options.orrery || options.smoke))
        throw std::invalid_argument("Custom cameras and tours require Sponza outside smoke tests");
    if (sequence && (options.capture || options.smoke || options.benchmark))
        throw std::invalid_argument("Use --sequence without --capture, --smoke or --benchmark");
    if (options.benchmark && options.smoke)
        throw std::invalid_argument("Use --benchmark outside smoke tests");
    if (options.captureFrames > 1 && ((!options.capture && !sequence && !options.benchmark) || options.smoke))
        throw std::invalid_argument("--frames requires --capture, --sequence or --benchmark outside smoke tests");
    if (!options.soakFile.empty()) {
        if (!options.benchmarkFile.empty() || options.capture || options.renderer.profile)
            throw std::invalid_argument("Run --soak-csv separately from --benchmark-csv, --profile and captures");
        if (!options.soakInterval) options.soakInterval = 300;
        if (!options.captureFrames) options.captureFrames = 18000;
    } else {
        if (options.soakInterval) throw std::invalid_argument("--soak-interval requires --soak-csv");
        if (options.captureFrames > 65536)
            throw std::invalid_argument("Use --soak-csv for runs longer than 65536 frames");
    }
    if (!options.captureFrames)
        options.captureFrames = options.benchmark ? 300 :
            (sequence && options.track.play ? int(options.track.fps) * CameraTrack::shotSeconds * CameraTrack::shotCount : 1);
    if (options.benchmark && options.captureFrames < 4)
        throw std::invalid_argument("Use at least four frames for --benchmark");
    if (options.renderer.debug != cosmic::DebugView::Lit) {
        if (options.luminance) throw std::invalid_argument("Choose one diagnostic view");
        const bool motion = options.renderer.debug == cosmic::DebugView::Velocity ||
                            options.renderer.debug == cosmic::DebugView::History;
        if (options.smoke && (!motion || !options.column || !options.capture))
            throw std::invalid_argument("Diagnostic smoke tests require --debug velocity or history, --column and --capture");
    }
    if (options.renderer.debug == cosmic::DebugView::EmitterChart ||
        options.renderer.debug == cosmic::DebugView::NearEmitterChart) options.meshLamps = true;
    if ((options.flashlight || !options.spots.empty()) &&
        (options.orrery || options.renderer.colorChart || options.renderer.debug == cosmic::DebugView::Photometry))
        throw std::invalid_argument("Use --spot and --flashlight with the Sponza scene outside calibration mode");
    if (options.transmission >= 0 && options.fabric == sponza::Fabric::Off)
        throw std::invalid_argument("--fabric-transmission requires textile geometry");
    if (options.fabric != sponza::Fabric::Off && (options.orrery || options.renderer.colorChart))
        throw std::invalid_argument("--fabric requires Sponza");
    if (options.garden.thickness != 1 && options.garden.selection == sponza::Garden::Off)
        throw std::invalid_argument("--leaf-thickness requires a garden");
    if (options.garden.selection != sponza::Garden::Off && (options.orrery || options.renderer.colorChart))
        throw std::invalid_argument("--garden requires Sponza");
    if (options.animateColumn && options.smoke)
        throw std::invalid_argument("The column smoke test has its own scripted edits");
    if (options.breeze != glm::vec2(0) && options.fabric == sponza::Fabric::Off &&
        options.garden.selection == sponza::Garden::Off)
        throw std::invalid_argument("--breeze needs --fabric or --garden");
    if (options.sceneTime && !options.animateColumn && options.wind == glm::vec2(0) &&
        options.breeze == glm::vec2(0) && options.lights.clock.rate == 0)
        throw std::invalid_argument("--scene-time needs --animate-column, --wind, --breeze or --day-rate");
    if (options.inset && (options.orrery || options.renderer.colorChart))
        throw std::invalid_argument("--inset requires a Sponza scene");
    if (options.textureBudgetMiB && options.orrery) throw std::invalid_argument("Texture streaming needs Sponza");
    if (options.halfMiB && options.halfMiB >= options.textureBudgetMiB)
        throw std::invalid_argument("--texture-half-mib must be a portion of --texture-mib");
    if (options.bc7 && !options.textureBudgetMiB)
        throw std::invalid_argument("Specify a texture budget for BC7 with --texture-mib");
    if (!options.renderer.textureFeedback && !options.textureBudgetMiB)
        throw std::invalid_argument("Specify a texture budget with --texture-priority");
    if (options.waitForTextures && !options.textureBudgetMiB)
        throw std::invalid_argument("Specify a texture budget with --wait-textures");
    if (options.uploadKiB != 2048 && !options.textureBudgetMiB)
        throw std::invalid_argument("Specify a texture budget with --upload-kib");
    if (options.column && options.orrery) throw std::invalid_argument("--column requires Sponza");
    if (options.column && options.smoke && options.view != 1)
        throw std::invalid_argument("The column smoke test requires the courtyard view");
    if (options.restartEvery && (options.captureFrames <= options.restartEvery || options.smoke || options.benchmark))
        throw std::invalid_argument("Use --restart-every N with a capture or sequence longer than N frames");
    if (options.recoverDevice && (options.smoke || options.benchmark || options.capture || !options.sequence.empty()))
        throw std::invalid_argument("--recover-device is for interactive use");
    return options;
}

struct OrbitCamera {
    float yaw = 0, pitch = 0.21f, distance = 7.18f;
    cosmic::View view(float time) const {
        const glm::vec3 center{0, -0.26f, 0};
        const glm::vec3 direction{std::sin(yaw) * std::cos(pitch), std::sin(pitch),
                                  std::cos(yaw) * std::cos(pitch)};
        return {center + distance * direction, center, glm::radians(36.f), time};
    }
};

void verifyCapture(const char* path, SDL_Window* window, const Options& options) {
    auto image = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>(
        SDL_LoadPNG(path), SDL_DestroySurface);
    if (!image)
        throw std::runtime_error(SDL_GetError());
    int w = 960, h = 600;
    if ((window && !SDL_GetWindowSizeInPixels(window, &w, &h)) || image->w != w || image->h != h)
        throw std::runtime_error("Capture does not match the resized viewport");

    // Broad color checks tolerate rounding differences across GPUs and both sample counts.
    unsigned cyan = 0, gold = 0, dark = 0, highlights = 0, stone = 0;
    for (int y = 0; y < h; y += 4) {
        for (int x = 0; x < w; x += 4) {
            Uint8 r{}, g{}, b{}, a{};
            if (!SDL_ReadSurfacePixel(image.get(), x, y, &r, &g, &b, &a))
                throw std::runtime_error(SDL_GetError());
            if (options.luminance && (std::abs(r-g) > 1 || std::abs(r-b) > 1))
                throw std::runtime_error("Display replacement did not produce grayscale output");
            cyan += b > 170 && g > 120 && b > r + 55;
            gold += r > 165 && g > 90 && r > b + 40;
            dark += r < 50 && g < 70 && b < 100;
            highlights += r > 165 && g > 145 && b > 110;
            stone += r > 65 && r < 165 && std::abs(r-g) < 30 && std::abs(r-b) < 50;
        }
    }
    if (options.luminance && (dark < 100 || stone < 100 || highlights < 25))
        throw std::runtime_error("Expected luminance detail in shadows, midtones and highlights");
    if (!options.luminance && options.orrery && (cyan < 100 || gold < 50 || dark < 1000))
        throw std::runtime_error("Expected a visible blue planet, brass rings and dark background");
    if (!options.luminance && !options.orrery && (stone < 2000 || highlights < 200 || dark < 200))
        throw std::runtime_error("Expected Sponza stone, sunlit surfaces and shadow detail");
    std::cout << "Capture size and scene colors verified\n";
}

// Debug velocity displays previous UV minus current UV centered on half gray.
// The camera strafes right on frame 3. The column moves left on frame 13.
void verifyVelocity(const char* path, int frame) {
    auto image = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>(SDL_LoadPNG(path), SDL_DestroySurface);
    if (!image) throw std::runtime_error(SDL_GetError());
    unsigned positive = 0, negative = 0, moving = 0, covered = 0;
    for (int y = 0; y < image->h; ++y) {
        for (int x = 0; x < image->w; ++x) {
            Uint8 r, g, b;
            if (!SDL_ReadSurfacePixel(image.get(), x, y, &r, &g, &b, nullptr))
                throw std::runtime_error(SDL_GetError());
            if (!b) continue; // clear depth
            ++covered;
            positive += r > b + 3;
            negative += r + 3 < b;
            moving += std::abs(r-b) > 3 || std::abs(g-b) > 3;
        }
    }
    std::cout << "Velocity frame " << frame << " moving " << moving << "/" << covered << '\n';
    if (covered < 100000 || (frame == 3 ? positive < covered / 2 || negative > 10 :
        frame == 13 ? positive < 1000 || negative > 10 || moving > covered / 4 : moving > 10))
        throw std::runtime_error("Incorrect camera or instance motion on frame " + std::to_string(frame));
}

void verifyHistory(const char* path, int frame) {
    auto image = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>(SDL_LoadPNG(path), SDL_DestroySurface);
    if (!image) throw std::runtime_error(SDL_GetError());
    int accepted = 0;
    for (int y = 0; y < image->h; ++y) {
        for (int x = 0; x < image->w; ++x) {
            Uint8 r{}, g{}, b{};
            if (!SDL_ReadSurfacePixel(image.get(), x, y, &r, &g, &b, nullptr))
                throw std::runtime_error(SDL_GetError());
            accepted += r > 20;
        }
    }
    const int pixels = image->w * image->h;
    const bool reset = frame == 1 || frame == 6 || frame == 9;
    std::cout << "History frame " << frame << " accepted " << accepted << "/" << pixels << '\n';
    if (reset ? accepted != 0 : accepted < pixels / 2)
        throw std::runtime_error("Incorrect history after camera movement, cut or resize");
    // The column occupies about 20k pixels after the move. Both its new
    // position and the revealed background must reject stale samples.
    if ((frame == 13 && pixels - accepted < 30000) || (frame == 14 && pixels - accepted < 17000) ||
        (frame == 24 && pixels - accepted > 10000))
        throw std::runtime_error("Incorrect GTAO disocclusion or history recovery");
}

void run(const Options& options) {
    using Clock = std::chrono::steady_clock;
    const auto launch = Clock::now();
    auto mark = launch;
    auto profileStage = [&](std::string_view stage) {
        if (!options.renderer.profile && !options.benchmark) return;
        const auto now = Clock::now();
        auto ms = [&](Clock::time_point from) {
            return std::chrono::duration<double,std::milli>(now-from).count();
        };
        std::cout << "Startup " << stage << " " << ms(mark) << " ms, cumulative " << ms(launch) << " ms\n";
        mark = now;
    };
    const bool sequence = !options.sequence.empty();
    const bool automated = options.smoke || options.capture || sequence || options.benchmark;
    if (sequence) {
        std::filesystem::create_directories(options.sequence);
        // Preflight the entire range before spending time rendering a long take.
        for (int i = 0; i < options.captureFrames; ++i)
            (void)framePath(options.sequence,options.firstFrame+unsigned(i),options.linearSequence);
    }
    cosmic::diagnostics::Benchmark timing(options.benchmark && options.soakFile.empty() ? size_t(options.captureFrames) : 0);
    SoakRun soak;
    auto config = options.renderer;
    if (!options.orrery && !config.colorChart && (!automated || options.inset)) config.viewportCapacity = 1;
    if (!options.soakFile.empty()) {
        config.onTimings = [&](auto passes) { soak.gpu(passes); };
        if (options.inset) config.onViewportTimings = [&](auto,auto passes) { soak.gpu(passes); };
    } else if (options.benchmark) {
        config.onTimings = [&](auto passes) { timing.gpu(passes); };
        if (options.inset) config.onViewportTimings = [&](auto,auto passes) { timing.inset(passes); };
    }
    const bool testReference = options.smoke && options.renderer.pathTrace;
    // The light-edit smoke script expects an otherwise stationary world.
    // The animation script separately checks a hold and restart.
    const bool testWind = options.smoke && !options.column && !testReference &&
                          !options.sceneTime && options.breeze != glm::vec2(0);
    const bool testLights = options.smoke && !options.orrery && !options.column && !testReference && !testWind &&
                            options.lights.clock.rate == 0 &&
                            !options.luminance && options.renderer.debug == cosmic::DebugView::Lit;
    const bool testVelocity = options.smoke && options.renderer.debug == cosmic::DebugView::Velocity;
    const bool testHistory = options.smoke && options.renderer.debug == cosmic::DebugView::History;
    const char* title = options.orrery ?
        "Cosmic Engine  /  Orrery     |     Drag to orbit   •   Scroll to zoom   •   Space to pause   •   R to reset" :
        "Cosmic Engine  /  Sponza     |     WASD move   •   RMB look   •   LMB inspect   •   Tab inset   •   Q/E down/up   •   C column   •   R reset";
    cosmic::OffscreenTarget output{options.smoke ? 640u : uint32_t(options.width),
                                  options.smoke ? 360u : uint32_t(options.height)};
    const int limit = options.smoke ? 24 : (automated ? options.captureFrames : 0);
    cosmic::Application app({
        .title = title, .width = int(output.width), .height = int(output.height),
        .mode = options.offscreen ? cosmic::WindowMode::Offscreen :
                automated ? cosmic::WindowMode::Hidden : cosmic::WindowMode::Interactive,
        .highPixelDensity = true, .frameLimit = uint64_t(limit)
    });
    auto* window = app.window();
    if (window) profileStage("window");
    else std::cout << "Offscreen target " << output.width << 'x' << output.height << '\n';
    auto programs = [&](const cosmic::Geometry& geometry) {
        if (options.orrery) return cosmic::ShaderPair{studioVS,studioPS};
        auto shaders = cosmic::standard::shaders(geometry);
        if (!options.indexedLayers) shaders.rays.indexedLayers = shaders.software.indexedLayers = false;
        return shaders;
    };
    auto create = [&](const cosmic::Geometry& geometry) {
        auto shaders = programs(geometry);
        if (window) return std::make_unique<cosmic::Renderer>(*window,geometry,shaders,config);
        return std::make_unique<cosmic::Renderer>(output,geometry,shaders,config);
    };
    auto geometryFor = [&](const Sponza& palace, const cosmic::RenderScene& world) {
        auto geometry = palace.geometry(world);
        if (!options.meshLamps || options.renderer.debug == cosmic::DebugView::Photometry)
            geometry.localLights = cosmic::LocalLights::Spheres;
        else geometry.localLights = options.flashlight || !options.spots.empty()
            ? cosmic::LocalLights::Mixed : cosmic::LocalLights::Meshes;
        return geometry;
    };
    std::unique_ptr<Sponza> source;
    std::unique_ptr<Orrery> model;
    std::unique_ptr<cosmic::RenderScene> scene;
    std::unordered_map<std::string,cosmic::InstanceHandle> names;
    cosmic::EmitterGeometry emitters;
    std::unique_ptr<sponza::WindMotion> windMotion;
    ColumnDemo column;
    std::vector<cosmic::Draw> draws;
    auto renderer = [&]() {
        if (options.orrery) {
            model = std::make_unique<Orrery>();
            profileStage("scene");
            return create(model->geometry());
        }
        source = std::make_unique<Sponza>(options.fabric,options.transmission,options.meshLamps,options.pane,
            options.glassLayers,options.decalOpacity,options.garden,options.breeze != glm::vec2(0),
            options.textureBudgetMiB,options.uploadKiB,options.bc7,options.halfMiB);
        auto& palace = *source;
        if (!palace.plantRigs.empty() || !palace.panels.empty())
            windMotion = std::make_unique<sponza::WindMotion>(*palace.deformation,palace.panels,palace.plantRigs,
                                                               options.breeze);
        if (!palace.plantRigs.empty()) {
            std::cout << "Garden: " << palace.plantRigs.size() << " plants, " << windMotion->jointCount()
                      << " joints, " << palace.deformation->skinWeights().size() << " skinned vertices\n";
        }
        if (!palace.panels.empty()) {
            std::cout << "Cloth: " << palace.panels.size() << " panels, " << windMotion->particleCount()
                      << " particles, breeze " << options.breeze.x << ", " << options.breeze.y << " m/s\n";
        }
        emitters = std::move(palace.emitters);
        scene = std::move(palace.scene);
        column.source = palace.instances.at("column_2ndfloor_10");
        names = std::move(palace.instances);
        if (options.column && !options.smoke) column.advance(*scene);
        auto geometry = geometryFor(palace,*scene);
        profileStage("scene");
        return create(geometry);
    }();
    // Only the explicit restart paths retain the CPU mesh and texture sources.
    if (!options.restartEvery && !options.recoverDevice) source.reset();
    profileStage("renderer");
    bool reference = options.renderer.pathTrace;
    double trackTime = options.track.startSeconds.value_or(0);
    double sceneTime = options.sceneTime.value_or(trackTime + double(options.firstFrame)/options.track.fps);
    auto controls = options.lights;
    auto indirect = [&] { return reference || renderer->usesSurfaceCache() || renderer->info().voxelLighting; };
    auto lighting = controls.apply(indirect());
    auto toneMap = options.toneMap;
    auto meter = options.meter;
    auto lens = options.lens;
    auto film = options.film;
    cosmic::MeshLights rig;
    auto& lamps = rig.sources;
    std::vector<cosmic::PointLight> combined;
    combined.reserve(cosmic::LightGrid::capacity);
    const bool beamAvailable = options.flashlight || !options.spots.empty();
    bool beamOn = options.flashlight.has_value();
    const float beamLumens = options.flashlight.value_or(1700.f);
    const auto sourceRevision = [&] {
        return options.meshLamps ? scene->emissionRevision() : scene->worldRevision();
    };
    uint64_t lampRevision = UINT64_MAX;
    auto showSettings = [&] {
        std::cout << "Display " << transforms[uint32_t(toneMap)] << " | " << lighting.compensation << " stops";
        if (scene) {
            if (controls.clock.start) {
                const auto sun = controls.clock.sample(sceneTime);
                std::cout << " | sun az " << glm::degrees(sun.azimuth) << " el " << glm::degrees(sun.elevation)
                          << " deg | " << controls.clock.rate << "x";
            } else std::cout << " | " << sponza::dayNames[controls.settingIndex];
            std::cout << " | EV100 " << lighting.ev100
                      << " | sun " << lighting.sunLux << " lx";
            if (controls.air.enabled) std::cout << " | atmosphere " << lighting.daylight.atmosphere.sourceLux << " lx above";
            if (!controls.air.enabled || controls.skyLux) std::cout << " | sky " << lighting.skyLux << " lx";
            std::cout << " | " << lamps.size() << " lamps";
            if (!options.spots.empty()) std::cout << " | " << options.spots.size() << " spots";
            if (beamAvailable) std::cout << " | flashlight " << (beamOn ? beamLumens : 0.f) << " lm (K)";
            if (!rig.triangles.empty()) std::cout << " | " << rig.triangles.size() << " emitting triangles";
        }
        std::cout << '\n';
    };
    bool luminance = options.luminance;
    auto applyDisplay = [&] {
        if (luminance)
            renderer->setDisplayPass({"sandbox.luminance", luminancePS});
        else
            renderer->resetDisplayPass();
    };
    if (luminance) applyDisplay();
    sample::Pointer cursor;
    sample::Inset inset(options.inset,options.view == 2 ? 2 : 1);
    bool canPick = renderer->info().pickingAvailable;
    if (options.pick && !canPick) throw std::runtime_error("Picking unavailable");
    std::string selection;
    auto inspect = [&] {
        auto result = cursor.poll(*renderer,*scene);
        if (!result) return false;
        selection.clear();
        if (result->hit) {
            const auto& hit = *result->hit;
            const auto name = std::ranges::find_if(names,[&](const auto& pair) { return pair.second == hit.instance; });
            selection = std::format("{}   |   primitive {}   |   ({:.3f}, {:.3f}, {:.3f}) m   |   depth {:.3f} m",
                name == names.end() ? "Instance "+std::to_string(hit.instance.slot) : name->first,
                hit.primitiveIndex,hit.world.x,hit.world.y,hit.world.z,hit.depth);
        }
        std::cout << "Picked frame " << result->submissionId << "   " << (selection.empty() ? "background" : selection) << '\n';
        if (!automated) {
            auto text = selection.empty() ? std::string(title) : "Cosmic Engine  /  Sponza   |   "+selection;
            SDL_SetWindowTitle(window,text.c_str());
        }
        return true;
    };
    if (!automated && options.pick) cursor.point(options.pick->uv,options.pick->includePanes);
    OrbitCamera camera;
    FlyCamera fly = options.track.camera(options.view);
    bool playing = options.track.play;
    const bool windy = options.wind != glm::vec2(0);
    const bool animated = (windy || options.animateColumn || windMotion || controls.clock.rate != 0) && !options.sceneTime;
    int lastShot = -1;
    bool paused = false, cut = true;
    float time = 0;
    uint32_t subframe = 0;
    const auto batches = std::max(1u,options.subframes);
    if (options.subframes)
        std::cout << "Exposure integration " << batches << " subframes x "
                  << options.renderer.reference.samplesPerFrame << " paths, "
                  << batches*options.renderer.reference.samplesPerFrame << " spp per image\n";
    if (!options.soakFile.empty()) soak.start(options.soakFile,options.soakInterval);
    const auto benchmarkStart = Clock::now();
    bool recoveryAvailable = options.recoverDevice;
    auto restart = [&] {
        auto geometry = model ? model->geometry() : geometryFor(*source,*scene);
        auto shaders = programs(geometry);
        const cosmic::RendererRestartPlan plan(*renderer);
        cursor.cancel();
        renderer.reset();
        auto restored = window ? plan.create(*window,geometry,shaders) : plan.create(geometry,shaders);
        inset.rebind(restored);
        renderer = std::move(restored.renderer);
        canPick = renderer->info().pickingAvailable;
        cut = true;
        app.resetElapsed();
        std::cout << "Restarted renderer after " << app.completed() << " frames\n";
    };
    cosmic::ApplicationCallbacks hooks;
    hooks.resize = [&] { renderer->resize(); };
    if (!automated) hooks.input = [&](const SDL_Event& event) {
        switch (event.type) {
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (canPick && scene && event.button.down)
                cursor.press(window,event.button,app.keyboard().held({SDL_SCANCODE_LSHIFT,SDL_SCANCODE_RSHIFT}));
            if (!options.orrery && event.button.button == SDL_BUTTON_RIGHT)
                SDL_SetWindowRelativeMouseMode(window, event.button.down);
            break;
        case SDL_EVENT_MOUSE_MOTION:
            if (!options.orrery && (event.motion.state & SDL_BUTTON_RMASK)) {
                playing = false;
                fly.yaw -= event.motion.xrel * 0.003f;
                fly.pitch = std::clamp(fly.pitch - event.motion.yrel * 0.003f, -1.55f, 1.55f);
            } else if (options.orrery && (event.motion.state & SDL_BUTTON_LMASK)) {
                camera.yaw -= event.motion.xrel * 0.006f;
                camera.pitch = std::clamp(camera.pitch + event.motion.yrel * 0.006f, 0.015f, 1.48f);
            }
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            if (options.orrery)
                camera.distance = std::clamp(camera.distance - event.wheel.y * 0.38f, 2.4f, 14.f);
            else
                fly.speed = std::clamp(fly.speed * std::pow(1.2f, event.wheel.y), 0.25f, 20.f);
            break;
        case SDL_EVENT_KEY_DOWN:
            if (event.key.key == SDLK_ESCAPE) {
                app.requestExit();
                return;
            }
            if (options.recoverDevice && event.key.key == SDLK_F8) restart();
            if (event.key.key == SDLK_SPACE && (options.orrery || playing || animated))
                paused = !paused;
            if (scene && !options.renderer.colorChart && event.key.key == SDLK_TAB) {
                cursor.cancel();
                inset.change(*renderer,3,(event.key.mod & SDL_KMOD_SHIFT) != 0);
            }
            if (scene && event.key.key == SDLK_U)
                sample::cycleRenderScale(*renderer,window,inset,(event.key.mod & SDL_KMOD_SHIFT) != 0);
            if (scene && event.key.key == SDLK_F) {
                playing = !playing;
                paused = false;
                cut = playing;
            }
            if (options.renderer.debug == cosmic::DebugView::Lit && event.key.key == SDLK_L) {
                luminance = !luminance;
                applyDisplay();
            }
            if ((event.key.key == SDLK_T || event.key.key == SDLK_LEFTBRACKET ||
                               event.key.key == SDLK_RIGHTBRACKET)) {
                if (event.key.key == SDLK_T)
                    toneMap = cosmic::ToneMap((uint32_t(toneMap) + 1) % std::size(transforms));
                else
                    lighting.compensation = std::clamp(lighting.compensation +
                        (event.key.key == SDLK_LEFTBRACKET ? -0.5f : 0.5f), -16.f, 16.f);
                showSettings();
            }
            if (beamAvailable && event.key.key == SDLK_K) {
                beamOn = !beamOn;
                showSettings();
            }
            if (scene && event.key.key == SDLK_J) {
                if (film.coverage > 0) film.coverage = 0;
                else {
                    film = options.film;
                    if (!film.coverage) { film.coverage = 0.53f; film.pooling = 0.85f; }
                }
                std::cout << "Paving water coverage " << film.coverage << "\n";
            }
            if (event.key.key == SDLK_B && options.renderer.localExposure) {
                lens.localExposure = lens.localExposure > 0 ? 0 : options.lens.localExposure;
                std::cout << "Local exposure " << lens.localExposure << "\n";
            }
            if (event.key.key == SDLK_M && options.renderer.metering) {
                meter.manual = !meter.manual;
                std::cout << (meter.manual ? "Manual exposure\n" : "Histogram exposure\n");
            }
            if (event.key.key == SDLK_P && renderer->canPathTrace()) {
                reference = !reference;
                renderer->setPathTracing(reference);
                lighting.ev100 = controls.apply(indirect()).ev100;
                cut = true;
                if (!reference) SDL_SetWindowTitle(window, title);
                std::cout << (reference ? "Path tracing enabled" : "Raster rendering enabled") << '\n';
            }
            if (scene && event.key.key == SDLK_H) {
                if (controls.clock.start) {
                    *controls.clock.start += std::chrono::hours(1);
                    controls.updateSun(lighting,sceneTime);
                    cut = true;
                } else {
                    controls.settingIndex = (controls.settingIndex + 1u) % unsigned(std::size(sponza::dayNames));
                    controls.compensation = lighting.compensation;
                    lighting = controls.apply(indirect());
                    rig.bind(lighting);
                    lampRevision = UINT64_MAX;
                }
                showSettings();
            }
            if (scene && !options.animateColumn && event.key.key == SDLK_C) column.advance(*scene);
            if (!options.orrery && event.key.key >= SDLK_1 && event.key.key <= SDLK_3) {
                playing = false;
                fly = FlyCamera::preset(int(event.key.key - SDLK_1) + 1);
                cut = true;
            }
            if (event.key.key == SDLK_R) {
                cut = true;
                camera = {};
                playing = options.track.play;
                paused = false;
                trackTime = options.track.startSeconds.value_or(0);
                sceneTime = options.sceneTime.value_or(trackTime);
                fly = options.track.camera(options.view);
                time = 0;
            }
            break;
        }
    };

    // Ordinary shots advance once per logical frame. A path-traced exposure
    // instead samples the authored timeline at each absolute shutter instant.
    auto samplePose = [&](int frames, float delta, const cosmic::ExposureSlice& slice) {
        const auto number = uint32_t(slice.image);
        if (options.subframes) {
            const float fraction = options.camera.shutterFraction(1.f/options.track.fps);
            const auto pose = options.track.exposure(slice,fraction,options.sceneTime,
                                                     windy || options.animateColumn || windMotion);
            sceneTime = pose.scene;
            trackTime = pose.camera;
            time = float(pose.seconds);
        } else if (automated)
            time = options.smoke ? frames * 0.05f : float(double(number)/options.track.fps);
        else if (!paused)
            time += delta;
        if (options.orrery)
            draws = model->pose(time);
        else if (playing || (options.subframes && options.track.startSeconds)) {
            if (!options.subframes) {
                if (automated) trackTime = options.track.startSeconds.value_or(0) + double(number) / options.track.fps;
                else if (!paused && !cut) trackTime += delta;
            }
            const int shot = options.track.sample(trackTime, fly);
            cut = cut || shot != lastShot;
            lastShot = shot;
        } else if (!automated) {
            constexpr cosmic::KeyAxis strafe{{SDL_SCANCODE_A},{SDL_SCANCODE_D}};
            constexpr cosmic::KeyAxis lift{{SDL_SCANCODE_Q},{SDL_SCANCODE_E}};
            constexpr cosmic::KeyAxis forward{{SDL_SCANCODE_S},{SDL_SCANCODE_W}};
            const auto& keys = app.keyboard();
            fly.move(delta,{keys.axis(strafe),keys.axis(lift),keys.axis(forward)},
                     keys.held({SDL_SCANCODE_LSHIFT,SDL_SCANCODE_RSHIFT}));
        }
        // Use the display timeline for deterministic takes. Reference
        // samples and paused frames integrate a single simulation state.
        if (animated && !paused && !reference) {
            if (automated) sceneTime = options.track.startSeconds.value_or(0) + double(number)/options.track.fps;
            else if (frames && !cut) sceneTime += delta;
        }
        if (options.animateColumn) column.animate(*scene,sceneTime);
        if (windMotion) windMotion->sample(*scene,sceneTime);
    };
    float delta{};
    Clock::time_point prepareStart;
    hooks.frame.update = [&](const cosmic::FrameTime& frame) {
        if (options.restartEvery && frame.index && frame.index%options.restartEvery == 0) restart();
        if (options.benchmark) prepareStart = Clock::now();
        delta = std::min(std::chrono::duration<float>(frame.elapsed).count(),0.05f);
        if (!options.subframes) samplePose(int(frame.index),delta,{options.firstFrame+frame.index,0,1});
    };
    hooks.frame.render = [&](const cosmic::FrameTime& state) {
        int frames = int(state.index);
        if (state.attempt && options.benchmark) prepareStart = Clock::now();
        const uint32_t number = options.firstFrame+uint32_t(frames);
        const cosmic::ExposureSlice slice{number,subframe,batches};
        if (options.subframes) samplePose(frames,delta,slice);
        std::string checkpoint;
        if (testVelocity || testHistory) {
            // Include the resize, first appearance, removal and immediate slot reuse.
            switch (frames + 1) {
            case 1: case 3: case 4: case 6: case 9: case 12: case 13: case 14: case 15:
                checkpoint = std::string(options.capture) + "." + std::to_string(frames + 1) + ".png";
                break;
            }
        } else if (options.smoke && options.column) {
            checkpoint = ColumnDemo::capturePath(options.capture, frames + 1);
        }
        if (sequence && slice.last()) checkpoint = framePath(options.sequence,number,options.linearSequence);
        const char* capture = slice.last() && frames + 1 == limit && options.capture ? options.capture :
                              (checkpoint.empty() ? nullptr : checkpoint.c_str());
        if (options.renderer.debug == cosmic::DebugView::Photometry) {
            lamps = {{fly.eye, 6.f, glm::vec3(16000), 0.1f}};
            lighting.points = lamps;
        } else if (scene && lampRevision != sourceRevision()) {
            if (options.meshLamps) rig = emitters.build(*scene,glm::vec3(1.63f,0.88f,0.32f)*450.f,18.f);
            else lamps = Sponza::lamps(*scene);
            for (auto& lamp : lamps) lamp.intensity *= lighting.emissionScale;
            rig.bind(lighting);
            lampRevision = sourceRevision();
        }
        if (controls.clock.start) controls.updateSun(lighting,sceneTime);
        if (!frames && !subframe) showSettings();
        auto view = scene ? fly.view(time) : camera.view(time);
        view.lighting = lighting;
        view.lighting.film = film;
        if (beamAvailable) {
            combined.assign(lamps.begin(),lamps.end());
            combined.insert(combined.end(),options.spots.begin(),options.spots.end());
            if (beamOn) {
                const auto forward = glm::normalize(view.target-view.eye);
                const auto right = glm::normalize(glm::cross(forward,view.up));
                const auto origin = view.eye+.11f*right-.095f*glm::cross(right,forward);
                cosmic::SpotCone cone{view.eye+forward*5.f-origin,glm::radians(10.f),glm::radians(24.f)};
                combined.push_back(cosmic::spotLight(origin,cone,beamLumens,
                                                      cosmic::blackbody(4400.f),28.f,.023f));
                combined.back().moving = true;
            }
            view.lighting.points = combined;
        }
        if (windy) {
            // Moving the density field along +X samples data from -X.
            auto& layer = view.lighting.daylight.atmosphere.clouds;
            layer.moving = animated && !reference && !paused;
            for (int i = 0; i < 2; ++i) {
                double offset = double(layer.offset[i]) - sceneTime * options.wind[i];
                if (std::abs(offset) > 1e6) offset = std::remainder(offset,2e6);
                layer.offset[i] = float(offset);
            }
        }
        view.fog = options.fog;
        view.waitForTextures = options.waitForTextures;
        view.lens = lens;
        view.meter = meter;
        view.deltaSeconds = automated ? 1.f / options.track.fps : delta;
        view.toneMap = toneMap;
        options.camera.apply(view,time);
        if (options.subframes) {
            // The camera, pose, light rig and atmosphere have already
            // advanced to this instant. Avoid a second shutter sweep.
            view.exposure = slice;
            view.shutter = {};
        } else if (automated && !options.track.play && options.track.startSeconds && view.shutter.fraction > 0) {
            // A still sampled from the tour can integrate across the shutter
            // without moving its center or advancing temporal AA histories.
            const double t = *options.track.startSeconds;
            const double previousTime = t-1.0/options.track.fps;
            if (previousTime >= 0) {
                FlyCamera here, earlier;
                if (options.track.sample(t,here) == options.track.sample(previousTime,earlier)) {
                    auto prior = earlier.view(time);
                    prior.deltaSeconds = view.deltaSeconds;
                    options.camera.apply(prior,std::max(0.f,time-view.deltaSeconds));
                    view.shutter.previous = cosmic::CameraPose{prior.eye,prior.target,prior.verticalFovRadians};
                }
            }
        }
        if (!frames && !subframe && options.camera.finitePupil())
            std::cout << "Lens " << 1000*view.apertureRadius << " mm equivalent radius | focus "
                      << view.focusDistance << " m | vertical " << glm::degrees(view.verticalFovRadians) << " degrees\n";
        view.resetTransport = options.smoke && options.column && capture && !testVelocity && !testHistory;
        // Compare lit column checkpoints with identical sampling phases.
        view.cut = cut || (testHistory && frames == 5) ||
                   (options.smoke && options.column && capture && !testVelocity && !testHistory);
        if (testLights) {
            // Light edits must dirty the right world-space data even without a cut.
            const int frame = frames + 1;
            auto& light = view.lighting;
            if (frame == 3) light.ev100 += light.ev100 < 0 ? 1.f : -1.f;
            if (frame == 5 || frame == 6) light.daylight.direction = -light.daylight.direction;
            if (frame == 6) light.daylight.color.x += 0.1f;
            if (frame == 8) {
                if (light.daylight.atmosphere.enabled) light.daylight.atmosphere.aerosol =
                    light.daylight.atmosphere.aerosol > 3.f ? 1.f : 4.f;
                else light.daylight.skyRotation += 0.25f;
            }
            if (frame == 10) light.film.coverage = light.film.coverage > 0 ? 0.f : 0.5f;
            if (frame == 12) {
                light.points = {};
                light.emissionScale = 0;
            }
        }
        if (testReference) {
            // Exercise history independently of the camera cut flag. Gain and
            // the display transform must preserve the lighting estimate.
            const int frame = frames + 1;
            if (frame == 3) view.lighting.compensation += view.lighting.compensation > 0 ? -1.f : 1.f;
            if (frame == 4) view.toneMap = cosmic::ToneMap::AgX;
            if (frame == 5 || frame == 6) view.lighting.sunLux = lighting.sunLux == 0 ? 500.f : 0.f;
            if (frame == 7) view.eye.x += 0.1f;
            if (frame == 9) view.lighting.film.coverage = film.coverage > 0 ? 0.f : 0.5f;
            if (frame == 11) view.cut = true;
            if (frame == 17) view.focusDistance = options.camera.focus > 3.f ? 2.f : 6.f;
            if (frame == 19) view.lighting.points = {};
            if (frame == 22 || frame == 23) view.lighting.daylight.direction = -view.lighting.daylight.direction;
            if (frame == 23) view.lighting.daylight.color.x += 0.1f;
        }
        if (scene && automated && !options.smoke && slice.last() && frames + 1 == limit) {
            const auto eye = view.eye;
            const auto target = view.target;
            std::cout << "Camera --eye " << eye.x << ' ' << eye.y << ' ' << eye.z << " --target "
                      << target.x << ' ' << target.y << ' ' << target.z << " --fov " << glm::degrees(view.verticalFovRadians) << '\n';
        }
        if (automated && options.pick && slice.last() && frames + 1 == limit)
            cursor.point(options.pick->uv,options.pick->includePanes);
        cursor.prepare(view);
        if (!frames && !subframe) profileStage("prepare");
        const auto start = options.benchmark ? Clock::now() : Clock::time_point{};
        bool presented;
        try {
            presented = scene ?
                inset.submit(*renderer,window,*scene,view,FlyCamera::preset(int(inset.camera()+1)).view(time).camera(),capture,output) :
                renderer->render(view,draws,capture);
        } catch (const cosmic::DeviceLost& error) {
            if (!recoveryAvailable) throw;
            recoveryAvailable = false;
            app.log().write(cosmic::Severity::Warning,"renderer",error.what());
            std::cerr << error.what() << "\nAttempting one renderer restart\n";
            restart();
            subframe = 0;
            return cosmic::FrameResult::Retry;
        }
        if (!presented) {
            if (options.subframes) {
                subframe = 0;
                cut = true;
            }
            return cosmic::FrameResult::Retry;
        }
        cursor.presented();
        if (!automated && scene) inspect();
        if (soak)
            soak.frame(*renderer,std::chrono::duration<double,std::milli>(Clock::now()-prepareStart).count(),
                       view.cut,frames+1 == limit);
        else if (options.benchmark)
            timing.submitted(std::chrono::duration<double,std::milli>(Clock::now()-start).count(),
                             std::chrono::duration<double,std::milli>(start-prepareStart).count(),view.cut,capture,*renderer,inset.handle());
        if (config.presentTiming) timing.collectPresentation(*renderer);
        cut = false;
        if (options.subframes) {
            if (renderer->sceneStats().pathSamples != (subframe+1)*options.renderer.reference.samplesPerFrame)
                throw std::runtime_error("Incomplete path-traced exposure");
            if (++subframe < batches) return cosmic::FrameResult::Subframe;
            subframe = 0;
        }
        ++frames;
        if (frames == 1) profileStage(options.offscreen ? "first submission" : "first present");
        if (reference) {
            const auto samples = renderer->sceneStats().pathSamples;
            if (!automated && (samples <= 8 || frames % 8 == 0)) {
                const auto message = "Cosmic Engine  /  Sponza     |     Path tracing    " +
                    std::to_string(samples) + " spp     |     " +
                    (selection.empty() ? "P   return to raster" : selection);
                SDL_SetWindowTitle(window, message.c_str());
            }
            if (options.renderer.profile || frames == limit)
                std::cout << "Reference samples: " << samples << '\n';
        }
        if (testLights) {
            const auto stats = inset.handle() ? renderer->sceneStats(inset.handle()) : renderer->sceneStats();
            const bool mappedSun = renderer->info().rays == cosmic::RayMode::Off;
            if (renderer->info().sunShadowMap != mappedSun ||
                (frames >= 2 && frames <= 8 && stats.shadowRendered != (mappedSun && (frames == 5 || frames == 7))))
                throw std::runtime_error("Incorrect sun shadow invalidation on frame " + std::to_string(frames));
            const bool recaptured = frames == 1 || (frames >= 5 && frames <= 13);
            if (renderer->usesSurfaceCache() && stats.capturedSurfaces != recaptured)
                throw std::runtime_error("Incorrect GI invalidation on frame " + std::to_string(frames));
        }
        if (testReference) {
            constexpr uint32_t expected[] = {
                1,2,3,4, 1,2,1,1, 1,1,1,1, 1,1,2,3, 1,1,1,0, 0,1,1,1
            };
            if (renderer->sceneStats().pathSamples != expected[frames-1] * options.renderer.reference.samplesPerFrame)
                throw std::runtime_error("Incorrect path history on frame " + std::to_string(frames));
            if (frames >= 11 && frames <= 13) column.advance(*scene);
            if (frames == 19 || frames == 21) {
                reference = !reference;
                renderer->setPathTracing(reference);
            }
        }
        if (testVelocity || testHistory) {
            if (capture && testVelocity) verifyVelocity(capture, frames);
            if (capture && testHistory) verifyHistory(capture, frames);
            if (frames == 2) fly.eye.z -= 0.2f;
            if (frames == 4) fly.eye.z += 0.2f;
        }
        if (options.smoke && options.column)
            column.testFrame(frames, *scene, inset.handle() ? renderer->sceneStats(inset.handle()) : renderer->sceneStats(),
                             fly.view(time), renderer->info().rays == cosmic::RayMode::Off);
        if (options.smoke && luminance) {
            if (frames == 3) renderer->resetDisplayPass();
            if (frames == 5) applyDisplay();
            if (frames == 12) {
                auto expectRejection = [&](cosmic::DisplayPass pass) {
                    try {
                        renderer->setDisplayPass(pass);
                        throw std::runtime_error("Accepted incompatible display pass");
                    } catch (const std::invalid_argument& error) {
                        std::cout << "Rejected test pass: " << error.what() << '\n';
                    }
                };
                expectRejection({"sandbox.wrongVersion", luminancePS, 2});
                expectRejection({"sandbox.wrongStage", studioVS});
                expectRejection({"sandbox.wrongBindings", cosmic::standard::shaders({}).fragment});
            }
        }
        // Exercise the transition between continuous animation and a
        // paused shot, including resolution of stochastic lamp history.
        if (testWind) {
            if (frames == 12) paused = true;
            if (frames == 16) paused = false;
        }
        if (options.smoke && frames == 8) {
            if (window) {
                if (!SDL_SetWindowSize(window,960,600) || !SDL_SyncWindow(window))
                    throw std::runtime_error(SDL_GetError());
                int width{}, height{};
                if (!SDL_GetWindowSize(window,&width,&height) || width != 960 || height != 600)
                    throw std::runtime_error("Window did not resize");
                renderer->resize();
            } else {
                output = {960,600};
                renderer->resize(output);
            }
            camera.yaw = 0.5f;
            fly.eye += fly.direction() * 0.55f;
            fly.yaw -= 0.14f;
        }
        return cosmic::FrameResult::Complete;
    };
    const auto runStats = app.run(hooks);
    if (options.renderer.diagnostics) app.report(std::cout,runStats);
    const auto frames = runStats.frames;
    if (automated && options.pick) {
        renderer->waitIdle();
        if (!inspect()) throw std::runtime_error("Missing selection result");
    }
    if (options.benchmark) {
        renderer->waitIdle();
        const auto completed = std::chrono::duration<double,std::milli>(Clock::now()-benchmarkStart).count();
        std::cout << "Complete run through GPU drain " << completed << " ms, mean " << completed/frames << " ms/frame\n";
        if (config.presentTiming) timing.collectPresentation(*renderer,true);
        if (!soak) timing.report(options.benchmarkFile,options.offscreen);
    }
    if (options.textureBudgetMiB) {
        const auto s = renderer->textureStats();
        std::cout << "Texture pool: " << s.resident << '/' << s.layers << " resident, capacity " << s.capacity
                  << ", pinned " << s.pinned << ", missing " << s.missing << ", promotions " << s.promotions
                  << ", evictions " << s.evictions << ", cancelled " << s.cancelled << ", failed " << s.failed
                  << ", uploaded " << s.bytesUploaded/1048576. << " MiB, tail " << s.fallbackBytes/1048576.
                  << " MiB, detail " << s.detailBytes/1048576. << " MiB\n";
        if (s.halfSlots)
            std::cout << "Texture mip 1: " << s.halfResident << " resident, capacity " << s.halfCapacity
                      << ", selected " << s.halfWanted << ", upgrades " << s.upgrades << ", downgrades " << s.downgrades
                      << ", pool " << s.halfBytes/1048576. << " MiB, copied " << s.bytesCopied/1048576.
                      << " MiB, weight " << s.halfWeight << ", previews " << s.previews << '\n';
        if (s.encoding == cosmic::TextureEncoding::BC7)
            std::cout << "BC7 texture detail, exact opacity " << s.coverageBytes/1048576. << " MiB\n";
        if (s.feedback)
            std::cout << "Texture feedback: " << s.feedbackViews << " views, " << s.feedbackSamples
                      << " samples, visible weight " << s.visibleWeight << ", resident " << s.residentWeight << '\n';
        if (s.failed) std::cerr << "Texture fallback: " << s.lastError << '\n';
    }
    if (options.benchmark || options.renderer.profile)
        cosmic::diagnostics::Benchmark::reportMemory(renderer->memoryStats(), options.renderer.profile);
    if (options.smoke && options.capture && !testVelocity && !testHistory) {
        verifyCapture(options.capture, window, options);
        if (options.column) ColumnDemo::verify(options.capture);
    }
    if (options.renderer.diagnostics) {
        const auto info = renderer->info();
        if (info.diagnosticCheckpoints && !info.checkpointCount)
            throw std::runtime_error("No checkpoint markers recorded");
        std::cout << "Queue checkpoints recorded " << info.checkpointCount << '\n';
    }
    if (options.offscreen && (!renderer->info().offscreen || renderer->info().surfaceRevision))
        throw std::runtime_error("Offscreen capture created a presentation surface");
    std::cout << (options.offscreen ? "Rendered offscreen " : "Presented ") << frames << " frames\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        auto options = parse(argc, argv);
        if (options.persistPipelines && options.renderer.pipelineCacheDirectory.empty()) {
            if (auto base = SDL_GetBasePath())
                options.renderer.pipelineCacheDirectory = cosmic::pathFromUtf8(base) / "PipelineCache";
        }
        cosmic::diagnostics::runWithTrace(options.traceFile,[&] { run(options); });
        if (options.renderer.validate) {
            const auto errors = cosmic::Renderer::validationErrors();
            std::cout << "Validation errors: " << errors << '\n';
            if (errors)
                return 1;
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Cosmic: " << e.what() << '\n';
        return 1;
    }
}

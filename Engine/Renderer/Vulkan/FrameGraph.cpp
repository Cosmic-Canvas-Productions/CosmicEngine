#include "FrameGraph.hpp"
#include "TargetBatch.hpp"
#include <algorithm>
#include <stdexcept>
#include <string_view>

namespace cosmic::vk {
using rg::Access;
using rg::Kind;

FrameGraph::FrameGraph(Sun sun, bool msaa, Capture capture, Visibility visibility, RenderPath path, AmbientMode ambient,
                       FrameFeatures features)
    : deferred(path != RenderPath::Forward), reference(features.pathTrace), denoise(features.filterLighting),
      taa(features.temporalAA), upscale(features.upscale), defocus(features.defocus), motion(features.motion),
      grouped(features.grouped), effect(features.frameEffect), withParticles(features.particles),
      withOpticalLayers(features.opticalLayers), quality(features.quality),
      volumeTile(features.volumeTile), aoMode(ambient), visibilityMode(visibility) {
    const bool rays = features.rays, cache = features.cache;
    if (features.textureFeedback && (path != RenderPath::Visibility || reference))
        throw std::invalid_argument("Texture feedback needs the visibility buffer");
    if (features.decalHistory && (!taa || !features.textureStreaming))
        throw std::invalid_argument("Local decal history needs temporal reconstruction and streamed textures");
    if (features.software && !rays) throw std::invalid_argument("Software traversal requires tracing");
    const auto worldRead = features.software ? Access::StorageRead : Access::RayRead;
    computeReference = reference && features.software;
    if (motion && reference) throw std::invalid_argument("A path camera samples its own shutter");
    if (defocus && reference) throw std::invalid_argument("A path camera samples its own aperture");
    const auto historyRead = computeReference ? Access::ShaderSample : Access::Sampled;
    if (volumeTile && (!deferred || reference)) throw std::invalid_argument("Froxel grid requires deferred raster lighting");
    if (features.meter && !features.optics) throw std::invalid_argument("Metering requires optics");
    if (features.localExposure && !features.optics) throw std::invalid_argument("Local exposure requires optics");
    if (features.captureLens && !features.optics)
        throw std::invalid_argument("Lens capture requires optics");
    if (upscale && !taa) throw std::invalid_argument("Temporal scaling requires temporal AA");
    if (taa && (!deferred || reference)) throw std::invalid_argument("Temporal AA requires a deferred raster view");
    if (features.splitLighting && !denoise) throw std::invalid_argument("Separate light sampling requires filtered GI");
    if (grouped && (!features.splitLighting || features.software))
        throw std::invalid_argument("Grouped ray queues require separate hardware GI and direct lighting");
    if (denoise && !cache) throw std::invalid_argument("Lighting filter requires surface GI");
    if (!deferred && ambient != AmbientMode::Off)
        throw std::invalid_argument("GTAO requires deferred rendering");
    if (reference && (!rays || !deferred || sun != Sun::Absent || indirect() || ambient != AmbientMode::Off))
        throw std::invalid_argument("Path tracing requires a ray scene without raster passes");
    if (sun == Sun::Traced && (!deferred || !rays))
        throw std::invalid_argument("Traced sunlight requires a deferred ray scene");
    const bool shadowMap = sun != Sun::Absent && sun != Sun::Traced;
    if (path == RenderPath::Automatic || (deferred && (msaa || (!reference && sun == Sun::Absent))))
        throw std::invalid_argument("Deferred rendering requires a single-sample textured scene and a resolved path");
    rg::Graph graph;
    auto bind = [&](Slot slot, rg::Graph::Resource resource) {
        slots.push_back(slot);
        return resource;
    };
    auto pass = [&](Command command, const char* name) {
        commands.push_back(command);
        // Publishing a camera texture is a graph output even on a
        // frame with no capture, readback or presentation.
        return graph.pass(name,features.offscreen && command == Command::Finish);
    };

    // Single-queue prologue. Geometry is persistent across plans and
    // submissions. The stream owns its transfer and cross-frame barriers.
    if (features.deformation) {
        commands.push_back(Command::UploadPose);
        graph.pass("cosmic.uploadPose",true);
    }

    // The atmosphere subpass owns the transient dependencies of its LUTs
    // and the layout of its reflection cube. Publish its SH buffer here as
    // the dependency shared by every consumer of the complete sky.
    rg::Graph::Resource sky;
    if (features.atmosphere) {
        const auto lighting = bind(Slot::Sky,graph.external("Atmosphere harmonics",Kind::Buffer,Access::StorageRead));
        sky = graph.write(pass(Command::Atmosphere,"cosmic.atmosphere"),lighting,Access::ComputeWrite);
    }
    const auto skyReader = [&](auto p) {
        if (features.atmosphere) graph.read(p,sky,Access::StorageRead);
    };
    const auto shadowReader = (volumeTile && !rays) || features.voxelLighting ? Access::ShaderSample : Access::Sampled;
    rg::Graph::Resource shadow;
    if (shadowMap) {
        shadow = bind(Slot::Shadow, graph.external("Sun depth", Kind::Depth,
            sun == Sun::Build ? Access::Undefined : shadowReader));
        if (sun == Sun::Build || sun == Sun::Refresh)
            shadow = graph.write(pass(Command::Shadow, "cosmic.sun"), shadow, Access::DepthWrite);
    }

    rg::Graph::Resource voxels;
    if (sun == Sun::Relight && !features.voxelLighting)
        throw std::invalid_argument("Relighting needs a voxel field");
    if (features.voxelLighting) {
        if (!shadowMap) throw std::invalid_argument("Voxel lighting needs raster shadows");
        if (cache) throw std::invalid_argument("Voxel lighting and surface cache are mutually exclusive");
        voxels = bind(Slot::Voxels,graph.external("Voxel irradiance",Kind::Buffer,Access::StorageRead));
        if (sun == Sun::Build || sun == Sun::Refresh) {
            const auto update = pass(Command::Voxelize,"cosmic.voxelize");
            voxels = graph.write(update,voxels,Access::ComputeReadWrite);
        }
        if (sun != Sun::Cached) {
            const auto integrate = pass(Command::VoxelLighting,"cosmic.voxelLighting");
            graph.read(integrate,shadow,shadowReader);
            voxels = graph.write(integrate,voxels,Access::ComputeReadWrite);
        }
    }

    rg::Graph::Resource world;
    if (rays) {
        if (!deferred) throw std::invalid_argument("Tracing requires deferred rendering");
        // Software trees are ordinary buffers. Immutable uploads have a
        // transfer barrier and CPU instance writes precede queue submission.
        world = bind(Slot::RayWorld, graph.external("Ray scene", Kind::Buffer,
                     features.software ? Access::StorageRead : Access::Undefined));
        if (!features.software)
            world = graph.write(pass(Command::RayScene, "cosmic.rayScene"), world, Access::AccelerationBuild);
    }

    rg::Graph::Resource surfaces, radiance, medium;
    if (features.sharedTransport && !cache) throw std::invalid_argument("Shared transport requires a surface cache");
    if (features.surfaceLookup && !cache) throw std::invalid_argument("Surface lookup requires a surface cache");
    if (cache && (!rays || reference)) throw std::invalid_argument("Surface cache requires real-time tracing");
    if (features.sharedTransport) {
        surfaces = bind(Slot::Surfaces,graph.external("Surface attributes",Kind::Buffer,Access::StorageRead));
        radiance = bind(Slot::Radiance,graph.external("Outgoing light",Kind::Buffer,Access::StorageRead));
        if (volumeTile) medium = bind(Slot::Medium,graph.external("Medium probes",Kind::Buffer,Access::StorageRead));
    } else if (cache) {
        auto captureCards = pass(Command::SurfaceCapture, "cosmic.surfaceCapture");
        graph.read(captureCards, world, worldRead);
        surfaces = graph.write(captureCards, bind(Slot::Surfaces, graph.external("Surface attributes",
                               Kind::Buffer, Access::StorageRead)),
                               (features.deformation || features.atmosphere) ? Access::ComputeReadWrite : Access::ComputeWrite);
        radiance = bind(Slot::Radiance, graph.external("Outgoing light", Kind::Buffer, Access::StorageRead));
        // Motion selection borrows the outgoing sample words until the
        // bounce pass replaces them. Medium transport reads the other slot.
        if (features.deformation && !features.software)
            radiance = graph.write(captureCards, radiance, Access::ComputeReadWrite);
        auto previous = bind(Slot::PreviousRadiance, graph.external("Last outgoing light",
                             Kind::Buffer, Access::StorageRead));
        if (volumeTile) {
            auto probes = pass(Command::MediumTransport, "cosmic.mediumTransport");
            skyReader(probes);
            graph.read(probes, world, worldRead);
            graph.read(probes, surfaces, Access::StorageRead);
            graph.read(probes, previous, Access::StorageRead);
            medium = graph.write(probes, bind(Slot::Medium, graph.external("Medium probes",
                                 Kind::Buffer, Access::StorageRead)), Access::ComputeReadWrite);
        }
        const auto bounce = [&](auto stage, Access output) {
            skyReader(stage);
            if (volumeTile) graph.read(stage, medium, Access::StorageRead);
            graph.read(stage, world, worldRead);
            graph.read(stage, surfaces, Access::StorageRead);
            graph.read(stage, previous, Access::StorageRead);
            radiance = graph.write(stage, radiance, output);
        };
        // The lookup writes either a completed sample or a pending marker
        // into this iteration's output. Order all lookup batches before
        // resolving pending samples, keeping last iteration's input intact.
        // The same lookup pipeline also consumes completed incident
        // light during transport, so its storage binding is read/write.
        if (features.surfaceLookup)
            bounce(pass(Command::SurfaceLookup, "cosmic.surfaceLookup"), Access::ComputeReadWrite);
        bounce(pass(Command::SurfaceTransport, "cosmic.surfaceTransport"),
               features.surfaceLookup ? Access::ComputeReadWrite : Access::ComputeWrite);
    }

    // The camera cull never feeds the sun pass. Its cached depth must include
    // off-camera occluders, even on a frame with no visible camera geometry.
    rg::Graph::Resource indirectCommands;
    if (indirect()) {
        indirectCommands = bind(Slot::Commands, graph.external("Camera commands", Kind::Buffer, Access::Undefined));
        indirectCommands = graph.write(pass(Command::Cull, "cosmic.cull"), indirectCommands, Access::ComputeWrite);
    }

    rg::Graph::Resource hdr, depth, scaleState;
    std::array<rg::Graph::Resource, gbufferFormats.size()> surface{};
    if (reference) {
        const auto trace = pass(Command::TracePaths, "cosmic.pathTrace");
        skyReader(trace);
        graph.read(trace, world, worldRead);
        graph.read(trace, bind(Slot::PreviousReference,
                   graph.external("Previous reference", Kind::Color, historyRead)), historyRead);
        hdr = graph.write(trace, bind(Slot::Hdr, graph.external("Reference HDR", Kind::Color, historyRead)),
                          computeReference ? Access::StorageImageWrite : Access::ColorWrite);
    } else {
        hdr = bind(Slot::Hdr, graph.transient("Scene HDR", Kind::Color));
        depth = bind(Slot::Depth, graph.transient("Scene depth", Kind::Depth));
    }
    rg::Graph::Resource demand;
    if (!reference && deferred) {
        const bool ids = path == RenderPath::Visibility;
        auto raster = ids ? pass(Command::Visibility, "cosmic.visibility") : pass(Command::GBuffer, "cosmic.gbuffer");
        if (indirect()) graph.read(raster, indirectCommands, Access::IndirectRead);
        depth = graph.write(raster, depth, Access::DepthWrite);
        auto writer = raster;
        if (ids) {
            auto hits = bind(Slot::Ids, graph.transient("Packet and triangle", Kind::Color));
            hits = graph.write(raster, hits, Access::ColorWrite);
            writer = pass(Command::Resolve, "cosmic.resolve");
            graph.read(writer,hits,features.textureFeedback ? Access::ShaderSample : Access::Sampled);
            if (features.textureFeedback) {
                auto sample = pass(Command::TextureFeedback,"cosmic.textureFeedback");
                graph.read(sample,hits,Access::ShaderSample);
                auto result = bind(Slot::TextureFeedback,graph.external("Texture demand",Kind::Buffer,Access::Undefined));
                demand = graph.write(sample,result,Access::ComputeWrite);
            }
        }
        constexpr std::array names{"Base", "Normal", "Surface", "Velocity", "Emission and occlusion",
                                   "Specular reflectance", "Clearcoat", "Optical layers"};
        static_assert(names.size() == surface.size());
        for (auto slot : {Slot::Base, Slot::Normal, Slot::Surface, Slot::Velocity, Slot::Emission, Slot::Reflectance, Slot::Clearcoat, Slot::OpticalLayers}) {
            if (slot==Slot::Clearcoat && !(features.clearcoat || withOpticalLayers)) continue;
            if (slot==Slot::OpticalLayers && !withOpticalLayers) continue;
            auto image = bind(slot, graph.transient(names[channel(slot)], Kind::Color));
            surface[channel(slot)] = graph.write(writer, image, Access::ColorWrite);
        }

        rg::Graph::Resource visibilityTerm;
        if (ambient != AmbientMode::Off) {
            auto reduce = pass(Command::DepthPyramid, "cosmic.depthPyramid");
            graph.read(reduce, depth, Access::DepthReadSampled);
            auto pyramid = graph.write(reduce, bind(Slot::Pyramid, graph.transient("Depth pyramid", Kind::Color)),
                                       Access::ColorWrite);
            auto horizons = pass(Command::Horizons, "cosmic.gtao");
            auto filter = pass(Command::Spatial, "cosmic.gtaoSpatial");
            for (auto p : {horizons, filter}) {
                graph.read(p, pyramid, Access::Sampled);
                graph.read(p, surface[channel(Slot::Normal)], Access::Sampled);
            }
            auto raw = graph.write(horizons, bind(Slot::RawAO, graph.transient("Raw GTAO", Kind::Color)),
                                   Access::ColorWrite);
            graph.read(filter, raw, Access::Sampled);
            visibilityTerm = graph.write(filter, bind(Slot::SpatialAO, graph.transient("Spatial GTAO", Kind::Color)),
                                         Access::ColorWrite);
            if (ambient == AmbientMode::Temporal) {
                auto temporal = pass(Command::Temporal, "cosmic.gtaoTemporal");
                graph.read(temporal, visibilityTerm, Access::Sampled);
                graph.read(temporal, depth, Access::DepthReadSampled);
                graph.read(temporal, surface[channel(Slot::Normal)], Access::Sampled);
                graph.read(temporal, surface[channel(Slot::Velocity)], Access::Sampled);
                // Each history is read by the next frame before its slot is reused.
                graph.read(temporal, bind(Slot::PreviousAO, graph.external("Previous GTAO", Kind::Color, Access::Sampled)),
                           Access::Sampled);
                auto history = bind(Slot::HistoryAO, graph.external("GTAO history", Kind::Color, Access::Sampled));
                visibilityTerm = graph.write(temporal, history, Access::ColorWrite);
            }
        }
        std::array<rg::Graph::Resource, 3> raw, filtered;
        std::array<rg::Graph::Resource, 4> history;
        rg::Graph::Resource priorSun;
        if (denoise) {
            const auto gather = pass(Command::Gather, "cosmic.gather");
            const auto direct = features.splitLighting ? pass(Command::DirectLight, "cosmic.directLight") : gather;
            const auto inputs = [&](auto p) {
                skyReader(p);
                graph.read(p, world, worldRead);
                graph.read(p, depth, Access::DepthReadSampled);
                for (auto channel : {Slot::Normal, Slot::Base, Slot::Surface, Slot::Reflectance})
                    graph.read(p, surface[FrameGraph::channel(channel)], Access::Sampled);
                if (features.clearcoat || withOpticalLayers) graph.read(p,surface[channel(Slot::Clearcoat)],Access::Sampled);
                if (withOpticalLayers) graph.read(p,surface[channel(Slot::OpticalLayers)],Access::Sampled);
            };
            inputs(gather);
            // Rigid motion raises the adaptive budget for short histories.
            graph.read(gather, surface[channel(Slot::Velocity)], Access::Sampled);
            if (features.splitLighting) {
                inputs(direct);
                graph.read(direct, surface[channel(Slot::Velocity)], Access::Sampled);
            }
            if (volumeTile) graph.read(gather, medium, Access::StorageRead);
            graph.read(gather, surfaces, Access::StorageRead);
            graph.read(gather, radiance, Access::StorageRead);

            const char* signals[] = {"diffuse", "specular", "local and sun", "geometry"};
            for (size_t i = 0; i < raw.size(); ++i) {
                const auto target = bind(Slot(size_t(Slot::RawDiffuse)+i),
                    graph.transient(std::string("Sampled ") + signals[i], Kind::Color));
                const auto access = grouped && i < 2 ? Access::StorageImageWrite : Access::ColorWrite;
                raw[i] = graph.write(i == 2 ? direct : gather,target,access);
                filtered[i] = bind(Slot(size_t(Slot::FilterDiffuse)+i),
                    graph.transient(std::string("Filtered ") + signals[i], Kind::Color));
            }
            const auto temporal = pass(Command::ReprojectLight, "cosmic.lightHistory");
            for (auto signal : raw) graph.read(temporal, signal, Access::Sampled);
            graph.read(temporal, depth, Access::DepthReadSampled);
            for (auto slot : {Slot::Base, Slot::Normal, Slot::Surface, Slot::Velocity})
                graph.read(temporal, surface[channel(slot)], Access::Sampled);
            for (size_t i = 0; i < history.size(); ++i) {
                const auto prior = bind(Slot(size_t(Slot::PriorDiffuse)+i),
                    graph.external(std::string("Previous ") + signals[i], Kind::Color, Access::Sampled));
                // The indirect shader may consult previous diffuse moments
                // and surface confidence. Fixed quality uses the same SPIR-V.
                if (i == 0 || i == 3) graph.read(gather, prior, Access::Sampled);
                // Disocclusions invalidate the per-pixel shadow prediction.
                if (i == 3 && features.splitLighting) graph.read(direct, prior, Access::Sampled);
                // Predict the current solar ray count from the prior penumbra.
                if (i == 2) {
                    priorSun = prior;
                    graph.read(direct, prior, Access::Sampled);
                }
                graph.read(temporal, prior, Access::Sampled);
                const auto next = bind(Slot(size_t(Slot::LightDiffuse)+i),
                    graph.external(std::string("Accumulated ") + signals[i], Kind::Color, Access::Sampled));
                history[i] = graph.write(temporal, next, Access::ColorWrite);
            }

            // Recycle the noisy images as ping-pong targets after reprojection.
            auto wavelet = [&](Command command, const char* name, auto& input, auto& output, size_t count) {
                const auto stage = pass(command, name);
                graph.read(stage, history[3], Access::Sampled);
                graph.read(stage, surface[channel(Slot::Normal)], Access::Sampled);
                graph.read(stage, surface[channel(Slot::Surface)], Access::Sampled);
                if (ambient != AmbientMode::Off) graph.read(stage, visibilityTerm, Access::Sampled);
                for (size_t i = 0; i < count; ++i) {
                    graph.read(stage, input[i], Access::Sampled);
                    output[i] = graph.write(stage, output[i], Access::ColorWrite);
                }
            };
            wavelet(Command::Blur1, "cosmic.lightFilter.1", history, filtered, 3);
            wavelet(Command::Blur2, "cosmic.lightFilter.2", filtered, raw, 2);
            wavelet(Command::Blur4, "cosmic.lightFilter.4", raw, filtered, 2);
            wavelet(Command::Blur8, "cosmic.lightFilter.8", filtered, raw, 2);
        }
        auto light = pass(Command::Lighting, "cosmic.lighting");
        skyReader(light);
        if (denoise) {
            graph.read(light, raw[0], Access::Sampled);
            graph.read(light, raw[1], Access::Sampled);
            graph.read(light, filtered[2], Access::Sampled);
            graph.read(light, history[3], Access::Sampled);
        }
        if (shadowMap) graph.read(light, shadow, shadowReader);
        if (features.voxelLighting) graph.read(light,voxels,Access::StorageRead);
        if (rays) graph.read(light, world, worldRead);
        if (cache && volumeTile) graph.read(light, medium, Access::StorageRead);
        if (cache) {
            graph.read(light, surfaces, Access::StorageRead);
            graph.read(light, radiance, Access::StorageRead);
        }
        graph.read(light, depth, Access::DepthReadSampled);
        for (size_t i=0;i<surface.size();++i)
            if (i<channel(Slot::Clearcoat) || (i==channel(Slot::Clearcoat) && features.clearcoat) || withOpticalLayers)
                graph.read(light,surface[i],Access::Sampled);
        if (ambient != AmbientMode::Off) graph.read(light, visibilityTerm, Access::Sampled);
        // Forward overlays share the HDR target and test against read-only camera depth.
        if (indirect()) graph.read(light, indirectCommands, Access::IndirectRead);
        hdr = graph.write(light, hdr, Access::ColorWrite);
        if (volumeTile) {
            // The first plane holds column bounds only until scattering has
            // consumed them. The integration pass replaces the full image.
            const auto bounds = pass(Command::FogBounds, "cosmic.fogBounds");
            graph.read(bounds, hdr, Access::ShaderSample);
            auto limits = graph.write(bounds, bind(Slot::Integrated,
                graph.transient("Integrated radiance and transmission", Kind::Color)), Access::StorageImageWrite);
            const auto inject = pass(Command::Scatter, "cosmic.fogLight");
            graph.read(inject, limits, Access::ShaderSample);
            skyReader(inject);
            if (rays) graph.read(inject, world, worldRead);
            else graph.read(inject, shadow, shadowReader);
            // Traced fog samples its own phase direction and occlusion.
            if (features.voxelLighting && !rays) graph.read(inject,voxels,Access::StorageRead);
            if (cache) {
                graph.read(inject, surfaces, Access::StorageRead);
                graph.read(inject, medium, Access::StorageRead);
                graph.read(inject, radiance, Access::StorageRead);
            }
            graph.read(inject, bind(Slot::PreviousScattering, graph.external("Previous in-scattering",
                       Kind::Color, Access::ShaderSample)), Access::ShaderSample);
            auto scatter = graph.write(inject, bind(Slot::Scattering,
                graph.external("In-scattering", Kind::Color, Access::ShaderSample)), Access::StorageImageWrite);
            auto accumulate = pass(Command::Integrate, "cosmic.fogIntegrate");
            graph.read(accumulate, scatter, Access::ShaderSample);
            auto integral = graph.write(accumulate, limits, Access::StorageImageWrite);
            auto apply = pass(Command::ApplyFog, "cosmic.fogComposite");
            graph.read(apply, integral, Access::Sampled);
            graph.read(apply, hdr, Access::Sampled);
            hdr = graph.write(apply, bind(Slot::Fogged, graph.transient("HDR through fog", Kind::Color)), Access::ColorWrite);
        }
        if (taa) {
            rg::Graph::Resource decalAge;
            if (features.decalHistory) {
                const auto mark = pass(Command::DecalHistory,"cosmic.decalHistory");
                graph.read(mark,depth,Access::DepthReadSampled);
                decalAge = graph.write(mark,bind(Slot::DecalAge,graph.transient("Decal age",Kind::Color)),Access::ColorWrite);
            }
            const auto resolveAA = pass(Command::Antialias, upscale ? "cosmic.temporalScale" : "cosmic.temporalAA");
            if (features.decalHistory) graph.read(resolveAA,decalAge,Access::Sampled);
            if (upscale) {
                graph.read(resolveAA, bind(Slot::PriorState, graph.external("Previous sample weights",
                           Kind::Color, Access::Sampled)), Access::Sampled);
                scaleState = graph.write(resolveAA,bind(Slot::ScaleState,graph.external("Current sample weights",
                                         Kind::Color,Access::Sampled)),Access::ColorWrite);
            }
            if (denoise) {
                graph.read(resolveAA, history[2], Access::Sampled);
                graph.read(resolveAA, priorSun, Access::Sampled);
            }
            graph.read(resolveAA, hdr, Access::Sampled);
            graph.read(resolveAA, depth, Access::DepthReadSampled);
            graph.read(resolveAA, surface[channel(Slot::Velocity)], Access::Sampled);
            graph.read(resolveAA, bind(Slot::PriorResolved, graph.external("Previous HDR",
                       Kind::Color, Access::Sampled)), Access::Sampled);
            hdr = graph.write(resolveAA, bind(Slot::Resolved, graph.external("Antialiased HDR",
                              Kind::Color, Access::Sampled)), Access::ColorWrite);
        }
    } else if (!reference) {
        auto scene = pass(Command::Scene, "cosmic.forward");
        skyReader(scene);
        if (indirect()) graph.read(scene, indirectCommands, Access::IndirectRead);
        if (shadowMap) graph.read(scene, shadow, shadowReader);
        if (features.voxelLighting) graph.read(scene,voxels,Access::StorageRead);
        hdr = graph.write(scene, hdr, Access::ColorWrite);
        (void)graph.write(scene, depth, Access::DepthWrite);
        if (msaa) {
            auto color = bind(Slot::Msaa, graph.transient("Multisample color", Kind::Color));
            (void)graph.write(scene, color, Access::ColorWrite);
        }
    }

    if (withParticles) {
        auto buffer=bind(Slot::ParticleBuffer,graph.external("Particle sprites",Kind::Buffer,Access::Undefined));
        buffer=graph.write(pass(Command::ParticleMotion,"cosmic.particleMotion"),buffer,Access::ComputeWrite);
        auto draw=pass(Command::ParticleDraw,"cosmic.particleDraw");
        graph.read(draw,buffer,Access::StorageRead);
        graph.read(draw,hdr,historyRead);
        auto layer=graph.write(draw,bind(Slot::ParticleLayer,graph.transient("Particle radiance",Kind::Color)),Access::ColorWrite);
        auto compose=pass(Command::ParticleResolve,"cosmic.particleResolve");
        graph.read(compose,layer,Access::Sampled);
        graph.read(compose,hdr,historyRead);
        hdr=graph.write(compose,bind(Slot::ParticleScene,graph.transient("Scene with particles",Kind::Color)),Access::ColorWrite);
    }

    if (defocus) {
        auto reduce = pass(Command::PupilBounds,"cosmic.defocusBounds");
        graph.read(reduce,hdr,Access::RasterSample);
        auto ranges = graph.write(reduce,bind(Slot::PupilRanges,graph.transient("Signed blur bounds",Kind::Color)),
                                  Access::ColorWrite);
        auto layer = [&](Command command, const char* name, Slot slot) {
            const auto distribute = pass(command,name);
            graph.read(distribute,hdr,Access::RasterSample);
            graph.read(distribute,ranges,Access::RasterSample);
            return graph.write(distribute,bind(slot,graph.transient(name,Kind::Color)),Access::ColorWrite);
        };
        auto front = layer(Command::PupilNear,"cosmic.defocusNear",Slot::NearBlur);
        auto back = layer(Command::PupilFar,"cosmic.defocusFar",Slot::FarBlur);
        const auto combine = pass(Command::PupilResolve,"cosmic.defocus");
        graph.read(combine,hdr,Access::RasterSample);
        graph.read(combine,front,Access::Sampled);
        graph.read(combine,back,Access::Sampled);
        hdr = graph.write(combine,bind(Slot::Defocused,graph.transient("Finite aperture",Kind::Color)),Access::ColorWrite);
    }

    if (motion) {
        const auto reduce = pass(Command::MotionBounds,"cosmic.motionTiles");
        graph.read(reduce,hdr,Access::Sampled);
        if (deferred) graph.read(reduce,surface[channel(Slot::Velocity)],Access::Sampled);
        auto tiles = graph.write(reduce,bind(Slot::MotionTiles,graph.transient("Tile motion",Kind::Color)),Access::ColorWrite);
        const auto expand = pass(Command::MotionDilate,"cosmic.motionNeighborhood");
        graph.read(expand,tiles,Access::Sampled);
        auto neighbors = graph.write(expand,bind(Slot::MotionArea,graph.transient("Swept motion",Kind::Color)),
                                     Access::ColorWrite);
        const auto integrate = pass(Command::MotionResolve,"cosmic.motionBlur");
        graph.read(integrate,hdr,Access::Sampled);
        graph.read(integrate,neighbors,Access::Sampled);
        if (deferred) graph.read(integrate,surface[channel(Slot::Velocity)],Access::Sampled);
        hdr = graph.write(integrate,bind(Slot::MotionResult,graph.transient("Shutter exposure",Kind::Color)),Access::ColorWrite);
    }

    rg::Graph::Resource stats;
    if (inspect()) {
        auto copy = pass(Command::Inspect, "cosmic.visibilityReadback");
        graph.read(copy, indirectCommands, Access::CopySource);
        stats = bind(Slot::VisibilityReadback, graph.external("Visibility results", Kind::Buffer, Access::Undefined));
        stats = graph.write(copy, stats, Access::CopyDestination);
    }

    // Selection owns two single-pixel images per frame slot. They are
    // independent of the G-buffer, output resolution and history lifetimes.
    rg::Graph::Resource selection;
    if (features.picking) {
        auto pick = pass(Command::Pick,"cosmic.pick");
        auto ids = bind(Slot::PickIds,graph.external("Selection IDs",Kind::Color,Access::Undefined));
        auto z = bind(Slot::PickDepth,graph.external("Selection depth",Kind::Depth,Access::Undefined));
        ids = graph.write(pick,ids,Access::ColorWrite);
        z = graph.write(pick,z,Access::DepthWrite);
        auto copy = pass(Command::CopyPick,"cosmic.pickReadback");
        graph.read(copy,ids,Access::CopySource);
        auto result = bind(Slot::PickReadback,graph.external("Selection result",Kind::Buffer,Access::Undefined));
        selection = graph.write(copy,result,Access::CopyDestination);
    }

    // The path accumulation and all reconstruction histories stay scene
    // linear. Optional optical readback includes the display lens.
    rg::Graph::Resource pixels;
    auto readback = [&] {
        auto copy = pass(Command::CaptureLinear, "cosmic.captureLinear");
        graph.read(copy, hdr, Access::CopySource);
        pixels = bind(Slot::Pixels, graph.external("Linear readback", Kind::Buffer, Access::Undefined));
        pixels = graph.write(copy, pixels, Access::CopyDestination);
    };
    if (capture == Capture::Linear && !features.captureLens) readback();
    rg::Graph::Resource exposure;
    if (features.meter) {
        auto histogram = bind(Slot::Histogram, graph.external("EV100 histogram", Kind::Buffer, Access::Undefined));
        histogram = graph.write(pass(Command::ResetMeter, "cosmic.resetMeter"), histogram, Access::ComputeWrite);
        auto measure = pass(Command::Meter, "cosmic.meter");
        graph.read(measure, hdr, Access::ShaderSample);
        histogram = graph.write(measure, histogram, Access::ComputeReadWrite);
        auto adapt = pass(Command::Adapt, "cosmic.eyeAdaptation");
        graph.read(adapt, histogram, Access::StorageRead);
        graph.read(adapt, bind(Slot::PreviousExposure, graph.external("Prior exposure",
                   Kind::Buffer, Access::StorageRead)), Access::StorageRead);
        exposure = graph.write(adapt, bind(Slot::Exposure, graph.external("Metered exposure",
                               Kind::Buffer, Access::StorageRead)), Access::ComputeWrite);
    }
    auto grid = hdr;
    if (features.localExposure) {
        firstGrid = commands.size();
        constexpr std::array names{"cosmic.localExposure.build", "cosmic.localExposure.horizontal",
                                   "cosmic.localExposure.vertical"};
        static_assert(names.size() == ExposureGridTargets::passes);
        for (uint32_t i = 0; i < names.size(); ++i) {
            auto filter = pass(Command::ExposureGrid, names[i]);
            graph.read(filter, grid, Access::ShaderSample);
            auto image = bind(Slot(uint32_t(Slot::GridBuild)+i), graph.transient(names[i], Kind::Color));
            grid = graph.write(filter, image, Access::StorageImageWrite);
        }
    }
    if (features.optics) {
        firstOptical = commands.size();
        constexpr auto count = OpticalTargets::passes;
        std::array<rg::Graph::Resource, count + 1> source{};
        source.back() = hdr;
        for (uint32_t i = 0; i < count; ++i) {
            const auto pair = OpticalTargets::sources(i);
            const auto name = i < OpticalTargets::levels ? "cosmic.bloomReduce." + std::to_string(i) :
                              i+1 == count ? std::string("cosmic.lens") :
                              "cosmic.bloomExpand." + std::to_string(pair[1]);
            auto filter = pass(Command::Optical, name.c_str());
            for (size_t j = 0; j < pair.size(); ++j) {
                if (j && pair[j] == pair[0]) continue;
                graph.read(filter, source[pair[j]], pair[j] == count &&
                           (features.meter || features.localExposure || computeReference) ? Access::ShaderSample : Access::Sampled);
            }
            if (i+1 == count && features.localExposure) graph.read(filter, grid, Access::Sampled);
            if (i+1 == count && features.meter) graph.read(filter, exposure, Access::StorageRead);
            auto image = bind(Slot(uint32_t(Slot::LensFirst) + i), graph.transient(name + " HDR", Kind::Color));
            source[i] = graph.write(filter, image, Access::ColorWrite);
        }
        hdr = source[count-1];
    }
    if (capture == Capture::Linear && features.captureLens) readback();
    const auto sensorAccess = computeReference && !features.optics ? Access::ShaderSample : Access::Sampled;
    if (effect) {
        auto filter = pass(Command::FrameEffect, "cosmic.framePass");
        graph.read(filter, hdr, sensorAccess);
        graph.read(filter, bind(Slot::PriorEffect, graph.external("Previous frame pass", Kind::Color, Access::Sampled)),
                   Access::Sampled);
        hdr = graph.write(filter, bind(Slot::Effect, graph.external("Frame pass", Kind::Color, Access::Sampled)),
                          Access::ColorWrite);
    }
    auto display = pass(Command::Display, "cosmic.display");
    graph.read(display, hdr, effect ? Access::Sampled : sensorAccess);
    auto output = bind(Slot::Output, features.offscreen ?
        graph.external("Viewport output", Kind::Color, Access::Sampled) :
        graph.external("Swapchain", Kind::BackBuffer, Access::Acquired));
    output = graph.write(display, output, Access::ColorWrite);

    if (capture == Capture::Display) {
        auto copy = pass(Command::Capture, "cosmic.capture");
        graph.read(copy, output, Access::CopySource);
        pixels = bind(Slot::Pixels, graph.external("PNG readback", Kind::Buffer, Access::Undefined));
        pixels = graph.write(copy, pixels, Access::CopyDestination);
    }
    // The streamer tracks per-layer and per-mip transitions itself. Keep
    // this epilogue in the timed plan. Only the last camera can transfer
    // data, after all readers of the old material mapping.
    if (features.textureStreaming) {
        commands.push_back(Command::TextureUpload);
        graph.pass("cosmic.textureUpload",true);
    }
    auto finish = pass(Command::Finish, features.offscreen ? "cosmic.publish" : "cosmic.present");
    graph.read(finish, output, features.offscreen ? Access::Sampled : Access::Present);
    if (upscale) graph.read(finish, scaleState, Access::Sampled);
    if (capture != Capture::None) graph.read(finish, pixels, Access::HostRead);
    if (inspect()) graph.read(finish, stats, Access::HostRead);
    if (features.picking) graph.read(finish,selection,Access::HostRead);
    if (features.textureFeedback) graph.read(finish,demand,Access::HostRead);
    if (capture != Capture::None && features.meter) graph.read(finish, exposure, Access::HostRead);
    schedule = graph.compile();
    if (features.textureStreaming && (schedule.steps.size() < 2 ||
        command(schedule.steps[schedule.steps.size()-2]) != Command::TextureUpload))
        throw std::logic_error("Texture upload must follow all material readers");
    if (features.deformation && (schedule.steps.empty() || command(schedule.steps.front()) != Command::UploadPose))
        throw std::logic_error("Deformation must precede all geometry readers");
}

const Image& FrameGraph::attachment(Slot slot, const Targets& targets) {
    switch (slot) {
    case Slot::RawDiffuse: case Slot::RawSpecular: case Slot::RawDirect:
        return targets.light.raw[size_t(slot) - size_t(Slot::RawDiffuse)];
    case Slot::LightDiffuse: case Slot::LightSpecular: case Slot::LightDirect: case Slot::LightGuide:
        return targets.light.history[size_t(slot) - size_t(Slot::LightDiffuse)];
    case Slot::FilterDiffuse: case Slot::FilterSpecular: case Slot::FilterDirect:
        return targets.light.filtered[size_t(slot) - size_t(Slot::FilterDiffuse)];
    case Slot::Pyramid: return targets.ao.pyramid;
    case Slot::RawAO: return targets.ao.raw;
    case Slot::SpatialAO: return targets.ao.spatial;
    case Slot::HistoryAO: return targets.ao.history;
    case Slot::Scattering: return targets.volume.scattering;
    case Slot::Integrated: return targets.volume.integrated;
    case Slot::Fogged: return targets.volume.composite;
    case Slot::MotionTiles: return targets.motion.tiles;
    case Slot::MotionArea: return targets.motion.neighborhood;
    case Slot::MotionResult: return targets.motion.result;
    case Slot::PupilRanges: return targets.defocus.bounds;
    case Slot::NearBlur: return targets.defocus.foreground;
    case Slot::FarBlur: return targets.defocus.background;
    case Slot::Defocused: return targets.defocus.result;
    case Slot::GridBuild: case Slot::GridHorizontal: case Slot::GridVertical:
        return targets.optics.grid.volumes[size_t(slot) - size_t(Slot::GridBuild)];
    case Slot::Output: return targets.texture;
    case Slot::Resolved: return targets.resolved;
    case Slot::Effect: return targets.effect;
    case Slot::ParticleLayer: return targets.particleLayer;
    case Slot::ParticleScene: return targets.particleScene;
    case Slot::ScaleState: return targets.scaleState;
    case Slot::DecalAge: return targets.decalAge;
    case Slot::Hdr:    return targets.hdr;
    case Slot::Depth:  return targets.depth;
    case Slot::Msaa:   return targets.msaa;
    case Slot::Ids:    return targets.ids;
    case Slot::Base: case Slot::Normal: case Slot::Surface: case Slot::Velocity: case Slot::Emission: case Slot::Reflectance: case Slot::Clearcoat: case Slot::OpticalLayers:
        return targets.gbuffer[channel(slot)];
    default:
        if (slot < Slot::LensFirst || slot > Slot::LensLast) throw std::logic_error("Unbound graph image");
        return targets.optics.images[size_t(slot) - size_t(Slot::LensFirst)];
    }
}

uint64_t FrameGraph::targetMemory(VmaAllocator allocator, const Targets& targets, MemoryStats* details) const {
    uint64_t transient = 0;
    const auto account=[&](const Image& image,std::string_view name,bool history) {
        if (!image.allocation) throw std::logic_error("Missing allocation for " + std::string(name));
        if (!details && (history || image.sharedBytes)) return;
        VmaAllocationInfo info{};
        if (image.sharedBytes) info.size = image.sharedBytes;
        else {
            vmaGetAllocationInfo(allocator, image.allocation, &info);
            if (!history) transient += info.size;
        }
        if (!details) return;
        auto it = std::ranges::find(details->attachments, name, &AttachmentMemory::name);
        if (it == details->attachments.end()) {
            details->attachments.push_back({std::string(name), info.size, 1, history, image.sharedBytes != 0});
        } else {
            it->bytes += info.size;
            it->shared |= image.sharedBytes != 0;
            ++it->images;
        }
    };
    // The previous-frame bindings refer to the opposite slot's histories.
    // Swapchain and shadow images are owned outside the per-frame targets.
    for (size_t i = 0; i < slots.size(); ++i) {
        const auto slot = slots[i];
        const auto& resource = schedule.resources[i];
        if (resource.first == rg::unused || (resource.kind != Kind::Color && resource.kind != Kind::Depth)) continue;
        if ((slot >= Slot::PriorDiffuse && slot <= Slot::PriorGuide) || slot == Slot::PreviousAO ||
            slot == Slot::PreviousReference || slot == Slot::PreviousScattering || slot == Slot::PriorResolved ||
            slot == Slot::PriorEffect || slot == Slot::PriorState || slot == Slot::Shadow || slot == Slot::PickIds || slot == Slot::PickDepth) continue;
        account(attachment(slot,targets),resource.name,resource.imported);
    }
    // This private image lives between ordered draws within a single pass.
    if (targets.backdrop.handle) account(targets.backdrop,"Transmission backdrop",false);
    return transient;
}

void FrameGraph::allocate(Device& gpu, VkExtent2D extent, VkExtent2D output, std::array<Targets*,2> frames,
                          std::vector<VmaAllocation>& blocks, bool reuse, bool serial) const {
    // Offscreen hosts may serialize scratch access across consecutive
    // submissions. The ordinary path still packs each slot independently.
    const bool paired = reuse && serial;
    if (paired) {
        TargetBatch batch(gpu);
        describe(batch,extent,output,*frames[0],true,0);
        describe(batch,extent,output,*frames[1],true,schedule.steps.size());
        batch.allocate(blocks);
    } else {
        for (auto* frame : frames) {
            TargetBatch batch(gpu);
            describe(batch,extent,output,*frame,reuse,0);
            batch.allocate(blocks);
        }
    }
    for (auto* frame : frames) {
        frame->paired = paired && !blocks.empty();
        if (!prepareStorage(*frame)) throw std::logic_error("Overlapping transient image lifetimes");
    }
}

void FrameGraph::describe(TargetBatch& device, VkExtent2D extent, VkExtent2D output, Targets& targets,
                          bool reuse, size_t start) const {
    auto& gpu = device.gpu;
    if (denoise) targets.light.allocate(device,extent,grouped);
    if (volumeTile) targets.volume.allocate(device, extent, volumeTile);
    if (motion) targets.motion.allocate(device,output);
    if (defocus) targets.defocus.allocate(device,output,quality);
    if (withParticles) {
        device.image(targets.particleLayer,output,device.cameraFormat,
                     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,VK_SAMPLE_COUNT_1_BIT);
        device.image(targets.particleScene,output,device.cameraFormat,
                     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                     VK_SAMPLE_COUNT_1_BIT);
    }
    if (firstGrid != rg::unused) targets.optics.grid.allocate(device, output);
    if (firstOptical != rg::unused) targets.optics.allocate(device, output);
    if (effect)
        device.image(targets.effect, output, device.cameraFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                     VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT);
    if (upscale)
        device.image(targets.scaleState, output, hdrFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                     VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT);
    if (taa)
        device.image(targets.resolved, output, device.cameraFormat, VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT);
    if (reference)
        device.image(targets.hdr, extent, referenceFormat, VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                     (computeReference ? VK_IMAGE_USAGE_STORAGE_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) |
                     VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT);
    // History stays live through the following slot's temporal read.
    if (aoMode == AmbientMode::Temporal)
        device.image(targets.ao.history, extent, hdrFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                     VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT);
    for (size_t i = 0; i < slots.size(); ++i) {
        const auto& resource = schedule.resources[i];
        if (resource.imported || resource.first == rg::unused) continue;
        if (slots[i] <= Slot::FilterDirect || slots[i] >= Slot::PreviousScattering) continue;
        switch (slots[i]) {
        case Slot::Pyramid:
            targets.ao.allocatePyramid(device, extent);
            break;
        case Slot::RawAO: case Slot::SpatialAO:
            device.image(slots[i] == Slot::RawAO ? targets.ao.raw : targets.ao.spatial, extent, ambientFormat,
                         VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT);
            break;
        case Slot::DecalAge:
            device.image(targets.decalAge, extent, decalAgeFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                         VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT);
            break;
        case Slot::Hdr:
            device.image(targets.hdr, extent, device.cameraFormat, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                         VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT);
            break;
        case Slot::Msaa:
            device.image(targets.msaa, extent, device.cameraFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, gpu.samples);
            break;
        case Slot::Depth:
            device.image(targets.depth, extent, gpu.depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                         (deferred ? VK_IMAGE_USAGE_SAMPLED_BIT : 0), gpu.samples);
            break;
        case Slot::Ids:
            device.image(targets.ids, extent, visibilityFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                         VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT);
            break;
        case Slot::Base: case Slot::Normal: case Slot::Surface: case Slot::Velocity: case Slot::Emission: case Slot::Reflectance: case Slot::Clearcoat: case Slot::OpticalLayers:
            device.image(targets.gbuffer[channel(slots[i])], extent, materialFormats(true,withOpticalLayers)[channel(slots[i])],
                         VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_SAMPLE_COUNT_1_BIT);
            break;
        default: throw std::logic_error("Missing transient allocation for " + resource.name);
        }
    }
    if (reuse) {
        for (size_t i = 0; i < slots.size(); ++i) {
            const auto& resource = schedule.resources[i];
            if (!resource.imported && resource.first != rg::unused &&
                (resource.kind == Kind::Color || resource.kind == Kind::Depth))
                device.transient(attachment(slots[i], targets), resource, start);
        }
    }
}

bool FrameGraph::prepareStorage(Targets& targets) const {
    // Capture, visibility inspection and shadow refresh may select a
    // different schedule without reallocating the frame slot. Re-evaluate
    // the actual overlaps and every earlier access stage on a plan change.
    targets.priorStages.assign(slots.size(), 0);
    std::vector<VkPipelineStageFlags2> stages(slots.size());
    for (const auto& step : schedule.steps) {
        for (const auto& use : step.barriers) {
            stages[use.resource] |= resourceScope(use.resource,use.before).stage |
                                    resourceScope(use.resource,use.after).stage;
        }
    }

    std::vector<size_t> bound;
    for (size_t i = 0; i < slots.size(); ++i) {
        const auto& range = schedule.resources[i];
        if (range.imported || range.first == rg::unused || (range.kind != Kind::Color && range.kind != Kind::Depth))
            continue;
        const auto& image = attachment(slots[i], targets);
        if (!image.sharedBytes) continue;
        for (auto j : bound) {
            const auto& other = attachment(slots[j], targets);
            if (other.allocation != image.allocation || image.offset >= other.offset + other.sharedBytes ||
                other.offset >= image.offset + image.sharedBytes) continue;
            const auto& earlier = schedule.resources[j];
            if (earlier.last < range.first) targets.priorStages[i] |= stages[j];
            else if (range.last < earlier.first) targets.priorStages[j] |= stages[i];
            else return false;
        }
        bound.push_back(i);
    }
    return true;
}

Scope scope(Access access) {
    switch (access) {
    case Access::Undefined: return {};
    case Access::Acquired:
        // Chain the first layout transition to the swapchain semaphore wait.
        return {VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0, VK_IMAGE_LAYOUT_UNDEFINED};
    case Access::ColorWrite:
        return {VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    case Access::DepthWrite:
        return {VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL};
    case Access::DepthReadSampled:
        return {VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT |
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, readOnlyDepth};
    case Access::Sampled:
        return {VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    case Access::RasterSample:
        return {VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    case Access::ShaderSample:
        return {VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    case Access::CopySource:
        return {VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    case Access::CopyDestination:
        return {VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL};
    case Access::StorageImageWrite:
        return {VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL};
    case Access::ComputeReadWrite:
        return {VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED};
    case Access::ComputeWrite:
        return {VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED};
    case Access::AccelerationBuild:
        return {VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR, VK_IMAGE_LAYOUT_UNDEFINED};
    case Access::RayRead:
        return {VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR, VK_IMAGE_LAYOUT_UNDEFINED};
    case Access::StorageRead:
        return {VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT, VK_IMAGE_LAYOUT_UNDEFINED};
    case Access::IndirectRead:
        return {VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT, VK_IMAGE_LAYOUT_UNDEFINED};
    case Access::HostRead:
        return {VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT, VK_IMAGE_LAYOUT_UNDEFINED};
    case Access::Present:
        return {VK_PIPELINE_STAGE_2_NONE, 0, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR};
    }
    throw std::logic_error("Unknown render graph access");
}

Scope FrameGraph::resourceScope(size_t index, Access access) const {
    auto result = scope(access);
    if (slots[index]==Slot::ParticleBuffer && access==Access::StorageRead)
        result.stage=VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT;
    if (!grouped || (access != Access::Sampled && access != Access::DepthReadSampled)) return result;
    // The first reader of a G-buffer may be a fragment pass. Publish
    // writes to compute as well, even with no later layout transition.
    // The same scope protects next-frame history and transient aliases.
    const auto slot=slots[index];
    if (slot>=Slot::LightDiffuse && slot<=Slot::LightGuide)
        return scope(lightHistoryAccess(size_t(slot)-size_t(Slot::LightDiffuse)));
    if (slot>=Slot::PriorDiffuse && slot<=Slot::PriorGuide)
        return scope(lightHistoryAccess(size_t(slot)-size_t(Slot::PriorDiffuse)));
    switch (slot) {
    case Slot::Depth: case Slot::Base: case Slot::Normal: case Slot::Surface: case Slot::Velocity: case Slot::Emission: case Slot::Reflectance: case Slot::Clearcoat: case Slot::OpticalLayers:
        result.stage |= VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        break;
    default: break;
    }
    return result;
}

void FrameGraph::beginScratch(VkCommandBuffer cmd, const Targets& targets) const {
    if (!targets.paired) return;
    // The two slots can cover the same bytes with different images. All
    // draws use one queue, including the asynchronous settle draws before
    // readback. Finish the preceding slot before reusing its storage.
    VkMemoryBarrier2 memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    memory.srcStageMask = memory.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    memory.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    memory.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &memory;
    vkCmdPipelineBarrier2(cmd,&dependency);
}

void FrameGraph::synchronize(VkCommandBuffer cmd, const rg::Step& step, const Targets& targets,
                             VkImage shadow, VkImage output, External bindings) const {
    if (step.barriers.empty()) return;
    std::array<VkImageMemoryBarrier2, static_cast<size_t>(Slot::Count)> images;
    std::array<VkBufferMemoryBarrier2, static_cast<size_t>(Slot::Count)> bufferBarriers;
    VkMemoryBarrier2 memory[2]{};
    VkPipelineStageFlags2 aliasSources{}, aliasDestinations{};
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.pMemoryBarriers = memory;
    dependency.pImageMemoryBarriers = images.data();
    dependency.pBufferMemoryBarriers = bufferBarriers.data();
    for (const auto& barrier : step.barriers) {
        const auto src = resourceScope(barrier.resource,barrier.before);
        const auto dst = resourceScope(barrier.resource,barrier.after);
        const auto slot = slots[barrier.resource];
        if (slot == Slot::RayWorld) {
            // A query reads both levels. Cover all BLAS and TLAS memory,
            // including the first build submitted from another frame slot.
            if (barrier.after == Access::RayRead) {
                auto& acceleration = memory[dependency.memoryBarrierCount++];
                acceleration.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
                acceleration.srcStageMask = src.stage;
                acceleration.srcAccessMask = src.access;
                acceleration.dstStageMask = dst.stage;
                acceleration.dstAccessMask = dst.access;
            }
            continue;
        }
        if (schedule.resources[barrier.resource].kind == Kind::Buffer) {
            auto& buffer = bufferBarriers[dependency.bufferMemoryBarrierCount++];
            buffer = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
            const auto producer = scope(barrier.producer);
            buffer.srcStageMask = src.stage | producer.stage;
            buffer.srcAccessMask = src.access | producer.access;
            buffer.dstStageMask = dst.stage;
            buffer.dstAccessMask = dst.access;
            buffer.srcQueueFamilyIndex = buffer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            switch (slot) {
            case Slot::PickReadback: buffer.buffer = bindings.pickReadback; break;
            case Slot::ParticleBuffer: buffer.buffer = bindings.sprites; break;
            case Slot::TextureFeedback: buffer.buffer = bindings.textureFeedback; break;
            case Slot::Pixels: buffer.buffer = bindings.pixels; break;
            case Slot::VisibilityReadback: buffer.buffer = bindings.readback; break;
            case Slot::Commands: buffer.buffer = bindings.commands; break;
            case Slot::Voxels: case Slot::Surfaces:
                buffer.buffer = slot == Slot::Voxels ? bindings.voxels : bindings.surfaces;
                if (barrier.after == Access::ComputeReadWrite) {
                    // Fixed voxels and retained light masks can have been
                    // written by a capture in an earlier submission.
                    buffer.srcStageMask |= VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
                    buffer.srcAccessMask |= VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
                }
                break;
            case Slot::Sky: buffer.buffer = bindings.sky; break;
            case Slot::Medium: buffer.buffer = bindings.medium; break;
            case Slot::Histogram: buffer.buffer = bindings.histogram; break;
            case Slot::Exposure: buffer.buffer = bindings.exposure; break;
            case Slot::PreviousExposure: buffer.buffer = bindings.previousExposure; break;
            case Slot::Radiance: buffer.buffer = bindings.radiance; break;
            case Slot::PreviousRadiance: buffer.buffer = bindings.previousRadiance; break;
            default: throw std::logic_error("Unbound graph buffer");
            }
            buffer.size = VK_WHOLE_SIZE;
            continue;
        }
        auto& image = images[dependency.imageMemoryBarrierCount++];
        image = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        switch (slot) {
        case Slot::PickIds: image.image = bindings.pickIds; break;
        case Slot::PickDepth: image.image = bindings.pickDepth; break;
        case Slot::Shadow: image.image = shadow; break;
        case Slot::Output: image.image = output; break;
        default: image.image = attachment(slot,targets).handle; break;
        }
        image.srcStageMask = src.stage;
        // Chain discard transitions to the cross-slot dependency. Keep
        // the finer in-frame dependencies below for intra-slot aliases.
        if (targets.paired && barrier.before == Access::Undefined)
            image.srcStageMask |= dst.stage;
        if (barrier.before == Access::Undefined && targets.priorStages[barrier.resource]) {
            // Alias writes invalidate all subresources of this optimal
            // image. First use discards them. Order the layout transition
            // after every read and write of overlapping predecessors.
            image.srcStageMask |= targets.priorStages[barrier.resource];
            aliasSources |= targets.priorStages[barrier.resource];
            aliasDestinations |= dst.stage;
        }
        image.srcAccessMask = src.access;
        image.dstStageMask = dst.stage;
        image.dstAccessMask = dst.access;
        image.srcQueueFamilyIndex = image.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        image.oldLayout = src.layout;
        image.newLayout = dst.layout;
        const VkImageAspectFlags aspect = schedule.resources[barrier.resource].kind == Kind::Depth ?
            VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
        image.subresourceRange = {aspect, 0, 1, 0, 1};
        if (slot == Slot::Pyramid) {
            // Enter with all mips writable. The reduction pass transitions
            // each source mip before reading it, leaving only the last write.
            const auto levels = uint32_t(targets.ao.levels.size());
            if (barrier.after == Access::ColorWrite) image.subresourceRange.levelCount = levels;
            else image.subresourceRange.baseMipLevel = levels - 1;
        }
    }
    if (aliasSources) {
        // Image-specific barriers cannot express a dependency between
        // different VkImage handles. Make the prior writes available too.
        auto& alias = memory[dependency.memoryBarrierCount++];
        alias.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
        alias.srcStageMask = aliasSources;
        alias.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
        alias.dstStageMask = aliasDestinations;
        alias.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    }
    vkCmdPipelineBarrier2(cmd, &dependency);
}

} // namespace cosmic::vk

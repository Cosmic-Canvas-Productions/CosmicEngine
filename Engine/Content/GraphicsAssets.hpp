#pragma once

#include "RegularEntry.hpp"
#include "Library.hpp"
#include <algorithm>
#include <Assets/Environment.hpp>
#include <Core/Paths.hpp>
#include <Renderer/FrameProgram.hpp>
#include <Renderer/Renderer.hpp>
#include <Scene/Document.hpp>
#include <optional>

namespace cosmic::content {

// Scene settings refer to immutable package resources, independent of the
// mesh catalog. Keep only the installed keys once the renderer has copied
// them. Every scene in headless inspection follows the same resolution.
class GraphicsAssets {
public:
    explicit GraphicsAssets(std::filesystem::path directory={}) : root(std::move(directory)) {}

    void validate(const scene::EnvironmentSettings& settings,std::span<const ImageLight> entries={}) const {
        if (auto* image=selected(settings,entries)) image->validate();
        else if (settings.panorama) (void)sky(settings.panorama);
        if (settings.framePass) (void)program(settings.framePass);
    }

    bool apply(Renderer& renderer,const scene::EnvironmentSettings& settings,std::span<const ImageLight> entries={}) {
        const auto* image=selected(settings,entries);
        const auto key=image ? std::optional(image->digest) : std::nullopt;
        const bool changePass=framePass!=settings.framePass,changeSky=panorama!=settings.panorama || imageKey!=key;
        if (!changePass && !changeSky) return false;
        // Check every incoming asset before installing any of them. A
        // missing resource leaves the prior shot and histories intact.
        std::optional<FrameProgram> effect;
        std::optional<Environment> source;
        if (changePass && settings.framePass) effect=program(settings.framePass);
        if (changeSky && image) {
            source.emplace(Environment::withResponse());
            source->header=image->header;
            image->decode(source->radiance);
            source->validate();
        } else if (changeSky && settings.panorama) source=sky(settings.panorama);
        if (changePass) {
            renderer.setFrameProgram(effect ? &*effect : nullptr);
            framePass=settings.framePass;
        }
        if (changeSky) {
            renderer.setEnvironment(source ? &*source : nullptr);
            panorama=settings.panorama;
            imageKey=key;
        }
        return true;
    }

private:
    std::filesystem::path file(const char* folder,scene::AssetId id,const char* extension) const {
        const auto directory=root/folder;
        const auto path=directory/(std::to_string(id)+extension);
        if (root.empty() || !detail::regularEntry(root) || !detail::regularEntry(directory) ||
            !detail::regularEntry(path) || !std::filesystem::is_regular_file(path))
            throw std::invalid_argument("Missing graphics resource or link in path "+pathToUtf8(path));
        return path;
    }

    Environment sky(scene::AssetId id) const {
        return Environment::load(file("Skies",id,".cibl"));
    }

    static const ImageLight* selected(const scene::EnvironmentSettings& settings,std::span<const ImageLight> entries) {
        if (settings.skyModel!=scene::SkyModel::ImageBased) return nullptr;
        const auto found=std::ranges::find(entries,settings.panorama,&ImageLight::id);
        if (found==entries.end()) throw std::invalid_argument("Unknown image-based light in scene");
        return &*found;
    }
    std::optional<Digest> imageKey;
    std::filesystem::path root;
    scene::AssetId panorama{},framePass{};

    FrameProgram program(scene::AssetId id) const {
        return FrameProgram::load(file("Passes",id,".cfx"));
    }
};

} // namespace cosmic::content

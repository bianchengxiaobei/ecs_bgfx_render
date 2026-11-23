#pragma once

#include "asset/texture_loader.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace hbg::asset {

struct LightmapSource {
    std::string name;
    std::filesystem::path file;
    std::filesystem::path direction;
    std::filesystem::path shadowMask;
};

struct LightmapSet {
    std::vector<ImageAsset> colors;
    std::vector<ImageAsset> directions;
    std::vector<ImageAsset> shadowMasks;

    bool valid() const { return !colors.empty(); }
    bool hasDirections() const { return !directions.empty(); }
    bool hasShadowMask() const { return !shadowMasks.empty(); }
    std::uint32_t layerCount() const {
        return static_cast<std::uint32_t>(colors.size());
    }
    std::uint32_t layerStride() const {
        return 1u + (hasDirections() ? 1u : 0u) + (hasShadowMask() ? 1u : 0u);
    }
    std::uint32_t textureLayerCount() const {
        return layerCount() * layerStride();
    }
};

} // namespace hbg::asset

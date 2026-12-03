#pragma once

#include "asset/texture_loader.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace hbg::asset {

struct LightmapSource {
    std::string name;
    std::filesystem::path file;
    std::filesystem::path direction;
    std::filesystem::path shadowMask;
};

struct LightmapSet;
struct LightmapPackedData;

std::uint64_t computeLightmapSetContentHash(const LightmapSet& set);

struct LightmapPackedData {
    std::vector<std::uint8_t> pixels;
    std::vector<std::uint64_t> layerHashes;
    gfx::TextureFormat format = gfx::TextureFormat::RGBA8;
    std::uint64_t contentHash = 0;
    bool valid = false;
};

struct LightmapSet {
    std::vector<ImageAsset> colors;
    std::vector<ImageAsset> directions;
    std::vector<ImageAsset> shadowMasks;
    std::uint64_t contentHash = 0;
    bool contentHashValid = false;
    std::shared_ptr<const LightmapPackedData> packed;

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
    void refreshContentHash() {
        const std::uint64_t next = computeLightmapSetContentHash(*this);
        if (!packed || packed->contentHash != next) {
            packed.reset();
        }
        contentHash = next;
        contentHashValid = true;
    }
    bool refreshPackedData();
};

inline std::uint64_t mixLightmapHash(const std::uint64_t hash, const std::uint64_t value) {
    return hash ^ (value + 0x9e3779b97f4a7c15ull + (hash << 6u) + (hash >> 2u));
}

inline std::uint64_t hashLightmapImage(const std::uint64_t hash,
                                       const ImageAsset& image) {
    std::uint64_t mixed = mixLightmapHash(hash, image.width);
    mixed = mixLightmapHash(mixed, image.height);
    mixed = mixLightmapHash(mixed, static_cast<std::uint64_t>(image.format));
    for (const std::uint8_t byte : image.pixels) {
        mixed = (mixed ^ byte) * 0x100000001b3ull;
    }
    return mixed;
}

inline std::uint64_t computeLightmapSetContentHash(const LightmapSet& set) {
    std::uint64_t hash = 0xcbf29ce484222325ull;
    hash = mixLightmapHash(hash, set.colors.size());
    hash = mixLightmapHash(hash, set.directions.size());
    hash = mixLightmapHash(hash, set.shadowMasks.size());
    for (const ImageAsset& image : set.colors) {
        hash = hashLightmapImage(hash, image);
    }
    for (const ImageAsset& image : set.directions) {
        hash = hashLightmapImage(hash, image);
    }
    for (const ImageAsset& image : set.shadowMasks) {
        hash = hashLightmapImage(hash, image);
    }
    return hash;
}

inline std::vector<std::uint64_t> computeLightmapSetLayerHashes(const LightmapSet& set) {
    std::vector<std::uint64_t> hashes;
    if (set.colors.empty() ||
        (set.hasDirections() && set.directions.size() != set.colors.size()) ||
        (set.hasShadowMask() && set.shadowMasks.size() != set.colors.size())) {
        return hashes;
    }
    constexpr std::uint64_t kLayerSeed = 0xcbf29ce484222325ull;
    hashes.reserve(set.textureLayerCount());
    for (std::size_t index = 0; index < set.colors.size(); ++index) {
        hashes.push_back(hashLightmapImage(kLayerSeed, set.colors[index]));
        if (set.hasDirections()) {
            hashes.push_back(hashLightmapImage(kLayerSeed, set.directions[index]));
        }
        if (set.hasShadowMask()) {
            hashes.push_back(hashLightmapImage(kLayerSeed, set.shadowMasks[index]));
        }
    }
    return hashes;
}

inline std::vector<std::uint8_t> lightmapLayerUploadMask(
    const std::vector<std::uint64_t>& previousLayerHashes,
    const std::vector<std::uint64_t>& nextLayerHashes) {
    std::vector<std::uint8_t> mask(nextLayerHashes.size(), 1);
    if (previousLayerHashes.size() != nextLayerHashes.size()) {
        return mask;
    }
    for (std::size_t index = 0; index < nextLayerHashes.size(); ++index) {
        mask[index] = previousLayerHashes[index] != nextLayerHashes[index] ? 1 : 0;
    }
    return mask;
}

inline gfx::TextureFormat lightmapSetTargetFormat(const LightmapSet& set) {
    const auto anyFloat = [](const std::vector<ImageAsset>& layers) {
        return std::any_of(layers.begin(), layers.end(), [](const ImageAsset& image) {
            return image.format == gfx::TextureFormat::RGBA32F;
        });
    };
    if ((!set.colors.empty() &&
         set.colors.front().format == gfx::TextureFormat::RGBA32F) ||
        anyFloat(set.directions) || anyFloat(set.shadowMasks)) {
        return gfx::TextureFormat::RGBA32F;
    }
    return gfx::TextureFormat::RGBA8;
}

inline std::uint64_t lightmapSetUploadByteSize(const LightmapSet& set) {
    if (set.colors.empty()) {
        return 0;
    }
    if (set.packed && set.packed->valid) {
        return set.packed->pixels.size();
    }
    const ImageAsset& first = set.colors.front();
    if (!first.valid()) {
        return 0;
    }
    const std::uint64_t texelBytes =
        lightmapSetTargetFormat(set) == gfx::TextureFormat::RGBA32F ? 16ull : 4ull;
    return static_cast<std::uint64_t>(first.width) * first.height *
           set.textureLayerCount() * texelBytes;
}

inline bool appendLightmapPackedLayer(std::vector<std::uint8_t>& packed,
                                      const ImageAsset& image,
                                      const gfx::TextureFormat targetFormat,
                                      const std::uint32_t width,
                                      const std::uint32_t height) {
    if (!image.valid() || image.width != width || image.height != height ||
        (image.format != gfx::TextureFormat::RGBA8 &&
         image.format != gfx::TextureFormat::RGBA32F)) {
        return false;
    }
    const std::size_t sourceBytes = static_cast<std::size_t>(image.width) *
                                    image.height *
                                    (image.format == gfx::TextureFormat::RGBA32F ? 16u : 4u);
    if (image.pixels.size() != sourceBytes) {
        return false;
    }
    if (image.format == targetFormat) {
        packed.insert(packed.end(), image.pixels.begin(), image.pixels.end());
        return true;
    }
    const std::size_t texelCount = static_cast<std::size_t>(image.width) * image.height;
    if (targetFormat == gfx::TextureFormat::RGBA32F) {
        const std::size_t offset = packed.size();
        packed.resize(offset + texelCount * 16u);
        auto* destination = reinterpret_cast<float*>(packed.data() + offset);
        for (std::size_t index = 0; index < texelCount * 4u; ++index) {
            destination[index] = static_cast<float>(image.pixels[index]) * (1.0f / 255.0f);
        }
    } else {
        const auto* source = reinterpret_cast<const float*>(image.pixels.data());
        for (std::size_t index = 0; index < texelCount * 4u; ++index) {
            const float value = std::clamp(source[index], 0.0f, 1.0f);
            packed.push_back(static_cast<std::uint8_t>(value * 255.0f + 0.5f));
        }
    }
    return true;
}

inline bool packLightmapSet(const LightmapSet& set, const gfx::TextureFormat targetFormat,
                            std::vector<std::uint8_t>& packed) {
    packed.clear();
    if (targetFormat != gfx::TextureFormat::RGBA8 &&
        targetFormat != gfx::TextureFormat::RGBA32F) {
        return false;
    }
    if (set.colors.empty()) {
        return set.directions.empty() && set.shadowMasks.empty();
    }
    if (set.hasDirections() && set.directions.size() != set.colors.size()) {
        return false;
    }
    if (set.hasShadowMask() && set.shadowMasks.size() != set.colors.size()) {
        return false;
    }
    const ImageAsset& first = set.colors.front();
    if (!first.valid() || first.width > UINT16_MAX || first.height > UINT16_MAX) {
        return false;
    }
    const std::uint64_t texelBytes =
        targetFormat == gfx::TextureFormat::RGBA32F ? 16ull : 4ull;
    std::uint64_t totalBytes = 0;
    const auto account = [&](const std::vector<ImageAsset>& layers) {
        for (const ImageAsset& image : layers) {
            totalBytes += static_cast<std::uint64_t>(image.width) * image.height *
                          texelBytes;
            if (totalBytes > UINT32_MAX) {
                return false;
            }
        }
        return true;
    };
    if (!account(set.colors) || !account(set.directions) || !account(set.shadowMasks) ||
        totalBytes == 0) {
        return false;
    }
    packed.reserve(static_cast<std::size_t>(totalBytes));
    for (std::size_t index = 0; index < set.colors.size(); ++index) {
        if (!appendLightmapPackedLayer(packed, set.colors[index], targetFormat,
                                       first.width, first.height) ||
            (set.hasDirections() &&
             !appendLightmapPackedLayer(packed, set.directions[index], targetFormat,
                                        first.width, first.height)) ||
            (set.hasShadowMask() &&
             !appendLightmapPackedLayer(packed, set.shadowMasks[index], targetFormat,
                                        first.width, first.height))) {
            packed.clear();
            return false;
        }
    }
    return true;
}

inline bool LightmapSet::refreshPackedData() {
    if (!contentHashValid) {
        refreshContentHash();
    }
    if (packed && packed->valid && packed->contentHash == contentHash) {
        return true;
    }
    auto data = std::make_shared<LightmapPackedData>();
    data->contentHash = contentHash;
    data->format = lightmapSetTargetFormat(*this);
    if (!packLightmapSet(*this, data->format, data->pixels)) {
        packed.reset();
        return false;
    }
    data->layerHashes = computeLightmapSetLayerHashes(*this);
    data->valid = true;
    packed = std::move(data);
    return true;
}

} // namespace hbg::asset

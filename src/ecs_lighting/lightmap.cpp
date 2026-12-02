#include "ecs_lighting/lightmap.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace hbg::ecs_lighting {

using asset::ImageAsset;
using asset::TextureLoader;

namespace {

bool setError(std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
    return false;
}

std::uint64_t imageBytes(const ImageAsset& image) {
    return static_cast<std::uint64_t>(image.width) * image.height *
           (image.format == gfx::TextureFormat::RGBA32F ? 16u : 4u);
}

bool validLayerFormat(gfx::TextureFormat format) {
    return format == gfx::TextureFormat::RGBA8 ||
           format == gfx::TextureFormat::RGBA32F;
}

} // namespace

bool validateLightmapSet(const LightmapSet& set, std::string* error) {
    if (set.colors.empty()) {
        if (!set.directions.empty() || !set.shadowMasks.empty()) {
            return setError(error,
                            "lightmap directions/shadow masks require color layers");
        }
        return true;
    }
    if (set.colors.size() > std::numeric_limits<std::uint16_t>::max() ||
        set.textureLayerCount() > std::numeric_limits<std::uint16_t>::max()) {
        return setError(error, "lightmap set has too many packed texture layers");
    }
    if (set.hasDirections() && set.directions.size() != set.colors.size()) {
        return setError(error,
                        "directional lightmap layers must match the color layer count");
    }
    if (set.hasShadowMask() && set.shadowMasks.size() != set.colors.size()) {
        return setError(error,
                        "shadow mask layers must match the color layer count");
    }

    const ImageAsset& first = set.colors.front();
    if (!first.valid()) {
        return setError(error, "lightmap layer '" + first.name + "' has no pixels");
    }
    if (first.width > std::numeric_limits<std::uint16_t>::max() ||
        first.height > std::numeric_limits<std::uint16_t>::max()) {
        return setError(error, "lightmap dimensions exceed the texture range");
    }
    if (!validLayerFormat(first.format)) {
        return setError(error, "lightmap layers must be RGBA8 or RGBA32F");
    }

    for (const ImageAsset& image : set.colors) {
        if (!image.valid()) {
            return setError(error, "lightmap layer '" + image.name + "' has no pixels");
        }
        if (image.width != first.width || image.height != first.height) {
            return setError(error, "all lightmap layers must have identical dimensions");
        }
        if (image.format != first.format) {
            return setError(error, "all lightmap color layers must have identical formats");
        }
    }

    const auto validateAux = [&](const std::vector<ImageAsset>& layers,
                                 const char* label) {
        for (const ImageAsset& image : layers) {
            if (!image.valid()) {
                return setError(error, std::string(label) + " layer '" + image.name +
                                           "' has no pixels");
            }
            if (image.width != first.width || image.height != first.height) {
                return setError(error, std::string(label) +
                                           " layers must match the lightmap dimensions");
            }
            if (!validLayerFormat(image.format)) {
                return setError(error, std::string(label) +
                                           " layers must be RGBA8 or RGBA32F");
            }
        }
        return true;
    };
    if (!validateAux(set.directions, "directional lightmap") ||
        !validateAux(set.shadowMasks, "shadow mask")) {
        return false;
    }

    std::uint64_t totalBytes = 0;
    for (const ImageAsset& image : set.colors) {
        totalBytes += imageBytes(image);
    }
    for (const ImageAsset& image : set.directions) {
        totalBytes += imageBytes(image);
    }
    for (const ImageAsset& image : set.shadowMasks) {
        totalBytes += imageBytes(image);
    }
    if (totalBytes > std::numeric_limits<std::uint32_t>::max()) {
        return setError(error, "lightmap set is too large for one texture upload");
    }
    return true;
}

bool loadLightmapSet(const std::vector<LightmapSource>& sources,
                     const std::filesystem::path& baseDirectory, LightmapSet& set,
                     std::string* error) {
    set = {};
    const bool hasDirections =
        std::any_of(sources.begin(), sources.end(),
                    [](const LightmapSource& source) { return !source.direction.empty(); });
    const bool hasShadowMasks =
        std::any_of(sources.begin(), sources.end(),
                    [](const LightmapSource& source) { return !source.shadowMask.empty(); });
    set.colors.reserve(sources.size());
    set.directions.reserve(hasDirections ? sources.size() : 0);
    set.shadowMasks.reserve(hasShadowMasks ? sources.size() : 0);

    const auto loadLayer = [&](const std::filesystem::path& relative,
                               const std::string& name, ImageAsset& image) {
        const std::filesystem::path path =
            relative.is_absolute() ? relative : baseDirectory / relative;
        if (!TextureLoader::loadFromFile(path, image, error)) {
            return false;
        }
        image.name = name;
        return true;
    };

    for (const LightmapSource& source : sources) {
        if (source.file.empty()) {
            return setError(error, "lightmap source has no file");
        }
        if (hasDirections && source.direction.empty()) {
            return setError(error, "lightmap source '" + source.name +
                                       "' has no directional file");
        }
        if (hasShadowMasks && source.shadowMask.empty()) {
            return setError(error, "lightmap source '" + source.name +
                                       "' has no shadow mask file");
        }

        const std::filesystem::path path =
            source.file.is_absolute() ? source.file : baseDirectory / source.file;
        const std::string baseName =
            source.name.empty() ? path.filename().string() : source.name;
        ImageAsset image;
        if (!loadLayer(source.file, baseName, image)) {
            set = {};
            return false;
        }
        set.colors.push_back(std::move(image));
        if (hasDirections) {
            ImageAsset direction;
            if (!loadLayer(source.direction, baseName + ".direction", direction)) {
                set = {};
                return false;
            }
            set.directions.push_back(std::move(direction));
        }
        if (hasShadowMasks) {
            ImageAsset shadowMask;
            if (!loadLayer(source.shadowMask, baseName + ".shadowMask", shadowMask)) {
                set = {};
                return false;
            }
            set.shadowMasks.push_back(std::move(shadowMask));
        }
    }
    if (!validateLightmapSet(set, error)) {
        set = {};
        return false;
    }
    set.refreshContentHash();
    if (!set.refreshPackedData()) {
        set = {};
        return setError(error, "failed to pack the lightmap set for upload");
    }
    return true;
}

} // namespace hbg::ecs_lighting

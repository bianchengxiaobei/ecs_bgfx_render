#include "ecs_lighting/lightmap.h"

#include <doctest/doctest.h>

#include <filesystem>
#include <string>
#include <vector>

using namespace hbg;

namespace {

asset::ImageAsset makeLightmapLayer(std::string name, std::uint32_t width,
                                    std::uint32_t height) {
    asset::ImageAsset image;
    image.name = std::move(name);
    image.width = width;
    image.height = height;
    image.format = gfx::TextureFormat::RGBA32F;
    image.pixels.resize(static_cast<std::size_t>(width) * height * sizeof(float) * 4u);
    return image;
}

asset::ImageAsset makeLightmapLayer8(std::string name, std::uint32_t width,
                                     std::uint32_t height, std::uint8_t value) {
    asset::ImageAsset image;
    image.name = std::move(name);
    image.width = width;
    image.height = height;
    image.format = gfx::TextureFormat::RGBA8;
    image.pixels.assign(static_cast<std::size_t>(width) * height * 4u, value);
    return image;
}

} // namespace

TEST_CASE("LightmapSet accepts matching RGBA32F layers") {
    ecs_lighting::LightmapSet set;
    set.colors.push_back(makeLightmapLayer("lm0", 4, 4));
    set.colors.push_back(makeLightmapLayer("lm1", 4, 4));

    std::string error;
    CHECK(ecs_lighting::validateLightmapSet(set, &error));
    CHECK(error.empty());
    CHECK(set.layerCount() == 2);
}

TEST_CASE("LightmapSet accepts directional and shadow mask layers") {
    ecs_lighting::LightmapSet set;
    set.colors.push_back(makeLightmapLayer("lm0", 4, 4));
    set.colors.push_back(makeLightmapLayer("lm1", 4, 4));
    set.directions.push_back(makeLightmapLayer("lm0.dir", 4, 4));
    set.directions.push_back(makeLightmapLayer("lm1.dir", 4, 4));
    set.shadowMasks.push_back(makeLightmapLayer("lm0.mask", 4, 4));
    set.shadowMasks.push_back(makeLightmapLayer("lm1.mask", 4, 4));

    std::string error;
    CHECK(ecs_lighting::validateLightmapSet(set, &error));
    CHECK(error.empty());
    CHECK(set.hasDirections());
    CHECK(set.hasShadowMask());
    CHECK(set.layerCount() == 2);
    CHECK(set.layerStride() == 3);
    CHECK(set.textureLayerCount() == 6);
}

TEST_CASE("LightmapSet rejects mismatched auxiliary layers") {
    ecs_lighting::LightmapSet set;
    set.colors.push_back(makeLightmapLayer("lm0", 4, 4));
    set.colors.push_back(makeLightmapLayer("lm1", 4, 4));
    set.directions.push_back(makeLightmapLayer("lm0.dir", 4, 4));

    std::string error;
    CHECK_FALSE(ecs_lighting::validateLightmapSet(set, &error));
    CHECK(error.find("directional") != std::string::npos);

    set.directions.clear();
    set.shadowMasks.push_back(makeLightmapLayer("mask0", 8, 4));
    set.shadowMasks.push_back(makeLightmapLayer("mask1", 4, 4));
    error.clear();
    CHECK_FALSE(ecs_lighting::validateLightmapSet(set, &error));
    CHECK(error.find("shadow mask") != std::string::npos);
}

TEST_CASE("LightmapSet rejects mismatched layer dimensions and invalid layers") {
    ecs_lighting::LightmapSet set;
    set.colors.push_back(makeLightmapLayer("lm0", 4, 4));
    set.colors.push_back(makeLightmapLayer("lm1", 8, 4));

    std::string error;
    CHECK_FALSE(ecs_lighting::validateLightmapSet(set, &error));
    CHECK(error.find("dimensions") != std::string::npos);

    set.colors[1] = makeLightmapLayer("bad", 0, 0);
    error.clear();
    CHECK_FALSE(ecs_lighting::validateLightmapSet(set, &error));
    CHECK(!error.empty());
}

TEST_CASE("LightmapSet content hash is cached and content-sensitive") {
    ecs_lighting::LightmapSet set;
    set.colors.push_back(makeLightmapLayer("lm0", 4, 4));
    set.refreshContentHash();

    CHECK(set.contentHashValid);
    CHECK(set.contentHash == asset::computeLightmapSetContentHash(set));

    const std::uint64_t original = set.contentHash;
    set.colors[0].pixels[0] ^= 1u;
    set.refreshContentHash();
    CHECK(set.contentHash != original);
}

TEST_CASE("Lightmap per-layer hashes skip unchanged packed layers") {
    ecs_lighting::LightmapSet set;
    set.colors.push_back(makeLightmapLayer("lm0", 4, 4));
    set.directions.push_back(makeLightmapLayer("lm0.dir", 4, 4));
    set.shadowMasks.push_back(makeLightmapLayer("lm0.mask", 4, 4));
    set.colors[0].pixels[0] = 0x11u;
    set.directions[0].pixels[0] = 0x22u;
    set.shadowMasks[0].pixels[0] = 0x33u;

    const std::vector<std::uint64_t> previous =
        asset::computeLightmapSetLayerHashes(set);
    REQUIRE(previous.size() == 3);
    CHECK(asset::lightmapLayerUploadMask(previous, previous) ==
          std::vector<std::uint8_t>{0, 0, 0});

    set.colors[0].pixels[0] ^= 1u;
    const std::vector<std::uint64_t> colorChanged =
        asset::computeLightmapSetLayerHashes(set);
    CHECK(asset::lightmapLayerUploadMask(previous, colorChanged) ==
          std::vector<std::uint8_t>{1, 0, 0});

    set.directions[0].pixels[0] ^= 1u;
    const std::vector<std::uint64_t> directionChanged =
        asset::computeLightmapSetLayerHashes(set);
    CHECK(asset::lightmapLayerUploadMask(colorChanged, directionChanged) ==
          std::vector<std::uint8_t>{0, 1, 0});

    set.shadowMasks[0].pixels[0] ^= 1u;
    const std::vector<std::uint64_t> shadowChanged =
        asset::computeLightmapSetLayerHashes(set);
    CHECK(asset::lightmapLayerUploadMask(directionChanged, shadowChanged) ==
          std::vector<std::uint8_t>{0, 0, 1});
    CHECK(asset::lightmapLayerUploadMask({}, shadowChanged) ==
          std::vector<std::uint8_t>{1, 1, 1});

    set.colors.push_back(makeLightmapLayer("lm1", 4, 4));
    set.directions.push_back(makeLightmapLayer("lm1.dir", 4, 4));
    set.shadowMasks.push_back(makeLightmapLayer("lm1.mask", 4, 4));
    const std::vector<std::uint64_t> layerCountChanged =
        asset::computeLightmapSetLayerHashes(set);
    CHECK(layerCountChanged.size() == 6);
    CHECK(asset::lightmapLayerUploadMask(shadowChanged, layerCountChanged) ==
          std::vector<std::uint8_t>(6, 1));
}

TEST_CASE("LightmapSet prepacks mixed layer formats on the asset side") {
    ecs_lighting::LightmapSet set;
    set.colors.push_back(makeLightmapLayer8("lm0", 2, 2, 64));
    set.directions.push_back(makeLightmapLayer("lm0.dir", 2, 2));
    auto* direction = reinterpret_cast<float*>(set.directions[0].pixels.data());
    direction[0] = 0.25f;
    set.refreshContentHash();
    REQUIRE(set.refreshPackedData());
    REQUIRE(set.packed);

    const std::size_t layerBytes = 2u * 2u * 16u;
    CHECK(set.packed->valid);
    CHECK(set.packed->format == gfx::TextureFormat::RGBA32F);
    CHECK(set.packed->contentHash == set.contentHash);
    CHECK(set.packed->layerHashes == asset::computeLightmapSetLayerHashes(set));
    CHECK(set.packed->pixels.size() == layerBytes * 2u);
    const auto* packed = reinterpret_cast<const float*>(set.packed->pixels.data());
    CHECK(packed[0] == doctest::Approx(64.0f / 255.0f));
    CHECK(packed[layerBytes / sizeof(float)] == doctest::Approx(0.25f));

    const auto shared = set.packed;
    ecs_lighting::LightmapSet copy = set;
    CHECK(copy.packed == shared);
    set.colors[0].pixels[0] ^= 1u;
    set.refreshContentHash();
    CHECK(set.packed == nullptr);
}

TEST_CASE("loadLightmapSet reports a missing layer file") {
    ecs_lighting::LightmapSource source;
    source.name = "lm0";
    source.file = "missing-lightmap.png";

    ecs_lighting::LightmapSet set;
    std::string error;
    CHECK_FALSE(ecs_lighting::loadLightmapSet(
        std::vector<ecs_lighting::LightmapSource>{source},
        std::filesystem::temp_directory_path(), set, &error));
    CHECK(!error.empty());
    CHECK(!set.valid());
}

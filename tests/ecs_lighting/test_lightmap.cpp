#include "ecs_lighting/lightmap.h"

#include <doctest/doctest.h>

#include <filesystem>
#include <string>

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

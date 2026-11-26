#include "render/sky/environment_processor.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>

using namespace hbg;
using namespace hbg::render;

namespace {

asset::ImageAsset makeImage(uint32_t width, uint32_t height, const std::array<float, 4>& color) {
    asset::ImageAsset image;
    image.name = "test_environment";
    image.width = width;
    image.height = height;
    image.format = gfx::TextureFormat::RGBA32F;
    image.pixels.resize(static_cast<std::size_t>(width) * height * 4 * sizeof(float));
    auto* pixels = reinterpret_cast<float*>(image.pixels.data());
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * width + x) * 4;
            pixels[offset + 0] = color[0];
            pixels[offset + 1] = color[1];
            pixels[offset + 2] = color[2];
            pixels[offset + 3] = color[3];
        }
    }
    return image;
}

} // namespace

TEST_CASE("environment processor builds GGX mips and SH irradiance") {
    const std::array<float, 4> color = {2.0f, 4.0f, 6.0f, 1.0f};
    const asset::ImageAsset source = makeImage(64, 32, color);
    EnvironmentImage environment;
    std::string error;
    REQUIRE(EnvironmentProcessor::build(source, 0.0f, environment, &error));
    CHECK(error.empty());
    REQUIRE(environment.valid());
    CHECK(environment.width == 64);
    CHECK(environment.height == 32);
    CHECK(environment.mipCount == 6);
    REQUIRE(environment.mips.size() == 6);
    CHECK(environment.mips[0].size() == 64u * 32u * 4u);
    CHECK(environment.mips[5].size() == 2u * 1u * 4u);

    const Vec3 up = EnvironmentProcessor::evaluateSH(environment.sh, Vec3(0.0f, 1.0f, 0.0f));
    CHECK(up.x == doctest::Approx(color[0] / 3.14159265f).epsilon(0.002));
    CHECK(up.y == doctest::Approx(color[1] / 3.14159265f).epsilon(0.002));
    CHECK(up.z == doctest::Approx(color[2] / 3.14159265f).epsilon(0.002));

    for (const std::vector<float>& mip : environment.mips) {
        REQUIRE(!mip.empty());
        for (float value : mip) {
            CHECK(std::isfinite(value));
        }
    }
}

TEST_CASE("environment processor accepts a six-by-one cubemap strip") {
    const std::array<float, 4> color = {1.0f, 2.0f, 3.0f, 1.0f};
    const asset::ImageAsset source = makeImage(48, 8, color);
    EnvironmentImage environment;
    REQUIRE(EnvironmentProcessor::build(source, 0.0f, environment));
    CHECK(environment.width == 32);
    CHECK(environment.height == 16);
    CHECK(environment.mipCount == 5);
    const Vec3 up = EnvironmentProcessor::evaluateSH(environment.sh, Vec3(0.0f, 1.0f, 0.0f));
    CHECK(up.x == doctest::Approx(color[0] / 3.14159265f).epsilon(0.01));
}

TEST_CASE("environment processor converts six cubemap faces") {
    const std::array<std::array<float, 4>, 6> colors = {
        std::array<float, 4>{1.0f, 0.0f, 0.0f, 1.0f}, std::array<float, 4>{0.0f, 1.0f, 0.0f, 1.0f},
        std::array<float, 4>{0.0f, 0.0f, 1.0f, 1.0f}, std::array<float, 4>{1.0f, 1.0f, 0.0f, 1.0f},
        std::array<float, 4>{1.0f, 0.0f, 1.0f, 1.0f}, std::array<float, 4>{0.0f, 1.0f, 1.0f, 1.0f},
    };
    std::array<asset::ImageAsset, 6> faces;
    for (std::size_t index = 0; index < faces.size(); ++index) {
        faces[index] = makeImage(4, 4, colors[index]);
    }

    EnvironmentImage environment;
    std::string error;
    REQUIRE(EnvironmentProcessor::buildFromCubemapFaces(faces, 128, environment, &error));
    CHECK(error.empty());
    REQUIRE(environment.valid());
    CHECK(environment.width == 128);
    CHECK(environment.height == 64);

    const auto sample = [&environment](const Vec3& direction) {
        const Vec2 uv = EnvironmentProcessor::directionToEquirect(direction);
        const uint32_t x = std::min(static_cast<uint32_t>(uv.x * environment.width), environment.width - 1u);
        const uint32_t y = std::min(static_cast<uint32_t>(uv.y * environment.height), environment.height - 1u);
        const std::size_t offset = (static_cast<std::size_t>(y) * environment.width + x) * 4u;
        return Vec3(environment.mips[0][offset], environment.mips[0][offset + 1], environment.mips[0][offset + 2]);
    };
    const std::array<Vec3, 6> directions = {
        Vec3(1.0f, 0.0f, 0.0f),  Vec3(-1.0f, 0.0f, 0.0f), Vec3(0.0f, 1.0f, 0.0f),
        Vec3(0.0f, -1.0f, 0.0f), Vec3(0.0f, 0.0f, 1.0f),  Vec3(0.0f, 0.0f, -1.0f),
    };
    for (std::size_t index = 0; index < directions.size(); ++index) {
        const Vec3 color = sample(directions[index]);
        CHECK(color.x == doctest::Approx(colors[index][0]).epsilon(0.01));
        CHECK(color.y == doctest::Approx(colors[index][1]).epsilon(0.01));
        CHECK(color.z == doctest::Approx(colors[index][2]).epsilon(0.01));
    }
}

TEST_CASE("environment processor builds octahedral atlas mips") {
    const std::array<float, 4> color = {2.0f, 4.0f, 6.0f, 1.0f};
    const asset::ImageAsset source = makeImage(64, 32, color);
    EnvironmentImage environment;
    REQUIRE(EnvironmentProcessor::build(source, 0.0f, environment));

    std::vector<std::vector<float>> atlas;
    std::string error;
    REQUIRE(EnvironmentProcessor::buildOctahedralAtlas(environment, 32, atlas, &error));
    CHECK(error.empty());
    REQUIRE(atlas.size() == 6);
    for (std::size_t mip = 0; mip < atlas.size(); ++mip) {
        const std::uint32_t size = std::max(1u, 32u >> mip);
        REQUIRE(atlas[mip].size() == static_cast<std::size_t>(size) * size * 4u);
        for (std::size_t offset = 0; offset < atlas[mip].size(); offset += 4) {
            CHECK(atlas[mip][offset + 0] == doctest::Approx(color[0]).epsilon(0.01));
            CHECK(atlas[mip][offset + 1] == doctest::Approx(color[1]).epsilon(0.01));
            CHECK(atlas[mip][offset + 2] == doctest::Approx(color[2]).epsilon(0.01));
            CHECK(atlas[mip][offset + 3] == doctest::Approx(1.0f));
        }
    }

    CHECK_FALSE(EnvironmentProcessor::buildOctahedralAtlas(environment, 0, atlas, &error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("environment octahedral atlas applies HDRP texture padding") {
    const std::array<float, 4> color = {3.0f, 5.0f, 7.0f, 1.0f};
    const asset::ImageAsset source = makeImage(64, 32, color);
    EnvironmentImage environment;
    REQUIRE(EnvironmentProcessor::build(source, 0.0f, environment));

    std::vector<std::vector<float>> atlas;
    std::string error;
    REQUIRE(EnvironmentProcessor::buildOctahedralAtlas(environment, 32, atlas, &error, 8, 3));
    CHECK(error.empty());
    REQUIRE(atlas.size() == 6);
    for (std::size_t mip = 0; mip < atlas.size(); ++mip) {
        const std::uint32_t size = std::max(1u, 32u >> mip);
        REQUIRE(atlas[mip].size() == static_cast<std::size_t>(size) * size * 4u);
        for (std::size_t offset = 0; offset < atlas[mip].size(); offset += 4) {
            CHECK(atlas[mip][offset + 0] == doctest::Approx(color[0]).epsilon(0.01));
            CHECK(atlas[mip][offset + 1] == doctest::Approx(color[1]).epsilon(0.01));
            CHECK(atlas[mip][offset + 2] == doctest::Approx(color[2]).epsilon(0.01));
            CHECK(atlas[mip][offset + 3] == doctest::Approx(1.0f));
        }
    }
}

TEST_CASE("environment octahedral atlas padding follows mip scaling") {
    CHECK(EnvironmentProcessor::octahedralAtlasPadding(512, 16, 0, 3) == 16);
    CHECK(EnvironmentProcessor::octahedralAtlasPadding(512, 16, 1, 3) == 8);
    CHECK(EnvironmentProcessor::octahedralAtlasPadding(512, 16, 2, 3) == 4);
    CHECK(EnvironmentProcessor::octahedralAtlasPadding(512, 16, 3, 3) == 2);
    CHECK(EnvironmentProcessor::octahedralAtlasPadding(512, 16, 4, 3) == 2);
    CHECK(EnvironmentProcessor::octahedralAtlasPadding(512, 16, 6, 3) == 2);
}

TEST_CASE("environment octahedral atlas padding changes the border mapping") {
    asset::ImageAsset source = makeImage(64, 32, {0.0f, 0.0f, 0.5f, 1.0f});
    auto* pixels = reinterpret_cast<float*>(source.pixels.data());
    for (uint32_t y = 0; y < source.height; ++y) {
        for (uint32_t x = 0; x < source.width; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * source.width + x) * 4;
            pixels[offset + 0] = static_cast<float>(x) / static_cast<float>(source.width - 1);
            pixels[offset + 1] = static_cast<float>(y) / static_cast<float>(source.height - 1);
        }
    }

    EnvironmentImage environment;
    REQUIRE(EnvironmentProcessor::build(source, 0.0f, environment));
    std::vector<std::vector<float>> unpadded;
    std::vector<std::vector<float>> padded;
    REQUIRE(EnvironmentProcessor::buildOctahedralAtlas(environment, 32, unpadded));
    REQUIRE(EnvironmentProcessor::buildOctahedralAtlas(environment, 32, padded, nullptr, 8, 3));

    const std::size_t corner = 0;
    CHECK(std::abs(padded[0][corner + 0] - unpadded[0][corner + 0]) > 0.01f);
    CHECK(std::abs(padded[0][corner + 1] - unpadded[0][corner + 1]) > 0.01f);
    const std::size_t center = (16u * 32u + 16u) * 4u;
    CHECK(padded[0][center + 0] == doctest::Approx(unpadded[0][center + 0]).epsilon(0.02));
    CHECK(padded[0][center + 1] == doctest::Approx(unpadded[0][center + 1]).epsilon(0.02));
}

TEST_CASE("environment octahedral atlas keeps the positive Z face at its center") {
    std::array<asset::ImageAsset, 6> faces;
    for (asset::ImageAsset& face : faces) {
        face = makeImage(4, 4, {0.0f, 0.0f, 0.0f, 1.0f});
    }
    faces[4] = makeImage(4, 4, {2.0f, 0.0f, 0.0f, 1.0f});
    faces[5] = makeImage(4, 4, {0.0f, 0.0f, 2.0f, 1.0f});

    EnvironmentImage environment;
    REQUIRE(EnvironmentProcessor::buildFromCubemapFaces(faces, 128, environment));
    std::vector<std::vector<float>> atlas;
    REQUIRE(EnvironmentProcessor::buildOctahedralAtlas(environment, 32, atlas));
    const std::vector<float>& base = atlas.front();
    const std::size_t center = (16u * 32u + 16u) * 4u;
    CHECK(base[center + 0] > 1.5f);
    CHECK(base[center + 2] < 0.5f);
}

TEST_CASE("environment processor rejects mismatched cubemap faces") {
    std::array<asset::ImageAsset, 6> faces;
    for (asset::ImageAsset& face : faces) {
        face = makeImage(4, 4, {0.0f, 0.0f, 0.0f, 1.0f});
    }
    faces[3] = makeImage(8, 8, {0.0f, 0.0f, 0.0f, 1.0f});
    EnvironmentImage environment;
    std::string error;
    CHECK_FALSE(EnvironmentProcessor::buildFromCubemapFaces(faces, 128, environment, &error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("environment SH keeps a vertical gradient") {
    asset::ImageAsset source = makeImage(64, 32, {0.0f, 0.0f, 0.0f, 1.0f});
    auto* pixels = reinterpret_cast<float*>(source.pixels.data());
    for (uint32_t y = 0; y < source.height; ++y) {
        const float value = 1.0f - static_cast<float>(y) / static_cast<float>(source.height - 1);
        for (uint32_t x = 0; x < source.width; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * source.width + x) * 4;
            pixels[offset + 0] = value;
            pixels[offset + 1] = value;
            pixels[offset + 2] = value;
        }
    }

    EnvironmentImage environment;
    REQUIRE(EnvironmentProcessor::build(source, 0.0f, environment));
    const Vec3 top = EnvironmentProcessor::evaluateSH(environment.sh, Vec3(0.0f, 1.0f, 0.0f));
    const Vec3 bottom = EnvironmentProcessor::evaluateSH(environment.sh, Vec3(0.0f, -1.0f, 0.0f));
    CHECK(top.x > bottom.x);
    CHECK(top.y > bottom.y);
    CHECK(top.z > bottom.z);
}

TEST_CASE("environment direction and equirect coordinates round trip") {
    const std::array<Vec3, 5> directions = {
        Vec3(0.0f, 0.0f, 1.0f),
        Vec3(1.0f, 0.0f, 0.0f),
        Vec3(0.0f, 1.0f, 0.0f),
        Vec3(0.0f, -1.0f, 0.0f),
        normalize(Vec3(0.3f, 0.7f, -0.2f)),
    };
    for (const Vec3& direction : directions) {
        const Vec2 uv = EnvironmentProcessor::directionToEquirect(direction);
        CHECK(uv.x >= 0.0f);
        CHECK(uv.x <= 1.0f);
        CHECK(uv.y >= 0.0f);
        CHECK(uv.y <= 1.0f);
        const Vec3 rebuilt = EnvironmentProcessor::equirectToDirection(uv);
        CHECK(length(rebuilt - direction) < 1.0e-4f);
    }
}

TEST_CASE("environment processor rejects invalid images") {
    EnvironmentImage environment;
    std::string error;
    CHECK_FALSE(EnvironmentProcessor::build(asset::ImageAsset{}, 0.0f, environment, &error));
    CHECK_FALSE(error.empty());
}

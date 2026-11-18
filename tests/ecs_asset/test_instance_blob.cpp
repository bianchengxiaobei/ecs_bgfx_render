#include "ecs_asset/instance_blob.h"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace hbg;
using namespace hbg::ecs_asset;

namespace {

std::filesystem::path writeBlob(const std::filesystem::path& name,
                                std::uint32_t magic, std::uint32_t version,
                                std::uint32_t count, std::uint32_t stride,
                                std::uint32_t flags, const std::vector<std::array<float, 16>>& records) {
    const std::filesystem::path path = std::filesystem::temp_directory_path() / name;
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
    file.write(reinterpret_cast<const char*>(&version), sizeof(version));
    file.write(reinterpret_cast<const char*>(&count), sizeof(count));
    file.write(reinterpret_cast<const char*>(&stride), sizeof(stride));
    file.write(reinterpret_cast<const char*>(&flags), sizeof(flags));
    for (const auto& record : records) {
        file.write(reinterpret_cast<const char*>(record.data()), sizeof(float) * 16);
    }
    return path;
}

std::array<float, 16> translation(float x, float y, float z) {
    std::array<float, 16> matrix{};
    matrix[0] = 1.0f;
    matrix[5] = 1.0f;
    matrix[10] = 1.0f;
    matrix[12] = x;
    matrix[13] = y;
    matrix[14] = z;
    matrix[15] = 1.0f;
    return matrix;
}

} // namespace

TEST_CASE("loadInstanceBlob reads transforms") {
    constexpr std::uint32_t magic = 0x49534345u;
    const std::filesystem::path path =
        writeBlob("ecs_graphics_instances.ecsinst", magic, 1, 2, 64, 0,
                  {translation(1.0f, 2.0f, 3.0f), translation(4.0f, 5.0f, 6.0f)});

    InstanceBlob blob;
    std::string error;
    REQUIRE(loadInstanceBlob(path, blob, &error));
    CHECK(error.empty());
    CHECK(blob.count == 2);
    CHECK(blob.stride == 64);
    REQUIRE(blob.transforms.size() == 2);
    CHECK(blob.transforms[0].values[12] == doctest::Approx(1.0f));
    CHECK(blob.transforms[0].values[13] == doctest::Approx(2.0f));
    CHECK(blob.transforms[1].values[14] == doctest::Approx(6.0f));
    CHECK(blob.previousTransforms.empty());
}

TEST_CASE("loadInstanceBlob rejects bad magic and truncated payloads") {
    constexpr std::uint32_t goodMagic = 0x49534345u;
    const std::filesystem::path badMagic =
        writeBlob("ecs_graphics_bad_magic.ecsinst", 0u, 1, 1, 64, 0, {translation(0.0f, 0.0f, 0.0f)});
    const std::filesystem::path truncated =
        writeBlob("ecs_graphics_truncated.ecsinst", goodMagic, 1, 2, 64, 0, {translation(0.0f, 0.0f, 0.0f)});

    InstanceBlob blob;
    std::string error;
    CHECK_FALSE(loadInstanceBlob(badMagic, blob, &error));
    CHECK(error.find("magic") != std::string::npos);

    error.clear();
    CHECK_FALSE(loadInstanceBlob(truncated, blob, &error));
    CHECK_FALSE(error.empty());
}


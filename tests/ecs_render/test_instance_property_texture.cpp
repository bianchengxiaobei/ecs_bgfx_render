#include "ecs_render/instance_property_texture.h"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <vector>

using namespace hbg;
using namespace hbg::ecs_render;

TEST_CASE("InstancePropertyTexture packs texels for one instance per slot") {
    InstancePropertyTexture texture;
    REQUIRE(texture.initialize(nullptr, 9, 3, "test.properties"));
    CHECK(texture.initialized());
    CHECK_FALSE(texture.gpuBacked());
    CHECK(texture.width() == 2048);
    CHECK(texture.height() == 1);
    CHECK(texture.texelsPerInstance() == 9);
    CHECK(texture.capacity() == 3);
    REQUIRE(texture.data().size() == 2048);

    std::array<Vec4, 9> values{};
    for (std::uint16_t index = 0; index < values.size(); ++index) {
        values[index] = Vec4(static_cast<float>(index), 0.25f, 0.5f, 0.75f);
    }
    REQUIRE(texture.setSlot(2, values));
    CHECK(texture.data()[18] == values[0]);
    CHECK(texture.data()[26] == values[8]);
    CHECK(texture.flush());
    CHECK_FALSE(texture.setSlot(3, values));

    REQUIRE(texture.setTexel(1, 4, Vec4(9.0f, 8.0f, 7.0f, 6.0f)));
    CHECK(texture.data()[13] == Vec4(9.0f, 8.0f, 7.0f, 6.0f));
    CHECK_FALSE(texture.setTexel(1, 9, Vec4()));
}

TEST_CASE("InstancePropertyTexture wraps 32 vec4 instances into multiple rows") {
    InstancePropertyTexture texture;
    REQUIRE(texture.initialize(nullptr, 32, 100, "test.properties32"));
    CHECK(texture.width() == 2048);
    CHECK(texture.height() == 2);
    REQUIRE(texture.data().size() == 4096);

    std::array<Vec4, 32> values{};
    values[0] = Vec4(1.0f, 2.0f, 3.0f, 4.0f);
    values[31] = Vec4(5.0f, 6.0f, 7.0f, 8.0f);
    REQUIRE(texture.setSlot(99, values));
    const std::size_t base = 99 * 32;
    CHECK(texture.data()[base] == values[0]);
    CHECK(texture.data()[base + 31] == values[31]);
}

TEST_CASE("InstancePropertyTexture supports property sets up to the texture budget") {
    InstancePropertyTexture texture;
    REQUIRE(texture.initialize(nullptr, 512, 2, "test.properties512"));
    CHECK(texture.texelsPerInstance() == 512);
    CHECK(texture.width() == 2048);
    CHECK(texture.height() == 1);
    REQUIRE(texture.data().size() == 2048);

    std::vector<Vec4> values(512);
    values.front() = Vec4(1.0f, 2.0f, 3.0f, 4.0f);
    values.back() = Vec4(5.0f, 6.0f, 7.0f, 8.0f);
    REQUIRE(texture.setSlot(1, values));
    CHECK(texture.data()[512] == values.front());
    CHECK(texture.data()[1023] == values.back());
}

TEST_CASE("InstancePropertyTexture uploads dirty rows only") {
    InstancePropertyTexture texture;
    REQUIRE(texture.initialize(nullptr, 9, 300, "test.properties.upload"));
    CHECK(texture.height() == 2);
    CHECK(texture.dirtyRowCount() == 2);
    CHECK(texture.flush());
    CHECK_FALSE(texture.dirty());
    CHECK(texture.lastUploadFirstRow() == 0);
    CHECK(texture.lastUploadRowCount() == 2);
    CHECK(texture.lastUploadBytes() == 2u * 2048u * sizeof(Vec4));

    std::array<Vec4, 9> values{};
    for (std::uint16_t index = 0; index < values.size(); ++index) {
        values[index] = Vec4(static_cast<float>(index), 1.0f, 2.0f, 3.0f);
    }

    REQUIRE(texture.setSlot(0, values));
    CHECK(texture.dirtyRowCount() == 1);
    CHECK(texture.flush());
    CHECK(texture.lastUploadFirstRow() == 0);
    CHECK(texture.lastUploadRowCount() == 1);
    CHECK(texture.lastUploadBytes() == 2048u * sizeof(Vec4));

    REQUIRE(texture.setSlot(0, values));
    CHECK_FALSE(texture.dirty());

    REQUIRE(texture.setSlot(299, values));
    CHECK(texture.dirtyRowCount() == 1);
    CHECK(texture.flush());
    CHECK(texture.lastUploadFirstRow() == 1);
    CHECK(texture.lastUploadRowCount() == 1);
    REQUIRE(texture.setSlot(226, values));
    CHECK(texture.dirtyRowCount() == 1);
    REQUIRE(texture.setSlot(227, values));
    CHECK(texture.dirtyRowCount() == 2);
    CHECK(texture.flush());
    CHECK(texture.lastUploadFirstRow() == 0);
    CHECK(texture.lastUploadRowCount() == 2);

    REQUIRE(texture.setTexel(0, 0, values[0]));
    CHECK_FALSE(texture.dirty());
    REQUIRE(texture.setTexel(0, 0, Vec4(7.0f, 7.0f, 7.0f, 7.0f)));
    CHECK(texture.dirtyRowCount() == 1);
    CHECK(texture.flush());
    CHECK(texture.lastUploadBytes() == 2048u * sizeof(Vec4));
}

TEST_CASE("InstancePropertyTexture supports property sets beyond the old vec4 cap") {
    InstancePropertyTexture texture;
    REQUIRE(texture.initialize(nullptr, 20'000, 2, "test.properties20000"));
    CHECK(texture.texelsPerInstance() == 20'000);
    CHECK(texture.width() == 2048);
    CHECK(texture.height() == 20);
    REQUIRE(texture.data().size() == 40'960);

    std::vector<Vec4> values(20'000);
    values.front() = Vec4(1.0f, 2.0f, 3.0f, 4.0f);
    values.back() = Vec4(5.0f, 6.0f, 7.0f, 8.0f);
    REQUIRE(texture.setSlot(1, values));
    CHECK(texture.data()[20'000] == values.front());
    CHECK(texture.data()[39'999] == values.back());
}

TEST_CASE("InstancePropertyTexture enforces the expanded texture budget") {
    InstancePropertyTexture invalidTexels;
    CHECK_FALSE(invalidTexels.initialize(nullptr, 1'048'592, 1));
    CHECK_FALSE(invalidTexels.initialize(nullptr, 0, 1));

    InstancePropertyTexture invalidCapacity;
    CHECK_FALSE(invalidCapacity.initialize(nullptr, 4110, 0));

    InstancePropertyTexture validMaxTexels;
    REQUIRE(validMaxTexels.initialize(nullptr, 1'048'591, 1, "test.propertiesMax"));
    CHECK(validMaxTexels.texelsPerInstance() == 1'048'591);
    CHECK(validMaxTexels.height() == 513);

    CHECK(InstancePropertyTexture::maxCapacityFor(1'048'591) == 31);
    InstancePropertyTexture tooManyInstances;
    CHECK_FALSE(tooManyInstances.initialize(nullptr, 1'048'591, 32));

    CHECK(InstancePropertyTexture::maxCapacityFor(4110) == 8164);
    InstancePropertyTexture tooManySmallTexels;
    CHECK_FALSE(tooManySmallTexels.initialize(nullptr, 4110, 8165));

    InstancePropertyTexture tooTall;
    CHECK_FALSE(tooTall.initialize(nullptr, 512, 1'048'577));
}

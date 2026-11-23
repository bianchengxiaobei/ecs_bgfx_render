#include "ecs_occlusion/hi_z.h"

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <limits>
#include <vector>

using namespace hbg;
using namespace hbg::ecs_occlusion;

namespace {

Bounds makeBounds(const Vec3& center, const Vec3& extents) {
    Bounds bounds;
    bounds.min = Vec3(center.x - extents.x, center.y - extents.y, center.z - extents.z);
    bounds.max = Vec3(center.x + extents.x, center.y + extents.y, center.z + extents.z);
    return bounds;
}

Mat4 perspectiveProjection(const float nearPlane, const float farPlane) {
    Mat4 matrix{};
    const float a = farPlane / (nearPlane - farPlane);
    matrix.values[0] = 1.0f;
    matrix.values[5] = 1.0f;
    matrix.values[10] = a;
    matrix.values[11] = -1.0f;
    matrix.values[14] = farPlane * nearPlane / (nearPlane - farPlane);
    return matrix;
}

Mat4 homogeneousPerspectiveProjection(const float nearPlane, const float farPlane) {
    Mat4 matrix = perspectiveProjection(nearPlane, farPlane);
    matrix.values[10] = (farPlane + nearPlane) / (nearPlane - farPlane);
    matrix.values[14] = 2.0f * farPlane * nearPlane / (nearPlane - farPlane);
    return matrix;
}

} // namespace

TEST_CASE("Hi-Z build creates a max depth chain") {
    const std::array<float, 16> depth{
        0.1f, 0.2f, 0.3f, 0.4f,
        0.5f, 0.6f, 0.7f, 0.8f,
        0.9f, 0.1f, 0.2f, 0.3f,
        0.4f, 0.5f, 0.6f, 0.7f,
    };

    HiZBuffer buffer;
    std::string error;
    REQUIRE(buffer.build(depth, 4, 4, &error));
    CHECK(error.empty());
    CHECK(buffer.valid());
    CHECK(buffer.width() == 4);
    CHECK(buffer.height() == 4);
    CHECK(buffer.mipCount() == 3);
    CHECK(buffer.mipWidth(0) == 4);
    CHECK(buffer.mipHeight(0) == 4);
    CHECK(buffer.mipWidth(1) == 2);
    CHECK(buffer.mipHeight(1) == 2);
    CHECK(buffer.mipWidth(2) == 1);
    CHECK(buffer.mipHeight(2) == 1);
    CHECK(buffer.mip(0).size() == 16);
    CHECK(buffer.mip(1).size() == 4);
    CHECK(buffer.mip(2).size() == 1);

    const std::span<const float> mip1 = buffer.mip(1);
    CHECK(mip1[0] == doctest::Approx(0.6f));
    CHECK(mip1[1] == doctest::Approx(0.8f));
    CHECK(mip1[2] == doctest::Approx(0.9f));
    CHECK(mip1[3] == doctest::Approx(0.7f));
    CHECK(buffer.mip(2)[0] == doctest::Approx(0.9f));
}

TEST_CASE("Hi-Z odd dimensions retain edge pixels in the max chain") {
    std::vector<float> depth(5 * 3, 0.1f);
    depth[4 * 3 + 2] = 0.9f;
    HiZBuffer buffer;
    REQUIRE(buffer.build(depth, 5, 3));
    CHECK(buffer.mipCount() == 4);
    CHECK(buffer.mipWidth(1) == 3);
    CHECK(buffer.mipHeight(1) == 2);
    CHECK(buffer.mipWidth(2) == 2);
    CHECK(buffer.mipHeight(2) == 1);
    CHECK(buffer.mip(1)[1 * 3 + 2] == doctest::Approx(0.9f));
    CHECK(buffer.mip(2)[1] == doctest::Approx(0.9f));
    CHECK(buffer.mip(3)[0] == doctest::Approx(0.9f));
}

TEST_CASE("Hi-Z build validates dimensions and sanitizes depth") {
    HiZBuffer buffer;
    std::string error;
    CHECK_FALSE(buffer.build({}, 0, 4, &error));
    CHECK_FALSE(error.empty());
    CHECK_FALSE(buffer.valid());

    error.clear();
    CHECK_FALSE(buffer.build({}, 4, 4, &error));
    CHECK_FALSE(error.empty());

    const std::array<float, 4> depth{
        std::numeric_limits<float>::quiet_NaN(),
        -1.0f,
        2.0f,
        std::numeric_limits<float>::infinity(),
    };
    REQUIRE(buffer.build(depth, 2, 2, &error));
    CHECK(error.empty());
    CHECK(buffer.mip(0)[0] == 1.0f);
    CHECK(buffer.mip(0)[1] == 0.0f);
    CHECK(buffer.mip(0)[2] == 1.0f);
    CHECK(buffer.mip(0)[3] == 1.0f);
}

TEST_CASE("Hi-Z projects orthographic bounds to screen pixels") {
    HiZView view;
    view.projection = ProjectionType::Orthographic;
    view.viewProjection = Mat4::identity();

    HiZScreenBounds screen;
    const Bounds bounds = makeBounds(Vec3(0.0f, 0.0f, 0.5f), Vec3(0.25f, 0.25f, 0.25f));
    REQUIRE(projectBounds(bounds, view, 800, 600, screen));
    CHECK(screen.valid);
    CHECK(screen.minX == doctest::Approx(300.0f));
    CHECK(screen.maxX == doctest::Approx(500.0f));
    CHECK(screen.minY == doctest::Approx(225.0f));
    CHECK(screen.maxY == doctest::Approx(375.0f));
    CHECK(screen.nearestDepth == doctest::Approx(0.25f));

    HiZView bottomLeft = view;
    bottomLeft.originBottomLeft = true;
    const Bounds upper =
        makeBounds(Vec3(0.0f, 0.25f, 0.5f), Vec3(0.25f, 0.25f, 0.25f));
    REQUIRE(projectBounds(upper, bottomLeft, 800, 600, screen));
    CHECK(screen.minY == doctest::Approx(300.0f));
    CHECK(screen.maxY == doctest::Approx(450.0f));
}

TEST_CASE("Hi-Z projects perspective bounds and clips at the near plane") {
    HiZView view;
    view.projection = ProjectionType::Perspective;
    view.nearPlane = 0.1f;
    view.viewProjection = perspectiveProjection(0.1f, 100.0f);

    HiZScreenBounds screen;
    const Bounds interior =
        makeBounds(Vec3(0.0f, 0.0f, -5.0f), Vec3(0.5f, 0.5f, 0.5f));
    REQUIRE(projectBounds(interior, view, 320, 180, screen));
    CHECK(screen.valid);
    CHECK(screen.minX >= 0.0f);
    CHECK(screen.maxX <= 320.0f);
    CHECK(screen.minY >= 0.0f);
    CHECK(screen.maxY <= 180.0f);
    CHECK(screen.nearestDepth > 0.0f);
    CHECK(screen.nearestDepth < 1.0f);

    const Bounds crossing =
        makeBounds(Vec3(0.0f, 0.0f, 0.0f), Vec3(0.5f, 0.5f, 1.0f));
    REQUIRE(projectBounds(crossing, view, 320, 180, screen));
    CHECK(screen.valid);
    CHECK(screen.nearestDepth == 0.0f);

    const Bounds behind =
        makeBounds(Vec3(0.0f, 0.0f, 2.0f), Vec3(0.5f, 0.5f, 0.5f));
    CHECK_FALSE(projectBounds(behind, view, 320, 180, screen));
}

TEST_CASE("Hi-Z maps homogeneous NDC depth into the depth texture range") {
    const Bounds bounds = makeBounds(Vec3(0.0f, 0.0f, -5.0f), Vec3(0.5f, 0.5f, 0.5f));

    HiZView legacy;
    legacy.projection = ProjectionType::Perspective;
    legacy.nearPlane = 0.1f;
    legacy.viewProjection = perspectiveProjection(0.1f, 100.0f);

    HiZView homogeneous = legacy;
    homogeneous.homogeneousDepth = true;
    homogeneous.viewProjection = homogeneousPerspectiveProjection(0.1f, 100.0f);

    HiZScreenBounds legacyBounds;
    HiZScreenBounds homogeneousBounds;
    REQUIRE(projectBounds(bounds, legacy, 320, 180, legacyBounds));
    REQUIRE(projectBounds(bounds, homogeneous, 320, 180, homogeneousBounds));
    CHECK(homogeneousBounds.nearestDepth ==
          doctest::Approx(legacyBounds.nearestDepth));
    CHECK(homogeneousBounds.nearestDepth > 0.0f);
    CHECK(homogeneousBounds.nearestDepth < 1.0f);
}

TEST_CASE("Hi-Z conservative test rejects only fully hidden boxes") {
    std::vector<float> depth(8 * 8, 0.5f);
    HiZBuffer buffer;
    REQUIRE(buffer.build(depth, 8, 8));

    HiZView view;
    view.projection = ProjectionType::Orthographic;
    view.viewProjection = Mat4::identity();
    view.depthBias = 0.0f;

    HiZTestStats stats;
    CHECK(buffer.test(makeBounds(Vec3(0.0f, 0.0f, 0.8f), Vec3(0.5f, 0.5f, 0.1f)),
                      view, &stats) == HiZResult::Occluded);
    CHECK(stats.tests == 1);
    CHECK(stats.occluded == 1);
    CHECK(stats.mipSamples >= 1);

    CHECK(buffer.test(makeBounds(Vec3(0.0f, 0.0f, 0.2f), Vec3(0.5f, 0.5f, 0.1f)),
                      view) == HiZResult::Visible);
    CHECK(buffer.test(makeBounds(Vec3(0.0f, 0.0f, 0.5f), Vec3(0.5f, 0.5f, 0.4f)),
                      view) == HiZResult::Visible);
    CHECK(buffer.test(makeBounds(Vec3(2.0f, 0.0f, 0.8f), Vec3(0.5f, 0.5f, 0.1f)),
                      view) == HiZResult::Visible);

    std::fill(depth.begin(), depth.end(), 1.0f);
    REQUIRE(buffer.build(depth, 8, 8));
    CHECK(buffer.test(makeBounds(Vec3(0.0f, 0.0f, 0.8f), Vec3(0.5f, 0.5f, 0.1f)),
                      view) == HiZResult::Visible);
}

TEST_CASE("Hi-Z test bounds mip sampling and stays conservative") {
    std::vector<float> depth(8 * 8, 0.5f);
    depth[7] = 1.0f;
    HiZBuffer buffer;
    REQUIRE(buffer.build(depth, 8, 8));

    HiZView view;
    view.projection = ProjectionType::Orthographic;
    view.viewProjection = Mat4::identity();
    view.depthBias = 0.0f;

    HiZTestStats stats;
    CHECK(buffer.test(makeBounds(Vec3(0.0f, 0.0f, 0.8f), Vec3(0.95f, 0.95f, 0.1f)),
                      view, &stats) == HiZResult::Visible);
    CHECK(stats.mipSamples <= 4);

    stats = {};
    CHECK(buffer.test(makeBounds(Vec3(0.0f, 0.0f, 0.8f), Vec3(0.1f, 0.1f, 0.1f)),
                      view, &stats) == HiZResult::Occluded);
    CHECK(stats.mipSamples <= 4);
}

TEST_CASE("Hi-Z depth bias makes near misses visible") {
    std::vector<float> depth(4 * 4, 0.5f);
    HiZBuffer buffer;
    REQUIRE(buffer.build(depth, 4, 4));

    HiZView view;
    view.projection = ProjectionType::Orthographic;
    view.viewProjection = Mat4::identity();
    view.depthBias = 1.0e-4f;

    CHECK(buffer.test(makeBounds(Vec3(0.0f, 0.0f, 0.50105f), Vec3(0.1f, 0.1f, 0.001f)),
                      view) == HiZResult::Visible);
    CHECK(buffer.test(makeBounds(Vec3(0.0f, 0.0f, 0.6f), Vec3(0.1f, 0.1f, 0.001f)),
                      view) == HiZResult::Occluded);
}

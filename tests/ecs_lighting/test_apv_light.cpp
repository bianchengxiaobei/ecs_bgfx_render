#include "ecs_lighting/apv_bake.h"
#include "ecs_lighting/probes.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

namespace {

using namespace hbg;
using namespace hbg::ecs_lighting;

ApvBakeTriangle makeTriangle(const Vec3& a, const Vec3& b, const Vec3& c,
                             const bool solid = false) {
    ApvBakeTriangle triangle;
    triangle.a = a;
    triangle.b = b;
    triangle.c = c;
    triangle.solid = solid;
    return triangle;
}

ApvVolumeDesc makeVolume() {
    ApvVolumeDesc desc;
    desc.name = "light";
    desc.min = Vec3(-1.0f, 1.0f, -1.0f);
    desc.max = Vec3(1.0f, 2.0f, 1.0f);
    desc.minDistanceBetweenProbes = 1.0f;
    desc.simplificationLevels = 2;
    desc.shBands = 2;
    desc.bake.samplesPerProbe = 16;
    desc.bake.indirectBounces = 1;
    desc.bake.dilationDistance = 0.0f;
    desc.bake.maxProbes = 5000;
    desc.bake.seed = 1234;
    return desc;
}

std::vector<ApvBakeTriangle> makeFloor() {
    return {
        makeTriangle(Vec3(-10.0f, 0.0f, -10.0f), Vec3(10.0f, 0.0f, -10.0f),
                     Vec3(-10.0f, 0.0f, 10.0f)),
        makeTriangle(Vec3(10.0f, 0.0f, -10.0f), Vec3(10.0f, 0.0f, 10.0f),
                     Vec3(-10.0f, 0.0f, 10.0f))};
}

} // namespace

TEST_CASE("APV lighting keeps a constant sky in SH") {
    const ApvVolumeDesc desc = makeVolume();
    ApvBvh bvh;
    ApvBakeLighting lighting;
    lighting.environment.skyColor = Vec3(0.2f, 0.4f, 0.6f);
    lighting.environment.skyIntensity = 1.0f;

    ApvBakeResult result;
    REQUIRE(bakeApvVolume(desc, bvh, lighting, result));

    REQUIRE(!result.volume.probes.empty());
    for (const ecs::SHCoefficients& sh : result.volume.probes) {
        const Vec3 color = evaluateSH9(sh, Vec3(0.3f, 0.2f, 1.0f));
        CHECK(color.x == doctest::Approx(0.2f));
        CHECK(color.y == doctest::Approx(0.4f));
        CHECK(color.z == doctest::Approx(0.6f));
    }
    CHECK(result.stats.lightSamples == 0);
}

TEST_CASE("APV lighting projects a directional light into SH") {
    const ApvVolumeDesc desc = makeVolume();
    ApvBvh bvh;
    ApvBakeLighting lighting;
    lighting.environment.enabled = false;
    ApvBakeLight light;
    light.type = ApvBakeLightType::Directional;
    light.color = Vec3(1.0f, 1.0f, 1.0f);
    light.intensity = 1.0f;
    lighting.lights.push_back(light);

    ApvBakeResult result;
    REQUIRE(bakeApvVolume(desc, bvh, lighting, result));

    REQUIRE(!result.volume.probes.empty());
    const ecs::SHCoefficients& sh = result.volume.probes[0];
    const float lit = evaluateSH9(sh, Vec3(0.0f, 0.0f, 1.0f)).x;
    const float shadowed = evaluateSH9(sh, Vec3(0.0f, 0.0f, -1.0f)).x;
    CHECK(lit > 0.9f);
    CHECK(lit < 1.2f);
    CHECK(shadowed < 0.15f);
    CHECK(result.stats.shadowRays > 0);
}

TEST_CASE("APV lighting shadows direct light using the BVH") {
    ApvBvh bvh;
    bvh.build({
        makeTriangle(Vec3(-10.0f, -10.0f, 0.0f), Vec3(10.0f, -10.0f, 0.0f),
                     Vec3(-10.0f, 10.0f, 0.0f)),
        makeTriangle(Vec3(10.0f, -10.0f, 0.0f), Vec3(10.0f, 10.0f, 0.0f),
                     Vec3(-10.0f, 10.0f, 0.0f))});

    CHECK(bvh.occluded(Vec3(0.0f, 0.0f, 1.0f), Vec3(0.0f, 0.0f, -1.0f), 10.0f));
    CHECK_FALSE(bvh.occluded(Vec3(0.0f, 0.0f, 1.0f), Vec3(0.0f, 0.0f, 1.0f), 10.0f));
}

TEST_CASE("APV lighting traces indirect sky through a diffuse floor") {
    const ApvVolumeDesc desc = makeVolume();
    ApvBvh bvh;
    bvh.build(makeFloor());
    ApvBakeLighting lighting;
    lighting.environment.skyColor = Vec3(0.2f, 0.4f, 0.6f);
    lighting.environment.skyIntensity = 1.0f;

    ApvBakeResult result;
    REQUIRE(bakeApvVolume(desc, bvh, lighting, result));

    CHECK(result.stats.pathRays > 0);
    CHECK(result.stats.lightSamples > 0);
    REQUIRE(!result.volume.probes.empty());
    const ecs::SHCoefficients& sh = result.volume.probes[0];
    const Vec3 down = evaluateSH9(sh, Vec3(0.0f, -1.0f, 0.0f));
    CHECK(std::isfinite(down.x));
    CHECK(std::isfinite(down.y));
    CHECK(std::isfinite(down.z));
    CHECK(down.x > 0.0f);
}

TEST_CASE("APV lighting is deterministic") {
    const ApvBakeLighting lighting = [] {
        ApvBakeLighting result;
        result.environment.skyColor = Vec3(0.2f, 0.4f, 0.6f);
        ApvBakeLight light;
        light.type = ApvBakeLightType::Point;
        light.color = Vec3(1.0f, 0.8f, 0.6f);
        light.intensity = 4.0f;
        light.range = 10.0f;
        light.world = Mat4::identity();
        light.world.values[13] = 2.0f;
        result.lights.push_back(light);
        return result;
    }();
    const ApvVolumeDesc desc = makeVolume();
    ApvBvh bvh;
    bvh.build({makeTriangle(Vec3(-5.0f, 0.0f, -5.0f), Vec3(5.0f, 0.0f, -5.0f),
                            Vec3(-5.0f, 0.0f, 5.0f)),
               makeTriangle(Vec3(5.0f, 0.0f, -5.0f), Vec3(5.0f, 0.0f, 5.0f),
                            Vec3(-5.0f, 0.0f, 5.0f))});

    ApvBakeResult first;
    ApvBakeResult second;
    REQUIRE(bakeApvVolume(desc, bvh, lighting, first));
    REQUIRE(bakeApvVolume(desc, bvh, lighting, second));

    CHECK(first.volume.probes.size() == second.volume.probes.size());
    CHECK(std::equal(first.volume.probes.begin(), first.volume.probes.end(),
                     second.volume.probes.begin()));
    CHECK(first.volume.validity.size() == second.volume.validity.size());
    CHECK(std::equal(first.volume.validity.begin(), first.volume.validity.end(),
                     second.volume.validity.begin()));
    CHECK(first.stats.lightSamples == second.stats.lightSamples);
    CHECK(first.stats.shadowRays == second.stats.shadowRays);
}
TEST_CASE("APV lighting projects directional light with L1 SH") {
    ApvVolumeDesc desc = makeVolume();
    desc.shBands = 1;
    ApvBvh bvh;
    ApvBakeLighting lighting;
    lighting.environment.enabled = false;
    ApvBakeLight light;
    light.type = ApvBakeLightType::Directional;
    light.color = Vec3(1.0f, 1.0f, 1.0f);
    light.intensity = 1.0f;
    lighting.lights.push_back(light);

    ApvBakeResult result;
    REQUIRE(bakeApvVolume(desc, bvh, lighting, result));

    REQUIRE(!result.volume.probes.empty());
    const ecs::SHCoefficients& sh = result.volume.probes[0];
    const float lit = evaluateSH9(sh, Vec3(0.0f, 0.0f, 1.0f)).x;
    const float shadowed = evaluateSH9(sh, Vec3(0.0f, 0.0f, -1.0f)).x;
    CHECK(lit == doctest::Approx(0.75f).epsilon(0.1f));
    CHECK(shadowed < 1.0e-3f);
}

TEST_CASE("APV lighting handles emissive surfaces and a point light") {
    const ApvVolumeDesc desc = makeVolume();
    std::vector<ApvBakeTriangle> triangles = makeFloor();
    for (ApvBakeTriangle& triangle : triangles) {
        triangle.emissive = Vec3(0.5f, 0.25f, 0.1f);
    }
    ApvBvh bvh;
    bvh.build(std::move(triangles));

    ApvBakeLighting lighting;
    lighting.environment.enabled = false;
    ApvBakeLight light;
    light.type = ApvBakeLightType::Point;
    light.color = Vec3(1.0f, 0.8f, 0.6f);
    light.intensity = 4.0f;
    light.range = 10.0f;
    light.world.values[13] = 2.0f;
    lighting.lights.push_back(light);

    ApvBakeResult result;
    REQUIRE(bakeApvVolume(desc, bvh, lighting, result));
    CHECK(result.stats.emissiveHits > 0);
    CHECK(result.stats.shadowRays > 0);
    REQUIRE(!result.volume.probes.empty());
    const ecs::SHCoefficients& sh = result.volume.probes[0];
    for (const Vec4& value : sh.sh) {
        CHECK(std::isfinite(value.x));
        CHECK(std::isfinite(value.y));
        CHECK(std::isfinite(value.z));
        CHECK(std::isfinite(value.w));
    }
}

TEST_CASE("APV bakes sky occlusion separately from static SH") {
    ApvVolumeDesc desc = makeVolume();
    desc.sky = ApvSkyMode::Occlusion;
    desc.bake.skyOcclusionSamples = 64;
    desc.bake.samplesPerProbe = 8;
    ApvBvh bvh;
    bvh.build(makeFloor());
    ApvBakeLighting lighting;
    lighting.environment.skyColor = Vec3(0.2f, 0.4f, 0.6f);
    lighting.environment.skyIntensity = 1.0f;

    ApvBakeResult result;
    REQUIRE(bakeApvVolume(desc, bvh, lighting, result));
    CHECK((result.volume.header.flags & ApvFlagHasSkyOcclusion) != 0);
    REQUIRE(result.volume.skyOcclusion.size() == result.volume.probes.size());
    CHECK(result.stats.skyOcclusionRays > 0);
    CHECK(result.stats.skyOcclusionProbes > 0);
    for (const ecs::SHCoefficients& sh : result.volume.probes) {
        const Vec3 value = evaluateSH9(sh, Vec3(0.0f, 1.0f, 0.0f));
        CHECK(std::fabs(value.x) < 0.02f);
        CHECK(std::fabs(value.y) < 0.02f);
        CHECK(std::fabs(value.z) < 0.02f);
    }

    const Vec4& occlusion = result.volume.skyOcclusion.front();
    CHECK(occlusion.x > 0.35f);
    CHECK(occlusion.x < 0.65f);
    CHECK(occlusion.z > 0.05f);
}

TEST_CASE("APV occlusion matches baked sky for a constant sky") {
    ApvVolumeDesc bakedDesc = makeVolume();
    ApvVolumeDesc occlusionDesc = makeVolume();
    occlusionDesc.sky = ApvSkyMode::Occlusion;
    occlusionDesc.bake.skyOcclusionSamples = 32;
    ApvBvh bvh;
    ApvBakeLighting lighting;
    lighting.environment.skyColor = Vec3(0.2f, 0.4f, 0.6f);
    lighting.environment.skyIntensity = 1.0f;

    ApvBakeResult baked;
    ApvBakeResult occlusion;
    REQUIRE(bakeApvVolume(bakedDesc, bvh, lighting, baked));
    REQUIRE(bakeApvVolume(occlusionDesc, bvh, lighting, occlusion));

    const ecs::SHCoefficients sky = makeConstantSH(Vec3(0.2f, 0.4f, 0.6f));
    REQUIRE(!occlusion.volume.probes.empty());
    const ecs::SHCoefficients combined = combineApvSkyOcclusion(
        occlusion.volume.probes.front(), occlusion.volume.skyOcclusion.front(), sky,
        occlusion.volume.header.shBands);
    for (const Vec3 normal : {Vec3(0.0f, 1.0f, 0.0f), Vec3(0.0f, -1.0f, 0.0f),
                              Vec3(1.0f, 0.0f, 0.0f)}) {
        const Vec3 bakedValue = evaluateSH9(baked.volume.probes.front(), normal);
        const Vec3 occlusionValue = evaluateSH9(combined, normal);
        CHECK(occlusionValue.x == doctest::Approx(bakedValue.x).epsilon(0.01f));
        CHECK(occlusionValue.y == doctest::Approx(bakedValue.y).epsilon(0.01f));
        CHECK(occlusionValue.z == doctest::Approx(bakedValue.z).epsilon(0.01f));
    }
}

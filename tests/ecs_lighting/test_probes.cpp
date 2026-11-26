#include "ecs/world.h"
#include "ecs_lighting/probes.h"

#include <doctest/doctest.h>

#include <array>
#include <string>

using namespace hbg;
using namespace hbg::ecs_lighting;

namespace {

ecs::SHCoefficients constantColor(float r, float g, float b) {
    return makeConstantSH(Vec3(r, g, b));
}

LightProbeVolume makeGradientVolume() {
    LightProbeVolume volume;
    volume.name = "gradient";
    volume.min = Vec3(0.0f, 0.0f, 0.0f);
    volume.max = Vec3(1.0f, 1.0f, 1.0f);
    volume.resolution = {2, 2, 2};
    for (std::uint32_t z = 0; z < 2; ++z) {
        for (std::uint32_t y = 0; y < 2; ++y) {
            for (std::uint32_t x = 0; x < 2; ++x) {
                volume.sh.push_back(constantColor(static_cast<float>(x),
                                                  static_cast<float>(y),
                                                  static_cast<float>(z)));
            }
        }
    }
    return volume;
}

ProbeSet makeTetrahedronProbes() {
    ProbeSet set;
    set.probes = {
        ProbeSample{Vec3(0.0f, 0.0f, 0.0f), constantColor(1.0f, 0.0f, 0.0f)},
        ProbeSample{Vec3(1.0f, 0.0f, 0.0f), constantColor(0.0f, 1.0f, 0.0f)},
        ProbeSample{Vec3(0.0f, 1.0f, 0.0f), constantColor(0.0f, 0.0f, 1.0f)},
        ProbeSample{Vec3(0.0f, 0.0f, 1.0f), constantColor(1.0f, 1.0f, 1.0f)},
    };
    set.tetrahedra = {{{0, 1, 2, 3}}};
    return set;
}

} // namespace

TEST_CASE("constant SH evaluates to its diffuse color") {
    const ecs::SHCoefficients sh = constantColor(0.2f, 0.4f, 0.6f);
    const Vec3 color = evaluateSH9(sh, Vec3(0.0f, 0.0f, 1.0f));
    CHECK(color.x == doctest::Approx(0.2f));
    CHECK(color.y == doctest::Approx(0.4f));
    CHECK(color.z == doctest::Approx(0.6f));
}

TEST_CASE("packUnitySHCoefficients matches the Unity SHCoefficients layout") {
    std::array<std::array<float, 9>, 3> coefficients{};
    coefficients[0][0] = 0.8f;
    coefficients[0][3] = 0.3f;
    coefficients[0][6] = 0.2f;
    coefficients[1][8] = 0.7f;
    const ecs::SHCoefficients sh = packUnitySHCoefficients(coefficients);
    CHECK(sh.sh[0] == Vec4(0.3f, 0.0f, 0.0f, 0.6f));
    CHECK(sh.sh[6] == Vec4(0.0f, 0.7f, 0.0f, 1.0f));
    CHECK(sh.sh[7] == Vec4(1.0f, 1.0f, 1.0f, 1.0f));

    const ecs::SHCoefficients occluded =
        packUnitySHCoefficients(coefficients, Vec4(0.25f, 0.5f, 0.75f, 1.0f));
    CHECK(occluded.sh[7] == Vec4(0.25f, 0.5f, 0.75f, 1.0f));
}

TEST_CASE("probe interpolation uses tetrahedral weights and nearest fallback") {
    const ProbeSet set = makeTetrahedronProbes();
    std::string error;
    REQUIRE(validateProbeSet(set, &error));
    CHECK(error.empty());

    ecs::SHCoefficients sh;
    REQUIRE(interpolateProbeSH(set, Vec3(0.25f, 0.25f, 0.25f), sh, &error));
    CHECK(sh.sh[0].w == doctest::Approx(0.5f));
    CHECK(sh.sh[1].w == doctest::Approx(0.5f));
    CHECK(sh.sh[2].w == doctest::Approx(0.5f));

    REQUIRE(interpolateProbeSH(set, Vec3(8.0f, 0.0f, 0.0f), sh, &error));
    CHECK(sh.sh[0].w == doctest::Approx(0.0f));
    CHECK(sh.sh[1].w == doctest::Approx(1.0f));
}

TEST_CASE("light probe volume samples trilinear SH and clamps outside bounds") {
    const LightProbeVolume volume = makeGradientVolume();
    std::string error;
    REQUIRE(validateLightProbeVolume(volume, &error));
    CHECK(error.empty());

    ecs::SHCoefficients sh;
    REQUIRE(sampleLightProbeVolumeSH(volume, Vec3(0.5f, 0.5f, 0.5f), sh, &error));
    CHECK(sh.sh[0].w == doctest::Approx(0.5f));
    CHECK(sh.sh[1].w == doctest::Approx(0.5f));
    CHECK(sh.sh[2].w == doctest::Approx(0.5f));

    REQUIRE(sampleLightProbeVolumeSH(volume, Vec3(-1.0f, -1.0f, -1.0f), sh, &error));
    CHECK(sh.sh[0].w == doctest::Approx(0.0f));
    REQUIRE(sampleLightProbeVolumeSH(volume, Vec3(2.0f, 2.0f, 2.0f), sh, &error));
    CHECK(sh.sh[0].w == doctest::Approx(1.0f));
    CHECK(sh.sh[1].w == doctest::Approx(1.0f));
    CHECK(sh.sh[2].w == doctest::Approx(1.0f));
}

TEST_CASE("validateLightProbeVolume rejects wrong SH count and invalid bounds") {
    LightProbeVolume volume = makeGradientVolume();
    std::string error;
    volume.sh.pop_back();
    CHECK_FALSE(validateLightProbeVolume(volume, &error));
    CHECK(error.find("requires 8 SH entries") != std::string::npos);

    volume = makeGradientVolume();
    volume.max.x = volume.min.x;
    error.clear();
    CHECK_FALSE(validateLightProbeVolume(volume, &error));
    CHECK(error.find("max must be greater than min") != std::string::npos);
}

TEST_CASE("updateProxyVolumeProbeEntities updates moved entities") {
    ecs::World world;
    const std::vector<LightProbeVolume> volumes{makeGradientVolume()};
    const entt::entity entity = world.create();
    ecs::LocalToWorld transform;
    transform.value.values[12] = 1.0f;
    world.registry().emplace<ecs::LocalToWorld>(entity, transform);
    world.registry().emplace<ecs::ProxyVolumeProbeTag>(entity,
                                                       ecs::ProxyVolumeProbeTag{0});
    world.registry().emplace<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(
        entity, ecs::BuiltinMaterialPropertyUnity_SHCoefficients{});

    std::string error;
    CHECK(updateProxyVolumeProbeEntities(world.registry(), volumes, &error) == 1);
    CHECK(error.empty());
    const auto& sh = world.registry()
                         .get<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(entity)
                         .value;
    CHECK(sh.sh[0].w == doctest::Approx(1.0f));
    CHECK(updateProxyVolumeProbeEntities(world.registry(), volumes, &error) == 0);

    world.registry().patch<ecs::LocalToWorld>(entity, [](ecs::LocalToWorld& value) {
        value.value.values[12] = 0.0f;
    });
    CHECK(updateProxyVolumeProbeEntities(world.registry(), volumes, &error) == 1);
    const auto& moved = world.registry()
                            .get<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(entity)
                            .value;
    CHECK(moved.sh[0].w == doctest::Approx(0.0f));
}

TEST_CASE("validateProbeSet rejects invalid and degenerate tetrahedra") {
    ProbeSet set = makeTetrahedronProbes();
    set.tetrahedra[0][3] = 9;
    std::string error;
    CHECK_FALSE(validateProbeSet(set, &error));
    CHECK(error.find("unknown probe") != std::string::npos);

    set = makeTetrahedronProbes();
    set.probes[2].position = set.probes[1].position;
    set.probes[3].position = set.probes[1].position;
    error.clear();
    CHECK_FALSE(validateProbeSet(set, &error));
    CHECK(error.find("degenerate") != std::string::npos);
}

TEST_CASE("updateBlendProbeEntities updates changed blend probe SH") {
    ecs::World world;
    const ProbeSet set = makeTetrahedronProbes();

    const entt::entity entity = world.create();
    ecs::LocalToWorld transform;
    transform.value.values[12] = 0.25f;
    transform.value.values[13] = 0.25f;
    transform.value.values[14] = 0.25f;
    world.registry().emplace<ecs::LocalToWorld>(entity, transform);
    world.registry().emplace<ecs::BlendProbeTag>(entity);
    world.registry().emplace<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(
        entity, ecs::BuiltinMaterialPropertyUnity_SHCoefficients{});

    std::string error;
    CHECK(updateBlendProbeEntities(world.registry(), set, &error) == 1);
    CHECK(error.empty());
    const auto& sh =
        world.registry()
            .get<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(entity)
            .value;
    CHECK(sh.sh[0].w == doctest::Approx(0.5f));

    CHECK(updateBlendProbeEntities(world.registry(), set, &error) == 0);

    world.registry().patch<ecs::LocalToWorld>(
        entity, [](ecs::LocalToWorld& value) {
            value.value.values[12] = 20.0f;
        });
    CHECK(updateBlendProbeEntities(world.registry(), set, &error) == 1);
    const auto& moved =
        world.registry()
            .get<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(entity)
            .value;
    CHECK(moved.sh[1].w == doctest::Approx(1.0f));
}

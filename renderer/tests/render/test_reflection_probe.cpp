#include "render/scene/reflection_probe.h"

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <vector>

using namespace hbg;
using namespace hbg::render;

TEST_CASE("reflection probe capture face views follow the HDRP cubemap order") {
    const Vec3 position(2.0f, 3.0f, 4.0f);
    const std::array<Vec3, 6> forwards = {
        Vec3(1.0f, 0.0f, 0.0f),  Vec3(-1.0f, 0.0f, 0.0f), Vec3(0.0f, 1.0f, 0.0f),
        Vec3(0.0f, -1.0f, 0.0f), Vec3(0.0f, 0.0f, 1.0f),  Vec3(0.0f, 0.0f, -1.0f),
    };
    const std::array<Vec3, 6> ups = {
        Vec3(0.0f, 1.0f, 0.0f),  Vec3(0.0f, 1.0f, 0.0f), Vec3(0.0f, 0.0f, 1.0f),
        Vec3(0.0f, 0.0f, 1.0f), Vec3(0.0f, 1.0f, 0.0f), Vec3(0.0f, 1.0f, 0.0f),
    };

    for (std::size_t face = 0; face < forwards.size(); ++face) {
        const Mat4 view = reflectionProbeFaceView(position, face);
        CHECK(transformPoint(view, position) == Vec3(0.0f, 0.0f, 0.0f));
        const Vec3 forward = transformDirection(view, forwards[face]);
        CHECK(forward.z < -0.99f);
        CHECK(std::abs(forward.x) < 1.0e-5f);
        CHECK(std::abs(forward.y) < 1.0e-5f);
        const Vec3 up = transformDirection(view, ups[face]);
        CHECK(up.y > 0.99f);
    }
}

TEST_CASE("reflection probe box transform follows local axes") {
    ReflectionProbe probe;
    probe.position = Vec3(1.0f, 2.0f, 3.0f);
    probe.boxExtents = Vec3(2.0f, 3.0f, 4.0f);

    const Mat4 toWorld = probeToWorld(probe);
    CHECK(transformPoint(toWorld, Vec3(0.0f, 0.0f, 0.0f)) == Vec3(1.0f, 2.0f, 3.0f));
    CHECK(transformPoint(toWorld, Vec3(1.0f, 0.0f, 0.0f)) == Vec3(2.0f, 2.0f, 3.0f));
    CHECK(transformPoint(toWorld, Vec3(0.0f, 1.0f, 0.0f)) == Vec3(1.0f, 3.0f, 3.0f));
    CHECK(transformPoint(toWorld, Vec3(0.0f, 0.0f, 1.0f)) == Vec3(1.0f, 2.0f, 4.0f));

    CHECK(probeContainsWorld(probe, Vec3(1.0f, 2.0f, 3.0f)));
    CHECK(probeContainsWorld(probe, Vec3(2.9f, 4.9f, 6.9f)));
    CHECK_FALSE(probeContainsWorld(probe, Vec3(3.1f, 2.0f, 3.0f)));
    CHECK_FALSE(probeContainsWorld(probe, Vec3(1.0f, 5.1f, 3.0f)));
}

TEST_CASE("reflection probe rotation turns the local box axes") {
    ReflectionProbe probe;
    probe.rotation = Vec3(0.0f, 90.0f, 0.0f);
    probe.boxExtents = Vec3(2.0f, 1.0f, 1.0f);

    const Mat4 toWorld = probeToWorld(probe);
    CHECK(transformPoint(toWorld, Vec3(0.0f, 0.0f, 1.0f)).x == doctest::Approx(1.0f));
    CHECK(transformPoint(toWorld, Vec3(0.0f, 0.0f, 1.0f)).z == doctest::Approx(0.0f));
    CHECK(probeContainsWorld(probe, Vec3(0.9f, 0.0f, 0.0f)));
    CHECK_FALSE(probeContainsWorld(probe, Vec3(1.1f, 0.0f, 0.0f)));
    CHECK(probeContainsWorld(probe, Vec3(0.0f, 0.0f, 1.9f)));
    CHECK_FALSE(probeContainsWorld(probe, Vec3(0.0f, 0.0f, 2.1f)));
}

TEST_CASE("reflection probe influence fades at the box edges") {
    ReflectionProbe probe;
    probe.boxExtents = Vec3(1.0f, 1.0f, 1.0f);
    probe.blendDistance = 0.5f;

    CHECK(probeInfluenceWeight(probe, Vec3(0.0f, 0.0f, 0.0f)) == doctest::Approx(1.0f));
    CHECK(probeInfluenceWeight(probe, Vec3(0.75f, 0.0f, 0.0f)) == doctest::Approx(0.5f));
    CHECK(probeInfluenceWeight(probe, Vec3(1.0f, 0.0f, 0.0f)) == doctest::Approx(0.0f));
    CHECK(probeInfluenceWeight(probe, Vec3(1.1f, 0.0f, 0.0f)) == doctest::Approx(0.0f));
}

TEST_CASE("reflection probe visibility follows HDRP weighted linear fade") {
    ReflectionProbe probe;
    probe.fadeDistance = 100.0f;
    probe.weight = 0.5f;

    CHECK(probeVisibility(probe, Vec3(0.0f, 0.0f, 0.0f)) == doctest::Approx(0.5f));
    CHECK(probeVisibility(probe, Vec3(90.0f, 0.0f, 0.0f)) == doctest::Approx(0.5f));
    CHECK(probeVisibility(probe, Vec3(95.0f, 0.0f, 0.0f)) == doctest::Approx(0.25f));
    CHECK(probeVisibility(probe, Vec3(100.0f, 0.0f, 0.0f)) == doctest::Approx(0.0f));
    CHECK(probeVisibility(probe, Vec3(150.0f, 0.0f, 0.0f)) == doctest::Approx(0.0f));

    probe.weight = 0.0f;
    CHECK(probeVisibility(probe, Vec3(0.0f, 0.0f, 0.0f)) == doctest::Approx(0.0f));
    probe.weight = 1.0f;
    probe.fadeDistance = 0.0f;
    CHECK(probeVisibility(probe, Vec3(0.0f, 0.0f, 0.0f)) == doctest::Approx(0.0f));
}

TEST_CASE("reflection probe effective intensity folds multiplier and fade weight") {
    ReflectionProbe probe;
    probe.intensity = 0.75f;
    probe.multiplier = 2.0f;
    probe.weight = 0.5f;
    probe.fadeDistance = 100.0f;

    CHECK(probeEffectiveIntensity(probe, Vec3(0.0f, 0.0f, 0.0f)) == doctest::Approx(0.75f));
    CHECK(probeEffectiveIntensity(probe, Vec3(95.0f, 0.0f, 0.0f)) == doctest::Approx(0.375f));
    probe.multiplier = -1.0f;
    CHECK(probeEffectiveIntensity(probe, Vec3(0.0f, 0.0f, 0.0f)) == doctest::Approx(0.0f));
}

TEST_CASE("reflection probe rough reflections gate the sampled mip") {
    ReflectionProbe probe;
    CHECK(probeMaxMip(probe, 6.0f) == doctest::Approx(6.0f));
    probe.roughReflections = false;
    CHECK(probeMaxMip(probe, 6.0f) == doctest::Approx(0.0f));
    CHECK(probeMaxMip(probe, -2.0f) == doctest::Approx(0.0f));
}

TEST_CASE("reflection probe defaults match HDRP probe settings") {
    ReflectionProbe probe;
    CHECK(probe.mode == ReflectionProbeMode::Baked);
    CHECK(probe.realtimeMode == ReflectionProbeRealtimeMode::EveryFrame);
    CHECK_FALSE(probe.timeSlicing);
    CHECK(probe.cubeResolution == 128);
    CHECK_FALSE(probeRequiresRealtimeUpdate(probe, ReflectionProbeRuntimeState{}));
    CHECK(std::string(reflectionProbeModeName(probe.mode)) == "baked");
    CHECK(std::string(reflectionProbeRealtimeModeName(probe.realtimeMode)) == "every-frame");
}

TEST_CASE("reflection probe realtime update follows HDRP render modes") {
    ReflectionProbe probe;
    probe.mode = ReflectionProbeMode::Realtime;
    ReflectionProbeRuntimeState state;

    CHECK(probeRequiresRealtimeUpdate(probe, state));
    probeSetIsRendered(probe, state);
    CHECK(state.remainingSteps == kReflectionProbeReflectionMask);
    CHECK_FALSE(probeHasRemainingRenderSteps(ReflectionProbeRuntimeState{}));
    CHECK(probeHasRemainingRenderSteps(state));

    probe.realtimeMode = ReflectionProbeRealtimeMode::OnEnable;
    ReflectionProbeRuntimeState onEnable;
    CHECK(probeRequiresRealtimeUpdate(probe, onEnable));
    probeSetIsRendered(probe, onEnable);
    CHECK(onEnable.wasRenderedAfterOnEnable);
    CHECK(onEnable.remainingSteps == kReflectionProbeReflectionMask);
    onEnable.remainingSteps = 0;
    CHECK_FALSE(probeRequiresRealtimeUpdate(probe, onEnable));
    probeSetIsRendered(probe, onEnable);
    CHECK(onEnable.remainingSteps == 0);
}

TEST_CASE("reflection probe on-demand requests re-render once") {
    ReflectionProbe probe;
    probe.mode = ReflectionProbeMode::Realtime;
    probe.realtimeMode = ReflectionProbeRealtimeMode::OnDemand;
    ReflectionProbeRuntimeState state;

    CHECK(probeRequiresRealtimeUpdate(probe, state));
    probeSetIsRendered(probe, state);
    CHECK(state.wasRenderedSinceLastOnDemandRequest);
    state.remainingSteps = 0;
    CHECK_FALSE(probeRequiresRealtimeUpdate(probe, state));
    probeRequestRenderNextUpdate(state);
    CHECK(probeRequiresRealtimeUpdate(probe, state));
    probeSetIsRendered(probe, state);
    CHECK(state.remainingSteps == kReflectionProbeReflectionMask);
}

TEST_CASE("reflection probe time slicing emits one step per frame") {
    ReflectionProbe probe;
    probe.mode = ReflectionProbeMode::Realtime;
    probe.timeSlicing = true;
    ReflectionProbeRuntimeState state;
    probeSetIsRendered(probe, state);

    CHECK(probeNextRenderSteps(probe, state, 10) == 0x01u);
    CHECK(probeNextRenderSteps(probe, state, 10) == 0x00u);
    CHECK(probeNextRenderSteps(probe, state, 11) == 0x02u);
    CHECK(probeNextRenderSteps(probe, state, 12) == 0x04u);
    CHECK(probeNextRenderSteps(probe, state, 13) == 0x08u);
    CHECK(probeNextRenderSteps(probe, state, 14) == 0x10u);
    CHECK(probeNextRenderSteps(probe, state, 15) == 0x20u);
    CHECK(probeNextRenderSteps(probe, state, 16) == 0x80u);
    CHECK(probeNextRenderSteps(probe, state, 17) == 0x00u);
    CHECK_FALSE(probeHasRemainingRenderSteps(state));
}

TEST_CASE("reflection probe capture steps honor the per-frame limit") {
    ReflectionProbe probe;
    probe.mode = ReflectionProbeMode::Realtime;
    ReflectionProbeRuntimeState state;
    probeSetIsRendered(probe, state);

    CHECK(probeNextRenderSteps(probe, state, 20) == kReflectionProbeReflectionMask);
    CHECK(probeNextRenderSteps(probe, state, 20) == 0x00u);
    CHECK(probeNextRenderSteps(probe, state, 21) == 0x00u);
    CHECK_FALSE(probeHasRemainingRenderSteps(state));

    probe.mode = ReflectionProbeMode::Baked;
    ReflectionProbeRuntimeState baked;
    CHECK(probeNextRenderSteps(probe, baked, 22) == 0x00u);
    probe.mode = ReflectionProbeMode::Realtime;
    probe.cubeResolution = 0;
    CHECK_FALSE(probeRequiresRealtimeUpdate(probe, ReflectionProbeRuntimeState{}));
}

TEST_CASE("reflection probe debug info reports HDRP priority and fading") {
    ReflectionProbe probe;
    probe.boxExtents = Vec3(1.0f, 1.0f, 1.0f);
    probe.position = Vec3(0.0f, 0.0f, 0.0f);
    probe.multiplier = 2.0f;
    probe.importance = 2;

    CHECK(probeVolume(probe) == doctest::Approx(8.0f));
    const ReflectionProbeDebugInfo inside = reflectionProbeDebugInfo(probe, 1, Vec3(0.0f, 0.0f, 0.0f), 6.0f);
    CHECK(inside.activeSlot == 1);
    CHECK(inside.containsCamera);
    CHECK(inside.volume == doctest::Approx(8.0f));
    CHECK(inside.visibility == doctest::Approx(1.0f));
    CHECK(inside.influence == doctest::Approx(1.0f));
    CHECK(inside.effectiveIntensity == doctest::Approx(2.0f));
    CHECK(inside.maxMip == doctest::Approx(6.0f));

    probe.fadeDistance = 10.0f;
    const ReflectionProbeDebugInfo outside = reflectionProbeDebugInfo(probe, -1, Vec3(11.0f, 0.0f, 0.0f), 6.0f);
    CHECK(outside.activeSlot == -1);
    CHECK(outside.visibility == doctest::Approx(0.0f));
    CHECK(outside.effectiveIntensity == doctest::Approx(0.0f));
}

TEST_CASE("reflection probe priority is monotonic in importance and volume") {
    ReflectionProbe small;
    small.boxExtents = Vec3(1.0f, 1.0f, 1.0f);
    small.importance = 1;
    ReflectionProbe large = small;
    large.boxExtents = Vec3(2.0f, 2.0f, 2.0f);

    CHECK(probePriority(small) < probePriority(large));
    ReflectionProbe important = small;
    important.importance = 2;
    CHECK(probePriority(important) < probePriority(small));

    important.importance = 40000;
    small.importance = 32767;
    CHECK(probePriority(important) == probePriority(small));
    important.importance = -1;
    small.importance = 0;
    CHECK(probePriority(important) == probePriority(small));
}

TEST_CASE("reflection probe selection rejects faded probes") {
    std::vector<ReflectionProbe> probes(2);
    for (ReflectionProbe& probe : probes) {
        probe.boxExtents = Vec3(100.0f, 100.0f, 100.0f);
        probe.image = 0;
    }
    probes[0].importance = 2;
    probes[0].fadeDistance = 90.0f;
    probes[1].fadeDistance = 200.0f;

    const auto selected = selectReflectionProbes(probes, Vec3(95.0f, 0.0f, 0.0f));
    CHECK(selected[0] == 1);
    CHECK(selected[1] == -1);

    probes[0].fadeDistance = 200.0f;
    probes[0].weight = 0.0f;
    const auto weightRejected = selectReflectionProbes(probes, Vec3(95.0f, 0.0f, 0.0f));
    CHECK(weightRejected[0] == 1);
    CHECK(weightRejected[1] == -1);
}

TEST_CASE("reflection probe atlas exposes eight resident cells across four layers") {
    CHECK(kProbeArrayLayerCount == 8);
    CHECK(kProbeAtlasCapacity == 8);
    CHECK(probeAtlasLayerForCell(0) == 4);
    CHECK(probeAtlasLayerForCell(1) == 4);
    CHECK(probeAtlasLayerForCell(2) == 5);
    CHECK(probeAtlasLayerForCell(3) == 5);
    CHECK(probeAtlasLayerForCell(4) == 6);
    CHECK(probeAtlasLayerForCell(5) == 6);
    CHECK(probeAtlasLayerForCell(6) == 7);
    CHECK(probeAtlasLayerForCell(7) == 7);
    CHECK(probeAtlasOffsetXForCell(0) == doctest::Approx(0.0f));
    CHECK(probeAtlasOffsetXForCell(1) == doctest::Approx(0.5f));
    CHECK(probeAtlasOffsetXForCell(2) == doctest::Approx(0.0f));
    CHECK(probeAtlasOffsetXForCell(3) == doctest::Approx(0.5f));
  }

TEST_CASE("reflection probe atlas residency evicts the least recently used unpinned cell") {
    ProbeAtlasAllocator allocator;
    const std::array<int, kMaxActiveReflectionProbes> pinned = {0, 1, 2, 3};
    for (int probe = 0; probe < static_cast<int>(kProbeAtlasCapacity); ++probe) {
        CHECK(allocator.ensure(probe, 1u, pinned) >= 0);
    }
    CHECK(allocator.residentCount() == kProbeAtlasCapacity);
    CHECK(allocator.setReady(0, true));
    CHECK(allocator.setReady(4, true));
    CHECK(allocator.readyCount() == 2);

    const int cell = allocator.ensure(8, 2u, pinned);
    CHECK(cell >= 0);
    CHECK(allocator.find(4) == nullptr);
    CHECK(allocator.find(0) != nullptr);
    CHECK(allocator.find(8) != nullptr);
    CHECK(allocator.residentCount() == kProbeAtlasCapacity);

    CHECK(allocator.ensure(0, 3u, pinned) == allocator.findCell(0));
    const int replacement = allocator.ensure(9, 4u, pinned);
    CHECK(replacement >= 0);
    CHECK(allocator.find(5) == nullptr);
    CHECK(allocator.find(9) != nullptr);
    CHECK(allocator.invalidate(9));
    CHECK_FALSE(allocator.find(9)->ready);
    allocator.release(9);
    CHECK(allocator.find(9) == nullptr);
    CHECK(allocator.residentCount() == kProbeAtlasCapacity - 1u);
}

TEST_CASE("reflection probe selection picks the nearest four equal-priority probes") {
    std::vector<ReflectionProbe> probes(5);
    for (ReflectionProbe& probe : probes) {
        probe.boxExtents = Vec3(2.0f, 2.0f, 2.0f);
        probe.image = 0;
    }
    probes[0].position = Vec3(0.5f, 0.0f, 0.0f);
    probes[1].position = Vec3(-0.5f, 0.0f, 0.0f);
    probes[2].position = Vec3(0.0f, 0.0f, 1.5f);
    probes[3].position = Vec3(0.0f, 0.0f, 0.0f);
    probes[3].enabled = false;
    probes[4].position = Vec3(0.0f, 1.5f, 0.0f);

    const auto selected = selectReflectionProbes(probes, Vec3(0.0f, 0.0f, 0.0f));
    CHECK(selected[0] == 0);
    CHECK(selected[1] == 1);
    CHECK(selected[2] == 2);
    CHECK(selected[3] == 4);
}

TEST_CASE("reflection probe selection prioritizes importance") {
    std::vector<ReflectionProbe> probes(3);
    for (ReflectionProbe& probe : probes) {
        probe.boxExtents = Vec3(2.0f, 2.0f, 2.0f);
        probe.image = 0;
    }
    probes[0].position = Vec3(0.5f, 0.0f, 0.0f);
    probes[1].position = Vec3(-0.5f, 0.0f, 0.0f);
    probes[2].position = Vec3(0.0f, 0.0f, 1.5f);
    probes[2].importance = 2;

    const auto selected = selectReflectionProbes(probes, Vec3(0.0f, 0.0f, 0.0f));
    CHECK(selected[0] == 2);
    CHECK(selected[1] == 0);

    probes[2].importance = 0;
    const auto fallback = selectReflectionProbes(probes, Vec3(0.0f, 0.0f, 0.0f));
    CHECK(fallback[0] == 0);
    CHECK(fallback[1] == 1);
}

TEST_CASE("reflection probe selection uses the HDRP volume/importance priority") {
    std::vector<ReflectionProbe> probes(2);
    for (ReflectionProbe& probe : probes) {
        probe.image = 0;
        probe.importance = 1;
    }
    probes[0].boxExtents = Vec3(1.0f, 1.0f, 1.0f);
    probes[1].boxExtents = Vec3(2.0f, 2.0f, 2.0f);
    probes[0].position = Vec3(0.5f, 0.0f, 0.0f);
    probes[1].position = Vec3(0.0f, 0.0f, 0.0f);

    const auto selected = selectReflectionProbes(probes, Vec3(0.0f, 0.0f, 0.0f));
    CHECK(selected[0] == 0);
    CHECK(selected[1] == 1);

    probes[1].importance = 2;
    const auto importanceWins = selectReflectionProbes(probes, Vec3(0.0f, 0.0f, 0.0f));
    CHECK(importanceWins[0] == 1);
    CHECK(importanceWins[1] == 0);
}

TEST_CASE("reflection probe selection considers probes beyond the legacy active slots") {
    std::vector<ReflectionProbe> probes(5);
    for (std::size_t index = 0; index < probes.size(); ++index) {
        probes[index].boxExtents = Vec3(10.0f, 10.0f, 10.0f);
        probes[index].image = 0;
        probes[index].position = Vec3(static_cast<float>(index + 1), 0.0f, 0.0f);
    }
    probes[4].position = Vec3(0.1f, 0.0f, 0.0f);

    const auto selected = selectReflectionProbes(probes, Vec3(0.0f, 0.0f, 0.0f));
    CHECK(selected[0] == 4);
    CHECK(selected[1] == 0);
}

TEST_CASE("reflection probe selection covers the whole loaded pool") {
    std::vector<ReflectionProbe> probes(kMaxReflectionProbes);
    for (std::size_t index = 0; index < probes.size(); ++index) {
        probes[index].boxExtents = Vec3(10.0f, 10.0f, 10.0f);
        probes[index].image = 0;
        probes[index].position = Vec3(static_cast<float>(index + 1), 0.0f, 0.0f);
    }
    probes.back().position = Vec3(0.1f, 0.0f, 0.0f);

    const auto selected = selectReflectionProbes(probes, Vec3(0.0f, 0.0f, 0.0f));
    CHECK(selected[0] == static_cast<int>(kMaxReflectionProbes - 1));
    CHECK(selected[1] == 0);
}

TEST_CASE("realtime reflection probes can be selected without a baked texture") {
    std::vector<ReflectionProbe> probes(1);
    probes[0].boxExtents = Vec3(2.0f, 2.0f, 2.0f);
    probes[0].mode = ReflectionProbeMode::Realtime;
    probes[0].image = -1;

    const auto selected = selectReflectionProbes(probes, Vec3(0.0f, 0.0f, 0.0f));
    CHECK(selected[0] == 0);

    probes[0].mode = ReflectionProbeMode::Baked;
    const auto baked = selectReflectionProbes(probes, Vec3(0.0f, 0.0f, 0.0f));
    CHECK(baked[0] == -1);
}

TEST_CASE("reflection probe selection returns no probe outside influence") {
    std::vector<ReflectionProbe> probes(1);
    probes[0].boxExtents = Vec3(1.0f, 1.0f, 1.0f);
    probes[0].image = 0;
    probes[0].position = Vec3(10.0f, 0.0f, 0.0f);

    const auto selected = selectReflectionProbes(probes, Vec3(0.0f, 0.0f, 0.0f));
    CHECK(selected[0] == -1);
    CHECK(selected[1] == -1);
}

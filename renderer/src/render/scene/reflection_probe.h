#pragma once

#include "core/math.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace hbg::render {

constexpr std::size_t kMaxReflectionProbes = 8;
constexpr std::size_t kMaxActiveReflectionProbes = 4;
constexpr std::size_t kProbeAtlasProbesPerLayer = 2;
constexpr std::size_t kProbeAtlasLayerCount = 4;
constexpr std::size_t kProbeAtlasCapacity = kProbeAtlasLayerCount * kProbeAtlasProbesPerLayer;
constexpr std::size_t kProbeArrayLayerCount = kMaxActiveReflectionProbes + kProbeAtlasLayerCount;
static_assert(kProbeAtlasCapacity >= kMaxReflectionProbes,
              "probe atlas residency must cover every loaded reflection probe");

constexpr std::size_t probeAtlasLayerForCell(std::size_t cell) {
    return kMaxActiveReflectionProbes + cell / kProbeAtlasProbesPerLayer;
}

constexpr float probeAtlasOffsetXForCell(std::size_t cell) {
    return static_cast<float>(cell % kProbeAtlasProbesPerLayer) /
           static_cast<float>(kProbeAtlasProbesPerLayer);
}

enum class ReflectionProbeMode : std::uint8_t {
    Baked,
    Custom,
    Realtime,
};

enum class ReflectionProbeRealtimeMode : std::uint8_t {
    EveryFrame,
    OnEnable,
    OnDemand,
};

enum class ReflectionProbeRenderStep : std::uint8_t {
    None = 0,
    CubeFace0 = 1u << 0u,
    CubeFace1 = 1u << 1u,
    CubeFace2 = 1u << 2u,
    CubeFace3 = 1u << 3u,
    CubeFace4 = 1u << 4u,
    CubeFace5 = 1u << 5u,
    IncrementRenderCount = 1u << 7u,
};

using ReflectionProbeRenderSteps = std::uint8_t;

inline constexpr ReflectionProbeRenderSteps kReflectionProbeAllCubeFaces = 0x3fu;
inline constexpr ReflectionProbeRenderSteps kReflectionProbeReflectionMask =
    kReflectionProbeAllCubeFaces |
    static_cast<ReflectionProbeRenderSteps>(ReflectionProbeRenderStep::IncrementRenderCount);

struct ReflectionProbe {
    std::string name;
    int image = -1;
    Vec3 position{0.0f, 0.0f, 0.0f};
    Vec3 rotation{0.0f, 0.0f, 0.0f};
    Vec3 boxExtents{1.0f, 1.0f, 1.0f};
    float blendDistance = 0.1f;
    float intensity = 1.0f;
    float multiplier = 1.0f;
    float weight = 1.0f;
    float fadeDistance = 10000.0f;
    std::int32_t importance = 1;
    bool roughReflections = true;
    bool enabled = true;
    ReflectionProbeMode mode = ReflectionProbeMode::Baked;
    ReflectionProbeRealtimeMode realtimeMode = ReflectionProbeRealtimeMode::EveryFrame;
    bool timeSlicing = false;
    std::uint16_t cubeResolution = 128;
};

struct ReflectionProbeRuntimeState {
    ReflectionProbeRenderSteps remainingSteps = 0;
    std::uint32_t lastStepFrame = UINT32_MAX;
    std::uint32_t realtimeRenderCount = 0;
    bool hasPendingRenderRequest = false;
    bool wasRenderedAfterOnEnable = false;
    bool wasRenderedSinceLastOnDemandRequest = false;

    bool hasEverRendered() const { return realtimeRenderCount != 0; }
};

struct ReflectionProbeDebugInfo {
    int activeSlot = -1;
    bool containsCamera = false;
    float volume = 0.0f;
    std::uint64_t priority = 0;
    float visibility = 0.0f;
    float influence = 0.0f;
    float effectiveIntensity = 0.0f;
    float maxMip = 0.0f;
};

struct ProbeAtlasResidency {
    int probe = -1;
    bool ready = false;
    std::uint32_t lastUsedFrame = 0;
};

class ProbeAtlasAllocator {
  public:
    const ProbeAtlasResidency* find(int probe) const;
    int findCell(int probe) const;
    ProbeAtlasResidency* find(int probe);
    int ensure(int probe, std::uint32_t frame,
               const std::array<int, kMaxActiveReflectionProbes>& pinned);
    bool setReady(int probe, bool ready);
    bool invalidate(int probe);
    void release(int probe);
    void clear();
    std::size_t residentCount() const;
    std::size_t readyCount() const;
    const std::array<ProbeAtlasResidency, kProbeAtlasCapacity>& cells() const { return m_cells; }

  private:
    std::array<ProbeAtlasResidency, kProbeAtlasCapacity> m_cells{};
};

Mat4 probeRotation(const Vec3& rotationDegrees);
Mat4 probeToWorld(const ReflectionProbe& probe);
Mat4 probeWorldToProbe(const ReflectionProbe& probe);
Mat4 reflectionProbeFaceView(const Vec3& position, std::size_t face);
float probeInfluenceWeight(const ReflectionProbe& probe, const Vec3& worldPosition);
bool probeContainsWorld(const ReflectionProbe& probe, const Vec3& worldPosition);
float probeVisibility(const ReflectionProbe& probe, const Vec3& cameraPosition);
float probeVolume(const ReflectionProbe& probe);
std::uint64_t probePriority(const ReflectionProbe& probe);
float probeEffectiveIntensity(const ReflectionProbe& probe, const Vec3& cameraPosition);
float probeMaxMip(const ReflectionProbe& probe, float maxMip);
bool probeRequiresRealtimeUpdate(const ReflectionProbe& probe, const ReflectionProbeRuntimeState& state);
bool probeHasRemainingRenderSteps(const ReflectionProbeRuntimeState& state);
ReflectionProbeRenderSteps probeNextRenderSteps(const ReflectionProbe& probe, ReflectionProbeRuntimeState& state,
                                                std::uint32_t frameIndex);
void probeSetIsRendered(const ReflectionProbe& probe, ReflectionProbeRuntimeState& state);
void probeRequestRenderNextUpdate(ReflectionProbeRuntimeState& state);
void probeIncrementRealtimeRenderCount(ReflectionProbeRuntimeState& state);
const char* reflectionProbeModeName(ReflectionProbeMode mode);
const char* reflectionProbeRealtimeModeName(ReflectionProbeRealtimeMode mode);
ReflectionProbeDebugInfo reflectionProbeDebugInfo(const ReflectionProbe& probe, int activeSlot,
                                                  const Vec3& cameraPosition, float maxMip);
std::array<int, static_cast<std::size_t>(kMaxActiveReflectionProbes)>
selectReflectionProbes(const std::vector<ReflectionProbe>& probes, const Vec3& cameraPosition);

} // namespace hbg::render

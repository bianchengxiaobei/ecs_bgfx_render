#include "render/scene/reflection_probe.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <utility>

namespace hbg::render {
namespace {

constexpr float kDegreesToRadians = 3.14159265358979323846f / 180.0f;
constexpr float kMinimumExtent = 1.0e-4f;
constexpr float kMinimumBlend = 1.0e-4f;
constexpr int kMaxProbeImportance = 32767;

} // namespace

const ProbeAtlasResidency* ProbeAtlasAllocator::find(int probe) const {
    if (probe < 0) {
        return nullptr;
    }
    for (const ProbeAtlasResidency& cell : m_cells) {
        if (cell.probe == probe) {
            return &cell;
        }
    }
    return nullptr;
}

ProbeAtlasResidency* ProbeAtlasAllocator::find(int probe) {
    return const_cast<ProbeAtlasResidency*>(static_cast<const ProbeAtlasAllocator*>(this)->find(probe));
}

int ProbeAtlasAllocator::findCell(int probe) const {
    if (probe < 0) {
        return -1;
    }
    for (std::size_t cell = 0; cell < m_cells.size(); ++cell) {
        if (m_cells[cell].probe == probe) {
            return static_cast<int>(cell);
        }
    }
    return -1;
}

int ProbeAtlasAllocator::ensure(int probe, std::uint32_t frame,
                                const std::array<int, kMaxActiveReflectionProbes>& pinned) {
    if (probe < 0) {
        return -1;
    }
    if (ProbeAtlasResidency* existing = find(probe)) {
        existing->lastUsedFrame = frame;
        return findCell(probe);
    }

    const auto isPinned = [&pinned](int candidate) {
        return std::find(pinned.begin(), pinned.end(), candidate) != pinned.end();
    };

    int freeCell = -1;
    for (std::size_t cell = 0; cell < m_cells.size(); ++cell) {
        if (m_cells[cell].probe < 0) {
            freeCell = static_cast<int>(cell);
            break;
        }
    }
    if (freeCell < 0) {
        std::uint32_t oldestFrame = UINT32_MAX;
        for (std::size_t cell = 0; cell < m_cells.size(); ++cell) {
            const ProbeAtlasResidency& entry = m_cells[cell];
            if (isPinned(entry.probe)) {
                continue;
            }
            if (freeCell < 0 || entry.lastUsedFrame < oldestFrame) {
                freeCell = static_cast<int>(cell);
                oldestFrame = entry.lastUsedFrame;
            }
        }
    }
    if (freeCell < 0) {
        return -1;
    }

    m_cells[static_cast<std::size_t>(freeCell)] = ProbeAtlasResidency{probe, false, frame};
    return freeCell;
}

bool ProbeAtlasAllocator::setReady(int probe, bool ready) {
    ProbeAtlasResidency* cell = find(probe);
    if (cell == nullptr) {
        return false;
    }
    cell->ready = ready;
    return true;
}

bool ProbeAtlasAllocator::invalidate(int probe) {
    return setReady(probe, false);
}

void ProbeAtlasAllocator::release(int probe) {
    if (ProbeAtlasResidency* cell = find(probe)) {
        *cell = {};
    }
}

void ProbeAtlasAllocator::clear() {
    m_cells = {};
}

std::size_t ProbeAtlasAllocator::residentCount() const {
    std::size_t count = 0;
    for (const ProbeAtlasResidency& cell : m_cells) {
        count += cell.probe >= 0 ? 1u : 0u;
    }
    return count;
}

std::size_t ProbeAtlasAllocator::readyCount() const {
    std::size_t count = 0;
    for (const ProbeAtlasResidency& cell : m_cells) {
        count += cell.probe >= 0 && cell.ready ? 1u : 0u;
    }
    return count;
}

Mat4 reflectionProbeFaceView(const Vec3& position, std::size_t face) {
    static const std::array<Vec3, 6> forwards = {
        Vec3(1.0f, 0.0f, 0.0f),  Vec3(-1.0f, 0.0f, 0.0f), Vec3(0.0f, 1.0f, 0.0f),
        Vec3(0.0f, -1.0f, 0.0f), Vec3(0.0f, 0.0f, 1.0f),  Vec3(0.0f, 0.0f, -1.0f),
    };
    static const std::array<Vec3, 6> ups = {
        Vec3(0.0f, 1.0f, 0.0f),  Vec3(0.0f, 1.0f, 0.0f), Vec3(0.0f, 0.0f, 1.0f),
        Vec3(0.0f, 0.0f, 1.0f), Vec3(0.0f, 1.0f, 0.0f), Vec3(0.0f, 1.0f, 0.0f),
    };
    const std::size_t index = std::min(face, forwards.size() - 1u);
    return lookAtRH(position, position + forwards[index], ups[index]);
}

Mat4 probeRotation(const Vec3& rotationDegrees) {
    const float x = rotationDegrees.x * kDegreesToRadians;
    const float y = rotationDegrees.y * kDegreesToRadians;
    const float z = rotationDegrees.z * kDegreesToRadians;
    const float cx = std::cos(x);
    const float sx = std::sin(x);
    const float cy = std::cos(y);
    const float sy = std::sin(y);
    const float cz = std::cos(z);
    const float sz = std::sin(z);

    Mat4 rotationX = Mat4::identity();
    rotationX[5] = cx;
    rotationX[6] = sx;
    rotationX[9] = -sx;
    rotationX[10] = cx;

    Mat4 rotationY = Mat4::identity();
    rotationY[0] = cy;
    rotationY[2] = -sy;
    rotationY[8] = sy;
    rotationY[10] = cy;

    Mat4 rotationZ = Mat4::identity();
    rotationZ[0] = cz;
    rotationZ[1] = sz;
    rotationZ[4] = -sz;
    rotationZ[5] = cz;

    return rotationZ * rotationY * rotationX;
}

Mat4 probeToWorld(const ReflectionProbe& probe) {
    Mat4 matrix = probeRotation(probe.rotation);
    matrix[12] = probe.position.x;
    matrix[13] = probe.position.y;
    matrix[14] = probe.position.z;
    return matrix;
}

Mat4 probeWorldToProbe(const ReflectionProbe& probe) {
    return inverse(probeToWorld(probe));
}

float probeInfluenceWeight(const ReflectionProbe& probe, const Vec3& worldPosition) {
    const Vec3 local = transformPoint(probeWorldToProbe(probe), worldPosition);
    const Vec3 extents(std::max(std::abs(probe.boxExtents.x), kMinimumExtent),
                       std::max(std::abs(probe.boxExtents.y), kMinimumExtent),
                       std::max(std::abs(probe.boxExtents.z), kMinimumExtent));
    const Vec3 distanceToFace(extents.x - std::abs(local.x), extents.y - std::abs(local.y),
                              extents.z - std::abs(local.z));
    const float faceDistance = std::min(distanceToFace.x, std::min(distanceToFace.y, distanceToFace.z));
    if (faceDistance <= 0.0f) {
        return 0.0f;
    }
    return std::clamp(faceDistance / std::max(probe.blendDistance, kMinimumBlend), 0.0f, 1.0f);
}

bool probeContainsWorld(const ReflectionProbe& probe, const Vec3& worldPosition) {
    return probeInfluenceWeight(probe, worldPosition) > 0.0f;
}

float probeVisibility(const ReflectionProbe& probe, const Vec3& cameraPosition) {
    if (probe.fadeDistance <= 0.0f) {
        return 0.0f;
    }
    const float distance = length(cameraPosition - probe.position);
    const float fadeNear = 0.9f * probe.fadeDistance;
    const float scale = 1.0f / (probe.fadeDistance - fadeNear);
    const float bias = -fadeNear * scale;
    const float distanceFade = 1.0f - std::clamp(distance * scale + bias, 0.0f, 1.0f);
    return distanceFade * std::clamp(probe.weight, 0.0f, 1.0f);
}

float probeVolume(const ReflectionProbe& probe) {
    return 8.0f * std::abs(probe.boxExtents.x) * std::abs(probe.boxExtents.y) *
           std::abs(probe.boxExtents.z);
}

std::uint64_t probePriority(const ReflectionProbe& probe) {
    const float volume = probeVolume(probe);
    std::uint32_t volumeBits = 0;
    std::memcpy(&volumeBits, &volume, sizeof(volumeBits));
    volumeBits &= 0x7fffffffu;
    const int importance = std::clamp(probe.importance, 0, kMaxProbeImportance);
    return (static_cast<std::uint64_t>(kMaxProbeImportance - importance) << 31) | volumeBits;
}

float probeEffectiveIntensity(const ReflectionProbe& probe, const Vec3& cameraPosition) {
    return std::max(probe.intensity, 0.0f) * std::max(probe.multiplier, 0.0f) *
           probeVisibility(probe, cameraPosition);
}

float probeMaxMip(const ReflectionProbe& probe, float maxMip) {
    return probe.roughReflections ? std::max(maxMip, 0.0f) : 0.0f;
}

bool probeRequiresRealtimeUpdate(const ReflectionProbe& probe, const ReflectionProbeRuntimeState& state) {
    if (probe.mode != ReflectionProbeMode::Realtime || probe.cubeResolution == 0) {
        return false;
    }
    switch (probe.realtimeMode) {
    case ReflectionProbeRealtimeMode::EveryFrame:
        return true;
    case ReflectionProbeRealtimeMode::OnEnable:
        return !state.wasRenderedAfterOnEnable || probeHasRemainingRenderSteps(state);
    case ReflectionProbeRealtimeMode::OnDemand:
        return !state.wasRenderedSinceLastOnDemandRequest || probeHasRemainingRenderSteps(state);
    }
    return false;
}

bool probeHasRemainingRenderSteps(const ReflectionProbeRuntimeState& state) {
    return state.remainingSteps != 0;
}

ReflectionProbeRenderSteps probeNextRenderSteps(const ReflectionProbe& probe, ReflectionProbeRuntimeState& state,
                                                std::uint32_t frameIndex) {
    if (probe.mode != ReflectionProbeMode::Realtime) {
        return static_cast<ReflectionProbeRenderSteps>(ReflectionProbeRenderStep::None);
    }
    if (state.remainingSteps == 0 && state.hasPendingRenderRequest) {
        state.remainingSteps = kReflectionProbeReflectionMask;
        state.hasPendingRenderRequest = false;
    }

    ReflectionProbeRenderSteps nextSteps =
        probe.timeSlicing
                ? static_cast<ReflectionProbeRenderSteps>(
                      state.remainingSteps &
                      static_cast<ReflectionProbeRenderSteps>(0u - static_cast<unsigned>(state.remainingSteps)))
                : state.remainingSteps;
    const bool limitToOncePerFrame =
        probe.realtimeMode == ReflectionProbeRealtimeMode::EveryFrame || probe.timeSlicing;
    if (nextSteps != 0 && limitToOncePerFrame) {
        if (state.lastStepFrame == frameIndex) {
            nextSteps = static_cast<ReflectionProbeRenderSteps>(ReflectionProbeRenderStep::None);
        } else {
            state.lastStepFrame = frameIndex;
        }
    }
    state.remainingSteps &= static_cast<ReflectionProbeRenderSteps>(~nextSteps);
    return nextSteps;
}

void probeSetIsRendered(const ReflectionProbe& probe, ReflectionProbeRuntimeState& state) {
    if (probe.mode != ReflectionProbeMode::Realtime || probe.cubeResolution == 0) {
        return;
    }
    switch (probe.realtimeMode) {
    case ReflectionProbeRealtimeMode::EveryFrame:
        state.remainingSteps |= kReflectionProbeReflectionMask;
        break;
    case ReflectionProbeRealtimeMode::OnEnable:
        if (!state.wasRenderedAfterOnEnable) {
            state.remainingSteps |= kReflectionProbeReflectionMask;
            state.wasRenderedAfterOnEnable = true;
        }
        break;
    case ReflectionProbeRealtimeMode::OnDemand:
        if (!state.wasRenderedSinceLastOnDemandRequest) {
            state.remainingSteps |= kReflectionProbeReflectionMask;
            state.wasRenderedSinceLastOnDemandRequest = true;
        }
        break;
    }
}

void probeRequestRenderNextUpdate(ReflectionProbeRuntimeState& state) {
    state.wasRenderedSinceLastOnDemandRequest = false;
}

void probeIncrementRealtimeRenderCount(ReflectionProbeRuntimeState& state) {
    ++state.realtimeRenderCount;
}

const char* reflectionProbeModeName(ReflectionProbeMode mode) {
    switch (mode) {
    case ReflectionProbeMode::Baked:
        return "baked";
    case ReflectionProbeMode::Custom:
        return "custom";
    case ReflectionProbeMode::Realtime:
        return "realtime";
    }
    return "baked";
}

const char* reflectionProbeRealtimeModeName(ReflectionProbeRealtimeMode mode) {
    switch (mode) {
    case ReflectionProbeRealtimeMode::EveryFrame:
        return "every-frame";
    case ReflectionProbeRealtimeMode::OnEnable:
        return "on-enable";
    case ReflectionProbeRealtimeMode::OnDemand:
        return "on-demand";
    }
    return "every-frame";
}

ReflectionProbeDebugInfo reflectionProbeDebugInfo(const ReflectionProbe& probe, int activeSlot,
                                                  const Vec3& cameraPosition, float maxMip) {
    ReflectionProbeDebugInfo info;
    info.activeSlot = activeSlot;
    info.containsCamera = probeContainsWorld(probe, cameraPosition);
    info.volume = probeVolume(probe);
    info.priority = probePriority(probe);
    info.visibility = probeVisibility(probe, cameraPosition);
    info.influence = probeInfluenceWeight(probe, cameraPosition);
    info.effectiveIntensity = probeEffectiveIntensity(probe, cameraPosition);
    info.maxMip = probeMaxMip(probe, maxMip);
    return info;
}

std::array<int, kMaxActiveReflectionProbes>
selectReflectionProbes(const std::vector<ReflectionProbe>& probes, const Vec3& cameraPosition) {
    struct Candidate {
        std::uint64_t priority = 0;
        float distanceSquared = 0.0f;
        int index = -1;
    };

    std::array<int, kMaxActiveReflectionProbes> selected{-1, -1, -1, -1};
    std::vector<Candidate> candidates;
    candidates.reserve(probes.size());

    for (std::size_t index = 0; index < probes.size(); ++index) {
        const ReflectionProbe& probe = probes[index];
        const bool hasSource = probe.image >= 0 || probe.mode == ReflectionProbeMode::Realtime;
        if (!probe.enabled || !hasSource || probeVisibility(probe, cameraPosition) <= 0.0f ||
            !probeContainsWorld(probe, cameraPosition)) {
            continue;
        }
        const Vec3 local = transformPoint(probeWorldToProbe(probe), cameraPosition);
        candidates.push_back(Candidate{probePriority(probe), dot(local, local),
                                       static_cast<int>(index)});
    }

    std::sort(candidates.begin(), candidates.end(), [](const Candidate& lhs, const Candidate& rhs) {
        if (lhs.priority != rhs.priority) {
            return lhs.priority < rhs.priority;
        }
        if (lhs.distanceSquared != rhs.distanceSquared) {
            return lhs.distanceSquared < rhs.distanceSquared;
        }
        return lhs.index < rhs.index;
    });

    for (std::size_t index = 0; index < candidates.size() && index < selected.size(); ++index) {
        selected[index] = candidates[index].index;
    }
    return selected;
}

} // namespace hbg::render

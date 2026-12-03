#pragma once

#include "ecs/components.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <entt/entt.hpp>

namespace hbg::ecs_lighting {

struct LightProbeVolume;

inline constexpr std::uint32_t kApvMagic = 0x56504148u;
inline constexpr std::uint16_t kApvVersion = 1;
inline constexpr std::uint16_t kApvHeaderSize = 128;
inline constexpr std::uint32_t kApvProbesPerBrick = 64;
inline constexpr std::uint32_t kApvProbesPerBrickAxis = 4;

enum ApvFlags : std::uint32_t {
    ApvFlagHasVirtualOffsets = 1u << 0,
    ApvFlagHasSkyOcclusion = 1u << 1,
    ApvFlagHalfSH = 1u << 2,
    ApvFlagHasL2 = 1u << 3,
    ApvFlagHasProbeOcclusion = 1u << 4,
};

enum class ApvSamplingMode : std::uint8_t {
    Instance = 0,
    Pixel = 1,
};

enum class ApvSkyMode : std::uint8_t {
    Baked = 0,
    Occlusion = 1,
};

enum class ApvFallbackMode : std::uint8_t {
    Ambient = 0,
    Volume = 1,
};

struct ApvBakeSettings {
    std::uint32_t samplesPerProbe = 256;
    std::uint32_t indirectBounces = 2;
    float virtualOffsetDistance = 0.0f;
    float dilationDistance = 2.0f;
    std::uint32_t maxProbes = 500000;
    std::uint32_t seed = 1234;
    std::uint32_t splitTriangleThreshold = 1;
    std::uint32_t skyOcclusionSamples = 2048;
    std::uint32_t denoiseIterations = 0;
    float denoiseDistance = 0.0f;
    float denoiseStrength = 0.5f;
    bool probeOcclusion = false;
};

struct ApvVolumeDesc {
    std::string name;
    std::filesystem::path data;
    Vec3 min{};
    Vec3 max{};
    float minDistanceBetweenProbes = 0.0f;
    std::uint32_t simplificationLevels = 2;
    Vec3 probeOffset{};
    std::uint32_t shBands = 1;
    ApvSamplingMode sampling = ApvSamplingMode::Instance;
    ApvSkyMode sky = ApvSkyMode::Baked;
    std::uint32_t skyOcclusionBands = 1;
    ApvFallbackMode fallback = ApvFallbackMode::Ambient;
    std::string fallbackVolume;
    ApvBakeSettings bake{};
};

struct ApvHeader {
    std::uint32_t magic = kApvMagic;
    std::uint16_t version = kApvVersion;
    std::uint16_t headerSize = kApvHeaderSize;
    std::uint32_t flags = 0;
    std::uint32_t shBands = 1;
    std::uint32_t simplificationLevels = 2;
    std::uint32_t cellCount = 0;
    std::uint32_t brickCount = 0;
    std::uint32_t probeCount = 0;
    float minDistanceBetweenProbes = 0.0f;
    Vec3 min{};
    std::uint32_t cellCounts[3]{1, 1, 1};
    std::uint32_t reserved0 = 0;
    std::uint64_t cellTableOffset = 0;
    std::uint64_t brickTableOffset = 0;
    std::uint64_t shOffset = 0;
    std::uint64_t validityOffset = 0;
    std::uint64_t skyOcclusionOffset = 0;
    std::uint64_t supportOffset = 0;
    std::uint64_t contentHash = 0;
    std::uint64_t probeOcclusionOffset = 0;
};

static_assert(sizeof(ApvHeader) == 128);

struct ApvCellDesc {
    std::int32_t coord[3]{0, 0, 0};
    std::uint32_t brickStart = 0;
    std::uint32_t brickCount = 0;
    std::uint32_t flags = 0;
    std::uint32_t reserved = 0;
    std::uint32_t reserved2 = 0;
};

static_assert(sizeof(ApvCellDesc) == 32);

struct ApvBrick {
    std::int32_t position[3]{0, 0, 0};
    std::uint32_t subdivisionLevel = 0;
};

static_assert(sizeof(ApvBrick) == 16);

struct ApvVolume {
    ApvHeader header{};
    std::vector<ApvCellDesc> cells;
    std::vector<ApvBrick> bricks;
    std::vector<ecs::SHCoefficients> probes;
    std::vector<std::uint8_t> validity;
    std::vector<Vec4> skyOcclusion;
    std::vector<Vec4> probeOcclusion;
    std::vector<Vec3> support;
    std::string name;
    ApvFallbackMode fallback = ApvFallbackMode::Ambient;
    std::string fallbackVolumeName;
};

struct ApvVolumeInfo {
    ApvHeader header{};
    std::vector<ApvCellDesc> cells;
    std::vector<ApvBrick> bricks;
};

enum class ApvSampleStatus : std::uint8_t {
    Success = 0,
    InvalidVolume = 1,
    OutsideVolume = 2,
    MissingCell = 3,
    MissingBrick = 4,
    NoValidProbes = 5,
};

struct ApvSampleInfo {
    ApvSampleStatus status = ApvSampleStatus::Success;
    std::uint32_t invalidProbes = 0;
    bool usedNearestProbe = false;
    bool combinedSkyOcclusion = false;
};

struct ApvSkyLighting {
    ecs::SHCoefficients sh{};
    bool enabled = false;
    std::uint64_t revision = 0;
};

struct ApvRuntimeSettings {
    ApvSkyLighting sky{};
    ecs::SHCoefficients ambientSH{};
    const std::vector<LightProbeVolume>* fallbackVolumes = nullptr;
    float moveEpsilon = 1.0e-4f;
};

struct ApvUpdateStats {
    std::size_t entities = 0;
    std::size_t sampled = 0;
    std::size_t skipped = 0;
    std::size_t moved = 0;
    std::size_t skyUpdates = 0;
    std::size_t patched = 0;
    std::size_t fallbacks = 0;
    std::size_t volumeFallbacks = 0;
    std::size_t ambientFallbacks = 0;
    std::size_t cellFallbacks = 0;
    std::size_t cellsLoaded = 0;
    std::uint64_t invalidProbes = 0;
};

enum class ApvCellState : std::uint8_t {
    NotLoaded = 0,
    Loading = 1,
    Loaded = 2,
    Failed = 3,
};

struct ApvStreamingVolumeDesc {
    std::string name;
    std::filesystem::path path;
    ApvFallbackMode fallback = ApvFallbackMode::Ambient;
    std::string fallbackVolume;
};

struct ApvCellStreamerStats {
    std::size_t volumes = 0;
    std::size_t cells = 0;
    std::size_t loadedCells = 0;
    std::size_t loadingCells = 0;
    std::size_t failedCells = 0;
    std::size_t queuedLoads = 0;
    std::size_t activeLoads = 0;
    std::size_t cellLoads = 0;
    std::size_t cellUnloads = 0;
    std::size_t loadedProbes = 0;
};

class ApvCellStreamer {
public:
    explicit ApvCellStreamer(unsigned workerCount = 0);
    ~ApvCellStreamer();

    ApvCellStreamer(const ApvCellStreamer&) = delete;
    ApvCellStreamer& operator=(const ApvCellStreamer&) = delete;

    bool openVolume(const ApvStreamingVolumeDesc& desc, std::uint32_t& volumeIndex,
                    std::string* error = nullptr);
    bool closeVolume(std::uint32_t volumeIndex, std::string* error = nullptr);
    bool requestCell(std::uint32_t volumeIndex, std::uint32_t cellIndex,
                     int priority = 0, std::string* error = nullptr);
    bool releaseCell(std::uint32_t volumeIndex, std::uint32_t cellIndex,
                     std::string* error = nullptr);
    bool setCellPriority(std::uint32_t volumeIndex, std::uint32_t cellIndex,
                         int priority, std::string* error = nullptr);
    bool setCamera(std::uint32_t volumeIndex, Vec3 cameraPosition,
                   std::uint32_t maxCells = 0, std::string* error = nullptr);
    bool clearCamera(std::uint32_t volumeIndex, std::string* error = nullptr);
    bool poll(std::string* error = nullptr);

    std::size_t volumeCount() const noexcept;
    bool volumeOpen(std::uint32_t volumeIndex) const noexcept;
    const ApvVolumeInfo* volumeInfo(std::uint32_t volumeIndex) const noexcept;
    const std::string& volumeName(std::uint32_t volumeIndex) const noexcept;
    const ApvVolume* loadedCellPayload(std::uint32_t volumeIndex,
                                      std::uint32_t cellIndex) const noexcept;
    bool volumeHasSkyOcclusion(std::uint32_t volumeIndex) const noexcept;
    ApvFallbackMode volumeFallback(std::uint32_t volumeIndex) const noexcept;
    const std::string& volumeFallbackVolume(std::uint32_t volumeIndex) const noexcept;
    bool cellIndexForPosition(std::uint32_t volumeIndex, Vec3 position,
                              std::uint32_t& cellIndex) const noexcept;
    ApvCellState cellState(std::uint32_t volumeIndex,
                           std::uint32_t cellIndex) const noexcept;
    std::uint32_t cellRefCount(std::uint32_t volumeIndex,
                               std::uint32_t cellIndex) const noexcept;
    std::uint64_t cellRevision(std::uint32_t volumeIndex,
                               std::uint32_t cellIndex) const noexcept;
    bool sampleSH(std::uint32_t volumeIndex, Vec3 position,
                  const ecs::SHCoefficients* skySH, ecs::SHCoefficients& sh,
                  ApvSampleInfo* info = nullptr,
                  std::string* error = nullptr) const;
    ApvCellStreamerStats stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

std::uint64_t computeApvContentHash(const std::uint8_t* data, std::size_t size);

bool loadApvVolume(const std::filesystem::path& path, ApvVolume& volume,
                   std::string* error = nullptr);

bool loadApvVolumeInfo(const std::filesystem::path& path, ApvVolumeInfo& info,
                       std::string* error = nullptr);

bool loadApvVolumeCell(const std::filesystem::path& path, const ApvVolumeInfo& info,
                       std::uint32_t cellIndex, ApvVolume& volume,
                       std::string* error = nullptr);

bool writeApvVolume(const std::filesystem::path& path, const ApvVolume& volume,
                    std::string* error = nullptr);

bool validateApvVolume(const ApvVolume& volume, std::string* error = nullptr);

bool validateApvVolumeDesc(const ApvVolumeDesc& desc, const ApvVolume& volume,
                           std::string* error = nullptr);

bool sampleApvVolumeSH(const ApvVolume& volume, Vec3 position,
                       ecs::SHCoefficients& sh, std::string* error = nullptr);

bool sampleApvVolumeSH(const ApvVolume& volume, Vec3 position,
                       ecs::SHCoefficients& sh, ApvSampleInfo* info,
                       std::string* error = nullptr);

bool sampleApvVolumeSHWithSky(const ApvVolume& volume, Vec3 position,
                              const ecs::SHCoefficients& skySH,
                              ecs::SHCoefficients& sh,
                              ApvSampleInfo* info = nullptr,
                              std::string* error = nullptr);

ecs::SHCoefficients combineApvSkyOcclusion(
    const ecs::SHCoefficients& staticSH, const Vec4& skyOcclusion,
    const ecs::SHCoefficients& skySH, std::uint32_t shBands = 1);

std::size_t updateApvProbeEntities(entt::registry& registry,
                                   const std::vector<ApvVolume>& volumes,
                                   std::string* error = nullptr);

std::size_t updateApvProbeEntities(entt::registry& registry,
                                   const std::vector<ApvVolume>& volumes,
                                   const ApvRuntimeSettings& settings,
                                   ApvUpdateStats* stats = nullptr,
                                   std::string* error = nullptr);

std::size_t updateApvProbeEntities(entt::registry& registry,
                                   const ApvCellStreamer& streamer,
                                   const ApvRuntimeSettings& settings,
                                   ApvUpdateStats* stats = nullptr,
                                   std::string* error = nullptr);

} // namespace hbg::ecs_lighting

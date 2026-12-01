#include "render/sky/probe_manager.h"

#include "core/log.h"
#include "render/sky/environment_processor.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace hbg::render {
namespace {

constexpr std::uint32_t kProbeAtlasTexelPadding = 16;
constexpr std::uint32_t kProbeAtlasMipPadding = 3;

std::uint32_t probeAtlasPadding(std::uint32_t arrayHeight) {
    if (arrayHeight <= 1) {
        return 0;
    }
    return std::min(kProbeAtlasTexelPadding, std::max(1u, arrayHeight / 8u));
}

std::vector<float> resampleEnvironmentMip(const std::vector<float>& source, uint32_t sourceWidth, uint32_t sourceHeight,
                                          uint32_t targetWidth, uint32_t targetHeight) {
    std::vector<float> result(static_cast<std::size_t>(targetWidth) * targetHeight * 4u, 0.0f);
    if (sourceWidth == targetWidth && sourceHeight == targetHeight && source.size() == result.size()) {
        return source;
    }
    for (uint32_t y = 0; y < targetHeight; ++y) {
        const float sourceY =
            (static_cast<float>(y) + 0.5f) * static_cast<float>(sourceHeight) / static_cast<float>(targetHeight) - 0.5f;
        const uint32_t y0 =
            static_cast<uint32_t>(std::clamp(std::floor(sourceY), 0.0f, static_cast<float>(sourceHeight - 1u)));
        const uint32_t y1 = std::min(y0 + 1u, sourceHeight - 1u);
        const float ty = std::clamp(sourceY - static_cast<float>(y0), 0.0f, 1.0f);
        for (uint32_t x = 0; x < targetWidth; ++x) {
            const float sourceX =
                (static_cast<float>(x) + 0.5f) * static_cast<float>(sourceWidth) / static_cast<float>(targetWidth) -
                0.5f;
            const uint32_t x0 =
                static_cast<uint32_t>(std::clamp(std::floor(sourceX), 0.0f, static_cast<float>(sourceWidth - 1u)));
            const uint32_t x1 = std::min(x0 + 1u, sourceWidth - 1u);
            const float tx = std::clamp(sourceX - static_cast<float>(x0), 0.0f, 1.0f);
            const auto sample = [&source, sourceWidth](uint32_t sx, uint32_t sy, uint32_t channel) {
                return source[(static_cast<std::size_t>(sy) * sourceWidth + sx) * 4u + channel];
            };
            const std::size_t targetOffset = (static_cast<std::size_t>(y) * targetWidth + x) * 4u;
            for (uint32_t channel = 0; channel < 4; ++channel) {
                const float low = sample(x0, y0, channel) * (1.0f - tx) + sample(x1, y0, channel) * tx;
                const float high = sample(x0, y1, channel) * (1.0f - tx) + sample(x1, y1, channel) * tx;
                result[targetOffset + channel] = low * (1.0f - ty) + high * ty;
            }
        }
    }
    return result;
}

EnvironmentImage makePlaceholderEnvironment() {
    EnvironmentImage environment;
    environment.width = 1;
    environment.height = 1;
    environment.mipCount = 1;
    environment.mips.push_back({0.0f, 0.0f, 0.0f, 1.0f});
    return environment;
}

} // namespace

void ProbeManager::setGpuAtlasEnabled(bool enabled) {
    if (m_gpuAtlasEnabled == enabled) {
        return;
    }
    m_gpuAtlasEnabled = enabled;
    m_uploaded = {-1, -1, -1, -1};
    m_atlasAllocator.clear();
    m_atlasFrame = 0;
    for (GpuProbe& probe : m_probes) {
        if (!probe.gpuRealtime) {
            continue;
        }
        probe.gpuRealtime = false;
        probe.gpuWidth = 0;
        probe.gpuHeight = 0;
        probe.gpuMipCount = 0;
        probe.maxMip = static_cast<float>(std::max(probe.environment.mipCount, 1u) - 1u);
    }
}

bool ProbeManager::uploadEmptyLayer(gfx::ResourceManager& resources, std::size_t layer) {
    for (uint32_t mip = 0; mip < m_arrayMipCount; ++mip) {
        const uint32_t targetWidth = std::max(1u, static_cast<uint32_t>(m_arrayWidth) >> mip);
        const uint32_t targetHeight = std::max(1u, static_cast<uint32_t>(m_arrayHeight) >> mip);
        const std::vector<float> zeros(static_cast<std::size_t>(targetWidth) * targetHeight * 4u, 0.0f);
        const uint32_t size = static_cast<uint32_t>(zeros.size() * sizeof(float));
        const uint16_t pitch = static_cast<uint16_t>(targetWidth * sizeof(float) * 4u);
        if (!resources.updateTexture(m_textureArray, zeros.data(), size, static_cast<uint16_t>(targetWidth),
                                     static_cast<uint16_t>(targetHeight), pitch, static_cast<uint16_t>(layer),
                                     static_cast<uint8_t>(mip))) {
            HBG_LOGW("probes: failed to initialize probe array layer {} mip {}", layer, mip);
            return false;
        }
    }
    return true;
}

bool ProbeManager::uploadEmptyAtlasRegion(gfx::ResourceManager& resources, int atlasCell) {
    if (atlasCell < 0 || static_cast<std::size_t>(atlasCell) >= kProbeAtlasCapacity) {
        return false;
    }
    const std::size_t cell = static_cast<std::size_t>(atlasCell);
    const std::uint16_t layer = static_cast<std::uint16_t>(probeAtlasLayerForCell(cell));
    const std::uint32_t offsetIndex = static_cast<std::uint32_t>(cell % kProbeAtlasProbesPerLayer);
    for (uint32_t mip = 0; mip < m_arrayMipCount; ++mip) {
        const uint32_t regionSize = std::max(1u, static_cast<uint32_t>(m_arrayHeight) >> mip);
        const uint32_t x = offsetIndex * regionSize;
        const std::vector<float> zeros(static_cast<std::size_t>(regionSize) * regionSize * 4u, 0.0f);
        const uint32_t size = static_cast<uint32_t>(zeros.size() * sizeof(float));
        const uint16_t pitch = static_cast<uint16_t>(regionSize * sizeof(float) * 4u);
        if (!resources.updateTexture(m_textureArray, zeros.data(), size, static_cast<uint16_t>(regionSize),
                                     static_cast<uint16_t>(regionSize), pitch, layer,
                                     static_cast<uint8_t>(mip), static_cast<uint16_t>(x))) {
            HBG_LOGW("probes: failed to clear atlas cell {} in layer {} mip {}", atlasCell, layer, mip);
            return false;
        }
    }
    return true;
}

bool ProbeManager::uploadProbeLayer(gfx::ResourceManager& resources, std::size_t layer, int probeIndex) {
    if (probeIndex < 0) {
        return true;
    }
    if (probeIndex >= static_cast<int>(m_probes.size()) ||
        layer >= static_cast<std::size_t>(kMaxActiveReflectionProbes) || !m_textureArray.valid()) {
        return false;
    }

    const GpuProbe& probe = m_probes[static_cast<std::size_t>(probeIndex)];
    if (probe.gpuRealtime) {
        return true;
    }
    const EnvironmentImage& environment = probe.environment;
    const uint32_t uploadMipCount = std::min<uint32_t>(environment.mipCount, m_arrayMipCount);
    for (uint32_t mip = 0; mip < uploadMipCount; ++mip) {
        const uint32_t sourceWidth = std::max(1u, environment.width >> mip);
        const uint32_t sourceHeight = std::max(1u, environment.height >> mip);
        const uint32_t targetWidth = std::max(1u, static_cast<uint32_t>(m_arrayWidth) >> mip);
        const uint32_t targetHeight = std::max(1u, static_cast<uint32_t>(m_arrayHeight) >> mip);
        const std::vector<float> resampled =
            resampleEnvironmentMip(environment.mips[mip], sourceWidth, sourceHeight, targetWidth, targetHeight);
        const uint32_t size = static_cast<uint32_t>(resampled.size() * sizeof(float));
        const uint16_t pitch = static_cast<uint16_t>(targetWidth * sizeof(float) * 4u);
        if (!resources.updateTexture(m_textureArray, resampled.data(), size, static_cast<uint16_t>(targetWidth),
                                     static_cast<uint16_t>(targetHeight), pitch, static_cast<uint16_t>(layer),
                                     static_cast<uint8_t>(mip))) {
            HBG_LOGW("probes: failed to upload probe '{}' to layer {} mip {}",
                     m_probes[static_cast<std::size_t>(probeIndex)].descriptor.name, layer, mip);
            return false;
        }
    }
    for (uint32_t mip = uploadMipCount; mip < m_arrayMipCount; ++mip) {
        const uint32_t targetWidth = std::max(1u, static_cast<uint32_t>(m_arrayWidth) >> mip);
        const uint32_t targetHeight = std::max(1u, static_cast<uint32_t>(m_arrayHeight) >> mip);
        const std::vector<float> zeros(static_cast<std::size_t>(targetWidth) * targetHeight * 4u, 0.0f);
        const uint32_t size = static_cast<uint32_t>(zeros.size() * sizeof(float));
        const uint16_t pitch = static_cast<uint16_t>(targetWidth * sizeof(float) * 4u);
        if (!resources.updateTexture(m_textureArray, zeros.data(), size, static_cast<uint16_t>(targetWidth),
                                     static_cast<uint16_t>(targetHeight), pitch, static_cast<uint16_t>(layer),
                                     static_cast<uint8_t>(mip))) {
            HBG_LOGW("probes: failed to clear probe array layer {} mip {}", layer, mip);
            return false;
        }
    }
    return true;
}

bool ProbeManager::uploadProbeAtlasSlot(gfx::ResourceManager& resources, std::size_t slot, int probeIndex) {
    if (probeIndex < 0 || static_cast<std::size_t>(probeIndex) >= m_probes.size() ||
        slot >= static_cast<std::size_t>(kMaxActiveReflectionProbes) || !m_textureArray.valid()) {
        return false;
    }
    const GpuProbe& probe = m_probes[static_cast<std::size_t>(probeIndex)];
    if (probe.descriptor.mode != ReflectionProbeMode::Realtime) {
        return false;
    }
    if (m_arrayHeight < 2 || m_arrayWidth < 2u * m_arrayHeight) {
        return false;
    }

    const int atlasCell = m_atlasAllocator.findCell(probeIndex);
    if (atlasCell < 0) {
        HBG_LOGW("probes: '{}' has no atlas residency cell", probe.descriptor.name);
        return false;
    }
    const std::size_t cell = static_cast<std::size_t>(atlasCell);
    const std::size_t layer = probeAtlasLayerForCell(cell);
    if (!uploadEmptyAtlasRegion(resources, atlasCell)) {
        return false;
    }

    std::vector<std::vector<float>> atlasMips;
    std::string buildError;
    if (!EnvironmentProcessor::buildOctahedralAtlas(probe.environment, m_arrayHeight, atlasMips, &buildError,
                                                    probeAtlasPadding(m_arrayHeight), kProbeAtlasMipPadding)) {
        HBG_LOGW("probes: '{}' octahedral atlas build failed: {}", probe.descriptor.name, buildError);
        return false;
    }

    const std::uint32_t uploadMipCount =
        std::min<std::uint32_t>(m_arrayMipCount, static_cast<std::uint32_t>(atlasMips.size()));
    for (std::uint32_t mip = 0; mip < uploadMipCount; ++mip) {
        const std::uint32_t slotSize = std::max(1u, static_cast<std::uint32_t>(m_arrayHeight) >> mip);
        const std::vector<float>& pixels = atlasMips[mip];
        if (pixels.size() != static_cast<std::size_t>(slotSize) * slotSize * 4u) {
            HBG_LOGW("probes: '{}' octahedral atlas mip {} has an invalid size", probe.descriptor.name, mip);
            return false;
        }
        const std::uint32_t size = static_cast<std::uint32_t>(pixels.size() * sizeof(float));
        const std::uint16_t pitch = static_cast<std::uint16_t>(slotSize * sizeof(float) * 4u);
        const std::uint32_t x =
            static_cast<std::uint32_t>(cell % kProbeAtlasProbesPerLayer) * slotSize;
        if (!resources.updateTexture(m_textureArray, pixels.data(), size, static_cast<std::uint16_t>(slotSize),
                                     static_cast<std::uint16_t>(slotSize), pitch, static_cast<std::uint16_t>(layer),
                                     static_cast<std::uint8_t>(mip), static_cast<std::uint16_t>(x))) {
            HBG_LOGW("probes: failed to upload '{}' to octahedral layer {} mip {}", probe.descriptor.name, layer, mip);
            return false;
        }
    }
    m_atlasAllocator.setReady(probeIndex, true);
    return true;
}

bool ProbeManager::rebuildTextureArray(gfx::ResourceManager& resources, std::string* error,
                                         bool reuseCompatible) {
    uint32_t width = 1;
    uint32_t height = 1;
    uint32_t mipCount = 1;
    bool hasRealtime = false;
    for (const GpuProbe& probe : m_probes) {
        width = std::max(width, probe.environment.width);
        height = std::max(height, probe.environment.height);
        mipCount = std::max(mipCount, probe.environment.mipCount);
        if (probe.gpuRealtime) {
            width = std::max(width, static_cast<uint32_t>(probe.gpuWidth));
            height = std::max(height, static_cast<uint32_t>(probe.gpuHeight));
            mipCount = std::max(mipCount, static_cast<uint32_t>(probe.gpuMipCount));
        }
        hasRealtime = hasRealtime || probe.descriptor.mode == ReflectionProbeMode::Realtime;
    }
    const bool needsComputeWrite = m_gpuAtlasEnabled && hasRealtime;
    if (reuseCompatible && m_textureArray.valid() && width == m_arrayWidth && height == m_arrayHeight &&
        mipCount == m_arrayMipCount && needsComputeWrite == m_arrayComputeWrite) {
        return true;
    }

    if (m_textureArray.valid()) {
        resources.destroyTexture(m_textureArray);
        m_textureArray = {};
    }
    m_selected = {-1, -1, -1, -1};
    m_uploaded = {-1, -1, -1, -1};
    m_atlasAllocator.clear();
    m_atlasFrame = 0;
    m_arrayWidth = 0;
    m_arrayHeight = 0;
    m_arrayMipCount = 0;
    m_arrayComputeWrite = false;
    if (m_probes.empty()) {
        return true;
    }

    m_arrayWidth = static_cast<uint16_t>(width);
    m_arrayHeight = static_cast<uint16_t>(height);
    m_arrayMipCount = static_cast<uint8_t>(mipCount);
    m_arrayComputeWrite = needsComputeWrite;

    gfx::TextureDesc desc;
    desc.width = m_arrayWidth;
    desc.height = m_arrayHeight;
    desc.layers = static_cast<uint16_t>(kProbeArrayLayerCount);
    desc.mipCount = m_arrayMipCount;
    desc.format = gfx::TextureFormat::RGBA32F;
    desc.flags = BGFX_SAMPLER_UVW_CLAMP;
    desc.computeWrite = needsComputeWrite;
    desc.name = "probe.activeArray";
    m_textureArray = resources.createTexture(desc);
    if (!m_textureArray.valid()) {
        if (error != nullptr) {
            *error = "failed to create active probe texture array";
        }
        m_arrayWidth = 0;
        m_arrayHeight = 0;
        m_arrayMipCount = 0;
        m_arrayComputeWrite = false;
        return false;
    }

    for (std::size_t layer = 0; layer < kProbeArrayLayerCount; ++layer) {
        if (!uploadEmptyLayer(resources, layer)) {
            if (error != nullptr) {
                *error = "failed to initialize active probe texture array";
            }
            resources.destroyTexture(m_textureArray);
            m_textureArray = {};
            m_arrayWidth = 0;
            m_arrayHeight = 0;
            m_arrayMipCount = 0;
            m_arrayComputeWrite = false;
            return false;
        }
    }
    HBG_LOGI("probes: active probe array {}x{} ({} mips, {} layers, atlas padding {}/{} texels, gpu_atlas={})",
             m_arrayWidth, m_arrayHeight, m_arrayMipCount, desc.layers, probeAtlasPadding(m_arrayHeight),
             kProbeAtlasMipPadding, needsComputeWrite ? "on" : "off");
    return true;
}

bool ProbeManager::load(gfx::ResourceManager& resources, const std::vector<ReflectionProbe>& probes,
                        const std::vector<asset::ImageAsset>& images, std::string* error) {
    shutdown(resources);
    if (probes.size() > kMaxReflectionProbes) {
        HBG_LOGW("probes: {} declared, only the first {} probes are supported", probes.size(), kMaxReflectionProbes);
    }

    std::size_t realtimeCount = 0;
    for (const ReflectionProbe& probe : probes) {
        if (m_probes.size() >= kMaxReflectionProbes) {
            break;
        }
        if (!probe.enabled) {
            continue;
        }

        EnvironmentImage environment;
        if (probe.image >= 0) {
            if (static_cast<std::size_t>(probe.image) >= images.size()) {
                HBG_LOGW("probes: '{}' has an invalid image index", probe.name);
                if (probe.mode != ReflectionProbeMode::Realtime) {
                    continue;
                }
                environment = makePlaceholderEnvironment();
            } else {
                std::string buildError;
                if (!EnvironmentProcessor::build(images[static_cast<std::size_t>(probe.image)], 0.0f, environment,
                                                 &buildError)) {
                    HBG_LOGW("probes: '{}' environment build failed: {}", probe.name, buildError);
                    continue;
                }
            }
        } else if (probe.mode == ReflectionProbeMode::Realtime) {
            environment = makePlaceholderEnvironment();
        } else {
            HBG_LOGW("probes: '{}' requires a texture unless mode is realtime", probe.name);
            continue;
        }

        GpuProbe gpuProbe;
        gpuProbe.descriptor = probe;
        gpuProbe.maxMip = static_cast<float>(std::max(environment.mipCount, 1u) - 1u);
        gpuProbe.environment = std::move(environment);
        if (probe.mode == ReflectionProbeMode::Realtime) {
            ++realtimeCount;
        }
        m_probes.push_back(std::move(gpuProbe));
    }

    if (!rebuildTextureArray(resources, error)) {
        m_probes.clear();
        return false;
    }

    if (m_probes.empty()) {
        HBG_LOGI("probes: no active reflection probes");
    } else {
        HBG_LOGI("probes: {} reflection probes loaded ({} realtime, {} active layers, {} max)", m_probes.size(),
                 realtimeCount, kMaxActiveReflectionProbes, kMaxReflectionProbes);
    }
    select(resources, Vec3(0.0f, 0.0f, 0.0f), false, false);
    return true;
}

bool ProbeManager::updateRealtimeProbe(gfx::ResourceManager& resources, std::size_t probeIndex,
                                       const std::array<asset::ImageAsset, 6>& faces, std::string* error) {
    if (probeIndex >= m_probes.size()) {
        if (error != nullptr) {
            *error = "realtime probe index is out of range";
        }
        return false;
    }
    GpuProbe& probe = m_probes[probeIndex];
    if (probe.descriptor.mode != ReflectionProbeMode::Realtime) {
        if (error != nullptr) {
            *error = "probe is not in realtime mode";
        }
        return false;
    }
    if (probe.descriptor.cubeResolution == 0) {
        if (error != nullptr) {
            *error = "realtime probe cube resolution is zero";
        }
        return false;
    }

    probe.gpuRealtime = false;
    probe.gpuWidth = 0;
    probe.gpuHeight = 0;
    probe.gpuMipCount = 0;
    m_atlasAllocator.invalidate(static_cast<int>(probeIndex));

    const uint32_t capturedResolution =
        faces[0].width != 0 ? faces[0].width : static_cast<uint32_t>(probe.descriptor.cubeResolution);
    const uint32_t equirectWidth = std::max<uint32_t>(32u, capturedResolution * 4u);
    EnvironmentImage environment;
    std::string buildError;
    if (!EnvironmentProcessor::buildFromCubemapFaces(faces, equirectWidth, environment, &buildError)) {
        if (error != nullptr) {
            *error = "realtime probe cubemap build failed: " + buildError;
        }
        return false;
    }

    probe.environment = std::move(environment);
    probe.maxMip = static_cast<float>(std::max(probe.environment.mipCount, 1u) - 1u);
    probeIncrementRealtimeRenderCount(probe.realtime);
    probe.realtime.remainingSteps = 0;
    probe.realtime.hasPendingRenderRequest = false;
    probe.realtime.wasRenderedAfterOnEnable = true;
    probe.realtime.wasRenderedSinceLastOnDemandRequest = true;
    if (!rebuildTextureArray(resources, error, m_gpuAtlasEnabled)) {
        return false;
    }
    if (m_gpuAtlasEnabled) {
        for (std::size_t slot = 0; slot < m_selected.size(); ++slot) {
            if (m_selected[slot] == static_cast<int>(probeIndex)) {
                m_uploaded[slot] = -1;
            }
        }
    }
    select(resources, m_cameraPosition, m_enabled, m_skyFallback);
    return true;
}

bool ProbeManager::prepareGpuRealtimeProbe(gfx::ResourceManager& resources, std::size_t probeIndex,
                                           std::uint32_t cubeResolution, std::string* error) {
    if (!m_gpuAtlasEnabled) {
        if (error != nullptr) {
            *error = "GPU probe atlas is disabled";
        }
        return false;
    }
    if (probeIndex >= m_probes.size()) {
        if (error != nullptr) {
            *error = "realtime probe index is out of range";
        }
        return false;
    }
    GpuProbe& probe = m_probes[probeIndex];
    if (probe.descriptor.mode != ReflectionProbeMode::Realtime) {
        if (error != nullptr) {
            *error = "probe is not in realtime mode";
        }
        return false;
    }
    if (cubeResolution == 0) {
        if (error != nullptr) {
            *error = "GPU realtime probe capture size is zero";
        }
        return false;
    }

    const uint32_t width =
        std::clamp(std::max(32u, cubeResolution * 4u), 1u, kEnvironmentMaxWidth);
    const uint32_t height = std::max(1u, width / 2u);
    uint8_t mipCount = 1;
    while (mipCount < kEnvironmentMaxMipCount && (width >> mipCount) > 0) {
        ++mipCount;
    }
    probe.gpuRealtime = true;
    probe.gpuWidth = static_cast<uint16_t>(width);
    probe.gpuHeight = static_cast<uint16_t>(height);
    probe.gpuMipCount = mipCount;
    probe.maxMip = static_cast<float>(std::max<uint32_t>(mipCount, 1u) - 1u);

    if (!rebuildTextureArray(resources, error, true)) {
        return false;
    }
    select(resources, m_cameraPosition, m_enabled, m_skyFallback);
    return true;
}

bool ProbeManager::finishGpuRealtimeProbe(std::size_t probeIndex, std::string* error) {
    if (probeIndex >= m_probes.size()) {
        if (error != nullptr) {
            *error = "realtime probe index is out of range";
        }
        return false;
    }
    GpuProbe& probe = m_probes[probeIndex];
    if (probe.descriptor.mode != ReflectionProbeMode::Realtime || !probe.gpuRealtime) {
        if (error != nullptr) {
            *error = "probe is not configured for GPU realtime updates";
        }
        return false;
    }

    probeIncrementRealtimeRenderCount(probe.realtime);
    probe.realtime.remainingSteps = 0;
    probe.realtime.hasPendingRenderRequest = false;
    probe.realtime.wasRenderedAfterOnEnable = true;
    probe.realtime.wasRenderedSinceLastOnDemandRequest = true;
    return true;
}

void ProbeManager::shutdown(gfx::ResourceManager& resources) {
    if (m_textureArray.valid()) {
        resources.destroyTexture(m_textureArray);
        m_textureArray = {};
    }
    m_probes.clear();
    m_selected = {-1, -1, -1, -1};
    m_uploaded = {-1, -1, -1, -1};
    m_atlasAllocator.clear();
    m_atlasFrame = 0;
    m_arrayWidth = 0;
    m_arrayHeight = 0;
    m_arrayMipCount = 0;
    m_arrayComputeWrite = false;
    m_cameraPosition = Vec3(0.0f, 0.0f, 0.0f);
    m_enabled = false;
    m_skyFallback = false;
    m_uniforms = {};
}

void ProbeManager::select(gfx::ResourceManager& resources, const Vec3& cameraPosition, bool enabled, bool skyFallback) {
    m_cameraPosition = cameraPosition;
    m_enabled = enabled;
    m_skyFallback = skyFallback;

    std::array<int, kMaxActiveReflectionProbes> selected{-1, -1, -1, -1};
    if (enabled && !m_probes.empty()) {
        std::vector<ReflectionProbe> descriptors;
        descriptors.reserve(m_probes.size());
        for (const GpuProbe& probe : m_probes) {
            descriptors.push_back(probe.descriptor);
        }
        selected = selectReflectionProbes(descriptors, cameraPosition);
    }

    ++m_atlasFrame;
    for (std::size_t slot = 0; slot < selected.size(); ++slot) {
        if (selected[slot] < 0) {
            m_uploaded[slot] = -1;
            continue;
        }
        const std::size_t probeIndex = static_cast<std::size_t>(selected[slot]);
        const bool realtime = m_probes[probeIndex].descriptor.mode == ReflectionProbeMode::Realtime;
        int atlasCell = -1;
        if (realtime) {
            atlasCell = m_atlasAllocator.ensure(selected[slot], m_atlasFrame, selected);
            if (atlasCell < 0) {
                HBG_LOGW("probes: atlas residency is full; '{}' falls back to equirect",
                         m_probes[probeIndex].descriptor.name);
            }
        }

        bool atlasReady = atlasCell >= 0 && m_atlasAllocator.find(selected[slot])->ready;
        if (selected[slot] == m_uploaded[slot]) {
            if (!m_gpuAtlasEnabled && realtime && atlasCell >= 0 && !atlasReady) {
                atlasReady = uploadProbeAtlasSlot(resources, slot, selected[slot]);
            }
            if (atlasReady) {
                HBG_LOGD("probes: slot {} uses octahedral atlas for '{}'", slot,
                         m_probes[probeIndex].descriptor.name);
            }
            continue;
        }
        if (uploadProbeLayer(resources, slot, selected[slot])) {
            m_uploaded[slot] = selected[slot];
            if (!m_gpuAtlasEnabled && realtime && atlasCell >= 0 && !atlasReady) {
                atlasReady = uploadProbeAtlasSlot(resources, slot, selected[slot]);
            }
            if (atlasReady) {
                HBG_LOGD("probes: slot {} uses octahedral atlas for '{}'", slot,
                         m_probes[probeIndex].descriptor.name);
            }
        } else {
            HBG_LOGW("probes: active probe upload failed for slot {}", slot);
            m_uploaded[slot] = -1;
            selected[slot] = -1;
        }
    }
    m_selected = selected;

    m_uniforms = {};
    m_uniforms.worldToProbe0 = Mat4::identity();
    m_uniforms.worldToProbe1 = Mat4::identity();
    m_uniforms.worldToProbe2 = Mat4::identity();
    m_uniforms.worldToProbe3 = Mat4::identity();

    const auto fillProbe = [this, &cameraPosition](int index, Mat4& worldToProbe, Vec4& extents, Vec4& params,
                                                   Vec4& atlas) {
        if (index < 0 || static_cast<std::size_t>(index) >= m_probes.size()) {
            return false;
        }
        const GpuProbe& probe = m_probes[static_cast<std::size_t>(index)];
        worldToProbe = probeWorldToProbe(probe.descriptor);
        extents = Vec4(std::abs(probe.descriptor.boxExtents.x), std::abs(probe.descriptor.boxExtents.y),
                       std::abs(probe.descriptor.boxExtents.z), std::max(probe.descriptor.blendDistance, 0.0f));
        const float intensity = probeEffectiveIntensity(probe.descriptor, cameraPosition);
        const float maxMip = probeMaxMip(probe.descriptor, probe.maxMip);
        const ProbeAtlasResidency* residency = m_atlasAllocator.find(index);
        const int atlasCell = m_atlasAllocator.findCell(index);
        const bool useAtlas = residency != nullptr && residency->ready && atlasCell >= 0 &&
                              probe.descriptor.mode == ReflectionProbeMode::Realtime;
        params = Vec4(1.0f, intensity, maxMip, useAtlas ? -1.0f : 1.0f);
        if (useAtlas) {
            const std::size_t cell = static_cast<std::size_t>(atlasCell);
            atlas = Vec4(probeAtlasOffsetXForCell(cell), static_cast<float>(probeAtlasLayerForCell(cell)), 0.0f,
                         0.0f);
        }
        return true;
    };

    fillProbe(m_selected[0], m_uniforms.worldToProbe0, m_uniforms.extents0, m_uniforms.params0,
              m_uniforms.atlas0);
    fillProbe(m_selected[1], m_uniforms.worldToProbe1, m_uniforms.extents1, m_uniforms.params1,
              m_uniforms.atlas1);
    fillProbe(m_selected[2], m_uniforms.worldToProbe2, m_uniforms.extents2, m_uniforms.params2,
              m_uniforms.atlas2);
    fillProbe(m_selected[3], m_uniforms.worldToProbe3, m_uniforms.extents3, m_uniforms.params3,
              m_uniforms.atlas3);
    const float atlasContentWidth =
        m_arrayHeight > 1
            ? 0.5f * (1.0f - static_cast<float>(probeAtlasPadding(m_arrayHeight)) / static_cast<float>(m_arrayHeight))
            : 0.5f;
    m_uniforms.global = Vec4(static_cast<float>(selectedCount()), static_cast<float>(m_probes.size()),
                             skyFallback ? 1.0f : 0.0f, atlasContentWidth);
}

const ReflectionProbe* ProbeManager::descriptor(std::size_t index) const {
    if (index >= m_probes.size()) {
        return nullptr;
    }
    return &m_probes[index].descriptor;
}

ReflectionProbeRuntimeState* ProbeManager::runtimeState(std::size_t index) {
    if (index >= m_probes.size()) {
        return nullptr;
    }
    return &m_probes[index].realtime;
}

std::size_t ProbeManager::selectedCount() const {
    std::size_t count = 0;
    for (int index : m_selected) {
        if (index >= 0) {
            ++count;
        }
    }
    return count;
}

int ProbeManager::activeSlotForProbe(std::size_t probeIndex) const {
    for (std::size_t slot = 0; slot < m_selected.size(); ++slot) {
        if (m_selected[slot] == static_cast<int>(probeIndex)) {
            return static_cast<int>(slot);
        }
    }
    return -1;
}

std::uint32_t ProbeManager::atlasPaddingForMip(std::uint32_t mip) const {
    return EnvironmentProcessor::octahedralAtlasPadding(m_arrayHeight, probeAtlasPadding(m_arrayHeight), mip,
                                                        kProbeAtlasMipPadding);
}

bool ProbeManager::atlasRegionForProbe(std::size_t probeIndex, std::uint8_t* layer,
                                       std::uint32_t* offsetIndex) const {
    const int atlasCell = m_atlasAllocator.findCell(static_cast<int>(probeIndex));
    if (atlasCell < 0 || layer == nullptr || offsetIndex == nullptr) {
        return false;
    }
    const std::size_t cell = static_cast<std::size_t>(atlasCell);
    *layer = static_cast<std::uint8_t>(probeAtlasLayerForCell(cell));
    *offsetIndex = static_cast<std::uint32_t>(cell % kProbeAtlasProbesPerLayer);
    return true;
}

bool ProbeManager::markGpuAtlasReady(std::size_t slot, std::size_t probeIndex) {
    if (slot >= m_selected.size() || m_selected[slot] != static_cast<int>(probeIndex)) {
        return false;
    }
    return m_atlasAllocator.setReady(static_cast<int>(probeIndex), true);
}

bool ProbeManager::fallbackProbeAtlasSlot(gfx::ResourceManager& resources, std::size_t slot) {
    if (slot >= m_selected.size() || m_selected[slot] < 0) {
        return false;
    }
    return uploadProbeAtlasSlot(resources, slot, m_selected[slot]);
}

ProbeDebugInfo ProbeManager::debugInfo() const {
    ProbeDebugInfo info;
    info.enabled = m_enabled;
    info.skyFallback = m_skyFallback;
    info.loadedCount = m_probes.size();
    info.selectedCount = selectedCount();
    info.arrayWidth = m_arrayWidth;
    info.arrayHeight = m_arrayHeight;
    info.arrayMipCount = m_arrayMipCount;
    info.arrayLayers = static_cast<std::uint8_t>(kProbeArrayLayerCount);
    info.realtimeAtlasSlots = static_cast<std::uint32_t>(m_atlasAllocator.readyCount());
    info.atlasResidentCount = static_cast<std::uint32_t>(m_atlasAllocator.residentCount());
    info.atlasReadyCount = static_cast<std::uint32_t>(m_atlasAllocator.readyCount());
    info.gpuAtlasEnabled = m_gpuAtlasEnabled;
    info.atlasPadding = static_cast<std::uint16_t>(probeAtlasPadding(m_arrayHeight));
    info.atlasMipPadding = static_cast<std::uint8_t>(kProbeAtlasMipPadding);
    info.selected = m_selected;
    info.probes.reserve(m_probes.size());

    for (std::size_t index = 0; index < m_probes.size(); ++index) {
        const GpuProbe& probe = m_probes[index];
        int activeSlot = -1;
        for (std::size_t slot = 0; slot < m_selected.size(); ++slot) {
            if (m_selected[slot] == static_cast<int>(index)) {
                activeSlot = static_cast<int>(slot);
                break;
            }
        }

        ProbeDebugEntry entry;
        entry.descriptor = probe.descriptor;
        entry.debug = reflectionProbeDebugInfo(probe.descriptor, activeSlot, m_cameraPosition, probe.maxMip);
        entry.realtime = probe.realtime;
        info.probes.push_back(std::move(entry));
    }
    return info;
}

} // namespace hbg::render

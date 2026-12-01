#pragma once

#include "asset/texture_loader.h"
#include "gfx/generated/uniforms.h"
#include "gfx/resource_manager.h"
#include "gfx/texture.h"
#include "render/scene/reflection_probe.h"
#include "render/sky/environment_processor.h"

#include <array>
#include <cstddef>
#include <string>
#include <vector>

namespace hbg::render {

struct ProbeDebugEntry {
    ReflectionProbe descriptor;
    ReflectionProbeDebugInfo debug;
    ReflectionProbeRuntimeState realtime;
};

struct ProbeDebugInfo {
    bool enabled = false;
    bool skyFallback = false;
    std::size_t loadedCount = 0;
    std::size_t selectedCount = 0;
    uint16_t arrayWidth = 0;
    uint16_t arrayHeight = 0;
    uint8_t arrayMipCount = 0;
    uint8_t arrayLayers = 0;
    std::uint32_t realtimeAtlasSlots = 0;
    std::uint32_t atlasResidentCount = 0;
    std::uint32_t atlasReadyCount = 0;
    std::uint32_t atlasCapacity = static_cast<std::uint32_t>(kProbeAtlasCapacity);
    bool gpuAtlasEnabled = false;
    std::uint16_t atlasPadding = 0;
    uint8_t atlasMipPadding = 0;
    std::array<int, kMaxActiveReflectionProbes> selected{-1, -1, -1, -1};
    bool realtimeCaptureActive = false;
    bool realtimeCapturePending = false;
    bool realtimeCaptureGpuDirect = false;
    bool realtimeCaptureReadback = false;
    std::uint8_t realtimeCaptureSourceMips = 0;
    std::uint32_t realtimeCaptureProbe = UINT32_MAX;
    std::uint32_t realtimeCaptureFacesReady = 0;
    std::uint32_t realtimeCaptureOpaqueItems = 0;
    std::uint32_t realtimeCaptureTransparentItems = 0;
    std::uint32_t realtimeCaptureLights = 0;
    std::uint32_t realtimeCaptureShadowedLights = 0;
    std::uint32_t realtimeCaptureShadowRequests = 0;
    std::uint32_t realtimeCaptureCookieLights = 0;
    std::uint16_t realtimeCaptureResolution = 0;
    std::vector<ProbeDebugEntry> probes;
};

class ProbeManager {
  public:
    ProbeManager() = default;
    ~ProbeManager() = default;

    ProbeManager(const ProbeManager&) = delete;
    ProbeManager& operator=(const ProbeManager&) = delete;

    void setGpuAtlasEnabled(bool enabled);
    bool gpuAtlasEnabled() const { return m_gpuAtlasEnabled; }

    bool load(gfx::ResourceManager& resources, const std::vector<ReflectionProbe>& probes,
              const std::vector<asset::ImageAsset>& images, std::string* error = nullptr);
    bool updateRealtimeProbe(gfx::ResourceManager& resources, std::size_t probeIndex,
                             const std::array<asset::ImageAsset, 6>& faces, std::string* error = nullptr);
    bool prepareGpuRealtimeProbe(gfx::ResourceManager& resources, std::size_t probeIndex,
                                 std::uint32_t cubeResolution, std::string* error = nullptr);
    bool finishGpuRealtimeProbe(std::size_t probeIndex, std::string* error = nullptr);
    void shutdown(gfx::ResourceManager& resources);

    void select(gfx::ResourceManager& resources, const Vec3& cameraPosition, bool enabled, bool skyFallback);

    bool valid() const { return !m_probes.empty(); }
    std::size_t loadedCount() const { return m_probes.size(); }
    const ReflectionProbe* descriptor(std::size_t index) const;
    ReflectionProbeRuntimeState* runtimeState(std::size_t index);
    std::size_t selectedCount() const;
    int activeSlotForProbe(std::size_t probeIndex) const;
    gfx::TextureHandle textureArray() const { return m_textureArray; }
    std::uint16_t arrayWidth() const { return m_arrayWidth; }
    std::uint16_t arrayHeight() const { return m_arrayHeight; }
    std::uint8_t arrayMipCount() const { return m_arrayMipCount; }
    std::uint32_t atlasPaddingForMip(std::uint32_t mip) const;
    bool atlasRegionForProbe(std::size_t probeIndex, std::uint8_t* layer, std::uint32_t* offsetIndex) const;
    bool markGpuAtlasReady(std::size_t slot, std::size_t probeIndex);
    bool fallbackProbeAtlasSlot(gfx::ResourceManager& resources, std::size_t slot);
    const gfx::generated::ProbeUniforms& uniforms() const { return m_uniforms; }
    ProbeDebugInfo debugInfo() const;

  private:
    struct GpuProbe {
        ReflectionProbe descriptor;
        EnvironmentImage environment;
        ReflectionProbeRuntimeState realtime;
        float maxMip = 0.0f;
        std::uint16_t gpuWidth = 0;
        std::uint16_t gpuHeight = 0;
        std::uint8_t gpuMipCount = 0;
        bool gpuRealtime = false;
    };

    bool uploadProbeLayer(gfx::ResourceManager& resources, std::size_t layer, int probeIndex);
    bool uploadEmptyLayer(gfx::ResourceManager& resources, std::size_t layer);
    bool uploadEmptyAtlasRegion(gfx::ResourceManager& resources, int atlasCell);
    bool rebuildTextureArray(gfx::ResourceManager& resources, std::string* error = nullptr,
                             bool reuseCompatible = false);
    bool uploadProbeAtlasSlot(gfx::ResourceManager& resources, std::size_t slot, int probeIndex);

    std::vector<GpuProbe> m_probes;
    std::array<int, kMaxActiveReflectionProbes> m_selected{-1, -1, -1, -1};
    std::array<int, kMaxActiveReflectionProbes> m_uploaded{-1, -1, -1, -1};
    ProbeAtlasAllocator m_atlasAllocator;
    std::uint32_t m_atlasFrame = 0;
    gfx::TextureHandle m_textureArray;
    std::uint16_t m_arrayWidth = 0;
    std::uint16_t m_arrayHeight = 0;
    std::uint8_t m_arrayMipCount = 0;
    Vec3 m_cameraPosition{0.0f, 0.0f, 0.0f};
    bool m_enabled = false;
    bool m_skyFallback = false;
    bool m_gpuAtlasEnabled = false;
    bool m_arrayComputeWrite = false;
    gfx::generated::ProbeUniforms m_uniforms{};
};

} // namespace hbg::render

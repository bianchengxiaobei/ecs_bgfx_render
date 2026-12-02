#pragma once

#include "app/window.h"
#include "core/profiler.h"
#include "gfx/resource_manager.h"
#include "render/debug/debug_display.h"
#include "render/sky/probe_manager.h"
#include "shader/shader_library.h"

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

struct ImDrawData;

namespace hbg {

class DebugUI {
  public:
    DebugUI() = default;
    ~DebugUI() = default;

    DebugUI(const DebugUI&) = delete;
    DebugUI& operator=(const DebugUI&) = delete;

    bool init(gfx::ResourceManager& resources, shader::ShaderLibrary& shaderLibrary);
    void shutdown(gfx::ResourceManager& resources);

    bool valid() const { return m_valid; }
    bool renderDocLoaded() const { return m_renderDocLoaded; }
    render::DebugDisplaySettings& settings() { return m_settings; }
    const render::DebugDisplaySettings& settings() const { return m_settings; }
    const ProfilerStats& profilerStats() const { return m_profiler.stats(); }
    void setGpuLightListStatus(bool requested, bool active, bool bufferPath, bool indirect, uint32_t passes,
                               float cpuMs, bool shadowGpu, bool shadowIndirect, bool asyncRequested,
                               bool asyncActive, uint32_t capacityRequested, uint32_t capacityEffective,
                               uint32_t listStride, uint32_t truncated, bool capacityClamped) {
        m_gpuLightListRequested = requested;
        m_gpuLightListActive = active;
        m_gpuLightListBufferPath = bufferPath;
        m_gpuLightListIndirect = indirect;
        m_gpuLightListPasses = passes;
        m_gpuLightListCpuMs = cpuMs;
        m_gpuShadowCulling = shadowGpu;
        m_gpuShadowIndirect = shadowIndirect;
        m_asyncRequested = asyncRequested;
        m_asyncActive = asyncActive;
        m_lightListCapacityRequested = capacityRequested;
        m_lightListCapacityEffective = capacityEffective;
        m_lightListStride = listStride;
        m_lightListTruncated = truncated;
        m_lightListCapacityClamped = capacityClamped;
    }

    void setClusterStatsStatus(bool pending, bool valid, bool gpu, uint32_t clusters, uint32_t activeClusters,
                               uint32_t overflowClusters, uint32_t overflowLights, uint32_t maxOverflow,
                               uint32_t maxLights) {
        m_clusterStatsPending = pending;
        m_clusterStatsValid = valid;
        m_clusterStatsGpu = gpu;
        m_clusterStatsClusters = clusters;
        m_clusterStatsActiveClusters = activeClusters;
        m_clusterStatsOverflowClusters = overflowClusters;
        m_clusterStatsOverflowLights = overflowLights;
        m_clusterStatsMaxOverflow = maxOverflow;
        m_clusterStatsMaxLights = maxLights;
    }
    bool consumeClusterStatsReadbackRequest() {
        const bool requested = m_clusterStatsReadbackRequested;
        m_clusterStatsReadbackRequested = false;
        return requested;
    }

    void setHiZStatus(bool enabled, bool active, bool pending, uint16_t width, uint16_t height,
                      uint64_t tested, uint64_t occluded) {
        m_hiZEnabled = enabled;
        m_hiZActive = active;
        m_hiZPending = pending;
        m_hiZWidth = width;
        m_hiZHeight = height;
        m_hiZTested = tested;
        m_hiZOccluded = occluded;
    }

    void setEcsStatsText(std::string text) { m_ecsStatsText = std::move(text); }
    void setPickStatus(bool requested, bool pending, bool ready, uint32_t slot) {
        m_pickRequested = requested;
        m_pickPending = pending;
        m_pickReady = ready;
        m_pickSlot = slot;
    }
    void setEntityInspectorText(std::string text) { m_entityInspectorText = std::move(text); }
    void setProbeDebugInfo(render::ProbeDebugInfo info) { m_probeDebug = std::move(info); }
    void setEditorPanel(std::function<void()> panel) { m_editorPanel = std::move(panel); }
    void setDockingEnabled(bool enabled) { m_dockingEnabled = enabled; }
    void setVisible(bool visible) { m_visible = visible; }
    void setInspectorPanel(std::function<void()> panel) { m_inspectorPanel = std::move(panel); }
    void setExternalTexture(uint64_t id, uint64_t handle) {
        if (id == 0 || handle == 0) {
            m_externalTextures.erase(id);
            return;
        }
        m_externalTextures[id] = gfx::TextureHandle{
            static_cast<uint32_t>(handle & 0xffffffffull),
            static_cast<uint32_t>(handle >> 32)};
    }
    void clearExternalTexture(uint64_t id) { m_externalTextures.erase(id); }
    bool wantsMouseCapture() const { return m_wantsMouseCapture; }

    void beginFrame(const WindowInput& input, uint16_t width, uint16_t height, double deltaSeconds);
    void endFrame(uint16_t width, uint16_t height);

  private:
    void drawPanel();
    void drawInspector();
    void syncTextures(ImDrawData& drawData);
    gfx::TextureHandle textureFor(uint64_t id) const;

    gfx::ResourceManager* m_resources = nullptr;
    shader::ShaderLibrary* m_shaderLibrary = nullptr;
    gfx::ProgramHandle m_program;
    gfx::UniformHandle m_sampler;
    std::vector<gfx::TextureHandle> m_textures;
    std::unordered_map<uint64_t, gfx::TextureHandle> m_externalTextures;

    render::DebugDisplaySettings m_settings;
    render::ProbeDebugInfo m_probeDebug;
    Profiler m_profiler;
    bool m_valid = false;
    bool m_visible = true;
    bool m_dockingEnabled = false;

    bool m_renderDocLoaded = false;
    bool m_screenshotRequested = false;
    bool m_gpuLightListRequested = false;
    bool m_gpuLightListActive = false;
    bool m_gpuLightListBufferPath = false;
    bool m_gpuLightListIndirect = false;
    bool m_gpuShadowCulling = false;
    bool m_gpuShadowIndirect = false;
    bool m_asyncRequested = false;
    bool m_asyncActive = false;
    uint32_t m_gpuLightListPasses = 0;
    float m_gpuLightListCpuMs = 0.0f;
    uint32_t m_lightListCapacityRequested = 0;
    uint32_t m_lightListCapacityEffective = 0;
    uint32_t m_lightListStride = 0;
    uint32_t m_lightListTruncated = 0;
    bool m_lightListCapacityClamped = false;
    bool m_clusterStatsReadbackRequested = false;
    bool m_clusterStatsPending = false;
    bool m_clusterStatsValid = false;
    bool m_clusterStatsGpu = false;
    uint32_t m_clusterStatsClusters = 0;
    uint32_t m_clusterStatsActiveClusters = 0;
    uint32_t m_clusterStatsOverflowClusters = 0;
    uint32_t m_clusterStatsOverflowLights = 0;
    uint32_t m_clusterStatsMaxOverflow = 0;
    uint32_t m_clusterStatsMaxLights = 0;
    bool m_hiZEnabled = false;
    bool m_hiZActive = false;
    bool m_hiZPending = false;
    uint16_t m_hiZWidth = 0;
    uint16_t m_hiZHeight = 0;
    uint64_t m_hiZTested = 0;
    uint64_t m_hiZOccluded = 0;
    bool m_pickRequested = false;
    bool m_pickPending = false;
    bool m_pickReady = false;
    uint32_t m_pickSlot = UINT32_MAX;
    bool m_wantsMouseCapture = false;
    bool m_showInspector = true;
    uint32_t m_screenshotCount = 0;
    std::string m_ecsStatsText;
    std::string m_entityInspectorText;
    std::function<void()> m_editorPanel;
    std::function<void()> m_inspectorPanel;
};

} // namespace hbg

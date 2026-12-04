#pragma once

#include "gfx/buffer.h"
#include "gfx/generated/uniforms.h"
#include "gfx/resource_manager.h"
#include "gfx/texture.h"
#include "render/atmosphere/volumetric_fog_settings.h"
#include "render/camera/view_state.h"
#include "render/culling/draw_list.h"
#include "render/culling/draw_source.h"
#include "render/debug/debug_display.h"
#include "render/deformation/deformation_buffers.h"
#include "render/graph/render_graph.h"
#include "render/lighting/apv_gpu.h"
#include "render/lighting/cookie_atlas.h"
#include "render/lighting/light_builder.h"
#include "render/lighting/light_list_builder.h"
#include "render/material/material_system.h"
#include "render/pipeline/frame_settings.h"
#include "render/pipeline/pipeline_settings.h"
#include "render/postprocess/post_process_chain.h"
#include "render/postprocess/post_process_settings.h"
#include "render/postprocess/ssao_settings.h"
#include "render/postprocess/ssr_settings.h"
#include "render/postprocess/ssgi_settings.h"
#include "render/scene/planar_light_run.h"
#include "render/scene/render_scene.h"
#include "render/scene/sprite_sort.h"
#include "render/shadows/shadow_manager.h"
#include "render/sky/probe_manager.h"
#include "render/sky/sky_manager.h"
#include "shader/shader_library.h"

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <tuple>
#include <vector>

namespace hbg::gfx {
class Encoder;
}

namespace hbg::render {

class EcsDrawSource;
struct PlanarLightStylePass;

inline constexpr uint32_t kProbeCaptureMaxMips = 7;
inline constexpr uint32_t kLightmapSetsPerGroup = 8;
inline constexpr uint32_t kLightmapAtlasMaxLayers = 256;
inline constexpr uint32_t kDefaultLightmapResidentSetBudget = 32;
inline constexpr uint32_t kDefaultLightmapResidentUploadBudget = 2;
inline constexpr uint64_t kDefaultLightmapResidentUploadByteBudget = 64ull << 20;
inline constexpr uint64_t kDefaultLightmapResidentByteBudget = 0;
inline constexpr uint32_t kDefaultLightmapResidentRetentionFrames = 0;
inline constexpr uint32_t kDefaultLightmapTextureCacheSetBudget = 8;
inline constexpr uint64_t kDefaultLightmapTextureCacheByteBudget = 64ull << 20;
inline constexpr uint32_t kDefaultLightmapAtlasCacheSetBudget = 4;
inline constexpr uint64_t kDefaultLightmapAtlasCacheByteBudget = 256ull << 20;
inline constexpr uint64_t kDefaultLightmapAtlasAsyncUploadBytes = 16ull << 20;
inline constexpr uint32_t kMaxPendingLightmapAtlasUploads = 64;

using LightmapBudgetKey = std::tuple<std::uint64_t, std::uint32_t, std::uint32_t,
                                     std::uint32_t, std::uint32_t, std::uint32_t, bool, bool>;

struct ExternalVfxPassContext {
    gfx::Encoder& encoder;
    uint16_t viewId = 0;
    gfx::FrameBufferHandle frameBuffer;
    gfx::TextureHandle color;
    gfx::TextureHandle depth;
    Mat4 view = Mat4::identity();
    Mat4 projection = Mat4::identity();
    Mat4 viewProjection = Mat4::identity();
    Mat4 prevViewProjection = Mat4::identity();
    Vec3 cameraPosition{};
    Vec3 cameraForward{0.0f, 0.0f, -1.0f};
    Vec3 cameraRight{1.0f, 0.0f, 0.0f};
    Vec3 cameraUp{0.0f, 1.0f, 0.0f};
    Vec2 screenSize{};
    float time = 0.0f;
    float deltaSeconds = 0.0f;
    uint64_t frameIndex = 0;
};

using ExternalVfxPassCallback = std::function<void(const ExternalVfxPassContext&)>;

struct ExternalVideoPassContext {
    gfx::Encoder& encoder;
    uint16_t viewId = 0;
    gfx::FrameBufferHandle frameBuffer;
    gfx::TextureHandle color;
    gfx::TextureHandle depth;
    Mat4 viewProjection = Mat4::identity();
    Vec3 cameraPosition{};
    Vec2 screenSize{};
};

using ExternalVideoPassCallback = std::function<void(const ExternalVideoPassContext&)>;

struct ExternalDebugPassContext {
    gfx::Encoder& encoder;
    uint16_t viewId = 0;
    gfx::FrameBufferHandle frameBuffer;
    gfx::TextureHandle color;
    gfx::TextureHandle depth;
    Mat4 viewProjection = Mat4::identity();
    Vec2 screenSize{};
};

using ExternalDebugPassCallback = std::function<void(const ExternalDebugPassContext&)>;

struct ExternalDynamicMeshPassContext {
    gfx::Encoder& encoder;
    uint16_t viewId = 0;
    gfx::FrameBufferHandle frameBuffer;
    gfx::TextureHandle color;
    gfx::TextureHandle depth;
    Mat4 viewProjection = Mat4::identity();
    Vec2 screenSize{};
};

using ExternalDynamicMeshPassCallback =
    std::function<void(const ExternalDynamicMeshPassContext&)>;

struct ExternalTerrainSplatPassContext {
    gfx::Encoder& encoder;
    uint16_t viewId = 0;
    gfx::FrameBufferHandle frameBuffer;
    gfx::TextureHandle color;
    gfx::TextureHandle depth;
    Mat4 viewProjection = Mat4::identity();
    Vec2 screenSize{};
};

using ExternalTerrainSplatPassCallback =
    std::function<void(const ExternalTerrainSplatPassContext&)>;

class ForwardRenderer {
  public:
    struct FrameDiagnostics {
        uint32_t passCount = 0;
        uint32_t lightmapSets = 0;
        uint32_t lightmapGroups = 0;
        uint32_t lightmapActiveGroups = 0;
        uint32_t lightmapResidentSets = 0;
        uint32_t lightmapResidentPendingSets = 0;
        uint64_t lightmapResidentBytes = 0;
        uint64_t lightmapResidentPendingBytes = 0;
        bool lightmapResidentRestoreStalled = false;
        uint32_t lightmapResidentSetBudget = 0;
        uint32_t lightmapResidentUploadBudget = 0;
        uint64_t lightmapResidentUploadByteBudget = 0;
        uint64_t lightmapResidentByteBudget = 0;
        uint32_t lightmapResidentRetentionFrames = 0;
        uint64_t lightmapTextureCreates = 0;
        uint64_t lightmapResidentIncrementalUploads = 0;
        uint64_t lightmapTextureUpdates = 0;
        uint64_t lightmapTextureReuses = 0;
        uint64_t lightmapTextureAliases = 0;
        uint64_t lightmapTextureReleases = 0;
        uint64_t lightmapTextureCacheHits = 0;
        uint64_t lightmapTextureCacheEvictions = 0;
        uint32_t lightmapTextureCacheSets = 0;
        uint64_t lightmapTextureCacheBytes = 0;
        uint64_t lightmapHashComputes = 0;
        uint64_t lightmapHashReuses = 0;
        uint64_t lightmapPackComputes = 0;
        uint64_t lightmapPackReuses = 0;
        uint64_t lightmapUploadZeroCopy = 0;
        uint64_t lightmapUploadCopied = 0;
        uint64_t lightmapUploadLayers = 0;
        uint64_t lightmapUploadSkippedLayers = 0;
        bool lightmapAtlasEnabled = false;
        uint32_t lightmapAtlasCount = 0;
        uint32_t lightmapAtlasLayers = 0;
        uint32_t lightmapAtlasCapacity = 0;
        uint64_t lightmapAtlasUpdates = 0;
        uint64_t lightmapAtlasUpdatedLayers = 0;
        uint64_t lightmapAtlasSkippedLayers = 0;
        uint32_t lightmapAtlasCacheSets = 0;
        uint64_t lightmapAtlasCacheBytes = 0;
        uint64_t lightmapAtlasCacheHits = 0;
        uint64_t lightmapAtlasCacheEvictions = 0;
        uint32_t lightmapAtlasPendingUploads = 0;
        uint64_t lightmapAtlasDeferredUploads = 0;
        uint32_t gbufferTargets = 0;
        uint32_t postProcessPasses = 0;
        bool deferred = false;
        bool stencil = false;
        bool postProcessActive = false;
        bool postProcessComputeSupported = false;
        bool postProcessHistoryValid = false;
        bool postProcessTaaActive = false;
        bool postProcessTaaHistoryValid = false;
        uint32_t postProcessTaaHistoryFrames = 0;
        float postProcessWallMs = 0.0f;
        bool postProcessExposureActive = false;
        bool postProcessUberActive = false;
        bool postProcessBloomActive = false;
        bool postProcessDofActive = false;
        bool postProcessMotionBlurActive = false;
        bool postProcessFxaaActive = false;
        bool volumetricFogActive = false;
        uint32_t volumetricFogSteps = 0;
        uint16_t volumetricFogWidth = 0;
        uint16_t volumetricFogHeight = 0;
        float volumetricFogScale = 1.0f;
        bool volumetricFogTemporal = false;
        bool volumetricFogHistoryValid = false;
        bool ssaoTemporal = false;
        bool ssaoHistoryValid = false;
        uint32_t ssaoHistoryFrames = 0;
        bool ssrTemporal = false;
        bool ssrHistoryValid = false;
        uint32_t ssrHistoryFrames = 0;
        bool ssgiTemporal = false;
        bool ssgiHistoryValid = false;
        uint32_t ssgiHistoryFrames = 0;
        uint32_t volumetricFogPunctualLights = 0;
        uint32_t volumetricFogLocalVolumes = 0;
        uint32_t volumetricFogLocalMasks = 0;
        uint32_t shadowDrawnItems = 0;
        uint32_t shadowCulledItems = 0;
        bool ecsDrawSource = false;
        bool ecsCommandPath = false;
        uint32_t ecsDrawCommands = 0;
        uint32_t ecsDrawRanges = 0;
        uint32_t ecsCompactedInstances = 0;
        bool ecsGpuCompaction = false;
        uint32_t ecsGpuCompactionInstances = 0;
        bool ecsIndirect = false;
        uint32_t ecsIndirectDraws = 0;
        bool ecsOcclusionActive = false;
        bool ecsOcclusionReadbackPending = false;
        uint16_t ecsOcclusionWidth = 0;
        uint16_t ecsOcclusionHeight = 0;
        uint64_t ecsOcclusionTested = 0;
        uint64_t ecsOcclusionOccluded = 0;
        bool ecsPickRequested = false;
        bool ecsPickReadbackPending = false;
        bool ecsPickReady = false;
        uint32_t ecsPickSlot = UINT32_MAX;
        bool ecsPickInstancingEnabled = false;
        uint32_t ecsPickInstancedDraws = 0;
        uint32_t ecsPickInstancedInstances = 0;
        uint32_t ecsPickFallbackDraws = 0;
        uint32_t ecsDrawBatches = 0;
        uint32_t ecsTransparentItems = 0;
        bool skinComputeActive = false;
        uint32_t skinComputeDispatches = 0;
        bool gpuDeformedBoundsEnabled = false;
        bool gpuDeformedBoundsActive = false;
        bool gpuDeformedBoundsPending = false;
        uint32_t gpuDeformedBoundsItems = 0;
        uint64_t gpuDeformedBoundsReadbacks = 0;
        uint64_t opaqueInstances = 0;
        bool shadowCacheActive = false;
        uint32_t shadowCachedRequests = 0;
        bool shadowAreaCacheActive = false;
        uint32_t shadowCachedAreaRequests = 0;
        bool contactShadowsActive = false;
        uint16_t contactShadowWidth = 0;
        uint16_t contactShadowHeight = 0;
        bool gpuLightListRequested = false;
        bool gpuLightListActive = false;
        bool gpuLightListFallback = false;
        bool gpuLightListBufferPath = false;
        bool gpuLightListIndirect = false;
        uint32_t gpuLightListPasses = 0;
        float lightListCpuMs = 0.0f;
        uint32_t lightListCapacityRequested = 0;
        uint32_t lightListCapacityEffective = 0;
        uint32_t lightListStride = 0;
        uint32_t lightListTruncated = 0;
        bool lightListCapacityClamped = false;
        bool lightListFeatureFlagsActive = false;
        bool gpuShadowCulling = false;
        bool gpuShadowIndirect = false;
        uint32_t gpuShadowCullDispatches = 0;
        uint32_t gpuShadowIndirectDraws = 0;
        bool asyncGpuLightListRequested = false;
        bool asyncGpuLightListActive = false;
        bool clusterStatsValid = false;
        bool clusterStatsGpu = false;
        bool clusterStatsReadbackPending = false;
        uint32_t clusterStatsClusters = 0;
        uint32_t clusterStatsActiveClusters = 0;
        uint32_t clusterStatsOverflowClusters = 0;
        uint32_t clusterStatsOverflowLights = 0;
        uint32_t clusterStatsMaxOverflow = 0;
        uint32_t clusterStatsMaxLights = 0;
        uint32_t clusterStatsFeatureFlagsChecked = 0;
        uint32_t clusterStatsFeatureFlagMismatch = 0;
        bool apvActive = false;
        uint32_t apvVolumes = 0;
        uint32_t apvResidentCells = 0;
        uint32_t apvResidentBricks = 0;
        uint32_t apvBricks = 0;
        uint32_t apvProbes = 0;
        uint32_t apvSlotCapacity = 0;
        uint32_t apvPoolWidth = 0;
        uint32_t apvPoolHeight = 0;
        uint32_t apvPoolDepth = 0;
        uint64_t apvPoolBytes = 0;
        uint64_t apvPoolBudgetBytes = 0;
        uint32_t apvBrickBudget = 0;
        bool apvProbeOcclusion = false;
        double apvUpdateMs = 0.0;
        uint64_t apvSlotReuses = 0;
        uint64_t apvSlotDefrags = 0;
        uint32_t apvForwardDraws = 0;
        ProbeDebugInfo probes;
    };

    struct PickResult {
        bool ready = false;
        bool box = false;
        uint32_t slot = UINT32_MAX;
        std::vector<uint32_t> slots;
        uint64_t sequence = 0;
    };

    struct ClusterStats {
        bool valid = false;
        bool gpu = false;
        uint32_t clusters = 0;
        uint32_t activeClusters = 0;
        uint32_t overflowClusters = 0;
        uint32_t overflowLights = 0;
        uint32_t maxOverflow = 0;
        uint32_t maxLights = 0;
        uint32_t featureFlagsChecked = 0;
        uint32_t featureFlagMismatch = 0;
    };

    ForwardRenderer() = default;
    ~ForwardRenderer() = default;

    ForwardRenderer(const ForwardRenderer&) = delete;
    ForwardRenderer& operator=(const ForwardRenderer&) = delete;

    bool init(gfx::ResourceManager& resources, const RenderScene& scene, uint16_t width, uint16_t height);
    bool setSky(const std::string& path, float intensity = 1.0f, float rotationDegrees = 0.0f);
    void resize(uint16_t width, uint16_t height);
    void shutdown(gfx::ResourceManager& resources);

    void render(const RenderScene& scene, uint16_t width, uint16_t height, float time);
    void setExternalVfxPassCallback(ExternalVfxPassCallback callback);
    void setExternalVideoPassCallback(ExternalVideoPassCallback callback);
    void setExternalDebugPassCallback(ExternalDebugPassCallback callback);
    void setExternalDynamicMeshPassCallback(ExternalDynamicMeshPassCallback callback);
    void setExternalTerrainSplatPassCallback(ExternalTerrainSplatPassCallback callback);
    void setBackbufferTarget(gfx::TextureHandle target) { m_backbufferTarget = target; }
    gfx::TextureHandle backbufferTarget() const { return m_backbufferTarget; }
    bool valid() const { return m_valid; }
    void setDrawSource(const EcsDrawSource* source);
    const EcsDrawSource* drawSource() const { return m_ecsDrawSource; }
    void setEcsOcclusionEnabled(bool enabled);
    bool ecsOcclusionEnabled() const { return m_ecsOcclusionEnabled; }
    void setPickInstancingEnabled(bool enabled) { m_pickInstancingEnabled = enabled; }
    bool pickInstancingEnabled() const { return m_pickInstancingEnabled; }
    void requestPick(float normalizedX, float normalizedY);
    void requestScenePick(float normalizedX, float normalizedY,
                          uint32_t objectCount = UINT32_MAX);
    void requestBoxPick(float normalizedX0, float normalizedY0, float normalizedX1,
                        float normalizedY1);
    void clearPickResult();
    const PickResult& pickResult() const { return m_pickResult; }
    bool pickPending() const { return m_pickRequested || m_pickPassRecorded || m_pickReadbackPending; }
    bool pickRequested() const { return m_pickRequested || m_pickQueued; }
    bool pickReadbackPending() const { return m_pickPassRecorded || m_pickReadbackPending; }
    void setSelectedPickSlot(uint32_t slot);
    uint32_t selectedPickSlot() const { return m_selectedPickSlot; }
    void setDebugLightData(bool enabled) {
        m_debugDisplayMode = enabled ? DebugDisplayMode::LightData : DebugDisplayMode::None;
    }
    void setDebugDisplayMode(DebugDisplayMode mode) {
        m_debugDisplayMode = mode;
        m_shadowManager.setCacheSuppressed(mode == DebugDisplayMode::ShadowAtlasPunctual);
    }
    void setDebugLightClusterSlice(int slice) { m_debugLightClusterSlice = slice; }
    void setLightClusterEnabled(bool enabled) { m_lightClusterEnabled = enabled; }
    void setGpuLightListEnabled(bool enabled);
    void setGpuLightListBufferEnabled(bool enabled);
    bool gpuLightListActive() const { return m_gpuLightListActive; }
    void requestClusterStatsReadback();
    const ClusterStats& clusterStats() const { return m_clusterStats; }
    bool clusterStatsReadbackPending() const { return m_clusterStatsReadbackPending; }
    bool gpuLightListBufferActive() const { return m_gpuLightListBufferActive; }
    void setClearColor(const Vec4& color) { m_clearColor = color; }
    const Vec4& clearColor() const { return m_clearColor; }
    void setShadowsEnabled(bool enabled) { m_shadowsEnabled = enabled; }
    void setLightmapResidentSetBudget(uint32_t budget) {
        if (m_lightmapResidentSetBudget != budget) {
            m_lightmapResidentSetBudget = budget;
            m_lightmapResidencyDirty = true;
        }
    }
    uint32_t lightmapResidentSetBudget() const { return m_lightmapResidentSetBudget; }
    void setLightmapResidentUploadBudget(uint32_t budget) {
        if (m_lightmapResidentUploadBudget != budget) {
            m_lightmapResidentUploadBudget = budget;
            m_lightmapResidencyDirty = true;
        }
    }
    uint32_t lightmapResidentUploadBudget() const {
        return m_lightmapResidentUploadBudget;
    }
    void setLightmapResidentUploadByteBudget(uint64_t budget) {
        if (m_lightmapResidentUploadByteBudget != budget) {
            m_lightmapResidentUploadByteBudget = budget;
            m_lightmapResidencyDirty = true;
        }
    }
    uint64_t lightmapResidentUploadByteBudget() const {
        return m_lightmapResidentUploadByteBudget;
    }
    void setLightmapResidentByteBudget(uint64_t budget) {
        if (m_lightmapResidentByteBudget != budget) {
            m_lightmapResidentByteBudget = budget;
            m_lightmapResidencyDirty = true;
        }
    }
    uint64_t lightmapResidentByteBudget() const {
        return m_lightmapResidentByteBudget;
    }
    void setLightmapResidentRetentionFrames(uint32_t frames) {
        if (m_lightmapResidentRetentionFrames != frames) {
            m_lightmapResidentRetentionFrames = frames;
            m_lightmapResidencyDirty = true;
        }
    }
    uint32_t lightmapResidentRetentionFrames() const {
        return m_lightmapResidentRetentionFrames;
    }
    void setLightmapTextureCacheBudget(
        uint32_t setBudget,
        uint64_t byteBudget = kDefaultLightmapTextureCacheByteBudget) {
        if (m_lightmapTextureCacheSetBudget != setBudget ||
            m_lightmapTextureCacheByteBudget != byteBudget) {
            m_lightmapTextureCacheSetBudget = setBudget;
            m_lightmapTextureCacheByteBudget = byteBudget;
            m_lightmapTextureCacheTrimPending = true;
        }
    }
    uint32_t lightmapTextureCacheSetBudget() const {
        return m_lightmapTextureCacheSetBudget;
    }
    uint64_t lightmapTextureCacheByteBudget() const {
        return m_lightmapTextureCacheByteBudget;
    }
    void setLightmapAtlasEnabled(bool enabled) {
        if (m_lightmapAtlasEnabled != enabled) {
            m_lightmapAtlasEnabled = enabled;
            m_lightmapResidencyDirty = true;
        }
    }
    bool lightmapAtlasEnabled() const { return m_lightmapAtlasEnabled; }
    void setLightmapAtlasCacheBudget(
        uint32_t setBudget,
        uint64_t byteBudget = kDefaultLightmapAtlasCacheByteBudget) {
        if (m_lightmapAtlasCacheSetBudget != setBudget ||
            m_lightmapAtlasCacheByteBudget != byteBudget) {
            m_lightmapAtlasCacheSetBudget = setBudget;
            m_lightmapAtlasCacheByteBudget = byteBudget;
            m_lightmapAtlasCacheTrimPending = true;
        }
    }
    uint32_t lightmapAtlasCacheSetBudget() const {
        return m_lightmapAtlasCacheSetBudget;
    }
    uint64_t lightmapAtlasCacheByteBudget() const {
        return m_lightmapAtlasCacheByteBudget;
    }
    void setLightmapAtlasAsyncUploadEnabled(bool enabled) {
        m_lightmapAtlasAsyncUploadEnabled = enabled;
    }
    bool lightmapAtlasAsyncUploadEnabled() const {
        return m_lightmapAtlasAsyncUploadEnabled;
    }
    void setLightmapAtlasAsyncUploadBudget(uint32_t layersPerFrame) {
        m_lightmapAtlasAsyncUploadBudget = layersPerFrame == 0 ? 1u : layersPerFrame;
    }
    uint32_t lightmapAtlasAsyncUploadBudget() const {
        return m_lightmapAtlasAsyncUploadBudget;
    }
    void setLightmapAtlasAsyncUploadBytes(uint64_t bytesPerFrame) {
        m_lightmapAtlasAsyncUploadBytes =
            bytesPerFrame == 0 ? kDefaultLightmapAtlasAsyncUploadBytes : bytesPerFrame;
    }
    uint64_t lightmapAtlasAsyncUploadBytes() const {
        return m_lightmapAtlasAsyncUploadBytes;
    }
    void setReflectionProbesEnabled(bool enabled) {
        m_frameSettings.setEnabled(FrameSettingsField::ReflectionProbe, enabled);
    }
    bool reflectionProbesEnabled() const {
        return m_frameSettings.isEnabled(FrameSettingsField::ReflectionProbe);
    }
    void setSkinComputeEnabled(bool enabled);
    void setGpuDeformedBoundsEnabled(bool enabled) {
        if (m_gpuDeformedBoundsEnabled != enabled) {
            m_gpuDeformedBoundsEnabled = enabled;
            m_deformBoundsReadbackPending = false;
            m_deformBoundsKeys.clear();
            m_deformBoundsCachedKeys.clear();
            m_deformBoundsCachedValues.clear();
        }
    }
    bool gpuDeformedBoundsEnabled() const { return m_gpuDeformedBoundsEnabled; }
    void setWireframe(bool enabled) { m_wireframe = enabled; }
    void setRenderScale(float scale);
    float renderScale() const { return m_renderScale; }
    void setProbeGpuAtlasEnabled(bool enabled) { m_probeGpuAtlasRequested = enabled; }
    bool probeGpuAtlasEnabled() const { return m_probeGpuAtlasSupported; }
    void setViewJitter(bool enabled) { m_jitterEnabled = enabled; }
    bool viewJitter() const { return m_jitterEnabled; }
    void setSettings(const PipelineSettings& pipelineSettings, const FrameSettings& frameSettings);
    bool setShadowSettings(const ShadowSettings& settings);
    void setPostProcessSettings(const PostProcessSettings& settings);
    void setPostProcessProfile(const PostProcessProfile& profile);
    void setSsaoSettings(const SsaoSettings& settings);
    void setSsrSettings(const SsrSettings& settings);
    void setSsgiSettings(const SsgiSettings& settings);
    void setVolumetricFogSettings(const VolumetricFogSettings& settings);
    const PipelineSettings& pipelineSettings() const { return m_pipelineSettings; }
    const FrameSettings& frameSettings() const { return m_frameSettings; }
    const PostProcessSettings& postProcessSettings() const { return m_postProcessSettings; }
    const SsrSettings& ssrSettings() const { return m_ssrSettings; }
    const SsgiSettings& ssgiSettings() const { return m_ssgiSettings; }
    const VolumetricFogSettings& volumetricFogSettings() const { return m_volumetricFogSettings; }
    const ViewState& viewState() const { return m_viewState; }
    const std::vector<ShadowRequest>& shadowRequests() const { return m_shadowManager.requests(); }
    FrameDiagnostics frameDiagnostics() const;

    shader::ShaderLibrary& shaderLibrary() { return m_shaderLibrary; }
    const shader::ShaderLibrary& shaderLibrary() const { return m_shaderLibrary; }
    MaterialSystem& materialSystem() { return m_materialSystem; }
    const MaterialSystem& materialSystem() const { return m_materialSystem; }

  private:
    struct FramePassResources {
        RenderGraphTextureHandle color;
        RenderGraphTextureHandle depth;
        RenderGraphTextureHandle normal;
        RenderGraphTextureHandle motionVector;
        RenderGraphTextureHandle depthPyramid;
        RenderGraphTextureHandle lightData;
        RenderGraphTextureHandle lightList;
        RenderGraphTextureHandle clusterLightList;
        RenderGraphTextureHandle lightScreenBounds;
        RenderGraphTextureHandle lightBigTile;
        RenderGraphBufferHandle lightScreenBoundsBuffer;
        RenderGraphBufferHandle lightBigTileBuffer;
        RenderGraphBufferHandle lightFptlBuffer;
        RenderGraphBufferHandle lightClusterBuffer;
        RenderGraphBufferHandle lightClusterIndexBuffer;
        RenderGraphBufferHandle lightIndirectArgs;
        RenderGraphBufferHandle shadowRequestBuffer;
        RenderGraphBufferHandle shadowCasterBuffer;
        RenderGraphBufferHandle shadowBatchBuffer;
        RenderGraphBufferHandle shadowBatchBoundsBuffer;
        RenderGraphBufferHandle shadowInstanceBuffer;
        RenderGraphBufferHandle shadowIndirectBuffer;
        RenderGraphBufferHandle shadowStatsBuffer;
        RenderGraphBufferHandle ecsSourceInstanceBuffer;
        RenderGraphBufferHandle ecsCompactionIndexBuffer;
        RenderGraphBufferHandle ecsCompactInstanceBuffer;
        RenderGraphBufferHandle ecsCommandBuffer;
        RenderGraphBufferHandle ecsIndirectBuffer;
        RenderGraphBufferHandle ecsIndirectCpuBuffer;
        RenderGraphTextureHandle directionalShadow;
        RenderGraphTextureHandle punctualShadow;
        RenderGraphTextureHandle areaShadow;
        RenderGraphBufferHandle shadowContext;
        RenderGraphTextureHandle contactShadow;
        RenderGraphTextureHandle environment;
        RenderGraphTextureHandle skyEnvironment;
        RenderGraphTextureHandle ssao;
        RenderGraphTextureHandle ssaoRaw;
        RenderGraphTextureHandle ssaoBlur;
        RenderGraphTextureHandle ssaoHistory;
        RenderGraphTextureHandle ssaoHistoryPrevious;
        RenderGraphTextureHandle ssr;
        RenderGraphTextureHandle ssrRaw;
        RenderGraphTextureHandle ssrHistoryPrevious;
        RenderGraphTextureHandle ssgiRaw;
        RenderGraphTextureHandle ssgi;
        RenderGraphTextureHandle ssgiHistoryPrevious;
        RenderGraphBufferHandle fullscreen;
        std::array<RenderGraphTextureHandle, 3> decal{};
        std::array<RenderGraphTextureHandle, 4> gbuffer{};
        RenderGraphTextureHandle gbufferLightmap;
        RenderGraphTextureHandle gbufferShadowMask;
    };

    struct PlanarLightFrame {
        bool active = false;
        SortedSprites sortedSprites;
        PlanarLightRuns runs;
        std::uint32_t missingCookieAssets = 0;
        std::vector<RenderGraphTextureHandle> normalTextures;
        std::vector<std::vector<RenderGraphTextureHandle>> shadowTextures;
        std::vector<std::vector<RenderGraphTextureHandle>> shadowDepthTextures;
        std::vector<std::vector<std::uint32_t>> shadowLightIndices;
        std::vector<std::array<RenderGraphTextureHandle, kMaxPlanarLightStyles>> styleTextures;
    };

    PlanarLightFrame m_planarFrame;

    bool shadowsActive() const;
    bool contactShadowsActive() const;
    bool motionVectorsActive() const;
    bool objectMotionVectorsActive() const;
    const char* deferredUnavailableReason() const;
    bool ensureGBufferTextures(uint16_t renderWidth, uint16_t renderHeight);
    void releaseGBufferTextures();
    bool ensureDecalTextures(uint16_t renderWidth, uint16_t renderHeight);
    void releaseDecalTextures();
    gfx::TextureFormat selectHdrFormat() const;
    gfx::TextureFormat selectDepthFormat() const;
    gfx::TextureFormat selectNormalFormat() const;
    gfx::TextureFormat selectMotionVectorFormat() const;
    gfx::TextureFormat selectDepthPyramidFormat() const;
    gfx::TextureFormat selectSsaoFormat() const;
    void buildDrawLists(const RenderScene& scene);
    const DrawList& forwardDrawList(bool transparent) const;
    void updateCamera(const RenderScene& scene, uint16_t width, uint16_t height);
    void syncTaaJitter();
    void updateGlobalUniforms();
    void updateLights(const RenderScene& scene);
    bool ensureLightDataTexture();
    void uploadLightData();
    void uploadLightData(const GpuLightData& lightData);
    bool ensureLightListTexture(uint16_t renderWidth, uint16_t renderHeight);
    bool ensureLightBigTileTexture(uint16_t renderWidth, uint16_t renderHeight);
    bool ensureClusterLightListTextures(uint16_t renderWidth, uint16_t renderHeight);
    bool ensureLightListBuffers(uint16_t renderWidth, uint16_t renderHeight);
    void releaseLightListBuffers();
    bool ensureShadowGpuBuffers(uint32_t requestCount, uint32_t casterCount, uint32_t batchCount,
                                bool ecsMode);
    void releaseShadowGpuBuffers();
    bool updateShadowGpuData(const RenderScene& scene);
    void addGpuShadowCullPass(RenderGraph& graph, const FramePassResources& resources,
                              uint32_t requestIndex = 0);
    void prepareEcsGpuCompaction();
    void addEcsGpuCompactionPass(RenderGraph& graph, const FramePassResources& resources);
    bool prepareEcsIndirectCommands();
    void releaseEcsIndirectBuffers();
    void addEcsIndirectArgsPass(RenderGraph& graph, const FramePassResources& resources);
    void updateLightList();
    void updateCpuLightList();
    void updateLightListFeatureFlags();
    bool uploadCpuLightList();
    void uploadClusterLightList();
    void pollClusterStatsReadback();
    void submitClusterStatsReadback();
    bool ensureClusterStatsReadbackTexture(uint16_t width, uint16_t height);
    void releaseClusterStatsReadbackTexture();
    void pollHiZReadback();
    void submitHiZReadback();
    bool ensureHiZReadbackTexture(uint16_t width, uint16_t height);
    void releaseHiZReadbackTexture();
    void addHiZPasses(RenderGraph& graph, RenderGraphTextureHandle depth, uint16_t width,
                      uint16_t height);
    enum class PickMode : uint8_t { None, Point, Box };
    void pollPickReadback();
    void submitPickReadback();
    bool ensurePickReadbackTexture(uint16_t width, uint16_t height);
    void releasePickReadbackTexture();
    void addPickingPass(RenderGraph& graph, RenderGraphTextureHandle depth, uint16_t width,
                        uint16_t height);
    void addSelectionOutlinePass(RenderGraph& graph, RenderGraphTextureHandle color,
                                 RenderGraphTextureHandle depth, uint16_t width,
                                 uint16_t height);
    void updateSelectedPick();
    void renderPickingPass(gfx::Encoder& encoder, bgfx::ViewId view,
                           gfx::FrameBufferHandle frameBuffer, uint16_t width, uint16_t height);
    void renderSelectionOutlinePass(gfx::Encoder& encoder, bgfx::ViewId view,
                                    gfx::FrameBufferHandle frameBuffer, uint16_t width,
                                    uint16_t height);
    void bindPickVertexBuffer(gfx::Encoder& encoder, const EcsPickInstance& instance,
                              const GpuMesh& mesh) const;
    void renderDepthPyramidMax(gfx::Encoder& encoder, bgfx::ViewId view,
                               gfx::FrameBufferHandle frameBuffer, gfx::TextureHandle source,
                               uint16_t sourceWidth, uint16_t sourceHeight, uint16_t width,
                               uint16_t height);
    void updateClusterStatsFromCpu();
    void releaseLightListTexture();
    void releaseLightBigTileTexture();
    void releaseClusterLightListTextures();
    bool gpuLightListPathAvailable();
    gfx::ProgramHandle lightListProgram(shader::PassId pass, uint64_t materialKey = 0,
                                        bool apv = false);
    void bindLightList(gfx::Encoder& encoder, bool cluster) const;
    void bindLightListTexture(gfx::Encoder& encoder, bool cluster) const;
    void updateEnvironmentUniforms();
    void updateApv(const RenderScene& scene);
    void bindProbeTextures(gfx::Encoder& encoder) const;
    bool ensureLightmapTexture(gfx::ResourceManager& resources, const RenderScene& scene);
    bool ensureLightmapTexture(gfx::ResourceManager& resources,
                               const std::vector<const asset::LightmapSet*>& sets);
    bool ensureLightmapAtlas(gfx::ResourceManager& resources,
                             const std::vector<const asset::LightmapSet*>& sets);
    bool lightmapAtlasEligible(std::size_t setCount) const;
    void updateLightmapAtlasByteStats(gfx::ResourceManager& resources);
    bool uploadLightmapResidencyIncremental(
        gfx::ResourceManager& resources,
        const std::vector<const asset::LightmapSet*>& sets);
    bool takeCachedLightmapTexture(const LightmapBudgetKey& key, gfx::TextureHandle& texture);
    bool cacheLightmapTexture(gfx::ResourceManager& resources, const LightmapBudgetKey& key,
                              gfx::TextureHandle texture, std::uint64_t bytes);
    bool cacheOrDestroyLightmapTexture(gfx::ResourceManager& resources, gfx::TextureHandle texture,
                                       std::uint64_t hash, const Vec4& layout);
    bool evictOldestCachedLightmapTexture(gfx::ResourceManager& resources);
    void trimLightmapTextureCache(gfx::ResourceManager& resources);
    void clearLightmapTextureCache(gfx::ResourceManager& resources);
    void updateLightmapResidencyByteStats(gfx::ResourceManager& resources, const RenderScene& scene);
    void remapLightmapResidencyState(const RenderScene& scene);
    void updateLightmapResidency(gfx::ResourceManager& resources, const RenderScene& scene);
    void bindLightmapTexture(gfx::Encoder& encoder, uint8_t stage = 12,
                             uint32_t lightmapSet = 0) const;
    void bindLightmapSetTextures(gfx::Encoder& encoder, uint32_t baseSet,
                                 uint32_t setCount) const;
    bool hasLightmapTexture() const { return !m_lightmapTextures.empty(); }
    bool isLightmapGroupActive(uint32_t group) const;
    uint32_t lightmapActiveGroupCount() const;
    gfx::TextureHandle lightmapTexture(uint32_t lightmapSet) const;
    bool bindInstancePropertyTexture(gfx::Encoder& encoder, const DrawItem& item) const;
    void bindSkinMatrices(gfx::Encoder& encoder, const DrawItem& item, bool includePrevious = false) const;
    void bindVertexBuffer(gfx::Encoder& encoder, const DrawItem& item, const GpuMesh& mesh) const;
    void updateDeformation();
    void addDeformationPass(RenderGraph& graph);
    bool ensureDeformedBoundsBuffers(uint32_t itemCount);
    void addDeformationBoundsPass(RenderGraph& graph);
    void submitDeformedBoundsReadback();
    void pollDeformedBoundsReadback();
    void releaseDeformedBoundsBuffers();
    bool ensureCookieAtlasTexture();
    void uploadCookieAtlas();
    void bindCookieAtlas(gfx::Encoder& encoder) const;
    void updateContactShadowUniforms();
    void updatePostProcessUniforms();
    void updateSsaoUniforms(bool enabled);
    void updateSsrUniforms(bool enabled);
    void updateSsgiUniforms(bool enabled);
    void updateVolumetricFogUniforms(bool enabled, bool historyValid, bool temporalActive, bool punctualLights,
                                     uint16_t fogWidth, uint16_t fogHeight);
    void updateLocalFogUniforms(const RenderScene& scene, uint32_t& localVolumeCount);
    bool ensureLocalFogMaskTextures(gfx::ResourceManager& resources, const RenderScene& scene);
    void releaseLocalFogMaskTextures(gfx::ResourceManager& resources);
    bool ensureVolumetricFogHistory(uint16_t fogWidth, uint16_t fogHeight);
    void releaseVolumetricFogHistory();
    bool ensureSsaoHistory(uint16_t width, uint16_t height);
    void releaseSsaoHistory();
    bool ensureSsrHistory(uint16_t width, uint16_t height);
    void releaseSsrHistory();
    bool ensureSsgiHistory(uint16_t width, uint16_t height);
    void releaseSsgiHistory();
    void addShadowPass(RenderGraph& graph, const FramePassResources& resources,
                       RenderGraphTextureHandle directionalShadow, RenderGraphTextureHandle punctualShadow,
                       RenderGraphTextureHandle areaShadow, const RenderScene& scene);
    void addGpuLightListPasses(RenderGraph& graph, const FramePassResources& resources);
    RenderGraphTextureHandle addContactShadowPass(RenderGraph& graph, const FramePassResources& resources,
                                                  bool deferred);
    void addShadowAtlasClearPass(RenderGraph& graph, RenderGraphTextureHandle atlas, uint16_t size);
    void addClearPass(RenderGraph& graph, RenderGraphTextureHandle color, RenderGraphTextureHandle depth,
                      bool debugBlack);
    void addPrepassPass(RenderGraph& graph, RenderGraphTextureHandle normal, RenderGraphTextureHandle depth,
                        const RenderScene& scene, bool depthOnly);
    void addObjectsMotionVectorsPass(RenderGraph& graph, RenderGraphTextureHandle motionVector,
                                     RenderGraphTextureHandle depth, const RenderScene& scene);
    void addCameraMotionVectorsPass(RenderGraph& graph, RenderGraphTextureHandle motionVector,
                                    RenderGraphTextureHandle depth, RenderGraphTextureHandle depthPyramid);
    void addDepthPyramidPasses(RenderGraph& graph, RenderGraphTextureHandle depth,
                               RenderGraphTextureHandle depthPyramid);
    void addSkyPass(RenderGraph& graph, RenderGraphTextureHandle color, RenderGraphTextureHandle environment);
    RenderGraphTextureHandle addVolumetricFogPass(RenderGraph& graph, const FramePassResources& resources,
                                                  RenderGraphTextureHandle color, const RenderScene& scene);
    void addGBufferClearPass(RenderGraph& graph, const std::array<RenderGraphTextureHandle, 4>& gbuffer,
                             RenderGraphTextureHandle depth, RenderGraphBufferHandle fullscreen);
    void addDecalPasses(RenderGraph& graph, const FramePassResources& resources, const RenderScene& scene);
    void addGBufferPass(RenderGraph& graph, const FramePassResources& resources, const RenderScene& scene);
    void addGBufferLightmapPass(RenderGraph& graph, const FramePassResources& resources, const RenderScene& scene);
    void addGBufferShadowMaskPass(RenderGraph& graph, const FramePassResources& resources);
    void addSSAOPasses(RenderGraph& graph, FramePassResources& resources);
    void addSSRPasses(RenderGraph& graph, FramePassResources& resources);
    void addSSGIPasses(RenderGraph& graph, FramePassResources& resources);
    void addDeferredLightingPass(RenderGraph& graph, const FramePassResources& resources);
    void addDeferredLightmapPass(RenderGraph& graph, const FramePassResources& resources);
    void addDeferredSHAmbientPass(RenderGraph& graph, const FramePassResources& resources);
    void recordForwardFrame(RenderGraph& graph, FramePassResources& resources, const RenderScene& scene,
                            DebugDisplayMode debugMode, bool materialDebug);
    void recordDeferredFrame(RenderGraph& graph, FramePassResources& resources, const RenderScene& scene,
                             DebugDisplayMode debugMode, bool materialDebug);
    void addForwardPass(RenderGraph& graph, RenderGraphTextureHandle color, RenderGraphTextureHandle depth,
                        RenderGraphTextureHandle lightData, RenderGraphTextureHandle lightList,
                        RenderGraphTextureHandle clusterLightList,
                        RenderGraphBufferHandle lightFptlBuffer, RenderGraphBufferHandle clusterLightListBuffer, RenderGraphTextureHandle directionalShadow,
                        RenderGraphTextureHandle punctualShadow, RenderGraphTextureHandle areaShadow,
                        RenderGraphBufferHandle shadowContext, RenderGraphTextureHandle contactShadow,
                        const RenderScene& scene, bool transparent, bool forwardOnly = false);
    void addWireframePass(RenderGraph& graph, RenderGraphTextureHandle color, RenderGraphTextureHandle depth,
                          const RenderScene& scene);
    void addExternalVfxPass(RenderGraph& graph, const FramePassResources& resources);
    void addExternalVideoPass(RenderGraph& graph, const FramePassResources& resources);
    void addExternalDynamicMeshPass(RenderGraph& graph, const FramePassResources& resources);
    void addExternalTerrainSplatPass(RenderGraph& graph, const FramePassResources& resources);
    void addExternalDebugPass(RenderGraph& graph, const FramePassResources& resources,
                              RenderGraphTextureHandle presentationColor);
    void addPlanarLightPasses(RenderGraph& graph, const FramePassResources& resources,
                              const RenderScene& scene);
    void addPlanarVolumePasses(RenderGraph& graph, const FramePassResources& resources,
                               const RenderScene& scene);
    void renderPlanarNormalPass(gfx::Encoder& encoder, bgfx::ViewId view,
                                gfx::FrameBufferHandle frameBuffer, const RenderScene& scene,
                                const SortedSprites& sortedSprites, const PlanarLightRun& run);
    void renderPlanarShadowPass(gfx::Encoder& encoder, bgfx::ViewId view,
                                gfx::FrameBufferHandle frameBuffer, const RenderScene& scene,
                                const PlanarLight& light, const std::vector<std::uint32_t>& casterIndices,
                                float coverageScale = 1.0f, bool volumeShadow = false);
    void renderPlanarLightVolumePass(gfx::Encoder& encoder, bgfx::ViewId view,
                                     gfx::FrameBufferHandle frameBuffer, const RenderScene& scene,
                                     const std::vector<std::uint32_t>& lightIndices,
                                     const std::vector<gfx::TextureHandle>& shadowTextures);
    void renderPlanarLightPass(gfx::Encoder& encoder, bgfx::ViewId view,
                               gfx::FrameBufferHandle frameBuffer, const RenderScene& scene,
                               const PlanarLightStylePass& stylePass, gfx::TextureHandle normalTexture,
                               const std::vector<std::uint32_t>& shadowLightIndices,
                               const std::vector<gfx::TextureHandle>& shadowTextures);
    void addSpritePass(RenderGraph& graph, const FramePassResources& resources,
                       const RenderScene& scene);
    void renderSpritePass(gfx::Encoder& encoder, bgfx::ViewId view,
                          gfx::FrameBufferHandle frameBuffer, const RenderScene& scene,
                          gfx::TextureHandle sceneDepth, const PlanarLightFrame* planarFrame,
                          const std::vector<std::array<gfx::TextureHandle, kMaxPlanarLightStyles>>*
                              styleTextures);
    void addDebugMaterialPass(RenderGraph& graph, RenderGraphTextureHandle color, RenderGraphTextureHandle depth,
                              const RenderScene& scene, DebugDisplayMode debugMode);
    void addDebugGBufferPass(RenderGraph& graph, const FramePassResources& resources, DebugDisplayMode debugMode);
    void addPresentationPass(RenderGraph& graph, const FramePassResources& resources,
                             RenderGraphTextureHandle presentationColor, DebugDisplayMode debugMode,
                             RenderGraphTextureHandle bloomColor = {}, RenderGraphTextureHandle taaHistory = {},
                             RenderGraphTextureHandle dofCoc = {});
    gfx::BufferHandle instanceBufferFor(const DrawItem& item) const;
    bool drawShadowBatch(gfx::Encoder& encoder, bgfx::ViewId view, const DrawList& list, const DrawBatch& batch,
                         const RenderScene& scene);
    bool submitEcsIndirect(gfx::Encoder& encoder, bgfx::ViewId view, const DrawItem& item,
                           const GpuMesh& mesh, gfx::ProgramHandle program,
                           gfx::BufferHandle instanceBuffer, uint32_t depth = 0);
    bool drawForwardBatch(gfx::Encoder& encoder, bgfx::ViewId view, const DrawList& list, const DrawBatch& batch,
                          const RenderScene& scene, gfx::TextureHandle contactShadow, bool clusterList);
    bool bindDeformedInstanceBatch(gfx::Encoder& encoder, const DrawItem& first);
    void resetDeformDrawParams(gfx::Encoder& encoder) const;
    bool renderGpuShadowPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                             const RenderScene& scene, const ShadowRequest& request, uint32_t requestIndex);
    void renderShadowPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                          const RenderScene& scene, uint32_t requestIndex,
                          ShadowManager* shadowManagerOverride = nullptr);
    void renderPrepass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                       const RenderScene& scene, bool depthOnly);
    void renderObjectsMotionVectors(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                    const RenderScene& scene);
    void renderCameraMotionVectors(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                   gfx::TextureHandle depth, bool cameraOnly);
    void renderDepthPyramidMip(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                               gfx::TextureHandle source, uint16_t sourceWidth, uint16_t sourceHeight, uint16_t width,
                               uint16_t height, uint8_t sourceMip, bool copyDepth);
    void renderSkyPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                       gfx::TextureHandle environment);
    void renderGBufferPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                           const RenderScene& scene, bool decals);
    void renderGBufferLightmapPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                    const RenderScene& scene);
    void renderGBufferShadowMask(gfx::Encoder& encoder, bgfx::ViewId view,
                                 gfx::FrameBufferHandle frameBuffer);
    void renderGBufferClear(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                            bool useShader);
    void renderDecalClear(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer);
    void renderDecalPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                         const RenderScene& scene, std::size_t decalIndex, gfx::TextureHandle depthPyramid);
    void updateDecalUniforms(const Decal& decal);
    void renderSSAOPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                        uint16_t width, uint16_t height, gfx::TextureHandle depthPyramid,
                        gfx::TextureHandle normalBuffer);
    void renderSSAOBlurPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                            uint16_t width, uint16_t height, gfx::TextureHandle ssaoInput,
                            gfx::TextureHandle depthPyramid, gfx::TextureHandle normalBuffer);
    void renderSSAOTemporalPass(gfx::Encoder& encoder, bgfx::ViewId view,
                                gfx::FrameBufferHandle frameBuffer, uint16_t width, uint16_t height,
                                gfx::TextureHandle ssaoInput, gfx::TextureHandle depthPyramid,
                                gfx::TextureHandle motionVectors, gfx::TextureHandle history,
                                bool historyValid);
    void renderSSAOUpsamplePass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                uint16_t width, uint16_t height, gfx::TextureHandle ssaoInput,
                                gfx::TextureHandle depthPyramid, gfx::TextureHandle normalBuffer);
    void renderSSRTracePass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                            uint16_t width, uint16_t height, gfx::TextureHandle sceneColor,
                            gfx::TextureHandle depthPyramid, gfx::TextureHandle gbuffer0,
                            gfx::TextureHandle gbuffer1, gfx::TextureHandle gbuffer2,
                            gfx::TextureHandle environment, gfx::TextureHandle ssao);
    void renderSSRTemporalPass(gfx::Encoder& encoder, bgfx::ViewId view,
                               gfx::FrameBufferHandle frameBuffer, uint16_t width, uint16_t height,
                               gfx::TextureHandle ssrInput, gfx::TextureHandle depthPyramid,
                               gfx::TextureHandle motionVectors, gfx::TextureHandle history,
                               bool historyValid);
    void renderSSRCompositePass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                uint16_t width, uint16_t height, gfx::TextureHandle ssr);
    void renderSSGITracePass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                             uint16_t width, uint16_t height, gfx::TextureHandle sceneColor,
                             gfx::TextureHandle depthPyramid, gfx::TextureHandle gbuffer2,
                             gfx::TextureHandle environment);
    void renderSSGIDenoisePass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                               uint16_t width, uint16_t height, gfx::TextureHandle ssgiRaw,
                               gfx::TextureHandle depthPyramid);
    void renderSSGITemporalPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                uint16_t width, uint16_t height, gfx::TextureHandle ssgiRaw,
                                gfx::TextureHandle depthPyramid, gfx::TextureHandle motionVectors,
                                gfx::TextureHandle history, gfx::TextureHandle historyDepth,
                                gfx::TextureHandle historyNormal, gfx::TextureHandle currentNormal,
                                bool historyValid);
    void renderSSGICompositePass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                 uint16_t width, uint16_t height, gfx::TextureHandle ssgi,
                                 gfx::TextureHandle depthPyramid, gfx::TextureHandle gbuffer0,
                                 gfx::TextureHandle gbuffer1, gfx::TextureHandle ssao);
    void renderContactShadowPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::TextureHandle output,
                                 gfx::TextureHandle depth, gfx::TextureHandle lightData,
                                 gfx::TextureHandle lightList, bool gbufferTarget, bool halfResolution,
                                 uint16_t width, uint16_t height);
    void renderDeferredLightmap(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                uint16_t width, uint16_t height,
                                const std::array<gfx::TextureHandle, 4>& gbuffer,
                                gfx::TextureHandle gbufferLightmap, gfx::TextureHandle ssao,
                                uint32_t baseSet, uint32_t setCount);
    void renderDeferredSHAmbient(gfx::Encoder& encoder, bgfx::ViewId view,
                                 gfx::FrameBufferHandle frameBuffer, uint16_t width, uint16_t height,
                                 const std::array<gfx::TextureHandle, 4>& gbuffer,
                                 gfx::TextureHandle depthPyramid, gfx::TextureHandle gbufferLightmap,
                                 gfx::TextureHandle environment, gfx::TextureHandle ssao);
    void renderDeferredLighting(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                gfx::TextureHandle depthPyramid, const std::array<gfx::TextureHandle, 4>& gbuffer,
                                gfx::TextureHandle lightData,
                                gfx::TextureHandle lightList, gfx::TextureHandle directionalShadow,
                                gfx::TextureHandle punctualShadow, gfx::BufferHandle shadowContext,
                                gfx::TextureHandle environment, gfx::TextureHandle ssao,
                                gfx::TextureHandle gbufferShadowMask, bool staticShadowMask);
    void renderForwardPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                           const RenderScene& scene, bool transparent, bool forwardOnly,
                           gfx::TextureHandle contactShadow, const DrawList* listOverride = nullptr);
    void renderWireframePass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                             const RenderScene& scene);
    void renderDebugMaterialPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                 const RenderScene& scene, DebugDisplayMode debugMode);
    void renderDebugGBufferPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                const std::array<gfx::TextureHandle, 4>& gbuffer, gfx::TextureHandle depth,
                                DebugDisplayMode debugMode);
    void renderPresentation(gfx::Encoder& encoder, bgfx::ViewId view,
                            gfx::FrameBufferHandle frameBuffer, gfx::TextureHandle color,
                            gfx::TextureHandle depth, gfx::TextureHandle lightData, gfx::TextureHandle lightList,
                            gfx::TextureHandle normal, gfx::TextureHandle motionVector, gfx::TextureHandle depthPyramid,
                            gfx::TextureHandle directionalShadow, gfx::TextureHandle punctualShadow,
                            gfx::BufferHandle shadowContext, gfx::TextureHandle contactShadow,
                            gfx::TextureHandle ssao, gfx::TextureHandle ssr,
                            gfx::TextureHandle ssgi, gfx::TextureHandle decal0, gfx::BufferHandle fullscreen,
                            DebugDisplayMode debugMode,
                            gfx::TextureHandle exposureValue = {}, gfx::TextureHandle exposureHistogram = {},
                            gfx::TextureHandle colorGradingLut = {}, gfx::TextureHandle bloom = {},
                            gfx::TextureHandle taaHistory = {}, gfx::TextureHandle dofCoc = {},
                            gfx::TextureHandle hiZDepth = {});

    gfx::ResourceManager* m_resources = nullptr;
    ExternalVfxPassCallback m_externalVfxPassCallback;
    ExternalVideoPassCallback m_externalVideoPassCallback;
    ExternalDebugPassCallback m_externalDebugPassCallback;
    ExternalDynamicMeshPassCallback m_externalDynamicMeshPassCallback;
    ExternalTerrainSplatPassCallback m_externalTerrainSplatPassCallback;
    MaterialSystem m_materialSystem;
    RenderGraph m_renderGraph{"Forward Renderer"};
    shader::ShaderLibrary m_shaderLibrary;
    MaterialSamplers m_materialSamplers;
    gfx::generated::GlobalUniformBinder m_globalBinder;
    gfx::generated::PassUniformBinder m_passBinder;
    gfx::generated::ClusterUniformBinder m_clusterBinder;
    gfx::generated::SsaoUniformBinder m_ssaoBinder;
    gfx::generated::SsrUniformBinder m_ssrBinder;
    gfx::generated::SsgiUniformBinder m_ssgiBinder;
    gfx::generated::DecalUniformBinder m_decalBinder;
    gfx::generated::MaterialUniformBinder m_materialBinder;
    gfx::generated::ObjectUniformBinder m_objectBinder;
    gfx::generated::PrepassUniformBinder m_prepassBinder;
    gfx::generated::EnvironmentUniformBinder m_environmentBinder;
    gfx::generated::ProbeUniformBinder m_probeBinder;
    gfx::generated::ApvUniformBinder m_apvBinder;
    gfx::generated::DebugUniformBinder m_debugBinder;
    gfx::generated::FogUniformBinder m_fogBinder;
    gfx::generated::ContactUniformBinder m_contactBinder;

    std::array<gfx::TextureHandle, 4> m_gbufferTextures{};
    gfx::TextureHandle m_gbufferLightmapTexture;
    gfx::TextureHandle m_gbufferShadowMaskTexture;
    bool m_deferredLightLayersActive = false;
    bool m_deferredStaticShadowMaskActive = false;
    std::array<gfx::UniformHandle, 4> m_gbufferSamplers{};
    gfx::UniformHandle m_gbufferLightmapSampler;
    uint16_t m_gbufferWidth = 0;
    uint16_t m_gbufferHeight = 0;
    std::array<gfx::TextureHandle, 3> m_decalTextures{};
    std::array<gfx::TextureHandle, 3> m_decalFallbackTextures{};
    std::array<gfx::UniformHandle, 3> m_decalSamplers{};
    gfx::UniformHandle m_decalAlbedoSampler;
    gfx::UniformHandle m_decalNormalSampler;
    gfx::UniformHandle m_decalMaskSampler;
    uint16_t m_decalWidth = 0;
    uint16_t m_decalHeight = 0;
    gfx::BufferHandle m_fullscreenVertexBuffer;
    gfx::UniformHandle m_hdrSampler;
    gfx::TextureHandle m_environmentFallback;
    gfx::UniformHandle m_environmentSampler;
    struct LightmapTextureCacheEntry {
        gfx::TextureHandle texture{};
        std::uint64_t bytes = 0;
        std::uint64_t lastUsedFrame = 0;
    };
    struct LightmapAtlasState {
        std::uint16_t width = 0;
        std::uint16_t height = 0;
        std::uint16_t layers = 0;
        std::uint16_t capacity = 0;
        gfx::TextureFormat format = gfx::TextureFormat::RGBA8;
        std::vector<std::uint32_t> setIndices;
        std::vector<std::uint32_t> layerBases;
        std::vector<std::uint16_t> setLayers;
        std::vector<std::uint64_t> layerHashes;
        gfx::TextureHandle texture{};
    };
    struct LightmapAtlasCacheEntry {
        LightmapAtlasState atlas;
        std::uint64_t lastUsedFrame = 0;
    };
    struct PendingLightmapAtlasUpload {
        gfx::TextureHandle texture;
        const std::uint8_t* data = nullptr;
        std::shared_ptr<const void> owner;
        std::uint32_t size = 0;
        std::uint16_t width = 0;
        std::uint16_t height = 0;
        std::uint16_t pitch = 0;
        std::uint16_t layer = 0;
    };
    void cacheLightmapAtlases();
    void trimLightmapAtlasCache(gfx::ResourceManager& resources);
    void clearLightmapAtlasCache(gfx::ResourceManager& resources);
    bool queueLightmapAtlasUpload(gfx::ResourceManager& resources,
                                  gfx::TextureHandle texture, const std::uint8_t* data,
                                  const std::shared_ptr<const void>& owner,
                                  std::uint32_t size, std::uint16_t width,
                                  std::uint16_t height, std::uint16_t pitch,
                                  std::uint16_t layer);
    void flushLightmapAtlasUploads(gfx::ResourceManager& resources, bool flushAll = false);
    std::uint64_t lightmapAtlasBytes(gfx::ResourceManager& resources,
                                     const LightmapAtlasState& atlas) const;
    std::vector<gfx::TextureHandle> m_lightmapTextures;
    std::vector<LightmapAtlasState> m_lightmapAtlases;
    std::vector<LightmapAtlasCacheEntry> m_lightmapAtlasCache;
    std::uint32_t m_lightmapAtlasCacheSetBudget =
        kDefaultLightmapAtlasCacheSetBudget;
    std::uint64_t m_lightmapAtlasCacheByteBudget =
        kDefaultLightmapAtlasCacheByteBudget;
    std::uint64_t m_lightmapAtlasCacheBytes = 0;
    std::uint64_t m_lightmapAtlasCacheHits = 0;
    std::uint64_t m_lightmapAtlasCacheEvictions = 0;
    std::deque<PendingLightmapAtlasUpload> m_lightmapAtlasUploads;
    std::uint32_t m_lightmapAtlasAsyncUploadBudget = 2;
    std::uint64_t m_lightmapAtlasAsyncUploadBytes =
        kDefaultLightmapAtlasAsyncUploadBytes;
    std::uint64_t m_lightmapAtlasDeferredUploads = 0;
    bool m_lightmapAtlasAsyncUploadEnabled = true;
    bool m_lightmapAtlasCacheTrimPending = false;
    bool m_lightmapAtlasEnabled = true;
    std::uint64_t m_lightmapAtlasUpdates = 0;
    std::uint64_t m_lightmapAtlasUpdatedLayers = 0;
    std::uint64_t m_lightmapAtlasSkippedLayers = 0;
    gfx::TextureHandle m_lightmapFallback;
    gfx::UniformHandle m_lightmapSampler;
    std::array<gfx::UniformHandle, kLightmapSetsPerGroup - 1> m_lightmapSetSamplers{};
    std::vector<Vec4> m_lightmapSetLayouts;
    std::vector<std::uint64_t> m_lightmapSetHashes;
    std::vector<std::vector<std::uint64_t>> m_lightmapSetLayerHashes;
    std::vector<std::uint8_t> m_lightmapActiveSetMask;
    std::vector<std::uint8_t> m_lightmapResidentSetMask;
    std::vector<std::uint64_t> m_lightmapLastActiveFrame;
    Vec4 m_lightmapParams{};
    std::uint32_t m_lightmapResidentSetBudget = kDefaultLightmapResidentSetBudget;
    std::uint32_t m_lightmapResidentUploadBudget =
        kDefaultLightmapResidentUploadBudget;
    std::uint64_t m_lightmapResidentUploadByteBudget =
        kDefaultLightmapResidentUploadByteBudget;
    std::uint64_t m_lightmapResidentByteBudget =
        kDefaultLightmapResidentByteBudget;
    std::uint32_t m_lightmapResidentRetentionFrames =
        kDefaultLightmapResidentRetentionFrames;
    bool m_lightmapResidencyDirty = true;
    bool m_lightmapResidentRestoreStalled = false;
    std::uint64_t m_lightmapResidentBytes = 0;
    std::uint64_t m_lightmapResidentPendingBytes = 0;
    std::uint64_t m_lightmapRevision = 0;
    std::uint64_t m_lightmapTextureCreates = 0;
    std::uint64_t m_lightmapResidentIncrementalUploads = 0;
    std::uint64_t m_lightmapTextureUpdates = 0;
    std::uint64_t m_lightmapTextureReuses = 0;
    std::uint64_t m_lightmapTextureAliases = 0;
    std::uint64_t m_lightmapTextureReleases = 0;
    std::uint64_t m_lightmapTextureCacheHits = 0;
    std::uint64_t m_lightmapTextureCacheEvictions = 0;
    std::uint64_t m_lightmapTextureCacheBytes = 0;
    std::map<LightmapBudgetKey, LightmapTextureCacheEntry> m_lightmapTextureCache;
    std::uint32_t m_lightmapTextureCacheSetBudget =
        kDefaultLightmapTextureCacheSetBudget;
    std::uint64_t m_lightmapTextureCacheByteBudget =
        kDefaultLightmapTextureCacheByteBudget;
    bool m_lightmapTextureCacheTrimPending = false;
    std::uint64_t m_lightmapHashComputes = 0;
    std::uint64_t m_lightmapHashReuses = 0;
    std::uint64_t m_lightmapPackComputes = 0;
    std::uint64_t m_lightmapPackReuses = 0;
    std::uint64_t m_lightmapUploadZeroCopy = 0;
    std::uint64_t m_lightmapUploadCopied = 0;
    std::uint64_t m_lightmapUploadLayers = 0;
    std::uint64_t m_lightmapUploadSkippedLayers = 0;
    gfx::UniformHandle m_probeArraySampler;
    gfx::TextureHandle m_probeArrayFallback;
    std::array<gfx::UniformHandle, 6> m_probeCaptureSamplers{};
    gfx::UniformHandle m_probeMipParams;
    gfx::UniformHandle m_probeConvolveParams;
    gfx::UniformHandle m_probeConvolveParams2;
    gfx::UniformHandle m_cookieAtlasSampler;
    gfx::UniformHandle m_instancePropertyTextureSampler;
    gfx::UniformHandle m_instancePropertyTextureParams;
    gfx::TextureHandle m_cookieAtlasTexture;
    gfx::TextureHandle m_cookieAtlasFallback;
    gfx::TextureHandle m_ssaoFallback;
    gfx::TextureHandle m_contactShadowFallback;
    gfx::UniformHandle m_ssaoSampler;
    gfx::UniformHandle m_ssaoInputSampler;
    gfx::UniformHandle m_ssaoHistorySampler;
    gfx::UniformHandle m_ssrSampler;
    gfx::UniformHandle m_ssrHistorySampler;
    gfx::UniformHandle m_ssgiSampler;
    gfx::UniformHandle m_ssgiRawSampler;
    gfx::UniformHandle m_ssgiHistorySampler;
    gfx::UniformHandle m_ssgiHistoryDepthSampler;
    gfx::UniformHandle m_ssgiHistoryNormalSampler;
    gfx::TextureHandle m_lightDataTexture;
    gfx::UniformHandle m_lightDataSampler;
    std::vector<Vec4> m_lightDataUpload;
    gfx::TextureHandle m_lightListTexture;
    gfx::TextureHandle m_clusterTexture;
    gfx::TextureHandle m_lightScreenBoundsTexture;
    gfx::TextureHandle m_lightBigTileTexture;
    gfx::TextureHandle m_lightViewRowsTexture;
    gfx::BufferHandle m_lightScreenBoundsBuffer;
    gfx::BufferHandle m_lightBigTileBuffer;
    gfx::BufferHandle m_lightFptlBuffer;
    gfx::BufferHandle m_lightClusterBuffer;
    gfx::BufferHandle m_lightIndirectArgsBuffer;
    gfx::BufferHandle m_activeLightListBuffer;
    gfx::UniformHandle m_lightListSampler;
    gfx::UniformHandle m_lightViewRowsSampler;
    gfx::UniformHandle m_lightScreenBoundsSampler;
    gfx::UniformHandle m_lightBigTileSampler;
    gfx::UniformHandle m_shadowSampler;
    gfx::UniformHandle m_shadowPunctualSampler;
    gfx::UniformHandle m_shadowPointSampler;
    gfx::UniformHandle m_shadowPointPunctualSampler;
    gfx::UniformHandle m_contactShadowSampler;
    gfx::UniformHandle m_skinMatrices;
    gfx::UniformHandle m_skinPrevMatrices;
    gfx::UniformHandle m_deformParams;
    gfx::UniformHandle m_deformOffsets;
    gfx::UniformHandle m_morphParams;
    gfx::UniformHandle m_deformDrawParams;
    gfx::UniformHandle m_deformBoundsParams;
    DeformationBuffers m_deformationBuffers;
    bool m_skinComputeEnabled = false;
    bool m_skinComputeActive = false;
    uint32_t m_skinComputeDispatches = 0;
    bool m_gpuDeformedBoundsEnabled = false;
    bool m_gpuDeformedBoundsActive = false;
    gfx::BufferHandle m_deformBoundsRangeBuffer;
    gfx::BufferHandle m_deformBoundsBuffer;
    std::uint32_t m_deformBoundsCapacity = 0;
    std::uint32_t m_deformBoundsItemCount = 0;
    std::uint32_t m_deformBoundsReadbackFrame = 0;
    bool m_deformBoundsReadbackPending = false;
    std::uint64_t m_deformBoundsReadbacks = 0;
    std::vector<std::uint32_t> m_deformBoundsRangeData;
    std::vector<std::uint32_t> m_deformBoundsReadbackData;
    std::vector<GpuDeformedBoundsKey> m_deformBoundsKeys;
    std::vector<GpuDeformedBoundsKey> m_deformBoundsCachedKeys;
    std::vector<Bounds> m_deformBoundsCachedValues;

    gfx::UniformHandle m_depthSourceSampler;
    std::array<gfx::UniformHandle, kMaxSpriteSecondaryTextures> m_spriteSecondarySamplers{};
    gfx::UniformHandle m_planarColorUniform;
    gfx::UniformHandle m_planarParamsUniform;
    gfx::UniformHandle m_planarPointUniform;
    gfx::UniformHandle m_planarPositionUniform;
    gfx::UniformHandle m_planarNormalParamsUniform;
    gfx::UniformHandle m_planarNormalSampler;
    gfx::UniformHandle m_planarCookieUniform;
    gfx::UniformHandle m_planarCookieParamsUniform;
    gfx::UniformHandle m_planarCookieSampler;
    gfx::UniformHandle m_planarShadowParamsUniform;
    gfx::UniformHandle m_planarShadowSampler;
    gfx::UniformHandle m_planarModelUniform;
    gfx::UniformHandle m_planarWorldToLightUniform;
    std::array<gfx::UniformHandle, kMaxPlanarLightStyles> m_planarStyleSamplers{};
    std::array<gfx::UniformHandle, kMaxPlanarLightStyles> m_planarStyleUniforms{};
    gfx::UniformHandle m_normalSampler;
    gfx::UniformHandle m_motionVectorSampler;
    gfx::UniformHandle m_depthPyramidSampler;
    gfx::UniformHandle m_depthDebugSampler;
    gfx::UniformHandle m_shadowAtlasSampler;
    gfx::UniformHandle m_fogSourceSampler;
    gfx::UniformHandle m_fogHistorySampler;
    gfx::UniformHandle m_fogLowResSampler;
    std::array<gfx::UniformHandle, kMaxLocalFogMasks> m_fogMaskSamplers{};
    std::array<gfx::TextureHandle, kMaxLocalFogMasks> m_fogMaskTextures{};
    gfx::TextureHandle m_fogMaskFallback;
    std::vector<int> m_localFogMaskSlots;
    uint32_t m_localFogMaskCount = 0;

    gfx::generated::GlobalUniforms m_globalUniforms;
    gfx::generated::PassUniforms m_passUniforms;
    gfx::generated::ClusterUniforms m_clusterUniforms;
    gfx::generated::SsaoUniforms m_ssaoUniforms;
    gfx::generated::SsrUniforms m_ssrUniforms;
    gfx::generated::SsgiUniforms m_ssgiUniforms;
    gfx::generated::DecalUniforms m_decalUniforms;
    gfx::generated::ObjectUniforms m_objectUniforms;
    gfx::generated::PrepassUniforms m_prepassUniforms;
    gfx::generated::EnvironmentUniforms m_environmentUniforms;
    gfx::generated::ProbeUniforms m_probeUniforms;
    gfx::generated::ApvUniforms m_apvUniforms;
    ApvGpuBudget m_apvBudget;
    ApvGpu m_apvGpu;
    std::uint64_t m_apvRevision = std::numeric_limits<std::uint64_t>::max();
    bool m_apvGpuBuilt = false;
    bool m_apvGpuActive = false;
    bool m_apvGpuFailureLogged = false;
    uint32_t m_apvForwardDraws = 0;
    double m_apvLastUpdateMs = 0.0;
    gfx::generated::PostProcessUniforms m_postProcessUniforms;
    gfx::generated::DebugUniforms m_debugUniforms;
    gfx::generated::FogUniforms m_fogUniforms;
    gfx::generated::ContactUniforms m_contactUniforms;
    DrawList m_opaqueDrawList;
    DrawList m_forwardOpaqueDrawList;
    DrawList m_transparentDrawList;
    DrawList m_shadowDrawList;
    DrawList m_prepassDrawList;
    DrawList m_gbufferDrawList;
    DrawList m_motionVectorDrawList;
    DrawList m_wireframeDrawList;
    DrawList m_probeCaptureOpaqueDrawList;
    DrawList m_probeCaptureTransparentDrawList;
    const EcsDrawSource* m_ecsDrawSource = nullptr;
    bool m_ecsOcclusionEnabled = false;
    bool m_sceneAssetSyncFailed = false;
    gfx::TextureHandle m_hiZReadbackTexture;
    gfx::TextureHandle m_hiZDebugTexture;
    gfx::TextureFormat m_hiZReadbackFormat = gfx::TextureFormat::RG32F;
    uint8_t m_hiZReadbackComponents = 2;
    uint16_t m_hiZReadbackWidth = 0;
    uint16_t m_hiZReadbackHeight = 0;
    uint32_t m_hiZReadbackFrame = 0;
    bool m_hiZReadbackPending = false;
    bool m_hiZMaxRecorded = false;
    bool m_hiZReady = false;
    bool m_hiZDebugValid = false;
    bool m_hiZInvalidDepthLogged = false;
    uint64_t m_hiZSequence = 0;
    EcsOcclusionSnapshot m_hiZReadbackSnapshot;
    EcsOcclusionSnapshot m_hiZReadySnapshot;
    std::vector<float> m_hiZReadbackData;
    std::vector<float> m_hiZReadyDepth;
    gfx::UniformHandle m_pickViewProjUniform;
    gfx::UniformHandle m_pickModelUniform;
    gfx::UniformHandle m_pickIdUniform;
    gfx::UniformHandle m_pickAlphaClipUniform;
    gfx::TextureHandle m_pickReadbackTexture;
    std::vector<uint8_t> m_pickReadbackData;
    std::vector<EcsPickInstance> m_pickInstances;
    EcsPickInstance m_selectedPick;
    PickResult m_pickResult;
    float m_pickX = 0.0f;
    float m_pickY = 0.0f;
    float m_pickBoxX0 = 0.0f;
    float m_pickBoxY0 = 0.0f;
    float m_pickBoxX1 = 1.0f;
    float m_pickBoxY1 = 1.0f;
    uint16_t m_pickPixelX = 0;
    uint16_t m_pickPixelY = 0;
    uint16_t m_pickRegionX = 0;
    uint16_t m_pickRegionY = 0;
    uint16_t m_pickRegionWidth = 0;
    uint16_t m_pickRegionHeight = 0;
    uint32_t m_pickReadbackFrame = 0;
    uint32_t m_selectedPickSlot = UINT32_MAX;
    uint64_t m_pickSequence = 0;
    bool m_pickRequested = false;
    bool m_pickQueued = false;
    bool m_pickPassRecorded = false;
    bool m_pickReadbackPending = false;
    bool m_pickReadbackBox = false;
    bool m_pickInstancingEnabled = false;
    bool m_pickSceneObjects = false;
    uint32_t m_scenePickObjectLimit = UINT32_MAX;
    uint32_t m_pickInstancedDraws = 0;
    uint32_t m_pickInstancedInstances = 0;
    uint32_t m_pickFallbackDraws = 0;
    PickMode m_pickMode = PickMode::None;
    PickMode m_queuedPickMode = PickMode::None;
    bool m_selectedPickValid = false;
    ViewState m_viewState;
    Camera m_camera;
    Vec3 m_cameraPosition{0.0f, 0.0f, 0.0f};
    Vec3 m_cameraForward{0.0f, 0.0f, -1.0f};
    Vec3 m_ambientColor{0.08f, 0.09f, 0.11f};
    Vec4 m_clearColor{0.0627f, 0.0627f, 0.0941f, 1.0f};
    LightBuilder m_lightBuilder;
    LightBuilder m_probeCaptureLightBuilder;
    CookieAtlas m_cookieAtlas;
    uint64_t m_cookieAtlasUploadHash = 0;
    bool m_cookieAtlasUploaded = false;
    LightListBuilder m_lightListBuilder;
    LightListBuilder m_clusterStatsReferenceBuilder;
    bool m_clusterStatsReferenceValid = false;
    ShadowManager m_shadowManager;
    ShadowSettings m_shadowSettings;
    SkyManager m_skyManager;
    ProbeManager m_probeManager;
    struct ProbeCaptureState {
        struct CookieBinding {
            const Light* light = nullptr;
            uint32_t tileIndex = 0;
            uint32_t frameIndex = UINT32_MAX;
            Vec4 scaleOffset;
        };
        std::array<gfx::TextureHandle, 6> color;
        std::array<gfx::TextureHandle, 6> readback;
        std::array<gfx::FrameBufferHandle, 6> frameBuffers;
        std::array<std::array<gfx::FrameBufferHandle, kProbeCaptureMaxMips>, 6> mipFrameBuffers{};
        std::uint8_t faceMipCount = 1;
        std::array<asset::ImageAsset, 6> faces;
        std::array<uint32_t, 6> readbackFrames{};
        std::array<bool, 6> readbackPending{};
        std::array<bool, 6> awaitingBlit{};
        std::array<bool, 6> faceReady{};
        gfx::TextureHandle depth;
        std::size_t probeIndex = 0;
        ReflectionProbeRenderSteps remainingSteps = 0;
        std::uint16_t resolution = 0;
        std::uint32_t shadowedLights = 0;
        std::uint32_t cookieLights = 0;
        std::vector<CookieBinding> cookieBindings;
        bool active = false;
        bool resourcesReady = false;
        bool warningLogged = false;
        bool clampWarningLogged = false;
        bool completionLogged = false;
        bool gpuDirect = false;
        bool gpuAtlasPending = false;
        std::size_t gpuAtlasPendingProbe = 0;
        int gpuAtlasPendingSlot = -1;
        uint32_t gpuAtlasPendingFrame = 0;
    };
    ProbeCaptureState m_probeCapture;
    std::size_t m_probeCaptureCursor = 0;
    ShadowManager m_probeCaptureShadowManager;
    gfx::FrameBufferHandle m_probeCaptureDirectionalShadowFrameBuffer;
    gfx::FrameBufferHandle m_probeCapturePunctualShadowFrameBuffer;
    gfx::FrameBufferHandle m_probeCaptureAreaShadowFrameBuffer;
    bool m_probeCaptureShadowReady = false;
    bool m_probeCaptureShadowWarningLogged = false;
    bool m_probeGpuAtlasRequested = true;
    bool m_probeGpuAtlasSupported = false;
    bool m_probeGpuAtlasFailureLogged = false;
    const ShadowManager* m_forwardShadowManagerOverride = nullptr;
    void pollProbeCaptureReadback();
    void tryStartProbeCapture();
    void requestProbeCaptureRetry(std::size_t probeIndex);
    void fallbackProbeCaptureToCpu(std::size_t probeIndex, const char* reason);
    bool ensureProbeCaptureResources(std::uint16_t resolution);
    void releaseProbeCaptureResources();
    bool ensureProbeCaptureShadowResources();
    void createProbeCaptureShadowFramebuffers();
    void destroyProbeCaptureShadowFramebuffers();
    void releaseProbeCaptureShadowResources();
    void renderProbeCaptureShadowPasses(gfx::Encoder& encoder, const RenderScene& scene, uint32_t face);
    void applyProbeCaptureShadowUniforms();
    const ShadowManager& activeForwardShadowManager() const;
    void renderProbeCaptureFaces(gfx::Encoder& encoder, const RenderScene& scene);
    void renderProbeCaptureFaceMips(gfx::Encoder& encoder, std::uint32_t face);
    bool runProbeAtlasConvolve(gfx::Encoder& encoder, std::size_t probeIndex);
    void finalizeProbeGpuAtlas();
    PipelineSettings m_pipelineSettings;
    FrameSettings m_frameSettings;
    PostProcessSettings m_postProcessSettings;
    PostProcessChain m_postProcessChain;
    SsaoSettings m_ssaoSettings;
    SsrSettings m_ssrSettings;
    SsgiSettings m_ssgiSettings;
    VolumetricFogSettings m_volumetricFogSettings;
    DebugDisplayMode m_debugDisplayMode = DebugDisplayMode::None;
    int m_debugLightClusterSlice = -1;
    mutable bool m_formatWarningLogged = false;
    bool m_shadowsEnabled = true;
    bool m_lightClusterEnabled = true;
    bool m_gpuLightListEnabled = false;
    bool m_gpuLightListActive = false;
    bool m_gpuLightListBufferEnabled = false;
    bool m_gpuLightListBufferActive = false;
    bool m_gpuLightListIndirectActive = false;
    bool m_gpuLightListWarningLogged = false;
    bool m_asyncGpuLightListWarningLogged = false;
    bool m_lightListCapacityWarningLogged = false;
    uint32_t m_lightListCapacity = kLightListDefaultCapacity;
    uint32_t m_lightListTextureCapacity = kLightListDefaultCapacity;
    uint32_t m_lightListEffectiveCapacity = kLightListDefaultCapacity;
    uint32_t m_clusterCapacity = 0;
    uint32_t m_clusterIndexCapacity = 0;
    uint32_t m_clusterOffsetCount = 0;
    uint16_t m_clusterTextureWidth = 0;
    uint32_t m_gpuLightListPasses = 0;
    double m_lightListCpuMs = 0.0;
    ClusterStats m_clusterStats;
    bool m_clusterStatsReadbackRequested = false;
    bool m_clusterStatsReadbackPending = false;
    bool m_clusterStatsReadbackTexturePath = false;
    uint32_t m_clusterStatsReadbackFrame = 0;
    uint32_t m_clusterStatsReadbackOffsetCount = 0;
    uint32_t m_clusterStatsReadbackFlagOffset = 0;
    uint32_t m_clusterStatsReadbackFlagCount = 0;
    uint32_t m_clusterStatsReadbackTotalCount = 0;
    gfx::TextureHandle m_clusterStatsReadbackTexture;
    std::vector<uint32_t> m_clusterStatsReadbackData;
    bool m_wireframe = false;
    bool m_jitterEnabled = false;
    bool m_depthPrepassActive = false;
    bool m_deferredActive = false;
    bool m_volumetricFogActive = false;
    uint32_t m_volumetricFogSteps = 0;
    uint16_t m_volumetricFogWidth = 0;
    uint16_t m_volumetricFogHeight = 0;
    bool m_volumetricFogTemporalActive = false;
    uint32_t m_volumetricFogPunctualLights = 0;
    uint32_t m_volumetricFogLocalVolumes = 0;
    uint32_t m_volumetricFogLocalMasks = 0;
    gfx::UniformHandle m_shadowCullParamsUniform;
    gfx::BufferHandle m_shadowRequestBuffer;
    gfx::BufferHandle m_shadowCasterBuffer;
    gfx::BufferHandle m_shadowBatchBuffer;
    gfx::BufferHandle m_shadowBatchBoundsBuffer;
    gfx::BufferHandle m_shadowInstanceBuffer;
    gfx::BufferHandle m_shadowIndirectBuffer;
    gfx::BufferHandle m_shadowStatsBuffer;
    uint32_t m_shadowGpuRequestCount = 0;
    uint32_t m_shadowGpuCasterCount = 0;
    uint32_t m_shadowGpuBatchCount = 0;
    uint32_t m_shadowGpuInstanceStrideVec4 = 4;
    bool m_shadowGpuEcsMode = false;
    std::vector<uint32_t> m_shadowGpuBatchFirstCaster;
    std::vector<uint32_t> m_shadowGpuBatchCasterCounts;
    bool m_shadowGpuCullingActive = false;
    bool m_shadowGpuIndirectActive = false;
    uint32_t m_shadowGpuCullDispatches = 0;
    uint32_t m_shadowIndirectDraws = 0;
    bool m_shadowGpuWarningLogged = false;
    gfx::BufferHandle m_ecsCommandBuffer;
    gfx::BufferHandle m_ecsIndirectBuffer;
    gfx::BufferHandle m_ecsIndirectCpuBuffer;
    uint32_t m_ecsIndirectRecordCount = 0;
    bool m_ecsIndirectActive = false;
    bool m_ecsNonForwardIndirectActive = false;
    bool m_ecsIndirectCpuUpload = false;
    uint32_t m_ecsIndirectDraws = 0;
    uint32_t m_ecsGpuCompactionCount = 0;
    bool m_ecsGpuCompactionActive = false;
    uint32_t m_shadowDrawnItems = 0;
    uint32_t m_shadowCulledItems = 0;
    uint16_t m_contactShadowWidth = 0;
    uint16_t m_contactShadowHeight = 0;
    bool m_contactShadowLogged = false;
    bool m_volumetricFogLogged = false;
    bool m_localFogVolumeWarningLogged = false;
    std::array<gfx::TextureHandle, 2> m_fogHistoryTextures{};
    uint16_t m_fogHistoryWidth = 0;
    uint16_t m_fogHistoryHeight = 0;
    uint32_t m_fogHistoryIndex = 0;
    uint32_t m_fogHistoryFrame = 0;
    bool m_fogHistoryValid = false;
    std::array<gfx::TextureHandle, 2> m_ssaoHistoryTextures{};
    uint16_t m_ssaoHistoryWidth = 0;
    uint16_t m_ssaoHistoryHeight = 0;
    uint32_t m_ssaoHistoryIndex = 0;
    uint32_t m_ssaoHistoryFrame = 0;
    bool m_ssaoHistoryValid = false;
    bool m_ssaoTemporalActive = false;
    bool m_ssaoTemporalFallbackLogged = false;
    std::array<gfx::TextureHandle, 2> m_ssrHistoryTextures{};
    uint16_t m_ssrHistoryWidth = 0;
    uint16_t m_ssrHistoryHeight = 0;
    uint32_t m_ssrHistoryIndex = 0;
    uint32_t m_ssrHistoryFrame = 0;
    bool m_ssrHistoryValid = false;
    bool m_ssrTemporalActive = false;
    std::array<gfx::TextureHandle, 2> m_ssgiHistoryTextures{};
    std::array<gfx::TextureHandle, 2> m_ssgiHistoryDepthTextures{};
    std::array<gfx::TextureHandle, 2> m_ssgiHistoryNormalTextures{};
    uint16_t m_ssgiHistoryWidth = 0;
    uint16_t m_ssgiHistoryHeight = 0;
    uint32_t m_ssgiHistoryIndex = 0;
    uint32_t m_ssgiHistoryFrame = 0;
    bool m_ssgiHistoryValid = false;
    bool m_ssgiTemporalActive = false;
    mutable bool m_deferredFallbackLogged = false;
    mutable bool m_decalFallbackLogged = false;
    float m_renderScale = 1.0f;
    gfx::TextureHandle m_backbufferTarget;
    float m_lastRenderTime = 0.0f;
    double m_postProcessWallTotalMs = 0.0;
    uint32_t m_postProcessWallFrames = 0;
    uint16_t m_width = 0;
    uint16_t m_height = 0;
    uint16_t m_depthPyramidMipCount = 1;
    uint32_t m_frameIndex = 0;
    bool m_hasLastRenderTime = false;
    bool m_valid = false;
};

} // namespace hbg::render

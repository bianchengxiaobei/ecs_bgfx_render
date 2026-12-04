#pragma once

#include "ecs_deform/buffers.h"
#include "ecs_occlusion/hi_z.h"
#include "ecs_render/batch_table.h"
#include "ecs_render/instance_store.h"
#include "render/culling/draw_source.h"

#include <array>
#include <cstdint>
#include <span>
#include <unordered_set>
#include <vector>

namespace hbg::ecs_asset {
class AssetRegistry;
class EcsRenderSceneBridge;
}

namespace hbg::render {
struct RenderScene;
}

namespace hbg::ecs_render {

class EcsBatchBuilder;
class RenderWorld;

void installMaterialAlphaRemapLookup(EcsBatchBuilder& builder,
                                     const render::RenderScene& scene);

class EcsBatchDrawSource final : public render::EcsDrawSource {
public:
    EcsBatchDrawSource(const BatchTable& table, const InstanceStore& store,
                       const RenderWorld& renderWorld,
                       const ecs_asset::EcsRenderSceneBridge& bridge,
                       const render::RenderScene& scene,
                       EcsBatchBuilder* builder = nullptr,
                       const ecs_asset::AssetRegistry* assets = nullptr);
    ~EcsBatchDrawSource() override;

    void rebuild();
    void prepare(const render::ViewState& viewState) const override;
    void setCommandPathEnabled(bool enabled) noexcept { m_commandPathEnabled = enabled; }
    void setGpuCompactionEnabled(bool enabled) const override;

    std::span<const render::DrawItem> items() const override {
        return m_items;
    }
    std::span<const render::EcsDrawCommand> commands() const override {
        return m_renderCommands;
    }
    std::uint32_t drawRangeCount() const override { return m_drawRangeCount; }
    bool buildShadowGpuData(const render::DrawItemView& shadowItems,
                            std::vector<std::uint32_t>& casterIndices,
                            std::vector<render::EcsShadowBatch>& batches) const override;
    bool commandPathActive() const override { return m_commandPathActive; }
    bool hasWideSkin() const override { return m_hasWideSkin; }
    void updateDeformation() const override;
    bool deformationFrame(render::DeformationFrameView& frame) const override;
    void applyGpuDeformedBounds(std::span<const render::GpuDeformedBoundsKey> keys,
                                std::span<const Bounds> bounds) const override;
    void resetDeformationHistory() const override;
    void setOcclusionData(const render::EcsOcclusionSnapshot& snapshot,
                          std::span<const float> depth) const override;
    void clearOcclusionData() const override;
    render::EcsOcclusionStats occlusionStats() const override;
    void collectPickInstances(std::vector<render::EcsPickInstance>& out) const override;
    bool fillPickInstance(std::uint32_t slot, render::EcsPickInstance& out) const override;
    void setPickIncludeSlots(std::span<const std::uint32_t> slots);
    void setPickExcludeSlots(std::span<const std::uint32_t> slots);
    void setPickIncludeEntities(std::span<const std::uint32_t> entityIndices);
    void setPickExcludeEntities(std::span<const std::uint32_t> entityIndices);
    void clearPickFilters() noexcept;
    bool pickFilterEnabled() const noexcept {
        return m_pickIncludeEnabled || m_pickExcludeEnabled ||
               m_pickIncludeEntitiesEnabled || m_pickExcludeEntitiesEnabled;
    }
    void setCpuSkinningEnabled(bool enabled) noexcept { m_cpuSkinningEnabled = enabled; }
    bool cpuSkinningEnabled() const noexcept { return m_cpuSkinningEnabled; }
    void setDeformedBoundsEnabled(bool enabled) noexcept { m_deformedBoundsEnabled = enabled; }
    bool deformedBoundsEnabled() const noexcept { return m_deformedBoundsEnabled; }
    std::uint32_t deformedBoundsCount() const noexcept { return m_deformedBoundsCount; }
    double deformedBoundsMs() const noexcept { return m_deformation.boundsMs(); }
    std::uint32_t compactedInstanceCount() const override;
    gfx::BufferHandle instanceBuffer() const override;
    gfx::TextureHandle instancePropertyTexture(std::uint64_t batchKey) const override;
    std::uint32_t instanceStride() const override;
    gfx::BufferHandle commandInstanceBuffer() const override;
    bool gpuCompactionActive() const override;
    gfx::BufferHandle compactionIndexBuffer() const override;

    std::span<const std::uint32_t> compactionSourceIndices() const noexcept {
        return m_compactedSourceIndices;
    }
    std::span<const std::byte> compactedInstanceData() const noexcept {
        return m_compactedData;
    }

private:
    struct PreviousDeformation {
        std::uint32_t deformedVertexOffset = UINT32_MAX;
        std::uint32_t vertexCount = 0;
        std::uint32_t meshIndex = UINT32_MAX;
        std::uint32_t owner = UINT32_MAX;
    };

    enum class PickFilterMode {
        Picking,
        SelectionOutline,
    };

    bool ensureCompactedStore() const;
    bool ensureCompactionIndexBuffer(std::uint32_t count) const;
    void releaseCompactionIndexBuffers() const;
    bool buildPickInstance(std::uint32_t slot, render::EcsPickInstance& out,
                           PickFilterMode mode = PickFilterMode::Picking) const;
    bool passesPickFilter(std::uint32_t slot, PickFilterMode mode) const noexcept;
    std::unordered_set<std::uint32_t> m_pickIncludeSlots;
    std::unordered_set<std::uint32_t> m_pickExcludeSlots;
    std::unordered_set<std::uint32_t> m_pickIncludeEntities;
    std::unordered_set<std::uint32_t> m_pickExcludeEntities;
    bool m_pickIncludeEnabled = false;
    bool m_pickExcludeEnabled = false;
    bool m_pickIncludeEntitiesEnabled = false;
    bool m_pickExcludeEntitiesEnabled = false;
    bool m_cpuSkinningEnabled = false;
    bool m_deformedBoundsEnabled = false;
    mutable bool m_deformedBoundsActive = false;
    mutable std::uint32_t m_deformedBoundsCount = 0;
    const BatchTable* m_table = nullptr;
    const InstanceStore* m_store = nullptr;
    const RenderWorld* m_renderWorld = nullptr;
    const ecs_asset::EcsRenderSceneBridge* m_bridge = nullptr;
    const render::RenderScene* m_scene = nullptr;
    EcsBatchBuilder* m_builder = nullptr;
    const ecs_asset::AssetRegistry* m_assets = nullptr;
    mutable std::vector<render::DrawItem> m_items;
    bool m_hasWideSkin = false;
    mutable std::vector<PreviousDeformation> m_previousDeformations;
    mutable ecs_deform::DeformationFrame m_deformation;
    mutable std::vector<render::EcsDrawCommand> m_renderCommands;
    mutable std::vector<std::byte> m_compactedData;
    mutable std::vector<std::uint32_t> m_compactedSourceIndices;
    mutable std::vector<std::uint32_t> m_compactionUploadData;
    mutable std::array<InstanceStore, 3> m_compactedStores;
    mutable std::array<gfx::BufferHandle, 3> m_compactionIndexBuffers;
    mutable std::array<std::uint32_t, 3> m_compactionIndexCapacities{};
    mutable std::uint32_t m_compactedStoreIndex = 0;
    mutable std::uint32_t m_compactionBufferIndex = 0;
    mutable std::uint32_t m_drawRangeCount = 0;
    mutable std::uint32_t m_gpuCompactionCount = 0;
    mutable bool m_compactedStoresInitialized = false;
    mutable bool m_gpuCompactionEnabled = false;
    mutable bool m_commandPathActive = false;
    mutable ecs_occlusion::HiZBuffer m_hiZ;
    mutable ecs_occlusion::HiZView m_hiZView;
    mutable render::EcsOcclusionStats m_occlusionStats;
    mutable std::uint64_t m_hiZOcclusionSequence = 0;
    mutable bool m_hiZOcclusionActive = false;
    bool m_commandPathEnabled = true;
};

} // namespace hbg::ecs_render

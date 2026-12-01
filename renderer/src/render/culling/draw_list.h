#pragma once

#include "core/bounds.h"
#include "core/math.h"
#include "render/camera/view_state.h"
#include "render/culling/sort_key.h"
#include "render/material/render_queue.h"
#include "render/material/shader_pass.h"
#include "render/scene/render_scene.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace hbg::render {

class EcsDrawSource;

inline constexpr uint64_t kWindingStateKeyBit = 0x9e3779b97f4a7c15ull;

inline bool hasNegativeDeterminant(const Mat4& matrix) {
    const float* m = matrix.values.data();
    const float determinant =
        m[0] * (m[5] * m[10] - m[9] * m[6]) -
        m[4] * (m[1] * m[10] - m[9] * m[2]) +
        m[8] * (m[1] * m[6] - m[5] * m[2]);
    return determinant < 0.0f;
}

struct DrawItem {
    uint32_t objectIndex = UINT32_MAX;
    uint32_t meshIndex = UINT32_MAX;
    uint32_t subMeshIndex = 0;
    uint32_t materialIndex = 0;
    uint32_t indexOffset = 0;
    uint32_t indexCount = 0;
    Mat4 world = Mat4::identity();
    Mat4 prevWorld = Mat4::identity();
    Bounds localBounds;
    Bounds worldBounds;
    float distance = 0.0f;
    RenderQueueType queueType = RenderQueueType::Unknown;
    ShaderPassMask passMask = 0;
    uint32_t lightLayerMask = 0xffffu;
    uint32_t lightmapSet = 0;
    ShadowCastingMode shadowCastingMode = ShadowCastingMode::On;
    MotionVectorGenerationMode motionMode = MotionVectorGenerationMode::Object;
    bool receiveShadows = true;
    bool staticShadowCaster = false;
    bool transparent = false;
    bool persistentInstances = false;
    const asset::Skin* skin = nullptr;
    uint32_t deformedVertexOffset = UINT32_MAX;
    uint32_t sourceVertexOffset = UINT32_MAX;
    uint32_t deformedVertexCount = 0;
    uint32_t previousDeformedVertexOffset = UINT32_MAX;
    uint32_t previousDeformedVertexCount = 0;
    uint32_t skinInfluenceCount = 0;
    uint32_t skinMatrixOffset = UINT32_MAX;
    uint32_t skinBoneCount = 0;
    uint32_t sparseRangeOffset = UINT32_MAX;
    uint32_t morphRangeOffset = UINT32_MAX;
    uint32_t morphWeightOffset = UINT32_MAX;
    uint32_t morphTargetCount = 0;
    bool cpuSkinned = false;
    uint32_t instancePropertyMask = 0;
    bool instancePropertyTexture = false;
    Vec4 instancePropertyParams;
    bool compactedInstances = false;
    bool forceSeparateBatch = false;
    uint32_t commandIndex = UINT32_MAX;
    uint32_t firstInstance = 0;
    uint32_t instanceCount = 0;
    DrawSortKey sortKey;
    uint64_t batchKey = 0;
    uint64_t filterKey = 0;
    uint64_t batchStateKey = 0;
    bool flipWinding = false;
    bool forceNoCull = false;

    bool hasMorph() const { return morphTargetCount != 0; }
};

struct DrawBatch {
    uint32_t firstItem = 0;
    uint32_t itemCount = 0;
    uint64_t stateKey = 0;
    uint64_t filterKey = 0;
    uint32_t meshIndex = UINT32_MAX;
    uint32_t materialIndex = 0;
};

struct DrawListDesc {
    ShaderPassMask passTags = kShaderPassMaskAll;
    RenderQueueRange queueRange = kRenderQueueRangeAll;
    SortingCriteria sortingCriteria = kOpaqueSortingCriteria;
    bool frustumCull = true;
};

class DrawItemView {
  public:
    class iterator {
      public:
        explicit iterator(const DrawItem* const* current = nullptr) : m_current(current) {}
        const DrawItem& operator*() const { return **m_current; }
        const DrawItem* operator->() const { return *m_current; }
        iterator& operator++() {
            ++m_current;
            return *this;
        }
        bool operator==(const iterator& other) const { return m_current == other.m_current; }
        bool operator!=(const iterator& other) const { return m_current != other.m_current; }

      private:
        const DrawItem* const* m_current = nullptr;
    };

    DrawItemView() = default;
    DrawItemView(const DrawItem* const* items, std::size_t count) : m_items(items), m_count(count) {}

    std::size_t size() const { return m_count; }
    bool empty() const { return m_count == 0; }
    const DrawItem& operator[](std::size_t index) const { return *m_items[index]; }
    const DrawItem& front() const { return *m_items[0]; }
    iterator begin() const { return iterator(m_items); }
    iterator end() const { return iterator(m_items != nullptr ? m_items + m_count : nullptr); }

  private:
    const DrawItem* const* m_items = nullptr;
    std::size_t m_count = 0;
};

class DrawList {
  public:
    void build(const RenderScene& scene, const ViewState& viewState, const DrawListDesc& desc);
    void buildFromSource(const EcsDrawSource& source, const ViewState& viewState,
                         const DrawListDesc& desc);
    void buildFromCommands(const EcsDrawSource& source, const ViewState& viewState,
                           const DrawListDesc& desc);
    void buildCulled(const DrawList& source, const std::array<Vec4, 6>& planes);
    void clear();

    bool empty() const { return m_itemPointers.empty(); }
    std::size_t size() const { return m_itemPointers.size(); }
    DrawItemView items() const { return DrawItemView(m_itemPointers.data(), m_itemPointers.size()); }
    const std::vector<DrawBatch>& batches() const { return m_batches; }
    uint32_t filteredCount() const { return m_filteredCount; }
    uint32_t culledCount() const { return m_culledCount; }

  private:
    void buildBatches();

    std::vector<DrawItem> m_ownedItems;
    std::vector<const DrawItem*> m_itemPointers;
    std::vector<DrawBatch> m_batches;
    uint32_t m_filteredCount = 0;
    uint32_t m_culledCount = 0;
};

} // namespace hbg::render

#pragma once

#include "core/math.h"
#include "gfx/buffer.h"
#include "gfx/generated/uniforms.h"
#include "gfx/texture.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace hbg::gfx {
class Encoder;
class ResourceManager;
} // namespace hbg::gfx

namespace hbg::render {

struct ApvGpuCell {
    std::int32_t coord[3]{0, 0, 0};
    std::uint32_t brickStart = 0;
    std::uint32_t brickCount = 0;
};

struct ApvGpuBrick {
    std::int32_t position[3]{0, 0, 0};
    std::uint32_t subdivisionLevel = 0;
};

struct ApvGpuVolume {
    std::string name;
    Vec3 min{};
    std::uint32_t cellCounts[3]{1, 1, 1};
    std::uint32_t simplificationLevels = 2;
    std::uint32_t shBands = 1;
    float minDistanceBetweenProbes = 1.0f;
    bool skyOcclusion = false;
    bool probeOcclusion = false;
    std::vector<ApvGpuCell> cells;
    std::vector<ApvGpuBrick> bricks;
    std::vector<std::array<Vec4, 7>> probes;
    std::vector<Vec4> skyOcclusionValues;
    std::vector<Vec4> probeOcclusionValues;
    std::vector<std::uint8_t> validity;
    std::vector<std::uint8_t> cellResident;
};

struct ApvGpuBudget {
    std::uint32_t maxVolumes = 8;
    std::uint32_t maxBricks = 8192;
    std::uint64_t maxRootEntries = 4ull * 1024ull * 1024ull;
    std::uint64_t maxPoolBytes = 256ull * 1024ull * 1024ull;
};

struct ApvGpuStats {
    bool active = false;
    std::uint32_t volumes = 0;
    std::uint32_t cells = 0;
    std::uint32_t residentCells = 0;
    std::uint32_t residentBricks = 0;
    std::uint32_t bricks = 0;
    std::uint32_t probes = 0;
    std::uint32_t poolSlotsX = 0;
    std::uint32_t poolSlotsY = 0;
    std::uint32_t poolSlotsZ = 0;
    std::uint32_t slotCapacity = 0;
    std::uint32_t poolWidth = 0;
    std::uint32_t poolHeight = 0;
    std::uint32_t poolDepth = 0;
    std::uint64_t poolBytes = 0;
    std::uint64_t poolBudgetBytes = 0;
    std::uint32_t brickBudget = 0;
    std::uint32_t rootEntries = 0;
    std::uint64_t slotReuses = 0;
    std::uint64_t slotDefrags = 0;
    bool probeOcclusion = false;
};

class ApvGpu {
  public:
    ApvGpu() = default;
    ~ApvGpu() = default;

    ApvGpu(const ApvGpu&) = delete;
    ApvGpu& operator=(const ApvGpu&) = delete;

    bool init(gfx::ResourceManager& resources, std::string* error = nullptr);
    void shutdown(gfx::ResourceManager& resources);

    bool update(const std::vector<ApvGpuVolume>& volumes, std::string* error = nullptr);
    bool setBudget(const ApvGpuBudget& budget, std::string* error = nullptr);
    void release();

    bool active() const { return m_active; }
    const ApvGpuStats& stats() const { return m_stats; }
    const gfx::generated::ApvUniforms& uniforms() const { return m_uniforms; }
    gfx::generated::ApvUniforms& uniforms() { return m_uniforms; }

    void bind(gfx::Encoder& encoder) const;
    void bindForward(gfx::Encoder& encoder) const;

  private:
    struct LayoutVolume {
        Vec3 min{};
        std::uint32_t cellCounts[3]{1, 1, 1};
        std::uint32_t simplificationLevels = 2;
        std::uint32_t shBands = 1;
        float minDistanceBetweenProbes = 1.0f;
        bool skyOcclusion = false;
        bool probeOcclusion = false;
        std::vector<ApvGpuCell> cells;
        std::vector<ApvGpuBrick> bricks;
        std::vector<std::uint32_t> brickSlots;
        std::uint32_t rootOffset = 0;
        std::uint32_t rootDims[3]{1, 1, 1};
    };

    bool createFallbacks(std::string* error);
    void destroyFallbacks(gfx::ResourceManager& resources);
    void destroyPool(gfx::ResourceManager& resources);
    bool sameLayout(const std::vector<ApvGpuVolume>& volumes) const;
    std::uint32_t residentBrickCount(const std::vector<ApvGpuVolume>& volumes) const;
    bool syncResidentSlots(const std::vector<ApvGpuVolume>& volumes,
                           std::string* error);
    bool allocateSlot(std::uint32_t& slot);
    void freeSlot(std::uint32_t slot);
    bool uploadResidentCells(const std::vector<ApvGpuVolume>& volumes,
                             std::string* error);
    bool updateForwardBuffer(const std::vector<ApvGpuVolume>& volumes,
                             std::string* error);
    void setInactive();

    gfx::ResourceManager* m_resources = nullptr;
    bool m_initialized = false;
    bool m_active = false;
    ApvGpuStats m_stats;

    gfx::UniformHandle m_poolSHSampler;
    gfx::UniformHandle m_poolAuxSampler;
    gfx::UniformHandle m_poolL2Sampler;

    gfx::TextureHandle m_poolSH;
    gfx::TextureHandle m_poolAux;
    gfx::TextureHandle m_poolL2;
    gfx::BufferHandle m_indexBuffer;
    gfx::BufferHandle m_forwardBuffer;

    gfx::TextureHandle m_fallbackPoolSH;
    gfx::TextureHandle m_fallbackPoolAux;
    gfx::TextureHandle m_fallbackPoolL2;
    gfx::BufferHandle m_fallbackIndexBuffer;
    gfx::BufferHandle m_fallbackForwardBuffer;

    gfx::generated::ApvUniforms m_uniforms;
    ApvGpuBudget m_budget;
    bool m_budgetDirty = false;
    std::vector<LayoutVolume> m_layout;
    std::vector<std::uint32_t> m_rootEntries;
    std::uint32_t m_slotCapacity = 0;
    std::vector<std::uint8_t> m_slotUsed;
    std::vector<std::uint8_t> m_slotEverUsed;
    std::vector<std::uint32_t> m_freeSlots;
    std::uint64_t m_slotReuses = 0;
    std::uint64_t m_slotDefrags = 0;
};

} // namespace hbg::render

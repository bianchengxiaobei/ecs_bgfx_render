#pragma once

#include "ecs_render/batch_table.h"
#include "ecs_render/render_world.h"
#include "ecs_render/upload.h"
#include "gfx/texture.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace hbg::ecs_render {

class DirtyTracker;
class GraphicsArchetype;
class GraphicsArchetypeRegistry;
class InstancePropertyTexture;
class InstanceStore;
class MaterialPropertyRegistry;

class EcsBatchBuilder {
public:
    EcsBatchBuilder(BatchTable& table, InstanceStore& store,
                    std::uint32_t graphicsArchetypeId,
                    std::uint32_t maxEntitiesPerBatch = 0);
    ~EcsBatchBuilder();

    void setMaterialPropertySource(const entt::registry& registry,
                                   const MaterialPropertyRegistry& properties,
                                   GraphicsArchetypeRegistry& archetypes);
    void setPreferPropertyTexture(bool prefer) noexcept { m_preferPropertyTexture = prefer; }

    struct MaterialAlphaRemap {
        float baseAlpha = 1.0f;
        float alphaCutoff = 0.5f;
        float remapMin = 0.0f;
        float remapMax = 1.0f;
        bool alphaClip = false;
    };
    using MaterialAlphaRemapLookup =
        std::function<MaterialAlphaRemap(std::uint32_t materialId)>;
    void setMaterialAlphaRemapLookup(MaterialAlphaRemapLookup lookup);

    bool rebuild(RenderWorld& renderWorld, std::string* error = nullptr);
    bool update(RenderWorld& renderWorld, DirtyTracker& dirty,
                std::string* error = nullptr);
    bool flush();
    void endFrame();

    bool hasInstancePropertyTexture(BatchId batchId) const noexcept;
    gfx::TextureHandle instancePropertyTexture(BatchId batchId) const noexcept;
    std::span<const Vec4> instancePropertyTextureData(BatchId batchId) const noexcept;
    Vec4 instancePropertyTextureParams(BatchId batchId) const noexcept;
    std::optional<std::uint32_t> instancePropertyTexel(BatchId batchId,
                                                       std::uint32_t nameId) const noexcept;
    bool readPickInstanceProperties(const RenderWorld& renderWorld, std::uint32_t slot,
                                    Vec4& baseColor, float& alphaCutoff,
                                    std::uint32_t& mask) const;

    const UploadQueue& uploads() const noexcept { return m_uploads; }
    std::uint64_t bytesWritten() const noexcept { return m_bytesWritten; }
    std::uint32_t slotsWritten() const noexcept { return m_slotsWritten; }

private:
    struct InstancePropertyValues {
        Vec4 baseColor = Vec4(1.0f, 1.0f, 1.0f, 1.0f);
        Vec4 lodFade = Vec4(1.0f, 1.0f, 0.0f, 0.0f);
        Vec3 emissive;
        float alphaCutoff = 0.0f;
        float metallic = 0.0f;
        float smoothness = 0.0f;
        std::uint32_t mask = 0;
    };
    bool enqueueTransform(const RenderWorld& renderWorld, std::uint32_t slot,
                          BatchId batchId, std::uint32_t slotInBatch,
                          const GraphicsArchetype* archetype, std::string* error);
    bool readInstancePropertyValues(const RenderWorld& renderWorld, std::uint32_t slot,
                                    const GraphicsArchetype& archetype,
                                    InstancePropertyValues& values, std::string* error) const;
    bool packInstanceProperties(const RenderWorld& renderWorld, BatchId batchId,
                                std::uint32_t slot, const GraphicsArchetype& archetype,
                                void* destination, std::size_t destinationSize,
                                std::string* error);
    void applyMaterialAlphaRemap(InstancePropertyValues& values, BatchId batchId);
    bool ensureInstancePropertyTexture(BatchId batchId, const GraphicsArchetype& archetype,
                                       std::uint32_t capacity, std::string* error);
    bool writeInstancePropertyTexture(const RenderWorld& renderWorld, std::uint32_t slot,
                                      BatchId batchId, std::uint32_t slotInBatch,
                                      const GraphicsArchetype& archetype, std::string* error);
    bool flushInstancePropertyTextures(std::string* error);
    void releaseInstancePropertyTextures();
    void pruneInstancePropertyTextures();
    InstancePropertyTexture* findInstancePropertyTexture(BatchId batchId) noexcept;
    const InstancePropertyTexture* findInstancePropertyTexture(BatchId batchId) const noexcept;
    bool usesInstancePropertyTexture(const GraphicsArchetype& archetype) const;
    std::uint32_t maxEntitiesForBatch(const GraphicsArchetype* archetype) const noexcept;
    bool enqueueProperties(const RenderWorld& renderWorld, std::uint32_t slot,
                           BatchId batchId, std::uint32_t slotInBatch,
                           const GraphicsArchetype& archetype, std::string* error);
    bool enqueueZero(BatchId batchId, std::uint32_t slotInBatch,
                     std::string* error);
    std::uint32_t graphicsArchetypeForSlot(const RenderWorld& renderWorld,
                                           std::uint32_t slot);
    void addBatchSlot(BatchId batchId, std::uint32_t renderSlot);
    void removeBatchSlot(BatchId batchId, std::uint32_t renderSlot);
    void rebuildBatchBounds(BatchId batchId, const RenderWorld& renderWorld);

    BatchTable* m_table = nullptr;
    InstanceStore* m_store = nullptr;
    UploadQueue m_uploads;
    std::vector<std::byte> m_instanceData;
    std::vector<std::vector<std::uint32_t>> m_batchSlots;
    std::vector<std::uint32_t> m_slotArchetypes;
    std::unordered_map<BatchId, std::unique_ptr<InstancePropertyTexture>>
        m_instancePropertyTextures;
    const entt::registry* m_ecsRegistry = nullptr;
    const MaterialPropertyRegistry* m_materialProperties = nullptr;
    bool m_preferPropertyTexture = false;
    MaterialAlphaRemapLookup m_materialAlphaRemapLookup;
    GraphicsArchetypeRegistry* m_archetypes = nullptr;
    std::uint32_t m_graphicsArchetypeId = kInvalidBatch;
    std::uint32_t m_fixedBytesPerInstance = 0;
    std::uint32_t m_maxEntitiesPerBatch = 0;
    std::uint64_t m_bytesWritten = 0;
    std::uint32_t m_slotsWritten = 0;
};

} // namespace hbg::ecs_render

#include "ecs_render/batch_builder.h"

#include "ecs_debug/debug_settings.h"

#include "ecs/components.h"
#include "ecs_render/dirty_tracker.h"
#include "ecs_render/generated/instance_properties.h"
#include "ecs_render/graphics_archetype.h"
#include "ecs_render/instance_property_layout.h"
#include "ecs_render/instance_property_texture.h"
#include "ecs_render/instance_store.h"
#include "ecs_render/material_property_registry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_set>
#include <utility>

namespace hbg::ecs_render {
namespace {

static_assert(InstancePropertyTexture::kMaxTexelsPerInstance ==
                  InstancePropertyLayout::kMaxTextureVec4 +
                      generated::kBuiltinTexelCount,
              "instance property texture budget must match layout plus builtins");

std::uint32_t propertyTextureTexelCount(const InstancePropertyLayout& layout) {
    std::uint32_t texels = 0;
    for (const AttributeProperty& property : layout.properties()) {
        const std::optional<std::uint32_t> index = layout.textureTexelIndex(property.nameId);
        if (!index.has_value()) {
            continue;
        }
        texels = std::max(
            texels, static_cast<std::uint32_t>(*index) +
                        static_cast<std::uint32_t>((property.gpuSize + 15u) / 16u));
    }
    return texels;
}

std::uint16_t halfFromFloat(const float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const std::uint32_t sign = (bits >> 16) & 0x8000u;
    const std::uint32_t exponent = (bits >> 23) & 0xffu;
    std::uint32_t mantissa = bits & 0x7fffffu;

    if (exponent == 0xffu) {
        return static_cast<std::uint16_t>(sign | 0x7c00u | (mantissa != 0 ? 0x200u : 0u));
    }

    const int32_t newExponent = static_cast<int32_t>(exponent) - 127 + 15;
    if (newExponent >= 0x1f) {
        return static_cast<std::uint16_t>(sign | 0x7c00u);
    }
    if (newExponent <= 0) {
        if (newExponent < -10) {
            return static_cast<std::uint16_t>(sign);
        }
        mantissa |= 0x800000u;
        const std::uint32_t shift = static_cast<std::uint32_t>(14 - newExponent);
        std::uint32_t halfMantissa = mantissa >> shift;
        if ((mantissa >> (shift - 1)) & 1u) {
            ++halfMantissa;
        }
        return static_cast<std::uint16_t>(sign | halfMantissa);
    }

    std::uint32_t halfExponent = static_cast<std::uint32_t>(newExponent) << 10;
    std::uint32_t halfMantissa = mantissa >> 13;
    if (mantissa & 0x1000u) {
        ++halfMantissa;
    }
    if (halfMantissa > 0x3ffu) {
        halfMantissa = 0;
        halfExponent += 0x400u;
        if (halfExponent >= 0x7c00u) {
            return static_cast<std::uint16_t>(sign | 0x7c00u);
        }
    }
    return static_cast<std::uint16_t>(sign | halfExponent | halfMantissa);
}

std::uint32_t packHalf2(const float x, const float y) {
    return static_cast<std::uint32_t>(halfFromFloat(x)) |
           (static_cast<std::uint32_t>(halfFromFloat(y)) << 16);
}

std::uint8_t quantizeUnorm8(const float value) {
    const float clamped = std::clamp(value, 0.0f, 1.0f);
    return static_cast<std::uint8_t>(std::lround(clamped * 255.0f));
}

std::uint8_t quantizeByte(const float value) {
    const float clamped = std::clamp(value, 0.0f, 255.0f);
    return static_cast<std::uint8_t>(std::lround(clamped));
}

std::uint32_t packEmissiveRgbe(const Vec3 value) {
    const float peak = std::max(value.x, std::max(value.y, value.z));
    if (!(peak > 0.0f) || !std::isfinite(peak)) {
        return 0;
    }

    int exponent = 0;
    std::frexp(peak, &exponent);
    exponent = std::clamp(exponent, -127, 127);
    const float scale = 255.0f / std::ldexp(1.0f, exponent);
    const std::uint8_t r = quantizeByte(value.x * scale);
    const std::uint8_t g = quantizeByte(value.y * scale);
    const std::uint8_t b = quantizeByte(value.z * scale);
    const std::uint8_t e = static_cast<std::uint8_t>(exponent + 128);
    return static_cast<std::uint32_t>(r) | (static_cast<std::uint32_t>(g) << 8) |
           (static_cast<std::uint32_t>(b) << 16) | (static_cast<std::uint32_t>(e) << 24);
}

bool fail(std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
    return false;
}

bool validMaterialMeshInfo(const ecs::MaterialMeshInfo& info) {
    return info.meshArrayIndex() >= 0 && info.materialArrayIndex() >= 0 && info.submesh >= 0;
}

bool isHdrpInstanceProperty(const std::uint32_t nameId) {
    return nameId == materialPropertyNameId(generated::kBaseColorName) ||
           nameId == materialPropertyNameId(generated::kEmissiveColorName) ||
           nameId == materialPropertyNameId(generated::kAlphaCutoffName) ||
           nameId == materialPropertyNameId(generated::kMetallicName) ||
           nameId == materialPropertyNameId(generated::kSmoothnessName) ||
           nameId == materialPropertyNameId(generated::kUnityLODFadeName);
}

BatchKey keyFor(const RenderWorld& renderWorld, const std::uint32_t slot, BatchTable& table,
                const std::uint32_t propertyLayoutId) {
    const ecs::MaterialMeshInfo& info = renderWorld.materialMeshInfo()[slot];
    const ecs::RenderFilterSettings& settings = renderWorld.filterSettings()[slot];
    BatchFilterSettings filter;
    filter.layer = static_cast<std::uint8_t>(std::clamp(settings.layer, 0, 255));
    filter.renderingLayerMask = settings.renderingLayerMask;
    filter.sortingLayer = settings.sortingLayer;
    filter.sortingOrder = settings.sortingOrder;
    filter.rendererPriority = settings.rendererPriority;
    filter.motionMode = static_cast<BatchMotionMode>(settings.motionMode);
    filter.shadowCastingMode = static_cast<BatchShadowMode>(settings.shadowCastingMode);
    filter.receiveShadows = settings.receiveShadows;
    filter.staticShadowCaster = settings.staticShadowCaster;

    BatchKey key;
    key.meshId = static_cast<std::uint32_t>(info.meshArrayIndex());
    key.materialId = static_cast<std::uint32_t>(info.materialArrayIndex());
    key.submesh = static_cast<std::uint16_t>(info.submesh);
    key.filterIndex = table.internFilter(filter);
    key.lodIndex = 0;
    key.propertyLayoutId = propertyLayoutId;
    key.pipelineState = renderWorld.skinHandles()[slot] != UINT32_MAX ? 1u : 0u;
    key.lightmapSet = renderWorld.lightmapSets()[slot];
    return key;
}

} // namespace

EcsBatchBuilder::EcsBatchBuilder(BatchTable& table, InstanceStore& store,
                                 const std::uint32_t graphicsArchetypeId,
                                 const std::uint32_t maxEntitiesPerBatch)
    : m_table(&table),
      m_store(&store),
      m_uploads(store),
      m_graphicsArchetypeId(graphicsArchetypeId),
      m_maxEntitiesPerBatch(maxEntitiesPerBatch) {}

EcsBatchBuilder::~EcsBatchBuilder() {
    releaseInstancePropertyTextures();
}

void EcsBatchBuilder::setMaterialPropertySource(
    const entt::registry& registry, const MaterialPropertyRegistry& properties,
    GraphicsArchetypeRegistry& archetypes) {
    m_ecsRegistry = &registry;
    m_materialProperties = &properties;
    m_archetypes = &archetypes;
    m_fixedBytesPerInstance =
        m_graphicsArchetypeId < m_archetypes->count()
            ? m_archetypes->at(m_graphicsArchetypeId).fixedBytesPerInstance()
            : 0;
    m_slotArchetypes.clear();
}

void EcsBatchBuilder::setMaterialAlphaRemapLookup(MaterialAlphaRemapLookup lookup) {
    m_materialAlphaRemapLookup = std::move(lookup);
}

void EcsBatchBuilder::applyMaterialAlphaRemap(InstancePropertyValues& values,
                                               const BatchId batchId) {
    if (!m_materialAlphaRemapLookup || m_table == nullptr) {
        return;
    }
    RenderBatch* batch = m_table->batch(batchId);
    if (batch == nullptr) {
        return;
    }
    const MaterialAlphaRemap remap = m_materialAlphaRemapLookup(batch->key.materialId);
    if (!remap.alphaClip) {
        return;
    }
    const float remapMin = std::min(remap.remapMin, remap.remapMax);
    const float remapMax = std::max(remap.remapMin, remap.remapMax);
    const float range = remapMax - remapMin;
    if (range == 1.0f && remapMin == 0.0f) {
        return;
    }
    const bool baseColorOverride =
        (values.mask & kInstanceBaseColorPropertyMask) != 0;
    const bool cutoffOverride =
        (values.mask & kInstanceAlphaCutoffPropertyMask) != 0;
    if (!baseColorOverride && !cutoffOverride) {
        return;
    }
    const float baseAlpha = baseColorOverride ? values.baseColor.w : remap.baseAlpha;
    if (baseColorOverride) {
        values.baseColor.w = baseAlpha * range;
    }
    const float cutoff = cutoffOverride ? values.alphaCutoff : remap.alphaCutoff;
    values.alphaCutoff = cutoff - remapMin * baseAlpha;
    values.mask |= kInstanceAlphaCutoffPropertyMask;
    if (batch != nullptr) {
        batch->instancePropertyMask |= kInstanceAlphaCutoffPropertyMask;
    }
}

std::uint32_t EcsBatchBuilder::graphicsArchetypeForSlot(
    const RenderWorld& renderWorld, const std::uint32_t slot) {
    if (m_ecsRegistry == nullptr || m_materialProperties == nullptr ||
        m_archetypes == nullptr) {
        return m_graphicsArchetypeId;
    }
    return m_archetypes->findOrAdd(buildGraphicsArchetype(
        *m_ecsRegistry, renderWorld.entity(slot), *m_materialProperties,
        m_fixedBytesPerInstance));
}

bool EcsBatchBuilder::usesInstancePropertyTexture(const GraphicsArchetype& archetype) const {
    if (archetype.properties().empty()) {
        return false;
    }
    if (m_preferPropertyTexture) {
        return true;
    }
    const InstancePropertyLayout layout = InstancePropertyLayout::fromArchetype(archetype);
    return !layout.valid() || layout.vec4Count() > 8 ||
           layout.findByName(materialPropertyNameId(generated::kUnityLightmapSTName)) !=
               nullptr ||
           layout.findByName(materialPropertyNameId(generated::kUnityLightmapIndexName)) !=
               nullptr ||
           layout.findByName(materialPropertyNameId(generated::kUnitySHCoefficientsName)) !=
               nullptr ||
           layout.findByName(materialPropertyNameId(generated::kUnityLODFadeName)) !=
               nullptr;
}

std::uint32_t EcsBatchBuilder::maxEntitiesForBatch(
    const GraphicsArchetype* archetype) const noexcept {
    std::uint32_t limit = m_maxEntitiesPerBatch;
    if (archetype == nullptr || !usesInstancePropertyTexture(*archetype)) {
        return limit;
    }
    const InstancePropertyLayout layout = InstancePropertyLayout::fromArchetype(*archetype);
    const std::uint32_t texels = propertyTextureTexelCount(layout);
    if (texels == 0) {
        return limit;
    }
    const std::uint32_t textureCapacity = InstancePropertyTexture::maxCapacityFor(texels);
    if (textureCapacity == 0) {
        return 1;
    }
    return limit == 0 ? textureCapacity : std::min(limit, textureCapacity);
}

InstancePropertyTexture* EcsBatchBuilder::findInstancePropertyTexture(
    const BatchId batchId) noexcept {
    const auto it = m_instancePropertyTextures.find(batchId);
    return it != m_instancePropertyTextures.end() ? it->second.get() : nullptr;
}

const InstancePropertyTexture* EcsBatchBuilder::findInstancePropertyTexture(
    const BatchId batchId) const noexcept {
    const auto it = m_instancePropertyTextures.find(batchId);
    return it != m_instancePropertyTextures.end() ? it->second.get() : nullptr;
}

bool EcsBatchBuilder::hasInstancePropertyTexture(const BatchId batchId) const noexcept {
    return findInstancePropertyTexture(batchId) != nullptr;
}

gfx::TextureHandle EcsBatchBuilder::instancePropertyTexture(
    const BatchId batchId) const noexcept {
    const InstancePropertyTexture* texture = findInstancePropertyTexture(batchId);
    return texture != nullptr ? texture->handle() : gfx::TextureHandle{};
}

std::span<const Vec4> EcsBatchBuilder::instancePropertyTextureData(
    const BatchId batchId) const noexcept {
    const InstancePropertyTexture* texture = findInstancePropertyTexture(batchId);
    return texture != nullptr ? texture->data() : std::span<const Vec4>{};
}

Vec4 EcsBatchBuilder::instancePropertyTextureParams(const BatchId batchId) const noexcept {
    const InstancePropertyTexture* texture = findInstancePropertyTexture(batchId);
    const RenderBatch* batch = m_table != nullptr ? m_table->batch(batchId) : nullptr;
    if (texture == nullptr || batch == nullptr) {
        return Vec4();
    }
    return Vec4(static_cast<float>(texture->width()),
                static_cast<float>(texture->texelsPerInstance()),
                static_cast<float>(texture->height()),
                static_cast<float>(batch->instancePropertyMask));
}

std::optional<std::uint32_t> EcsBatchBuilder::instancePropertyTexel(
    const BatchId batchId, const std::uint32_t nameId) const noexcept {
    const RenderBatch* batch = m_table != nullptr ? m_table->batch(batchId) : nullptr;
    if (batch == nullptr || !batch->instancePropertyTexture || m_archetypes == nullptr ||
        batch->graphicsArchetypeId >= m_archetypes->count()) {
        return std::nullopt;
    }
    const InstancePropertyLayout layout =
        InstancePropertyLayout::fromArchetype(m_archetypes->at(batch->graphicsArchetypeId));
    return layout.textureTexelIndex(nameId);
}

bool EcsBatchBuilder::readPickInstanceProperties(
    const RenderWorld& renderWorld, const std::uint32_t slot, Vec4& baseColor,
    float& alphaCutoff, std::uint32_t& mask) const {
    baseColor = Vec4(1.0f, 1.0f, 1.0f, 1.0f);
    alphaCutoff = 0.5f;
    mask = 0;
    if (m_materialProperties == nullptr || m_ecsRegistry == nullptr ||
        m_archetypes == nullptr || slot >= m_slotArchetypes.size()) {
        return false;
    }
    const std::uint32_t archetypeId = m_slotArchetypes[slot];
    if (archetypeId >= m_archetypes->count()) {
        return false;
    }
    InstancePropertyValues values;
    if (!readInstancePropertyValues(renderWorld, slot, m_archetypes->at(archetypeId), values,
                                    nullptr)) {
        return false;
    }
    baseColor = values.baseColor;
    alphaCutoff = values.alphaCutoff;
    mask = values.mask;
    return true;
}

bool EcsBatchBuilder::ensureInstancePropertyTexture(
    const BatchId batchId, const GraphicsArchetype& archetype, const std::uint32_t capacity,
    std::string* error) {
    if (!usesInstancePropertyTexture(archetype)) {
        return true;
    }
    if (m_store == nullptr || !m_store->initialized()) {
        return fail(error, "instance property texture requires an initialized instance store");
    }

    const InstancePropertyLayout layout = InstancePropertyLayout::fromArchetype(archetype);
    if (!layout.valid()) {
        return fail(error, "instance property layout exceeds the " +
                            std::to_string(InstancePropertyLayout::kMaxTextureBytes) +
                            " byte texture budget");
    }

    const std::uint32_t texels = propertyTextureTexelCount(layout);
    if (texels > InstancePropertyTexture::kMaxTexelsPerInstance) {
        return fail(error, "instance property texture exceeds " +
                            std::to_string(InstancePropertyTexture::kMaxTexelsPerInstance) +
                            " texels per instance");
    }

    InstancePropertyTexture* existing = findInstancePropertyTexture(batchId);
    if (existing != nullptr && existing->capacity() >= capacity &&
        existing->texelsPerInstance() >= texels) {
        RenderBatch* batch = m_table != nullptr ? m_table->batch(batchId) : nullptr;
        if (batch != nullptr) {
            batch->instancePropertyTexture = true;
            batch->instancePropertyTextureWidth = existing->width();
            batch->instancePropertyTextureHeight = existing->height();
            batch->instancePropertyTextureTexels = existing->texelsPerInstance();
        }
        return true;
    }

    auto texture = std::make_unique<InstancePropertyTexture>();
    if (!texture->initialize(m_store->resourceManager(),
                             static_cast<std::uint16_t>(texels), capacity,
                             "ecs.instancePropertyTexture." + std::to_string(batchId))) {
        return fail(error, "failed to create instance property texture");
    }
    m_instancePropertyTextures[batchId] = std::move(texture);

    RenderBatch* batch = m_table != nullptr ? m_table->batch(batchId) : nullptr;
    if (batch != nullptr) {
        const InstancePropertyTexture* created = findInstancePropertyTexture(batchId);
        batch->instancePropertyTexture = true;
        batch->instancePropertyTextureWidth = created->width();
        batch->instancePropertyTextureHeight = created->height();
        batch->instancePropertyTextureTexels = created->texelsPerInstance();
    }
    return true;
}

void EcsBatchBuilder::releaseInstancePropertyTextures() {
    m_instancePropertyTextures.clear();
}

void EcsBatchBuilder::pruneInstancePropertyTextures() {
    if (m_table == nullptr) {
        return;
    }
    for (auto it = m_instancePropertyTextures.begin(); it != m_instancePropertyTextures.end();) {
        const RenderBatch* batch = m_table->batch(it->first);
        if (batch == nullptr || !batch->alive || batch->liveCount == 0) {
            it = m_instancePropertyTextures.erase(it);
        } else {
            ++it;
        }
    }
}

bool EcsBatchBuilder::flushInstancePropertyTextures(std::string* error) {
    for (auto& [batchId, texture] : m_instancePropertyTextures) {
        (void)batchId;
        if (texture != nullptr && !texture->flush()) {
            return fail(error, "failed to upload an instance property texture");
        }
    }
    return true;
}

bool EcsBatchBuilder::rebuild(RenderWorld& renderWorld, std::string* error) {
    if (m_table == nullptr || m_store == nullptr || !m_store->initialized() ||
        !m_table->gpuBacked()) {
        return fail(error, "batch builder requires an initialized GPU-backed table and store");
    }
    if (m_store->stride() < sizeof(Mat4)) {
        return fail(error, "instance store stride is too small for a transform matrix");
    }

    m_uploads.reset();
    m_table->clear();
    releaseInstancePropertyTextures();
    renderWorld.clearRetiredBatchSlots();
    m_batchSlots.clear();
    m_slotArchetypes.assign(renderWorld.slotCount(), m_graphicsArchetypeId);
    m_bytesWritten = 0;
    m_slotsWritten = 0;
    m_instanceData.assign(m_store->stride(), std::byte{0});

    for (std::uint32_t slot = 0; slot < renderWorld.slotCount(); ++slot) {
        renderWorld.clearBatch(slot);
        if (!renderWorld.validSlot(slot)) {
            continue;
        }

        const ecs::MaterialMeshInfo& info = renderWorld.materialMeshInfo()[slot];
        if (!validMaterialMeshInfo(info)) {
            continue;
        }

        const std::uint32_t archetypeId = graphicsArchetypeForSlot(renderWorld, slot);
        m_slotArchetypes[slot] = archetypeId;
        const std::uint32_t layoutId =
            m_archetypes != nullptr && archetypeId < m_archetypes->count()
                ? m_archetypes->at(archetypeId).layoutId()
                : 0;
        const BatchKey key = keyFor(renderWorld, slot, *m_table, layoutId);
        const GraphicsArchetype* archetype =
            m_archetypes != nullptr && archetypeId < m_archetypes->count()
                ? &m_archetypes->at(archetypeId)
                : nullptr;
        const BatchSlot batchSlot =
            m_table->acquire(key, maxEntitiesForBatch(archetype), archetypeId);
        if (!batchSlot.valid()) {
            return fail(error, "failed to allocate a batch or GPU range");
        }

        RenderBatch* batch = m_table->batch(batchSlot.batch);
        if (batch == nullptr || batch->gpuAllocation.empty()) {
            return fail(error, "batch has no GPU allocation");
        }
        if (!renderWorld.setBatch(slot, batchSlot.batch, batchSlot.slot)) {
            return fail(error, "failed to assign render slot to a batch");
        }
        addBatchSlot(batchSlot.batch, slot);

        if (archetype != nullptr) {
            batch->instancePropertyMask =
                m_store->stride() >=
                        InstancePropertyLayout::kAttributeOffset +
                            InstancePropertyLayout::kAttributeBlockBytes
                    ? instancePropertyMask(*archetype)
                    : 0;
        }
        if (!enqueueTransform(renderWorld, slot, batchSlot.batch, batchSlot.slot,
                              archetype, error)) {
            return false;
        }

        m_table->updateBounds(batchSlot.batch, renderWorld.worldBounds()[slot]);
    }

    if (!m_uploads.flush()) {
        return fail(error, "failed to upload instance data");
    }
    if (!flushInstancePropertyTextures(error)) {
        return false;
    }
    return true;
}

bool EcsBatchBuilder::update(RenderWorld& renderWorld, DirtyTracker& dirty,
                             std::string* error) {
    if (m_table == nullptr || m_store == nullptr || !m_store->initialized() ||
        !m_table->gpuBacked()) {
        return fail(error, "batch builder requires an initialized GPU-backed table and store");
    }
    if (m_store->stride() < sizeof(Mat4)) {
        return fail(error, "instance store stride is too small for a transform matrix");
    }

    m_bytesWritten = 0;
    m_slotsWritten = 0;
    m_instanceData.assign(m_store->stride(), std::byte{0});
    if (m_slotArchetypes.size() < renderWorld.slotCount()) {
        m_slotArchetypes.resize(renderWorld.slotCount(), m_graphicsArchetypeId);
    }

    struct ZeroTarget {
        BatchId batch = kInvalidBatch;
        std::uint32_t slot = kInvalidBatchSlot;
    };

    std::vector<ZeroTarget> zeroTargets;
    std::vector<BatchId> affectedBatches;
    std::vector<std::uint64_t> writtenOffsets;
    affectedBatches.reserve(dirty.dirtySlots().size());
    writtenOffsets.reserve(dirty.dirtySlots().size());

    for (const RetiredBatchSlot& retired : renderWorld.retiredBatchSlots()) {
        if (retired.batch == kInvalidBatch) {
            continue;
        }

        removeBatchSlot(retired.batch, retired.renderSlot);
        const RenderBatch* batch = m_table->batch(retired.batch);
        if (batch != nullptr && retired.slot < batch->capacity) {
            zeroTargets.push_back(ZeroTarget{retired.batch, retired.slot});
            affectedBatches.push_back(retired.batch);
        }
        m_table->release(BatchSlot{retired.batch, retired.slot});
    }
    renderWorld.clearRetiredBatchSlots();

    if (ecs_debug::debugSettings().forceInstanceDataUpload) {
        for (std::uint32_t slot = 0; slot < renderWorld.slotCount(); ++slot) {
            if (renderWorld.validSlot(slot) && dirty.flags(slot) == DirtyFlags::None) {
                dirty.mark(slot, DirtyFlags::Transform);
            }
        }
    }

    for (const std::uint32_t slot : dirty.dirtySlots()) {
        const DirtyFlags flags = dirty.flags(slot);
        if (flags == DirtyFlags::None || !renderWorld.validSlot(slot)) {
            continue;
        }

        const ecs::MaterialMeshInfo& info = renderWorld.materialMeshInfo()[slot];
        const BatchId oldBatchId = renderWorld.batchId(slot);
        const std::uint32_t oldSlotInBatch = renderWorld.slotInBatch(slot);
        RenderBatch* oldBatch = m_table->batch(oldBatchId);
        const bool hasOldSlot =
            oldBatch != nullptr && oldSlotInBatch != kInvalidBatchSlot &&
            oldSlotInBatch < oldBatch->capacity && oldBatch->used[oldSlotInBatch] != 0;

        if (!validMaterialMeshInfo(info)) {
            if (hasOldSlot) {
                removeBatchSlot(oldBatchId, slot);
                zeroTargets.push_back(ZeroTarget{oldBatchId, oldSlotInBatch});
                affectedBatches.push_back(oldBatchId);
                m_table->release(BatchSlot{oldBatchId, oldSlotInBatch});
            }
            renderWorld.clearBatch(slot);
            m_slotArchetypes[slot] = m_graphicsArchetypeId;
            continue;
        }

        const std::uint32_t archetypeId = graphicsArchetypeForSlot(renderWorld, slot);
        const std::uint32_t layoutId =
            m_archetypes != nullptr && archetypeId < m_archetypes->count()
                ? m_archetypes->at(archetypeId).layoutId()
                : 0;
        const BatchKey key = keyFor(renderWorld, slot, *m_table, layoutId);
        const GraphicsArchetype* archetype =
            m_archetypes != nullptr && archetypeId < m_archetypes->count()
                ? &m_archetypes->at(archetypeId)
                : nullptr;
        const bool keepBatch = hasOldSlot && oldBatch->key == key;

        if (!keepBatch) {
            const BatchSlot newSlot =
                m_table->acquire(key, maxEntitiesForBatch(archetype), archetypeId);
            if (!newSlot.valid()) {
                return fail(error, "failed to allocate a batch or GPU range");
            }

            if (hasOldSlot) {
                removeBatchSlot(oldBatchId, slot);
                zeroTargets.push_back(ZeroTarget{oldBatchId, oldSlotInBatch});
                affectedBatches.push_back(oldBatchId);
                m_table->release(BatchSlot{oldBatchId, oldSlotInBatch});
            }

            if (!renderWorld.setBatch(slot, newSlot.batch, newSlot.slot)) {
                m_table->release(newSlot);
                return fail(error, "failed to assign render slot to a batch");
            }
            addBatchSlot(newSlot.batch, slot);
            affectedBatches.push_back(newSlot.batch);

            RenderBatch* newBatch = m_table->batch(newSlot.batch);
            if (newBatch != nullptr && archetype != nullptr) {
                newBatch->instancePropertyMask =
                    m_store->stride() >=
                            InstancePropertyLayout::kAttributeOffset +
                                InstancePropertyLayout::kAttributeBlockBytes
                        ? instancePropertyMask(*archetype)
                        : 0;
            }
            if (!enqueueTransform(renderWorld, slot, newSlot.batch, newSlot.slot,
                                  archetype, error)) {
                return false;
            }
            m_slotArchetypes[slot] = archetypeId;
            const RenderBatch* writtenBatch = m_table->batch(newSlot.batch);
            writtenOffsets.push_back(writtenBatch->gpuAllocation.begin +
                                     static_cast<std::uint64_t>(newSlot.slot) *
                                         m_store->stride());
            continue;
        }

        m_slotArchetypes[slot] = archetypeId;
        if (hasFlag(flags, DirtyFlags::Transform)) {
            if (!enqueueTransform(renderWorld, slot, oldBatchId, oldSlotInBatch, archetype,
                                  error)) {
                return false;
            }
            writtenOffsets.push_back(oldBatch->gpuAllocation.begin +
                                     static_cast<std::uint64_t>(oldSlotInBatch) *
                                         m_store->stride());
        } else if (hasFlag(flags, DirtyFlags::Property) && archetype != nullptr &&
                   !enqueueProperties(renderWorld, slot, oldBatchId, oldSlotInBatch,
                                      *archetype, error)) {
            return false;
        }

        if (hasFlag(flags, DirtyFlags::Transform | DirtyFlags::Bounds)) {
            affectedBatches.push_back(oldBatchId);
        }
    }

    if (!zeroTargets.empty()) {
        std::sort(writtenOffsets.begin(), writtenOffsets.end());
        writtenOffsets.erase(std::unique(writtenOffsets.begin(), writtenOffsets.end()),
                             writtenOffsets.end());
        std::unordered_set<std::uint64_t> zeroOffsets;
        zeroOffsets.reserve(zeroTargets.size());
        for (const ZeroTarget& target : zeroTargets) {
            const RenderBatch* batch = m_table->batch(target.batch);
            if (batch == nullptr || batch->gpuAllocation.empty() ||
                target.slot >= batch->capacity) {
                continue;
            }
            const std::uint64_t offset =
                batch->gpuAllocation.begin +
                static_cast<std::uint64_t>(target.slot) * m_store->stride();
            if (std::binary_search(writtenOffsets.begin(), writtenOffsets.end(), offset) ||
                !zeroOffsets.insert(offset).second) {
                continue;
            }
            if (!enqueueZero(target.batch, target.slot, error)) {
                return false;
            }
        }
    }

    std::sort(affectedBatches.begin(), affectedBatches.end());
    affectedBatches.erase(std::unique(affectedBatches.begin(), affectedBatches.end()),
                          affectedBatches.end());
    for (const BatchId batchId : affectedBatches) {
        rebuildBatchBounds(batchId, renderWorld);
    }

    if (!m_uploads.flush()) {
        return fail(error, "failed to upload instance data");
    }
    pruneInstancePropertyTextures();
    if (!flushInstancePropertyTextures(error)) {
        return false;
    }

    dirty.consume(DirtyFlags::All);
    return true;
}

bool EcsBatchBuilder::flush() {
    return m_uploads.flush() && flushInstancePropertyTextures(nullptr);
}

void EcsBatchBuilder::endFrame() {
    m_uploads.endFrame();
    ecs_debug::endFrame();
}

bool EcsBatchBuilder::readInstancePropertyValues(
    const RenderWorld& renderWorld, const std::uint32_t slot,
    const GraphicsArchetype& archetype, InstancePropertyValues& values,
    std::string* error) const {
    if (m_materialProperties == nullptr || m_ecsRegistry == nullptr) {
        return true;
    }

    values = InstancePropertyValues{};
    values.mask = instancePropertyMask(archetype);
    const auto copyProperty = [&](const std::string_view name,
                                  const std::uint32_t propertyMask,
                                  void* propertyDestination, const std::uint16_t size) {
        if ((values.mask & propertyMask) == 0) {
            return;
        }
        const std::uint32_t nameId = materialPropertyNameId(name);
        for (const InstanceProperty& property : archetype.properties()) {
            if (property.nameId != nameId) {
                continue;
            }
            const MaterialPropertyType* propertyType =
                m_materialProperties->findByType(property.typeId);
            if (propertyType == nullptr ||
                !m_materialProperties->copyProperty(
                    *propertyType, *m_ecsRegistry, renderWorld.entity(slot),
                    propertyDestination, size)) {
                std::memset(propertyDestination, 0, size);
            }
            return;
        }
    };

    copyProperty("_BaseColor", kInstanceBaseColorPropertyMask, &values.baseColor,
                 sizeof(values.baseColor));
    copyProperty("_EmissiveColor", kInstanceEmissiveColorPropertyMask, &values.emissive,
                 sizeof(values.emissive));
    copyProperty("_AlphaCutoff", kInstanceAlphaCutoffPropertyMask, &values.alphaCutoff,
                 sizeof(values.alphaCutoff));
    copyProperty("_Metallic", kInstanceMetallicPropertyMask, &values.metallic,
                 sizeof(values.metallic));
    copyProperty("_Smoothness", kInstanceSmoothnessPropertyMask, &values.smoothness,
                 sizeof(values.smoothness));
    copyProperty("unity_LODFade", kInstanceLODFadePropertyMask, &values.lodFade,
                 sizeof(values.lodFade));
    return error == nullptr || error->empty();
}

bool EcsBatchBuilder::packInstanceProperties(const RenderWorld& renderWorld,
                                             const BatchId batchId,
                                             const std::uint32_t slot,
                                             const GraphicsArchetype& archetype,
                                             void* destination,
                                             const std::size_t destinationSize,
                                             std::string* error) {
    if (destination == nullptr ||
        destinationSize < InstancePropertyLayout::kAttributeBlockBytes) {
        return fail(error, "instance property destination is too small");
    }

    InstancePropertyValues values;
    if (!readInstancePropertyValues(renderWorld, slot, archetype, values, error)) {
        return false;
    }
    applyMaterialAlphaRemap(values, batchId);

    const std::uint32_t word0 = packHalf2(values.baseColor.x, values.baseColor.y);
    const std::uint32_t word1 =
        (packHalf2(values.baseColor.z, 1.0f) & 0x0000ffffu) |
        (static_cast<std::uint32_t>(quantizeUnorm8(values.baseColor.w)) << 16);
    const std::uint32_t word2 = packEmissiveRgbe(values.emissive);
    const std::uint32_t word3 =
        static_cast<std::uint32_t>(quantizeUnorm8(values.metallic)) |
        (static_cast<std::uint32_t>(quantizeUnorm8(values.smoothness)) << 8) |
        (static_cast<std::uint32_t>(quantizeUnorm8(values.alphaCutoff)) << 16) |
        (values.mask << 24);

    std::array<std::uint32_t, 4> words{word0, word1, word2, word3};
    std::memcpy(destination, words.data(), sizeof(words));
    return true;
}

bool EcsBatchBuilder::writeInstancePropertyTexture(
    const RenderWorld& renderWorld, const std::uint32_t slot, const BatchId batchId,
    const std::uint32_t slotInBatch, const GraphicsArchetype& archetype,
    std::string* error) {
    if (!usesInstancePropertyTexture(archetype)) {
        return true;
    }

    InstancePropertyTexture* texture = findInstancePropertyTexture(batchId);
    if (texture == nullptr) {
        const RenderBatch* batch = m_table != nullptr ? m_table->batch(batchId) : nullptr;
        if (batch == nullptr ||
            !ensureInstancePropertyTexture(batchId, archetype, batch->capacity, error)) {
            return false;
        }
        texture = findInstancePropertyTexture(batchId);
    }
    if (texture == nullptr || slotInBatch >= texture->capacity()) {
        return fail(error, "instance property texture is missing or too small");
    }

    InstancePropertyValues values;
    if (!readInstancePropertyValues(renderWorld, slot, archetype, values, error)) {
        return false;
    }
    applyMaterialAlphaRemap(values, batchId);

    std::vector<Vec4> texels(texture->texelsPerInstance(), Vec4{});
    texels[generated::kBaseColorTexel] = values.baseColor;
    texels[generated::kEmissiveColorTexel] =
        Vec4(values.emissive.x, values.emissive.y, values.emissive.z, 0.0f);
    texels[generated::kAlphaCutoffTexel] =
        Vec4(values.alphaCutoff, 0.0f, 0.0f, 0.0f);
    texels[generated::kMetallicTexel] =
        Vec4(values.metallic, 0.0f, 0.0f, 0.0f);
    texels[generated::kSmoothnessTexel] =
        Vec4(values.smoothness, 0.0f, 0.0f, 0.0f);
    if ((values.mask & kInstanceLODFadePropertyMask) != 0 &&
        generated::kUnityLODFadeTexel < texels.size()) {
        texels[generated::kUnityLODFadeTexel] = values.lodFade;
    }

    const InstancePropertyLayout layout = InstancePropertyLayout::fromArchetype(archetype);
    for (const InstanceProperty& property : archetype.properties()) {
        if (isHdrpInstanceProperty(property.nameId)) {
            continue;
        }
        const std::optional<std::uint32_t> texelIndex =
            layout.textureTexelIndex(property.nameId);
        if (!texelIndex.has_value() || *texelIndex >= texels.size()) {
            continue;
        }
        const MaterialPropertyType* propertyType =
            m_materialProperties != nullptr ? m_materialProperties->findByType(property.typeId)
                                            : nullptr;
        std::vector<std::byte> raw(property.gpuSize);
        if (propertyType != nullptr && m_ecsRegistry != nullptr) {
            m_materialProperties->copyProperty(*propertyType, *m_ecsRegistry,
                                               renderWorld.entity(slot), raw.data(),
                                               raw.size());
        }
        for (std::uint16_t texel = 0;
             texel < (property.gpuSize + 15u) / 16u &&
             static_cast<std::size_t>(*texelIndex) + texel < texels.size();
             ++texel) {
            const std::size_t sourceOffset = static_cast<std::size_t>(texel) * 16u;
            const std::size_t copyBytes =
                std::min<std::size_t>(16u, raw.size() - sourceOffset);
            if (copyBytes != 0) {
                std::memcpy(&texels[*texelIndex + texel], raw.data() + sourceOffset,
                            copyBytes);
            }
        }
    }

    if (!texture->setSlot(slotInBatch, texels)) {
        return fail(error, "failed to write an instance property texture slot");
    }
    return true;
}
bool EcsBatchBuilder::enqueueTransform(const RenderWorld& renderWorld,
                                       const std::uint32_t slot,
                                       const BatchId batchId,
                                       const std::uint32_t slotInBatch,
                                       const GraphicsArchetype* archetype,
                                       std::string* error) {
    const RenderBatch* batch = m_table->batch(batchId);
    const std::uint32_t stride = m_store->stride();
    if (batch == nullptr || batch->gpuAllocation.empty() || batch->gpuStride != stride ||
        slotInBatch >= batch->capacity || m_instanceData.size() != stride) {
        return fail(error, "batch has an invalid instance allocation");
    }

    std::fill(m_instanceData.begin(), m_instanceData.end(), std::byte{0});
    std::memcpy(m_instanceData.data(), renderWorld.localToWorld()[slot].values.data(),
                sizeof(Mat4));
    const bool hasProperties =
        archetype != nullptr && instancePropertyMask(*archetype) != 0;
    const std::uint32_t previousOffset = m_store->previousTransformOffset();
    if (previousOffset != 0 && !hasProperties) {
        const ecs::RenderFilterSettings& filter = renderWorld.filterSettings()[slot];
        const Mat4& previous = filter.motionMode == ecs::MotionVectorGenerationMode::ForceNoMotion
                                   ? renderWorld.localToWorld()[slot]
                                   : renderWorld.previousLocalToWorld()[slot];
        std::memcpy(m_instanceData.data() + previousOffset, previous.values.data(), sizeof(Mat4));
    }

    if (hasProperties &&
        stride >= InstancePropertyLayout::kAttributeOffset +
                      InstancePropertyLayout::kAttributeBlockBytes) {
        void* propertyDestination =
            m_instanceData.data() + InstancePropertyLayout::kAttributeOffset;
        if (usesInstancePropertyTexture(*archetype)) {
            if (!writeInstancePropertyTexture(renderWorld, slot, batchId, slotInBatch,
                                              *archetype, error)) {
                return false;
            }
            const std::array<float, 4> instanceIndex{
                static_cast<float>(slotInBatch), 0.0f, 0.0f, 0.0f};
            std::memcpy(propertyDestination, instanceIndex.data(), sizeof(instanceIndex));
        } else if (!packInstanceProperties(
                       renderWorld, batchId, slot, *archetype, propertyDestination,
                       InstancePropertyLayout::kAttributeBlockBytes, error)) {
            return false;
        }
    }

    const std::uint64_t offset =
        batch->gpuAllocation.begin + static_cast<std::uint64_t>(slotInBatch) * stride;
    if (offset < batch->gpuAllocation.begin ||
        offset + stride > batch->gpuAllocation.end) {
        return fail(error, "batch instance allocation is out of range");
    }
    if (!m_uploads.enqueueCoalesced(offset, m_instanceData.data(), stride)) {
        return fail(error, "failed to enqueue instance data");
    }

    m_bytesWritten += stride;
    ++m_slotsWritten;
    return true;
}

bool EcsBatchBuilder::enqueueProperties(const RenderWorld& renderWorld,
                                        const std::uint32_t slot,
                                        const BatchId batchId,
                                        const std::uint32_t slotInBatch,
                                        const GraphicsArchetype& archetype,
                                        std::string* error) {
    if (m_materialProperties == nullptr || m_ecsRegistry == nullptr) {
        return true;
    }

    const RenderBatch* batch = m_table->batch(batchId);
    const std::uint32_t stride = m_store->stride();
    if (batch == nullptr || batch->gpuAllocation.empty() || batch->gpuStride != stride ||
        slotInBatch >= batch->capacity || m_instanceData.size() != stride) {
        return fail(error, "batch has an invalid instance allocation");
    }
    if (stride < InstancePropertyLayout::kAttributeOffset +
                     InstancePropertyLayout::kAttributeBlockBytes) {
        return true;
    }

    const std::uint64_t offset =
        batch->gpuAllocation.begin + static_cast<std::uint64_t>(slotInBatch) * stride +
        InstancePropertyLayout::kAttributeOffset;
    if (offset < batch->gpuAllocation.begin ||
        offset + InstancePropertyLayout::kAttributeBlockBytes >
            batch->gpuAllocation.end) {
        return fail(error, "instance property allocation is out of range");
    }

    std::array<std::byte, InstancePropertyLayout::kAttributeBlockBytes> propertyData{};
    if (usesInstancePropertyTexture(archetype)) {
        if (!writeInstancePropertyTexture(renderWorld, slot, batchId, slotInBatch,
                                          archetype, error)) {
            return false;
        }
        const std::array<float, 4> instanceIndex{
            static_cast<float>(slotInBatch), 0.0f, 0.0f, 0.0f};
        std::memcpy(propertyData.data(), instanceIndex.data(), sizeof(instanceIndex));
    } else if (!packInstanceProperties(renderWorld, batchId, slot, archetype,
                                       propertyData.data(), propertyData.size(), error)) {
        return false;
    }
    if (!m_uploads.enqueueRaw(offset, propertyData.data(), propertyData.size())) {
        return fail(error, "failed to enqueue material property data");
    }
    m_bytesWritten += propertyData.size();
    return true;
}

bool EcsBatchBuilder::enqueueZero(const BatchId batchId, const std::uint32_t slotInBatch,
                                  std::string* error) {
    const RenderBatch* batch = m_table->batch(batchId);
    const std::uint32_t stride = m_store->stride();
    if (batch == nullptr || batch->gpuAllocation.empty() || batch->gpuStride != stride ||
        slotInBatch >= batch->capacity || m_instanceData.size() != stride) {
        return fail(error, "batch has an invalid instance allocation");
    }

    std::fill(m_instanceData.begin(), m_instanceData.end(), std::byte{0});
    const std::uint64_t offset =
        batch->gpuAllocation.begin + static_cast<std::uint64_t>(slotInBatch) * stride;
    if (offset < batch->gpuAllocation.begin ||
        offset + stride > batch->gpuAllocation.end) {
        return fail(error, "batch instance allocation is out of range");
    }
    if (!m_uploads.enqueueCoalesced(offset, m_instanceData.data(), stride)) {
        return fail(error, "failed to enqueue retired instance data");
    }

    m_bytesWritten += stride;
    ++m_slotsWritten;
    return true;
}

void EcsBatchBuilder::addBatchSlot(const BatchId batchId, const std::uint32_t renderSlot) {
    if (batchId == kInvalidBatch) {
        return;
    }
    if (batchId >= m_batchSlots.size()) {
        m_batchSlots.resize(static_cast<std::size_t>(batchId) + 1);
    }
    m_batchSlots[batchId].push_back(renderSlot);
}

void EcsBatchBuilder::removeBatchSlot(const BatchId batchId, const std::uint32_t renderSlot) {
    if (batchId == kInvalidBatch || batchId >= m_batchSlots.size()) {
        return;
    }
    std::erase(m_batchSlots[batchId], renderSlot);
}

void EcsBatchBuilder::rebuildBatchBounds(const BatchId batchId,
                                         const RenderWorld& renderWorld) {
    if (m_table->batch(batchId) == nullptr) {
        return;
    }

    m_table->resetBounds(batchId);
    if (batchId >= m_batchSlots.size()) {
        return;
    }

    for (const std::uint32_t renderSlot : m_batchSlots[batchId]) {
        if (renderWorld.validSlot(renderSlot) &&
            renderWorld.batchId(renderSlot) == batchId) {
            m_table->updateBounds(batchId, renderWorld.worldBounds()[renderSlot]);
        }
    }
}

} // namespace hbg::ecs_render

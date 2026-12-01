#include "ecs_render/culling.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <limits>

namespace hbg::ecs_render {
namespace {

bool layerVisible(const BatchFilterSettings* filter, const std::uint32_t cullingLayerMask) {
    if (filter == nullptr) {
        return true;
    }
    if (filter->layer >= 32) {
        return false;
    }
    return (cullingLayerMask & (1u << filter->layer)) != 0;
}

std::uint64_t usedWord(const RenderBatch& batch, const std::uint32_t word) {
    std::uint64_t result = 0;
    const std::uint32_t begin = word * 64u;
    const std::uint32_t end = std::min(begin + 64u, batch.highWater);
    for (std::uint32_t slot = begin; slot < end; ++slot) {
        if (batch.used[slot] != 0) {
            result |= 1ull << (slot & 63u);
        }
    }
    return result;
}

} // namespace

bool CullingPipeline::computeLOD(const RenderWorld& renderWorld, const BatchTable& table,
                                 const BatchId batchId, const LODParams& params,
                                 const CullingOptions& options,
                                 const std::span<std::uint64_t> enabled,
                                 const std::span<const std::uint32_t> slotMap,
                                 float& graceDistance, std::uint64_t& instancesTested,
                                 bool& recomputed) {
    recomputed = false;
    const RenderBatch* batch = table.batch(batchId);
    if (batch == nullptr || enabled.empty()) {
        return false;
    }

    if (m_lodStates.size() <= batchId) {
        m_lodStates.resize(static_cast<std::size_t>(batchId) + 1);
    }
    LODState& state = m_lodStates[batchId];
    if (state.enabled.size() != enabled.size() || state.instanceCapacity != batch->highWater) {
        state.enabled.assign(enabled.size(), 0);
        state.lastUsed.assign(enabled.size(), 0);
        state.initialized = false;
        state.instanceCapacity = batch->highWater;
    }

    const std::uint16_t moveFixed =
        cameraMoveDistanceFixed16(options.cameraMoveDistance, params.distanceScale);
    bool usedChanged = false;
    for (std::size_t word = 0; word < enabled.size(); ++word) {
        const std::uint64_t used = usedWord(*batch, static_cast<std::uint32_t>(word));
        if ((used & ~state.lastUsed[word]) != 0) {
            usedChanged = true;
        }
        state.lastUsed[word] = used;
    }
    bool recompute = options.resetLOD || !state.initialized ||
                     options.distanceScaleChanged || usedChanged ||
                     state.forceLowLODPrevious != options.forceLowLOD ||
                     state.instanceCapacity != batch->highWater;

    if (state.initialized) {
        state.movementGraceFixed16 =
            state.movementGraceFixed16 > moveFixed
                ? static_cast<std::uint16_t>(state.movementGraceFixed16 - moveFixed)
                : 0;
        if (state.movementGraceFixed16 == 0) {
            recompute = true;
        }
    }

    if (recompute) {
        std::fill(state.enabled.begin(), state.enabled.end(), 0ull);
        float grace = std::numeric_limits<float>::max();
        instancesTested = 0;

        for (std::uint32_t slotInBatch = 0; slotInBatch < batch->highWater; ++slotInBatch) {
            if (batch->used[slotInBatch] == 0) {
                continue;
            }
            const std::uint32_t renderSlot = slotMap[slotInBatch];
            if (renderSlot == RenderWorld::kInvalidSlot) {
                continue;
            }
            ++instancesTested;

            const ecs::LODRange& rootRange = renderWorld.rootLodRanges()[renderSlot];
            const ecs::LODRange& instanceRange = renderWorld.lodRanges()[renderSlot];
            const bool selected = selectLODForInstance(
                params, renderWorld.rootLodWorldReferencePoints()[renderSlot], rootRange,
                renderWorld.lodWorldReferencePoints()[renderSlot], instanceRange,
                options.forceLowLOD != 0);
            if (selected) {
                state.enabled[slotInBatch >> 6u] |= 1ull << (slotInBatch & 63u);
            }
            grace = std::min(
                grace, lodGraceDistance(params, renderWorld.rootLodWorldReferencePoints()[renderSlot],
                                        rootRange, renderWorld.lodWorldReferencePoints()[renderSlot],
                                        instanceRange, options.forceLowLOD != 0));
        }

        state.movementGraceFixed16 = Fixed16CamDistance::fromFloatFloor(grace);
        state.forceLowLODPrevious = options.forceLowLOD;
        state.initialized = true;
        recomputed = true;
        graceDistance = Fixed16CamDistance::toFloat(state.movementGraceFixed16);
    } else {
        graceDistance = Fixed16CamDistance::toFloat(state.movementGraceFixed16);
    }

    for (std::size_t word = 0; word < enabled.size(); ++word) {
        enabled[word] = state.enabled[word] & usedWord(*batch, static_cast<std::uint32_t>(word));
    }
    return true;
}

void CullingPipeline::cullBatch(const RenderWorld& renderWorld, const BatchTable& table,
                                const CullingSplits& splits, const CullingView& view,
                                const LODParams& lodParams, ViewVisibility& visibility,
                                const CullingOptions& options, const BatchId batchId,
                                std::vector<std::uint64_t>& candidates,
                                std::vector<std::uint32_t>& slotMap, CullingStats& stats) {
    const RenderBatch* batch = table.batch(batchId);
    if (batch == nullptr || batch->highWater == 0) {
        return;
    }

    const BatchFilterSettings* filter = table.filter(batch->key.filterIndex);
    if (!layerVisible(filter, view.cullingLayerMask)) {
        return;
    }

    BatchVisibility* batchVisibility = visibility.batch(batchId);
    if (batchVisibility == nullptr) {
        return;
    }

    const std::span<std::uint8_t> splitMasks = visibility.splitMasks(batchId);
    const std::span<std::uint64_t> visibleWords = visibility.words(batchId);
    std::fill(visibleWords.begin(), visibleWords.end(), 0ull);
    std::fill(splitMasks.begin(), splitMasks.end(), std::uint8_t{0});
    batchVisibility->visibleCount = 0;
    batchVisibility->hasLOD = false;
    batchVisibility->lodGraceDistance = std::numeric_limits<float>::max();
    if (splitMasks.empty() && splits.splitCount() == 1) {
        batchVisibility->uniformSplitMask = splits.split(0).mask;
    } else {
        batchVisibility->uniformSplitMask = 0;
    }

    const std::span<const std::uint32_t> batchSlots = renderWorld.slotsForBatch(batchId);
    bool hasLOD = false;
    for (const std::uint32_t renderSlot : batchSlots) {
        if (renderWorld.validSlot(renderSlot) &&
            renderWorld.lodMasks()[renderSlot] != 0) {
            hasLOD = true;
            break;
        }
    }

    bool slotMapReady = false;
    const auto ensureSlotMap = [&]() {
        if (slotMapReady) {
            return;
        }
        slotMap.assign(batch->highWater, RenderWorld::kInvalidSlot);
        const std::span<const std::uint32_t> localSlots = renderWorld.slotInBatch();
        for (const std::uint32_t renderSlot : batchSlots) {
            if (!renderWorld.validSlot(renderSlot)) {
                continue;
            }
            const std::uint32_t localSlot = localSlots[renderSlot];
            if (localSlot < batch->highWater && batch->used[localSlot] != 0) {
                slotMap[localSlot] = renderSlot;
            }
        }
        slotMapReady = true;
    };

    candidates.assign(batchVisibility->wordCount, 0);
    if (hasLOD) {
        ensureSlotMap();
        batchVisibility->hasLOD = true;
        float grace = std::numeric_limits<float>::max();
        std::uint64_t tested = 0;
        bool recomputed = false;
        computeLOD(renderWorld, table, batchId, lodParams, options, candidates, slotMap,
                   grace, tested, recomputed);
        stats.lodInstancesTested += tested;
        if (recomputed) {
            ++stats.lodRecomputedBatches;
        } else {
            ++stats.lodReusedBatches;
        }
        batchVisibility->lodGraceDistance = grace;
    } else {
        for (std::uint32_t word = 0; word < candidates.size(); ++word) {
            candidates[word] = usedWord(*batch, word);
        }
    }

    bool anyBatchIn = false;
    bool anyBatchPartial = false;
    bool allBatchOut = true;

    const bool sphereCulling = splits.hasReceiverSpheres();
    const std::uint8_t batchSphereMask =
        sphereCulling ? splits.receiverSphereMask(batch->bounds) : 0xffu;

    for (std::size_t splitIndex = 0; splitIndex < splits.splitCount(); ++splitIndex) {
        ++stats.splitTests;
        const CullingSplitData& split = splits.split(splitIndex);
        const std::uint8_t splitBit = static_cast<std::uint8_t>(1u << (splitIndex & 7u));
        if (sphereCulling && (batchSphereMask & splitBit) == 0) {
            continue;
        }
        const IntersectResult receiverResult =
            splits.intersectReceiver(splitIndex, batch->bounds);
        if (receiverResult == IntersectResult::Out) {
            continue;
        }
        IntersectResult batchResult = splits.intersectBatch(splitIndex, batch->bounds);
        if (receiverResult == IntersectResult::Partial &&
            batchResult == IntersectResult::In) {
            batchResult = IntersectResult::Partial;
        }
        if (sphereCulling && batchResult != IntersectResult::Out) {
            batchResult = IntersectResult::Partial;
        }
        const IntersectResult effectiveBatchResult =
            !sphereCulling && !options.perInstanceCulling &&
                    batchResult == IntersectResult::Partial
                ? IntersectResult::In
                : batchResult;

        if (effectiveBatchResult == IntersectResult::In) {
            anyBatchIn = true;
            allBatchOut = false;
            for (std::size_t word = 0; word < candidates.size(); ++word) {
                const std::uint64_t candidateBits = candidates[word];
                visibleWords[word] |= candidateBits;
                std::uint64_t bits = candidateBits;
                const std::uint32_t base = static_cast<std::uint32_t>(word) * 64u;
                while (!splitMasks.empty() && bits != 0) {
                    const std::uint32_t bit = static_cast<std::uint32_t>(std::countr_zero(bits));
                    const std::uint32_t instance = base + bit;
                    if (instance < splitMasks.size()) {
                        splitMasks[instance] |= split.mask;
                    }
                    bits &= bits - 1;
                }
            }
        } else if (effectiveBatchResult == IntersectResult::Partial) {
            ensureSlotMap();
            anyBatchPartial = true;
            allBatchOut = false;

            for (std::size_t word = 0; word < candidates.size(); ++word) {
                std::uint64_t bits = candidates[word];
                const std::uint32_t base = static_cast<std::uint32_t>(word) * 64u;
                while (bits != 0) {
                    const std::uint32_t bit = static_cast<std::uint32_t>(std::countr_zero(bits));
                    const std::uint32_t instance = base + bit;
                    const std::uint32_t renderSlot =
                        instance < slotMap.size() ? slotMap[instance]
                                                  : RenderWorld::kInvalidSlot;
                    if (renderSlot != RenderWorld::kInvalidSlot) {
                        ++stats.instancesTested;
                        const Bounds& instanceBounds = renderWorld.worldBounds()[renderSlot];
                        const bool sphereVisible =
                            !sphereCulling ||
                            (splits.receiverSphereMask(instanceBounds) & splitBit) != 0;
                        if (sphereVisible &&
                            splits.intersectInstance(splitIndex, instanceBounds) !=
                                IntersectResult::Out) {
                            visibleWords[word] |= 1ull << (instance & 63u);
                            if (instance < splitMasks.size()) {
                                splitMasks[instance] |= split.mask;
                            }
                        }
                    }
                    bits &= bits - 1;
                }
            }
        }
    }

    ++stats.batches;
    if (anyBatchIn) {
        ++stats.batchesBatchIn;
    } else if (anyBatchPartial) {
        ++stats.batchesPartial;
    } else if (allBatchOut) {
        ++stats.batchesOut;
    }
    if (hasLOD) {
        ++stats.lodBatchesTested;
    }
}

void CullingPipeline::cull(const RenderWorld& renderWorld, const BatchTable& table,
                           const CullingSplits& splits, const CullingView& view,
                           const LODParams& lodParams, ViewVisibility& visibility,
                           CullingStats* stats, const CullingOptions& options) {
    const auto begin = std::chrono::steady_clock::now();
    if (stats != nullptr) {
        *stats = {};
    }

    visibility.reset(table, splits.splitCount() > 1);
    if (m_lodStates.size() < table.batchCount()) {
        m_lodStates.resize(table.batchCount());
    }

    const unsigned availableWorkers = m_executor.workerCount();
    m_scratch.resize(availableWorkers);
    for (WorkerScratch& scratch : m_scratch) {
        scratch.stats = {};
    }

    const unsigned requestedWorkers =
        options.workerCount == 0 ? availableWorkers : std::min(options.workerCount, availableWorkers);
    const unsigned batchWorkers =
        static_cast<unsigned>(std::min<std::size_t>(table.batchCount(), UINT32_MAX));
    const unsigned activeWorkers =
        table.batchCount() > 1 ? std::max(1u, std::min(requestedWorkers, batchWorkers)) : 1u;

    const auto processRange = [&](const unsigned workerIndex, const std::size_t rangeBegin,
                                  const std::size_t rangeEnd) {
        WorkerScratch& scratch = m_scratch[workerIndex];
        for (std::size_t batchIndex = rangeBegin; batchIndex < rangeEnd; ++batchIndex) {
            cullBatch(renderWorld, table, splits, view, lodParams, visibility, options,
                      static_cast<BatchId>(batchIndex), scratch.candidates, scratch.slotMap,
                      scratch.stats);
        }
    };

    if (activeWorkers <= 1) {
        processRange(0, 0, table.batchCount());
    } else {
        m_executor.parallelFor(table.batchCount(), processRange, activeWorkers);
    }

    visibility.recount();
    const auto end = std::chrono::steady_clock::now();
    if (stats != nullptr) {
        for (const WorkerScratch& scratch : m_scratch) {
            stats->batches += scratch.stats.batches;
            stats->batchesBatchIn += scratch.stats.batchesBatchIn;
            stats->batchesPartial += scratch.stats.batchesPartial;
            stats->batchesOut += scratch.stats.batchesOut;
            stats->instancesTested += scratch.stats.instancesTested;
            stats->lodBatchesTested += scratch.stats.lodBatchesTested;
            stats->lodInstancesTested += scratch.stats.lodInstancesTested;
            stats->lodRecomputedBatches += scratch.stats.lodRecomputedBatches;
            stats->lodReusedBatches += scratch.stats.lodReusedBatches;
            stats->splitTests += scratch.stats.splitTests;
        }
        stats->workers = activeWorkers;
        stats->visibleInstances = visibility.visibleCount();
        stats->cullMs = std::chrono::duration<double, std::milli>(end - begin).count();
    }
}

} // namespace hbg::ecs_render

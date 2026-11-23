#include "ecs_render/draw_command.h"

#include "ecs_render/sort.h"

#include <algorithm>
#include <bit>
#include <limits>

namespace hbg::ecs_render {
namespace {

bool settingsLess(const DrawCommandSettings& lhs, const DrawCommandSettings& rhs) {
    if (lhs.filterIndex != rhs.filterIndex) {
        return lhs.filterIndex < rhs.filterIndex;
    }
    if (lhs.flags != rhs.flags) {
        return lhs.flags < rhs.flags;
    }
    if (lhs.materialId != rhs.materialId) {
        return lhs.materialId < rhs.materialId;
    }
    if (lhs.meshId != rhs.meshId) {
        return lhs.meshId < rhs.meshId;
    }
    if (lhs.submesh != rhs.submesh) {
        return lhs.submesh < rhs.submesh;
    }
    if (lhs.splitMask != rhs.splitMask) {
        return lhs.splitMask < rhs.splitMask;
    }
    return lhs.batch < rhs.batch;
}

struct InstanceRecord {
    DrawCommandSettings settings;
    std::uint32_t instance = 0;
    std::uint32_t renderSlot = 0;
};

} // namespace

bool DrawCommandSettings::operator<(const DrawCommandSettings& other) const {
    return settingsLess(*this, other);
}

bool DrawCommandSettings::hasSortingPosition() const {
    return hasDrawCommandFlag(static_cast<DrawCommandFlags>(flags),
                              DrawCommandFlags::HasSortingPosition);
}

DrawCommandOutput generateDrawCommands(const ViewVisibility& visibility,
                                       const BatchTable& table,
                                       const RenderWorld& renderWorld) {
    DrawCommandOutput output;

    struct BinBuilder {
        DrawCommandSettings settings;
        std::vector<std::uint32_t> instances;
        std::vector<Vec3> positions;
    };

    std::vector<BinBuilder> bins;
    for (BatchId batchId = 0; batchId < static_cast<BatchId>(table.batchCount()); ++batchId) {
        const BatchVisibility* batchVisibility = visibility.batch(batchId);
        const RenderBatch* batch = table.batch(batchId);
        if (batchVisibility == nullptr || batch == nullptr || batch->highWater == 0) {
            continue;
        }

        const std::span<const std::uint64_t> words = visibility.words(batchId);
        bool anyVisible = batchVisibility->visibleCount != 0;
        for (std::size_t word = 0; !anyVisible && word < words.size(); ++word) {
            anyVisible = words[word] != 0;
        }
        if (!anyVisible) {
            continue;
        }

        std::vector<std::uint32_t> slotForBatchSlot(batch->highWater, RenderWorld::kInvalidSlot);
        const std::span<const std::uint32_t> localSlots = renderWorld.slotInBatch();
        for (const std::uint32_t renderSlot : renderWorld.slotsForBatch(batchId)) {
            if (!renderWorld.validSlot(renderSlot)) {
                continue;
            }
            const std::uint32_t localSlot = localSlots[renderSlot];
            if (localSlot < batch->highWater && batch->used[localSlot] != 0) {
                slotForBatchSlot[localSlot] = renderSlot;
            }
        }

        const BatchFilterSettings* filter = table.filter(batch->key.filterIndex);
        const std::uint32_t baseFlags =
            filter != nullptr && filter->motionMode != BatchMotionMode::Camera
                ? static_cast<std::uint32_t>(DrawCommandFlags::HasMotion)
                : 0u;

        std::vector<BinBuilder> localBins;
        for (std::uint32_t word = 0; word < words.size(); ++word) {
            std::uint64_t bits = words[word];
            const std::uint32_t base = word * 64u;
            while (bits != 0) {
                const std::uint32_t bit = static_cast<std::uint32_t>(std::countr_zero(bits));
                const std::uint32_t slotInBatch = base + bit;
                bits &= bits - 1;

                if (slotInBatch >= batch->highWater || batch->used[slotInBatch] == 0) {
                    continue;
                }
                const std::uint32_t renderSlot = slotForBatchSlot[slotInBatch];
                if (renderSlot == RenderWorld::kInvalidSlot) {
                    continue;
                }

                std::uint32_t flags = baseFlags;
                if ((renderWorld.flags()[renderSlot] &
                     static_cast<std::uint32_t>(RenderEntityFlag::DepthSorted)) != 0) {
                    flags |= static_cast<std::uint32_t>(DrawCommandFlags::HasSortingPosition);
                }

                DrawCommandSettings settings;
                settings.filterIndex = batch->key.filterIndex;
                settings.flags = flags;
                settings.materialId = batch->key.materialId;
                settings.meshId = batch->key.meshId;
                settings.submesh = batch->key.submesh;
                settings.splitMask = visibility.splitMask(batchId, slotInBatch);
                settings.batch = batchId;

                auto local = std::find_if(localBins.begin(), localBins.end(),
                                          [&](const BinBuilder& candidate) {
                                              return candidate.settings == settings;
                                          });
                if (local == localBins.end()) {
                    localBins.push_back(BinBuilder{settings, {}, {}});
                    local = localBins.end() - 1;
                }

                const std::uint64_t gpuInstance =
                    table.gpuInstanceIndex(BatchSlot{batchId, slotInBatch});
                const std::uint32_t instance = static_cast<std::uint32_t>(
                    gpuInstance != UINT64_MAX ? gpuInstance : batch->firstInstance + slotInBatch);
                local->instances.push_back(instance);
                if (settings.hasSortingPosition()) {
                    const Mat4& world = renderWorld.localToWorld()[renderSlot];
                    local->positions.emplace_back(world.values[12], world.values[13],
                                                   world.values[14]);
                }
            }
        }

        for (BinBuilder& local : localBins) {
            bins.push_back(std::move(local));
        }
    }

    std::vector<SortEntry64> sortedEntries(bins.size());
    for (std::size_t index = 0; index < bins.size(); ++index) {
        sortedEntries[index].key =
            (static_cast<std::uint64_t>(bins[index].settings.filterIndex) << 32) |
            bins[index].settings.flags;
        sortedEntries[index].value = static_cast<std::uint32_t>(index);
    }
    sortEntries64(sortedEntries, [&bins](const std::uint32_t lhs, const std::uint32_t rhs) {
        return settingsLess(bins[lhs].settings, bins[rhs].settings);
    });

    std::vector<BinBuilder> reorderedBins;
    reorderedBins.reserve(bins.size());
    for (const SortEntry64& entry : sortedEntries) {
        reorderedBins.push_back(std::move(bins[entry.value]));
    }
    bins = std::move(reorderedBins);

    for (BinBuilder& bin : bins) {
        DrawCommandBin commandBin;
        commandBin.instanceOffset = static_cast<std::uint32_t>(output.visibleInstances.size());
        commandBin.instanceCount = static_cast<std::uint32_t>(bin.instances.size());
        commandBin.drawCommandOffset = static_cast<std::uint32_t>(output.drawCommands.size());
        commandBin.hasSortingPosition = bin.settings.hasSortingPosition();

        output.visibleInstances.insert(output.visibleInstances.end(), bin.instances.begin(),
                                       bin.instances.end());
        if (commandBin.hasSortingPosition) {
            output.sortingPositions.insert(output.sortingPositions.end(), bin.positions.begin(),
                                           bin.positions.end());
        }

        const std::uint32_t maxPerCommand =
            commandBin.hasSortingPosition ? 1u : kMaxInstancesPerDrawCommand;
        std::uint32_t remaining = commandBin.instanceCount;
        std::uint32_t instanceOffset = commandBin.instanceOffset;
        std::uint32_t sortingOffset = commandBin.hasSortingPosition ? commandBin.instanceOffset : 0;
        while (remaining != 0) {
            DrawCommand command;
            command.settings = bin.settings;
            command.visibleOffset = instanceOffset;
            command.visibleCount = std::min(maxPerCommand, remaining);
            command.sortingPositionOffset = commandBin.hasSortingPosition ? sortingOffset : 0;
            output.drawCommands.push_back(command);
            instanceOffset += command.visibleCount;
            sortingOffset += command.visibleCount;
            remaining -= command.visibleCount;
        }

        output.bins.push_back(commandBin);
    }

    std::uint32_t rangeCommandStart = 0;
    std::uint32_t rangeCommandCount = 0;
    std::uint32_t rangeInstanceCount = 0;
    std::uint32_t rangeFilter = UINT32_MAX;
    bool rangeAllDepthSorted = true;

    const auto flushRange = [&]() {
        if (rangeCommandCount == 0) {
            return;
        }
        DrawCommandRange range;
        range.drawCommandsBegin = rangeCommandStart;
        range.drawCommandsCount = rangeCommandCount;
        if (rangeFilter < table.filterCount()) {
            if (const BatchFilterSettings* filter =
                    table.filter(static_cast<std::uint16_t>(rangeFilter))) {
                range.filterSettings = *filter;
            }
        }
        range.filterSettings.allDepthSorted = rangeAllDepthSorted;
        output.drawRanges.push_back(range);
        rangeCommandCount = 0;
        rangeInstanceCount = 0;
    };

    for (const DrawCommandBin& bin : output.bins) {
        const std::uint32_t commandCount =
            bin.hasSortingPosition
                ? bin.instanceCount
                : (bin.instanceCount + kMaxInstancesPerDrawCommand - 1) /
                      kMaxInstancesPerDrawCommand;
        for (std::uint32_t commandIndex = 0; commandIndex < commandCount; ++commandIndex) {
            const DrawCommand& command = output.drawCommands[bin.drawCommandOffset + commandIndex];
            const bool sameFilter = rangeFilter == command.settings.filterIndex;
            const bool tooManyCommands = rangeCommandCount + 1 > kMaxDrawCommandsPerDrawRange;
            const bool tooManyInstances =
                rangeInstanceCount + command.visibleCount > kMaxInstancesPerDrawRange;

            if (rangeCommandCount != 0 && (!sameFilter || tooManyCommands || tooManyInstances)) {
                flushRange();
            }
            if (rangeCommandCount == 0) {
                rangeCommandStart = bin.drawCommandOffset + commandIndex;
                rangeFilter = command.settings.filterIndex;
                rangeAllDepthSorted = true;
            }

            ++rangeCommandCount;
            rangeInstanceCount += command.visibleCount;
            rangeAllDepthSorted &= command.settings.hasSortingPosition();
        }
    }
    flushRange();

    return output;
}

} // namespace hbg::ecs_render

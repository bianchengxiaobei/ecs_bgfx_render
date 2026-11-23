#pragma once

#include "ecs_render/batch_key.h"

#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace hbg::ecs_render {

class BatchTable;

struct BatchVisibility {
    BatchId batch = kInvalidBatch;
    std::uint32_t firstWord = 0;
    std::uint32_t wordCount = 0;
    std::uint32_t splitMaskOffset = 0;
    std::uint32_t instanceCapacity = 0;
    std::uint32_t visibleCount = 0;
    float lodGraceDistance = std::numeric_limits<float>::max();
    std::uint8_t forceLowLODPrevious = 0;
    std::uint8_t uniformSplitMask = 0;
    bool hasLOD = false;
};

class ViewVisibility {
public:
    void reset(const BatchTable& table, bool perInstanceSplitMasks = true);
    void clear();

    bool usesPerInstanceSplitMasks() const noexcept { return m_perInstanceSplitMasks; }

    bool validBatch(BatchId batch) const noexcept {
        return batch < m_batches.size() && m_batches[batch].batch != kInvalidBatch;
    }

    const BatchVisibility* batch(BatchId id) const noexcept {
        return validBatch(id) ? &m_batches[id] : nullptr;
    }

    BatchVisibility* batch(BatchId id) noexcept {
        return validBatch(id) ? &m_batches[id] : nullptr;
    }

    std::span<const BatchVisibility> batches() const noexcept { return m_batches; }

    std::span<std::uint64_t> words(BatchId batch) noexcept;
    std::span<const std::uint64_t> words(BatchId batch) const noexcept;
    std::span<std::uint8_t> splitMasks(BatchId batch) noexcept;
    std::span<const std::uint8_t> splitMasks(BatchId batch) const noexcept;
    std::uint8_t splitMask(BatchId batch, std::uint32_t instance) const noexcept;

    bool visible(BatchId batch, std::uint32_t instance) const noexcept;
    void setVisible(BatchId batch, std::uint32_t instance, bool visible) noexcept;
    void clearVisible(BatchId batch) noexcept;
    void clearSplitMasks(BatchId batch) noexcept;

    std::uint32_t visibleCount() const noexcept { return m_visibleCount; }
    void recount() noexcept;

private:
    std::vector<BatchVisibility> m_batches;
    std::vector<std::uint64_t> m_words;
    std::vector<std::uint8_t> m_splitMasks;
    std::uint32_t m_visibleCount = 0;
    bool m_perInstanceSplitMasks = true;
};

} // namespace hbg::ecs_render

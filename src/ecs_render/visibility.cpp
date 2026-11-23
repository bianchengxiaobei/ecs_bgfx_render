#include "ecs_render/visibility.h"

#include "ecs_render/batch_table.h"

#include <algorithm>
#include <bit>

namespace hbg::ecs_render {

void ViewVisibility::reset(const BatchTable& table, const bool perInstanceSplitMasks) {
    m_batches.assign(table.batchCount(), BatchVisibility{});
    m_words.clear();
    m_splitMasks.clear();
    m_visibleCount = 0;
    m_perInstanceSplitMasks = perInstanceSplitMasks;

    for (BatchId id = 0; id < static_cast<BatchId>(table.batchCount()); ++id) {
        const RenderBatch* renderBatch = table.batch(id);
        if (renderBatch == nullptr) {
            continue;
        }

        BatchVisibility& visibility = m_batches[id];
        visibility.batch = id;
        visibility.instanceCapacity = renderBatch->highWater;
        visibility.wordCount = (renderBatch->highWater + 63u) / 64u;
        visibility.firstWord = static_cast<std::uint32_t>(m_words.size());
        visibility.splitMaskOffset = static_cast<std::uint32_t>(m_splitMasks.size());

        m_words.resize(m_words.size() + visibility.wordCount, 0);
        if (m_perInstanceSplitMasks) {
            m_splitMasks.resize(m_splitMasks.size() + renderBatch->highWater, 0);
        }
    }
}

void ViewVisibility::clear() {
    m_batches.clear();
    m_words.clear();
    m_splitMasks.clear();
    m_visibleCount = 0;
    m_perInstanceSplitMasks = true;
}

std::span<std::uint64_t> ViewVisibility::words(const BatchId batch) noexcept {
    if (!validBatch(batch)) {
        return {};
    }
    const BatchVisibility& visibility = m_batches[batch];
    return std::span<std::uint64_t>(m_words.data() + visibility.firstWord,
                                    visibility.wordCount);
}

std::span<const std::uint64_t> ViewVisibility::words(const BatchId batch) const noexcept {
    if (!validBatch(batch)) {
        return {};
    }
    const BatchVisibility& visibility = m_batches[batch];
    return std::span<const std::uint64_t>(m_words.data() + visibility.firstWord,
                                          visibility.wordCount);
}

std::span<std::uint8_t> ViewVisibility::splitMasks(const BatchId batch) noexcept {
    if (!validBatch(batch) || !m_perInstanceSplitMasks) {
        return {};
    }
    const BatchVisibility& visibility = m_batches[batch];
    return std::span<std::uint8_t>(m_splitMasks.data() + visibility.splitMaskOffset,
                                   visibility.instanceCapacity);
}

std::span<const std::uint8_t> ViewVisibility::splitMasks(const BatchId batch) const noexcept {
    if (!validBatch(batch) || !m_perInstanceSplitMasks) {
        return {};
    }
    const BatchVisibility& visibility = m_batches[batch];
    return std::span<const std::uint8_t>(m_splitMasks.data() + visibility.splitMaskOffset,
                                         visibility.instanceCapacity);
}

std::uint8_t ViewVisibility::splitMask(const BatchId batch,
                                       const std::uint32_t instance) const noexcept {
    if (!validBatch(batch)) {
        return 0;
    }
    const BatchVisibility& visibility = m_batches[batch];
    if (!m_perInstanceSplitMasks) {
        return visibility.uniformSplitMask;
    }
    if (instance >= visibility.instanceCapacity) {
        return 0;
    }
    return m_splitMasks[visibility.splitMaskOffset + instance];
}

bool ViewVisibility::visible(const BatchId batch, const std::uint32_t instance) const noexcept {
    if (!validBatch(batch)) {
        return false;
    }
    const BatchVisibility& visibility = m_batches[batch];
    const std::uint32_t word = instance >> 6u;
    if (word >= visibility.wordCount) {
        return false;
    }
    return (m_words[visibility.firstWord + word] & (1ull << (instance & 63u))) != 0;
}

void ViewVisibility::setVisible(const BatchId batch, const std::uint32_t instance,
                                const bool visible) noexcept {
    if (!validBatch(batch)) {
        return;
    }
    BatchVisibility& visibility = m_batches[batch];
    const std::uint32_t word = instance >> 6u;
    if (word >= visibility.wordCount) {
        return;
    }

    std::uint64_t& value = m_words[visibility.firstWord + word];
    const std::uint64_t mask = 1ull << (instance & 63u);
    const bool wasVisible = (value & mask) != 0;
    if (visible) {
        value |= mask;
        if (!wasVisible) {
            ++visibility.visibleCount;
            ++m_visibleCount;
        }
    } else {
        value &= ~mask;
        if (wasVisible) {
            --visibility.visibleCount;
            --m_visibleCount;
        }
    }
}

void ViewVisibility::clearVisible(const BatchId batch) noexcept {
    if (!validBatch(batch)) {
        return;
    }
    BatchVisibility& visibility = m_batches[batch];
    m_visibleCount -= visibility.visibleCount;
    visibility.visibleCount = 0;
    std::fill_n(m_words.begin() + visibility.firstWord, visibility.wordCount, 0ull);
}

void ViewVisibility::clearSplitMasks(const BatchId batch) noexcept {
    if (!validBatch(batch)) {
        return;
    }
    BatchVisibility& visibility = m_batches[batch];
    visibility.uniformSplitMask = 0;
    if (!m_perInstanceSplitMasks) {
        return;
    }
    std::fill_n(m_splitMasks.begin() + visibility.splitMaskOffset,
                visibility.instanceCapacity, std::uint8_t{0});
}

void ViewVisibility::recount() noexcept {
    m_visibleCount = 0;
    for (BatchVisibility& visibility : m_batches) {
        if (visibility.batch == kInvalidBatch) {
            continue;
        }

        std::uint32_t count = 0;
        for (std::uint32_t word = 0; word < visibility.wordCount; ++word) {
            count += static_cast<std::uint32_t>(
                std::popcount(m_words[visibility.firstWord + word]));
        }
        visibility.visibleCount = count;
        m_visibleCount += count;
    }
}

} // namespace hbg::ecs_render

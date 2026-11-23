#include "ecs_render/upload.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace hbg::ecs_render {
namespace {

constexpr std::size_t kRetainedStagingBytes = 8u << 20;
constexpr std::size_t kRetainedRangeCount = 1u << 16;

} // namespace

UploadQueue::UploadQueue(InstanceStore& store, const std::uint32_t framesInFlight)
    : m_store(store), m_framesInFlight(std::max(1u, framesInFlight)) {}

bool UploadQueue::enqueue(const std::uint64_t offset, const void* data,
                          const std::uint64_t size) {
    return enqueueInternal(offset, data, size, false, false);
}

bool UploadQueue::enqueueRaw(const std::uint64_t offset, const void* data,
                             const std::uint64_t size) {
    return enqueueInternal(offset, data, size, true, false);
}

bool UploadQueue::enqueueCoalesced(const std::uint64_t offset, const void* data,
                                   const std::uint64_t size) {
    return enqueueInternal(offset, data, size, false, true);
}

bool UploadQueue::enqueueInternal(const std::uint64_t offset, const void* data,
                                  const std::uint64_t size, const bool raw,
                                  const bool coalesce) {
    if (!m_store.initialized() || size == 0) {
        return size == 0;
    }
    if (data == nullptr) {
        return false;
    }

    const std::uint64_t alignment = raw ? 4 : m_store.stride();
    if (offset % alignment != 0 || size % alignment != 0 ||
        offset > m_store.capacity() || size > m_store.capacity() - offset ||
        offset > std::numeric_limits<std::uint32_t>::max() ||
        size > std::numeric_limits<std::uint32_t>::max()) {
        return false;
    }

    const auto* bytes = static_cast<const std::byte*>(data);
    if (coalesce && !m_ranges.empty()) {
        PendingRange& previous = m_ranges.back();
        if (previous.raw == raw && previous.offset + previous.size == offset &&
            previous.size <= std::numeric_limits<std::uint64_t>::max() - size) {
            m_staging.insert(m_staging.end(), bytes, bytes + static_cast<std::size_t>(size));
            previous.size += size;
            m_pendingBytes += size;
            return true;
        }
    }
    const std::uint64_t dataOffset = m_staging.size();
    m_staging.insert(m_staging.end(), bytes, bytes + static_cast<std::size_t>(size));
    m_ranges.push_back(PendingRange{offset, size, dataOffset, raw});
    m_pendingBytes += size;
    return true;
}

bool UploadQueue::flush() {
    if (m_ranges.empty()) {
        return true;
    }

    std::sort(m_ranges.begin(), m_ranges.end(),
              [](const PendingRange& lhs, const PendingRange& rhs) { return lhs.offset < rhs.offset; });

    std::vector<PendingRange> merged;
    merged.reserve(m_ranges.size());
    for (const PendingRange& range : m_ranges) {
        if (!merged.empty()) {
            PendingRange& previous = merged.back();
            const std::uint64_t previousEnd = previous.offset + previous.size;
            if (range.offset < previousEnd) {
                return false;
            }
            if (range.raw == previous.raw && range.offset == previousEnd &&
                range.dataOffset == previous.dataOffset + previous.size &&
                previous.size <= std::numeric_limits<std::uint32_t>::max() - range.size) {
                previous.size += range.size;
                continue;
            }
        }
        merged.push_back(range);
    }

    for (const PendingRange& range : merged) {
        const void* source = m_staging.data() + static_cast<std::size_t>(range.dataOffset);
        const bool written = range.raw ? m_store.writeBytes(range.offset, source, range.size)
                                       : m_store.write(range.offset, source, range.size);
        if (!written) {
            clearPending();
            return false;
        }
    }

    InFlightFrame completed;
    completed.frame = m_frame;
    completed.bytes = m_pendingBytes;
    m_ranges.clear();
    m_staging.clear();
    if (m_staging.capacity() > kRetainedStagingBytes) {
        std::vector<std::byte>().swap(m_staging);
    }
    if (m_ranges.capacity() > kRetainedRangeCount) {
        std::vector<PendingRange>().swap(m_ranges);
    }

    m_inFlightBytes += completed.bytes;
    m_uploadedBytes += completed.bytes;
    m_uploadedRanges += merged.size();
    m_maxFrameBytes = std::max(m_maxFrameBytes, completed.bytes);
    m_pendingBytes = 0;
    m_inFlight.push_back(std::move(completed));
    return true;
}

void UploadQueue::endFrame() {
    ++m_frame;

    for (auto iterator = m_inFlight.begin(); iterator != m_inFlight.end();) {
        if (m_frame >= iterator->frame + m_framesInFlight) {
            m_inFlightBytes -= iterator->bytes;
            iterator = m_inFlight.erase(iterator);
        } else {
            ++iterator;
        }
    }
}

void UploadQueue::reset() {
    clearPending();
    m_inFlight.clear();
    m_frame = 0;
    m_inFlightBytes = 0;
    m_uploadedBytes = 0;
    m_uploadedRanges = 0;
    m_maxFrameBytes = 0;
}

UploadStats UploadQueue::stats() const noexcept {
    UploadStats result;
    result.frame = m_frame;
    result.pendingBytes = m_pendingBytes;
    result.pendingRanges = m_ranges.size();
    result.inFlightBytes = m_inFlightBytes;
    result.inFlightFrames = m_inFlight.size();
    result.uploadedBytes = m_uploadedBytes;
    result.uploadedRanges = m_uploadedRanges;
    result.maxFrameBytes = m_maxFrameBytes;
    return result;
}

void UploadQueue::clearPending() {
    m_ranges.clear();
    m_staging.clear();
    m_pendingBytes = 0;
}

} // namespace hbg::ecs_render

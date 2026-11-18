#include "ecs_render/upload.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace hbg::ecs_render {

UploadQueue::UploadQueue(InstanceStore& store, const std::uint32_t framesInFlight)
    : m_store(store), m_framesInFlight(std::max(1u, framesInFlight)) {}

bool UploadQueue::enqueue(const std::uint64_t offset, const void* data, const std::uint64_t size) {
    if (!m_store.initialized() || size == 0) {
        return size == 0;
    }
    if (data == nullptr) {
        return false;
    }

    const std::uint64_t stride = m_store.stride();
    if (offset % stride != 0 || size % stride != 0 ||
        offset > m_store.capacity() || size > m_store.capacity() - offset ||
        offset > std::numeric_limits<std::uint32_t>::max() ||
        size > std::numeric_limits<std::uint32_t>::max()) {
        return false;
    }

    const std::uint64_t dataOffset = m_staging.size();
    const auto* bytes = static_cast<const std::byte*>(data);
    m_staging.insert(m_staging.end(), bytes, bytes + static_cast<std::size_t>(size));
    m_ranges.push_back(PendingRange{offset, size, dataOffset});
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
            if (range.offset == previousEnd && range.dataOffset == previous.dataOffset + previous.size &&
                previous.size <= std::numeric_limits<std::uint32_t>::max() - range.size) {
                previous.size += range.size;
                continue;
            }
        }
        merged.push_back(range);
    }

    for (const PendingRange& range : merged) {
        if (!m_store.write(range.offset, m_staging.data() + static_cast<std::size_t>(range.dataOffset),
                           range.size)) {
            clearPending();
            return false;
        }
    }

    InFlightFrame completed;
    completed.frame = m_frame;
    completed.bytes = m_pendingBytes;
    completed.ranges = std::move(m_ranges);
    completed.staging = std::move(m_staging);
    m_ranges.clear();
    m_staging.clear();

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

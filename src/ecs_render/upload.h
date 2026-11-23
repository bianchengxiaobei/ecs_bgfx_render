#pragma once

#include "ecs_render/instance_store.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace hbg::ecs_render {

struct UploadStats {
    std::uint64_t frame = 0;
    std::uint64_t pendingBytes = 0;
    std::uint64_t pendingRanges = 0;
    std::uint64_t inFlightBytes = 0;
    std::uint64_t inFlightFrames = 0;
    std::uint64_t uploadedBytes = 0;
    std::uint64_t uploadedRanges = 0;
    std::uint64_t maxFrameBytes = 0;
};

class UploadQueue {
public:
    explicit UploadQueue(InstanceStore& store, std::uint32_t framesInFlight = 3);

    UploadQueue(const UploadQueue&) = delete;
    UploadQueue& operator=(const UploadQueue&) = delete;
    UploadQueue(UploadQueue&&) = delete;
    UploadQueue& operator=(UploadQueue&&) = delete;

    bool enqueue(std::uint64_t offset, const void* data, std::uint64_t size);
    bool enqueueRaw(std::uint64_t offset, const void* data, std::uint64_t size);
    bool enqueueCoalesced(std::uint64_t offset, const void* data, std::uint64_t size);
    bool enqueue(GpuAllocation allocation, const void* data, std::uint64_t size) {
        return enqueue(allocation.begin, data, size);
    }
    bool flush();
    void endFrame();
    void reset();

    InstanceStore& store() noexcept { return m_store; }
    const InstanceStore& store() const noexcept { return m_store; }
    std::uint64_t frame() const noexcept { return m_frame; }
    std::uint32_t framesInFlight() const noexcept { return m_framesInFlight; }
    UploadStats stats() const noexcept;

private:
    struct PendingRange {
        std::uint64_t offset = 0;
        std::uint64_t size = 0;
        std::uint64_t dataOffset = 0;
        bool raw = false;
    };

    struct InFlightFrame {
        std::uint64_t frame = 0;
        std::uint64_t bytes = 0;
    };

    bool enqueueInternal(std::uint64_t offset, const void* data, std::uint64_t size, bool raw,
                         bool coalesce);
    void clearPending();

    InstanceStore& m_store;
    std::uint32_t m_framesInFlight = 3;
    std::uint64_t m_frame = 0;
    std::uint64_t m_pendingBytes = 0;
    std::uint64_t m_inFlightBytes = 0;
    std::uint64_t m_uploadedBytes = 0;
    std::uint64_t m_uploadedRanges = 0;
    std::uint64_t m_maxFrameBytes = 0;
    std::vector<PendingRange> m_ranges;
    std::vector<std::byte> m_staging;
    std::vector<InFlightFrame> m_inFlight;
};

} // namespace hbg::ecs_render

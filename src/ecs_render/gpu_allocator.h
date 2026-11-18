#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace hbg::ecs_render {

struct GpuAllocation {
    std::uint64_t begin = 0;
    std::uint64_t end = 0;

    static GpuAllocation ofSize(std::uint64_t begin, std::uint64_t size) {
        return GpuAllocation{begin, begin + size};
    }

    std::uint64_t length() const noexcept { return end - begin; }
    bool empty() const noexcept { return length() == 0; }

    bool operator==(const GpuAllocation&) const = default;
};

class GpuAllocator {
public:
    explicit GpuAllocator(std::uint64_t size = 0, std::uint32_t minimumAlignment = 16);

    void clear();
    bool resize(std::uint64_t newSize);

    GpuAllocation allocate(std::uint64_t size, std::uint32_t alignment = 1);
    void release(GpuAllocation allocation);

    std::uint64_t size() const noexcept { return m_size; }
    std::uint64_t freeSpace() const noexcept { return m_free; }
    std::uint64_t usedSpace() const noexcept { return m_size - m_free; }
    std::uint64_t onePastHighestUsedAddress() const noexcept;
    std::uint64_t freeBlockCount() const noexcept { return m_freeEndpoints.size() / 2; }
    std::uint32_t minimumAlignment() const noexcept {
        return static_cast<std::uint32_t>(1ull << m_minimumAlignmentLog2);
    }

    bool empty() const noexcept { return m_free == m_size; }
    bool full() const noexcept { return m_free == 0; }
    bool validate() const;

private:
    struct SizeBin {
        std::uint64_t sizeClass = 0;
        std::int32_t blocksId = -1;

        static SizeBin forAllocation(std::uint64_t size, std::uint32_t alignment);
        static SizeBin forBlock(const GpuAllocation& block);

        std::uint64_t size() const noexcept { return sizeClass >> kAlignmentBits; }
        int alignmentLog2() const noexcept {
            return static_cast<int>(sizeClass & kMaxAlignmentLog2);
        }
        std::uint64_t alignment() const noexcept {
            return 1ull << alignmentLog2();
        }

        bool hasCompatibleAlignment(const SizeBin& required) const noexcept {
            return alignmentLog2() >= required.alignmentLog2();
        }

        bool operator<(const SizeBin& rhs) const noexcept { return sizeClass < rhs.sizeClass; }
        bool operator==(const SizeBin& rhs) const noexcept { return sizeClass == rhs.sizeClass; }
    };

    static constexpr int kMaxAlignmentLog2 = 0x3f;
    static constexpr int kAlignmentBits = 6;

    static int alignmentLog2For(std::uint32_t alignment) noexcept;
    static std::uint64_t nextAligned(std::uint64_t offset, int alignmentLog2) noexcept;

    std::size_t findSmallestSufficientBin(const SizeBin& needle) const;
    std::size_t addNewBin(SizeBin bin, std::size_t index);
    void removeBinIfEmpty(SizeBin bin, std::size_t index);
    bool canFitAllocation(const SizeBin& allocation, const SizeBin& bin) const;
    GpuAllocation popBlockFromBin(const SizeBin& bin, std::size_t index);
    GpuAllocation cutAllocationFromBlock(const SizeBin& allocation, GpuAllocation block);
    bool overlapsFreeBlock(const GpuAllocation& block) const;
    void removeEndpoints(const GpuAllocation& block);
    void removeFreeBlock(const GpuAllocation& block);
    GpuAllocation coalesce(GpuAllocation block, std::uint64_t endpoint);
    GpuAllocation coalesce(GpuAllocation block);

    std::vector<SizeBin> m_sizeBins;
    std::vector<std::vector<GpuAllocation>> m_blocks;
    std::vector<std::int32_t> m_blockFreeIds;
    std::unordered_map<std::uint64_t, std::uint64_t> m_freeEndpoints;
    std::uint64_t m_size = 0;
    std::uint64_t m_free = 0;
    int m_minimumAlignmentLog2 = 0;
};

} // namespace hbg::ecs_render

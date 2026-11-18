#include "ecs_render/gpu_allocator.h"

#include <algorithm>
#include <bit>
#include <cstddef>

namespace hbg::ecs_render {

GpuAllocator::GpuAllocator(const std::uint64_t size, std::uint32_t minimumAlignment) {
    if (minimumAlignment == 0) {
        minimumAlignment = 1;
    }
    if (!std::has_single_bit(minimumAlignment)) {
        minimumAlignment = std::bit_ceil(minimumAlignment);
    }

    m_minimumAlignmentLog2 = std::countr_zero(minimumAlignment);
    resize(size);
}

void GpuAllocator::clear() {
    const std::uint64_t currentSize = m_size;
    m_sizeBins.clear();
    m_blocks.clear();
    m_blockFreeIds.clear();
    m_freeEndpoints.clear();
    m_size = 0;
    m_free = 0;
    resize(currentSize);
}

bool GpuAllocator::resize(const std::uint64_t newSize) {
    if (newSize == m_size) {
        return true;
    }
    if (newSize < m_size) {
        return false;
    }

    const std::uint64_t increase = newSize - m_size;
    release(GpuAllocation::ofSize(m_size, increase));
    m_size = newSize;
    return true;
}

GpuAllocation GpuAllocator::allocate(std::uint64_t size, std::uint32_t alignment) {
    if (size == 0) {
        return {};
    }

    size = nextAligned(size, m_minimumAlignmentLog2);
    alignment = std::max(alignment, minimumAlignment());
    alignment = std::bit_ceil(alignment);

    const SizeBin allocationBin = SizeBin::forAllocation(size, alignment);
    std::size_t index = findSmallestSufficientBin(allocationBin);
    while (index < m_sizeBins.size()) {
        const SizeBin bin = m_sizeBins[index];
        if (canFitAllocation(allocationBin, bin)) {
            const GpuAllocation block = popBlockFromBin(bin, index);
            return cutAllocationFromBlock(allocationBin, block);
        }
        ++index;
    }

    return {};
}

void GpuAllocator::release(const GpuAllocation allocation) {
    if (allocation.empty()) {
        return;
    }
    if (overlapsFreeBlock(allocation)) {
        return;
    }

    GpuAllocation block = coalesce(allocation);
    const SizeBin bin = SizeBin::forBlock(block);
    std::size_t index = findSmallestSufficientBin(bin);
    if (index >= m_sizeBins.size() || !(m_sizeBins[index] == bin)) {
        index = addNewBin(bin, index);
    }

    m_blocks[static_cast<std::size_t>(m_sizeBins[index].blocksId)].push_back(block);
    m_free += block.length();
    m_freeEndpoints[block.begin] = block.end;
    m_freeEndpoints[block.end] = block.begin;
}

std::uint64_t GpuAllocator::onePastHighestUsedAddress() const noexcept {
    const auto it = m_freeEndpoints.find(m_size);
    return it == m_freeEndpoints.end() ? m_size : it->second;
}

bool GpuAllocator::validate() const {
    if (m_free > m_size) {
        return false;
    }

    std::uint64_t totalFree = 0;
    std::uint64_t totalBlocks = 0;
    std::uint64_t nonEmptyLists = 0;

    for (const SizeBin& bin : m_sizeBins) {
        if (bin.blocksId < 0 ||
            static_cast<std::size_t>(bin.blocksId) >= m_blocks.size()) {
            return false;
        }
        const auto& blocks = m_blocks[static_cast<std::size_t>(bin.blocksId)];
        if (blocks.empty()) {
            return false;
        }
        ++nonEmptyLists;

        for (const GpuAllocation& block : blocks) {
            if (block.begin > block.end || block.end > m_size) {
                return false;
            }
            if (SizeBin::forBlock(block) != bin) {
                return false;
            }
            const auto beginIt = m_freeEndpoints.find(block.begin);
            const auto endIt = m_freeEndpoints.find(block.end);
            if (beginIt == m_freeEndpoints.end() || beginIt->second != block.end) {
                return false;
            }
            if (endIt == m_freeEndpoints.end() || endIt->second != block.begin) {
                return false;
            }
            totalFree += block.length();
            ++totalBlocks;
        }
    }

    if (totalFree != m_free || m_freeEndpoints.size() != totalBlocks * 2) {
        return false;
    }
    if (nonEmptyLists != m_sizeBins.size()) {
        return false;
    }
    if (m_blocks.size() != nonEmptyLists + m_blockFreeIds.size()) {
        return false;
    }

    for (const std::int32_t id : m_blockFreeIds) {
        if (id < 0 || static_cast<std::size_t>(id) >= m_blocks.size()) {
            return false;
        }
        if (!m_blocks[static_cast<std::size_t>(id)].empty()) {
            return false;
        }
    }

    return true;
}

GpuAllocator::SizeBin GpuAllocator::SizeBin::forAllocation(const std::uint64_t size,
                                                           const std::uint32_t alignment) {
    SizeBin bin;
    bin.sizeClass = (size << kAlignmentBits) |
                    static_cast<std::uint64_t>(alignmentLog2For(alignment));
    return bin;
}

GpuAllocator::SizeBin GpuAllocator::SizeBin::forBlock(const GpuAllocation& block) {
    SizeBin bin;
    const int log2 = block.begin == 0
                         ? kMaxAlignmentLog2
                         : std::min(kMaxAlignmentLog2,
                                    std::countr_zero(block.begin));
    bin.sizeClass = (block.length() << kAlignmentBits) |
                    static_cast<std::uint64_t>(log2);
    return bin;
}

int GpuAllocator::alignmentLog2For(const std::uint32_t alignment) noexcept {
    if (alignment == 0) {
        return 0;
    }
    return std::min(kMaxAlignmentLog2, std::countr_zero(alignment));
}

std::uint64_t GpuAllocator::nextAligned(const std::uint64_t offset,
                                        const int alignmentLog2) noexcept {
    if (alignmentLog2 <= 0) {
        return offset;
    }

    const std::uint64_t mask = (1ull << alignmentLog2) - 1;
    return (offset + mask) & ~mask;
}

std::size_t GpuAllocator::findSmallestSufficientBin(const SizeBin& needle) const {
    if (m_sizeBins.empty()) {
        return 0;
    }

    std::size_t lo = 0;
    std::size_t hi = m_sizeBins.size();

    for (;;) {
        const std::size_t d2 = (hi - lo) / 2;
        if (d2 == 0) {
            return needle < m_sizeBins[lo] || needle == m_sizeBins[lo] ? lo : lo + 1;
        }

        const std::size_t probe = lo + d2;
        if (needle < m_sizeBins[probe]) {
            hi = probe;
        } else if (m_sizeBins[probe] < needle) {
            lo = probe;
        } else {
            return probe;
        }
    }
}

std::size_t GpuAllocator::addNewBin(const SizeBin bin, const std::size_t index) {
    std::int32_t blocksId = -1;
    if (m_blockFreeIds.empty()) {
        blocksId = static_cast<std::int32_t>(m_blocks.size());
        m_blocks.emplace_back();
    } else {
        blocksId = m_blockFreeIds.back();
        m_blockFreeIds.pop_back();
    }

    SizeBin inserted = bin;
    inserted.blocksId = blocksId;
    m_sizeBins.insert(m_sizeBins.begin() + static_cast<std::ptrdiff_t>(index), inserted);
    return index;
}

void GpuAllocator::removeBinIfEmpty(const SizeBin bin, const std::size_t index) {
    if (!m_blocks[static_cast<std::size_t>(bin.blocksId)].empty()) {
        return;
    }

    m_sizeBins.erase(m_sizeBins.begin() + static_cast<std::ptrdiff_t>(index));
    m_blockFreeIds.push_back(bin.blocksId);
}

bool GpuAllocator::canFitAllocation(const SizeBin& allocation, const SizeBin& bin) const {
    if (m_blocks[static_cast<std::size_t>(bin.blocksId)].empty()) {
        return false;
    }
    if (bin.hasCompatibleAlignment(allocation)) {
        return true;
    }
    return bin.size() >= allocation.size() + allocation.alignment();
}

GpuAllocation GpuAllocator::popBlockFromBin(const SizeBin& bin, const std::size_t index) {
    auto& blocks = m_blocks[static_cast<std::size_t>(bin.blocksId)];
    GpuAllocation block = blocks.back();
    blocks.pop_back();
    removeEndpoints(block);
    m_free -= block.length();
    removeBinIfEmpty(bin, index);
    return block;
}

GpuAllocation GpuAllocator::cutAllocationFromBlock(const SizeBin& allocation,
                                                   const GpuAllocation block) {
    if (allocation.size() == block.length()) {
        return block;
    }

    const std::uint64_t alignedBegin = nextAligned(block.begin, allocation.alignmentLog2());
    const std::uint64_t alignedEnd = alignedBegin + allocation.size();

    if (alignedBegin > block.begin) {
        release(GpuAllocation{block.begin, alignedBegin});
    }
    if (alignedEnd < block.end) {
        release(GpuAllocation{alignedEnd, block.end});
    }

    return GpuAllocation{alignedBegin, alignedEnd};
}

bool GpuAllocator::overlapsFreeBlock(const GpuAllocation& allocation) const {
    for (const auto& blocks : m_blocks) {
        for (const GpuAllocation& free : blocks) {
            if (allocation.begin < free.end && free.begin < allocation.end) {
                return true;
            }
        }
    }
    return false;
}
void GpuAllocator::removeEndpoints(const GpuAllocation& block) {
    m_freeEndpoints.erase(block.begin);
    m_freeEndpoints.erase(block.end);
}

void GpuAllocator::removeFreeBlock(const GpuAllocation& block) {

    removeEndpoints(block);

    const SizeBin bin = SizeBin::forBlock(block);
    const std::size_t index = findSmallestSufficientBin(bin);

    if (index >= m_sizeBins.size() || !(m_sizeBins[index] == bin)) {
        return;
    }

    auto& blocks = m_blocks[static_cast<std::size_t>(m_sizeBins[index].blocksId)];

    const auto it = std::find(blocks.begin(), blocks.end(), block);
    if (it == blocks.end()) {
        return;
    }

    *it = blocks.back();
    blocks.pop_back();
    m_free -= block.length();
    removeBinIfEmpty(m_sizeBins[index], index);
}

GpuAllocation GpuAllocator::coalesce(const GpuAllocation block, const std::uint64_t endpoint) {
    const auto it = m_freeEndpoints.find(endpoint);
    if (it == m_freeEndpoints.end()) {
        return block;
    }

    const std::uint64_t otherEnd = it->second;
    if (endpoint == block.begin) {
        const GpuAllocation other{otherEnd, block.begin};
        removeFreeBlock(other);
        return GpuAllocation{other.begin, block.end};
    }

    const GpuAllocation other{block.end, otherEnd};
    removeFreeBlock(other);
    return GpuAllocation{block.begin, other.end};
}

GpuAllocation GpuAllocator::coalesce(const GpuAllocation block) {
    const GpuAllocation left = coalesce(block, block.begin);
    return coalesce(left, left.end);
}

} // namespace hbg::ecs_render

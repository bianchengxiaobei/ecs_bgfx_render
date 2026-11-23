#include "ecs_render/sort.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <thread>
#include <vector>

namespace hbg::ecs_render {
namespace {

constexpr std::size_t kParallelSortThreshold = 4096;
constexpr std::size_t kRadixSortThreshold = 16384;
constexpr unsigned kDefaultSlices = 4;
constexpr unsigned kRadixBits = 8;
constexpr unsigned kRadixBuckets = 1u << kRadixBits;
constexpr unsigned kRadixPasses = 8;

template <typename Function>
void runWorkers(const std::size_t count, Function&& function) {
    std::vector<std::thread> workers;
    workers.reserve(count);
    try {
        for (std::size_t worker = 0; worker < count; ++worker) {
            workers.emplace_back([&function, worker]() { function(worker); });
        }
    } catch (...) {
        for (std::thread& worker : workers) {
            if (worker.joinable()) {
                worker.join();
            }
        }
        throw;
    }
    for (std::thread& worker : workers) {
        if (worker.joinable()) {
            worker.join();
        }
    }
}

bool entryLess(const SortEntry64& lhs, const SortEntry64& rhs, const SortTieBreaker& tieBreaker) {
    if (lhs.key != rhs.key) {
        return lhs.key < rhs.key;
    }
    if (tieBreaker) {
        if (tieBreaker(lhs.value, rhs.value)) {
            return true;
        }
        if (tieBreaker(rhs.value, lhs.value)) {
            return false;
        }
    }
    return lhs.value < rhs.value;
}

void sortRange(std::span<SortEntry64> entries, const std::size_t begin, const std::size_t end,
               const SortTieBreaker& tieBreaker) {
    std::sort(entries.begin() + static_cast<std::ptrdiff_t>(begin),
              entries.begin() + static_cast<std::ptrdiff_t>(end),
              [&](const SortEntry64& lhs, const SortEntry64& rhs) {
                  return entryLess(lhs, rhs, tieBreaker);
              });
}

void sortTieGroups(std::span<SortEntry64> entries, const SortTieBreaker& tieBreaker) {
    std::size_t begin = 0;
    while (begin < entries.size()) {
        std::size_t end = begin + 1;
        while (end < entries.size() && entries[end].key == entries[begin].key) {
            ++end;
        }
        if (end - begin > 1) {
            sortRange(entries, begin, end, tieBreaker);
        }
        begin = end;
    }
}

void radixSort(std::span<SortEntry64> entries, const SortTieBreaker& tieBreaker,
               const std::size_t workerCount) {
    struct Chunk {
        std::size_t begin = 0;
        std::size_t end = 0;
    };

    const std::size_t count = entries.size();
    std::vector<Chunk> chunks(workerCount);
    const std::size_t chunkSize = (count + workerCount - 1) / workerCount;
    for (std::size_t worker = 0; worker < workerCount; ++worker) {
        chunks[worker].begin = worker * chunkSize;
        chunks[worker].end = std::min(chunks[worker].begin + chunkSize, count);
    }

    std::vector<SortEntry64> temp(count);
    SortEntry64* source = entries.data();
    SortEntry64* destination = temp.data();
    std::vector<std::array<std::uint32_t, kRadixBuckets>> histograms(workerCount);
    std::vector<std::uint32_t> starts(workerCount * kRadixBuckets);

    for (unsigned pass = 0; pass < kRadixPasses; ++pass) {
        for (auto& histogram : histograms) {
            histogram.fill(0u);
        }

        const unsigned shift = pass * kRadixBits;
        runWorkers(workerCount, [&](const std::size_t worker) {
            auto& histogram = histograms[worker];
            for (std::size_t index = chunks[worker].begin; index < chunks[worker].end; ++index) {
                const std::uint32_t bucket =
                    static_cast<std::uint32_t>((source[index].key >> shift) & (kRadixBuckets - 1u));
                ++histogram[bucket];
            }
        });

        std::uint32_t bucketBase = 0;
        for (std::uint32_t bucket = 0; bucket < kRadixBuckets; ++bucket) {
            std::uint32_t running = bucketBase;
            for (std::size_t worker = 0; worker < workerCount; ++worker) {
                starts[worker * kRadixBuckets + bucket] = running;
                running += histograms[worker][bucket];
            }
            bucketBase = running;
        }

        runWorkers(workerCount, [&](const std::size_t worker) {
            std::array<std::uint32_t, kRadixBuckets> offsets{};
            for (std::uint32_t bucket = 0; bucket < kRadixBuckets; ++bucket) {
                offsets[bucket] = starts[worker * kRadixBuckets + bucket];
            }
            for (std::size_t index = chunks[worker].begin; index < chunks[worker].end; ++index) {
                const std::uint32_t bucket =
                    static_cast<std::uint32_t>((source[index].key >> shift) & (kRadixBuckets - 1u));
                destination[offsets[bucket]++] = source[index];
            }
        });

        std::swap(source, destination);
    }

    if (source != entries.data()) {
        std::copy(source, source + count, entries.data());
    }
    sortTieGroups(entries, tieBreaker);
}

void mergeSlices(std::span<SortEntry64> entries, const std::size_t sliceCount,
                 const SortTieBreaker& tieBreaker) {
    const std::size_t count = entries.size();
    const std::size_t valuesPerSlice = (count + sliceCount - 1) / sliceCount;

    std::vector<std::size_t> read(sliceCount);
    std::vector<std::size_t> end(sliceCount);
    for (std::size_t slice = 0; slice < sliceCount; ++slice) {
        read[slice] = slice * valuesPerSlice;
        end[slice] = std::min(read[slice] + valuesPerSlice, count);
    }

    std::vector<SortEntry64> merged(count);
    for (std::size_t output = 0; output < count; ++output) {
        std::size_t bestSlice = sliceCount;
        for (std::size_t slice = 0; slice < sliceCount; ++slice) {
            if (read[slice] >= end[slice]) {
                continue;
            }
            if (bestSlice == sliceCount ||
                entryLess(entries[read[slice]], entries[read[bestSlice]], tieBreaker)) {
                bestSlice = slice;
            }
        }

        merged[output] = entries[read[bestSlice]];
        ++read[bestSlice];
    }

    std::copy(merged.begin(), merged.end(), entries.begin());
}

} // namespace

void sortEntries64(const std::span<SortEntry64> entries, const SortTieBreaker& tieBreaker,
                   const unsigned sliceCount) {
    if (entries.size() < 2) {
        return;
    }

    const std::size_t slices =
        std::min<std::size_t>(std::max(1u, sliceCount == 0 ? kDefaultSlices : sliceCount),
                              entries.size());
    if (slices == 1) {
        sortRange(entries, 0, entries.size(), tieBreaker);
        return;
    }

    if (entries.size() >= kRadixSortThreshold) {
        radixSort(entries, tieBreaker, slices);
        return;
    }

    const std::size_t valuesPerSlice = (entries.size() + slices - 1) / slices;
    if (entries.size() >= kParallelSortThreshold) {
        runWorkers(slices, [&](const std::size_t slice) {
            const std::size_t begin = slice * valuesPerSlice;
            const std::size_t end = std::min(begin + valuesPerSlice, entries.size());
            sortRange(entries, begin, end, tieBreaker);
        });
    } else {
        for (std::size_t slice = 0; slice < slices; ++slice) {
            const std::size_t begin = slice * valuesPerSlice;
            const std::size_t end = std::min(begin + valuesPerSlice, entries.size());
            sortRange(entries, begin, end, tieBreaker);
        }
    }

    mergeSlices(entries, slices, tieBreaker);
}

} // namespace hbg::ecs_render

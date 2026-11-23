#include "ecs_render/parallel_for.h"

#include <doctest/doctest.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

using namespace hbg::ecs_render;

TEST_CASE("ParallelExecutor covers each index exactly once across calls") {
    ParallelExecutor executor(4);
    CHECK(executor.workerCount() >= 1);

    constexpr std::size_t kCount = 257;
    std::vector<std::atomic<std::uint32_t>> hits(kCount);
    for (std::atomic<std::uint32_t>& hit : hits) {
        hit.store(0);
    }

    for (std::uint32_t iteration = 0; iteration < 3; ++iteration) {
        executor.parallelFor(kCount, [&](unsigned, const std::size_t begin,
                                         const std::size_t end) {
            for (std::size_t index = begin; index < end; ++index) {
                hits[index].fetch_add(1, std::memory_order_relaxed);
            }
        });
    }

    for (const std::atomic<std::uint32_t>& hit : hits) {
        CHECK(hit.load() == 3);
    }
}

TEST_CASE("ParallelExecutor honors the worker limit and propagates exceptions") {
    ParallelExecutor executor(4);
    std::atomic<std::uint32_t> activeWorkers{0};
    std::atomic<std::uint32_t> maxActiveWorkers{0};
    std::atomic<std::uint32_t> processed{0};

    executor.parallelFor(
        64,
        [&](unsigned, const std::size_t begin, const std::size_t end) {
            const std::uint32_t active = activeWorkers.fetch_add(1) + 1;
            std::uint32_t previous = maxActiveWorkers.load();
            while (active > previous &&
                   !maxActiveWorkers.compare_exchange_weak(previous, active)) {
            }
            processed.fetch_add(static_cast<std::uint32_t>(end - begin));
            activeWorkers.fetch_sub(1);
        },
        2);

    CHECK(processed.load() == 64);
    CHECK(maxActiveWorkers.load() <= 2);

    CHECK_THROWS_AS(
        executor.parallelFor(32, [](unsigned, std::size_t, std::size_t) {
            throw std::runtime_error("parallel task failure");
        }),
        std::runtime_error);

    std::atomic<std::uint32_t> afterFailure{0};
    executor.parallelFor(8, [&](unsigned, const std::size_t begin, const std::size_t end) {
        afterFailure.fetch_add(static_cast<std::uint32_t>(end - begin));
    });
    CHECK(afterFailure.load() == 8);
}

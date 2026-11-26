#include "ecs_asset/priority_task_pool.h"

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

using namespace hbg::ecs_asset;

namespace {

bool waitFor(const std::function<bool()>& condition, const int timeoutMs = 2000) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        if (condition()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return condition();
}

} // namespace

TEST_CASE("PriorityTaskPool runs higher priorities first and keeps FIFO ties") {
    PriorityTaskPool pool(1);
    CHECK(pool.workerCount() == 1);

    std::mutex mutex;
    std::condition_variable cv;
    bool blockerStarted = false;
    bool releaseBlocker = false;
    std::vector<int> order;

    const PriorityTaskPool::Handle blocker = pool.submit(0, [&]() {
        {
            std::lock_guard lock(mutex);
            blockerStarted = true;
        }
        cv.notify_all();
        {
            std::unique_lock lock(mutex);
            cv.wait(lock, [&]() { return releaseBlocker; });
            order.push_back(0);
        }
    });
    REQUIRE(waitFor([&]() {
        std::lock_guard lock(mutex);
        return blockerStarted;
    }));

    const PriorityTaskPool::Handle low = pool.submit(1, [&]() {
        std::lock_guard lock(mutex);
        order.push_back(1);
    });
    const PriorityTaskPool::Handle high = pool.submit(10, [&]() {
        std::lock_guard lock(mutex);
        order.push_back(10);
    });
    const PriorityTaskPool::Handle tie = pool.submit(10, [&]() {
        std::lock_guard lock(mutex);
        order.push_back(11);
    });

    CHECK(pool.active() == 1);
    CHECK(pool.queued() == 3);

    {
        std::lock_guard lock(mutex);
        releaseBlocker = true;
    }
    cv.notify_all();
    REQUIRE(waitFor([&]() {
        return PriorityTaskPool::isDone(blocker) && PriorityTaskPool::isDone(low) &&
               PriorityTaskPool::isDone(high) && PriorityTaskPool::isDone(tie);
    }));

    {
        std::lock_guard lock(mutex);
        CHECK(order == std::vector<int>{0, 10, 11, 1});
    }
    CHECK(pool.active() == 0);
    CHECK(pool.queued() == 0);
}

TEST_CASE("PriorityTaskPool reprioritizes pending work") {
    PriorityTaskPool pool(1);

    std::mutex mutex;
    std::condition_variable cv;
    bool blockerStarted = false;
    bool releaseBlocker = false;
    std::vector<int> order;

    const PriorityTaskPool::Handle blocker = pool.submit(0, [&]() {
        {
            std::lock_guard lock(mutex);
            blockerStarted = true;
        }
        cv.notify_all();
        std::unique_lock lock(mutex);
        cv.wait(lock, [&]() { return releaseBlocker; });
        order.push_back(0);
    });
    REQUIRE(waitFor([&]() {
        std::lock_guard lock(mutex);
        return blockerStarted;
    }));

    const PriorityTaskPool::Handle raised = pool.submit(1, [&]() {
        std::lock_guard lock(mutex);
        order.push_back(1);
    });
    CHECK(pool.reprioritize(raised, 20));
    const PriorityTaskPool::Handle normal = pool.submit(10, [&]() {
        std::lock_guard lock(mutex);
        order.push_back(10);
    });

    {
        std::lock_guard lock(mutex);
        releaseBlocker = true;
    }
    cv.notify_all();
    REQUIRE(waitFor([&]() {
        return PriorityTaskPool::isDone(blocker) && PriorityTaskPool::isDone(raised) &&
               PriorityTaskPool::isDone(normal);
    }));

    {
        std::lock_guard lock(mutex);
        CHECK(order == std::vector<int>{0, 1, 10});
    }
    CHECK_FALSE(pool.reprioritize(raised, 30));
}

TEST_CASE("PriorityTaskPool cancels pending work and marks running work canceled") {
    PriorityTaskPool pool(1);

    std::mutex mutex;
    std::condition_variable cv;
    bool blockerStarted = false;
    bool releaseBlocker = false;

    const PriorityTaskPool::Handle blocker = pool.submit(0, [&]() {
        {
            std::lock_guard lock(mutex);
            blockerStarted = true;
        }
        cv.notify_all();
        std::unique_lock lock(mutex);
        cv.wait(lock, [&]() { return releaseBlocker; });
    });
    REQUIRE(waitFor([&]() {
        std::lock_guard lock(mutex);
        return blockerStarted;
    }));

    std::atomic<bool> queuedRan{false};
    const PriorityTaskPool::Handle queued =
        pool.submit(5, [&]() { queuedRan.store(true); });
    CHECK(pool.queued() == 1);
    CHECK(pool.cancel(queued));
    CHECK(PriorityTaskPool::isCanceled(queued));
    CHECK(PriorityTaskPool::isDone(queued));
    CHECK(pool.queued() == 0);
    CHECK_FALSE(pool.cancel(queued));

    {
        std::lock_guard lock(mutex);
        releaseBlocker = true;
    }
    cv.notify_all();
    REQUIRE(waitFor([&]() { return PriorityTaskPool::isDone(blocker); }));
    CHECK_FALSE(queuedRan.load());

    std::atomic<bool> activeStarted{false};
    std::atomic<bool> activeRan{false};
    bool releaseActive = false;
    const PriorityTaskPool::Handle active = pool.submit(0, [&]() {
        activeStarted.store(true);
        cv.notify_all();
        std::unique_lock lock(mutex);
        cv.wait(lock, [&]() { return releaseActive; });
        activeRan.store(true);
    });
    REQUIRE(waitFor([&]() { return activeStarted.load(); }));
    CHECK(pool.active() == 1);
    CHECK(pool.cancel(active));
    CHECK(PriorityTaskPool::isCanceled(active));
    CHECK_FALSE(pool.cancel(active));

    {
        std::lock_guard lock(mutex);
        releaseActive = true;
    }
    cv.notify_all();
    REQUIRE(waitFor([&]() { return PriorityTaskPool::isDone(active); }));
    CHECK(activeRan.load());
    CHECK(pool.active() == 0);
}

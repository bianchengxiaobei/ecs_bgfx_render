#include "ecs_asset/priority_task_pool.h"

#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace hbg::ecs_asset {
namespace {

unsigned resolveWorkerCount(const unsigned requested) {
    if (requested != 0) {
        return std::clamp(requested, 1u, 32u);
    }
    const unsigned hardware = std::thread::hardware_concurrency();
    return std::clamp(hardware == 0 ? 2u : hardware / 2u, 1u, 4u);
}

} // namespace

struct PriorityTaskPool::Impl {
    struct PendingTask {
        int priority = 0;
        std::uint64_t sequence = 0;
        Handle handle;
        Task task;
    };

    explicit Impl(const unsigned workerCount) {
        workers.reserve(workerCount);
        try {
            for (unsigned index = 0; index < workerCount; ++index) {
                workers.emplace_back([this]() { workerLoop(); });
            }
        } catch (...) {
            {
                std::lock_guard lock(mutex);
                stopping = true;
            }
            wake.notify_all();
            for (std::thread& worker : workers) {
                if (worker.joinable()) {
                    worker.join();
                }
            }
            throw;
        }
    }

    ~Impl() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
            for (PendingTask& task : pending) {
                task.handle->canceled.store(true, std::memory_order_release);
                task.handle->done.store(true, std::memory_order_release);
            }
            pending.clear();
            queuedCount.store(0, std::memory_order_relaxed);
        }
        wake.notify_all();
        for (std::thread& worker : workers) {
            if (worker.joinable()) {
                worker.join();
            }
        }
    }

    void workerLoop() {
        for (;;) {
            PendingTask pendingTask;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [&]() { return stopping || !pending.empty(); });
                if (stopping) {
                    return;
                }

                std::size_t best = 0;
                for (std::size_t index = 1; index < pending.size(); ++index) {
                    const PendingTask& candidate = pending[index];
                    const PendingTask& current = pending[best];
                    if (candidate.priority > current.priority ||
                        (candidate.priority == current.priority &&
                         candidate.sequence < current.sequence)) {
                        best = index;
                    }
                }
                pendingTask = std::move(pending[best]);
                pending.erase(pending.begin() + static_cast<std::ptrdiff_t>(best));
                queuedCount.fetch_sub(1, std::memory_order_relaxed);
                activeCount.fetch_add(1, std::memory_order_relaxed);
                pendingTask.handle->active.store(true, std::memory_order_release);
            }

            try {
                if (pendingTask.task) {
                    pendingTask.task();
                }
            } catch (...) {
            }

            Handle& handle = pendingTask.handle;
            handle->active.store(false, std::memory_order_release);
            activeCount.fetch_sub(1, std::memory_order_relaxed);
            handle->done.store(true, std::memory_order_release);
        }
    }

    Handle submit(const int priority, Task task) {
        Handle handle = std::make_shared<TaskState>();
        {
            std::lock_guard lock(mutex);
            if (stopping) {
                throw std::runtime_error("priority task pool is stopping");
            }
            pending.push_back(PendingTask{priority, nextSequence++, handle, std::move(task)});
            queuedCount.fetch_add(1, std::memory_order_relaxed);
        }
        wake.notify_one();
        return handle;
    }

    bool cancel(const Handle& handle) {
        if (!handle) {
            return false;
        }

        std::lock_guard lock(mutex);
        if (handle->done.load(std::memory_order_acquire) ||
            handle->canceled.exchange(true, std::memory_order_acq_rel)) {
            return false;
        }

        if (!handle->active.load(std::memory_order_acquire)) {
            const auto it = std::find_if(
                pending.begin(), pending.end(),
                [&](const PendingTask& task) { return task.handle == handle; });
            if (it != pending.end()) {
                pending.erase(it);
                queuedCount.fetch_sub(1, std::memory_order_relaxed);
            }
            handle->done.store(true, std::memory_order_release);
        }
        return true;
    }

    bool reprioritize(const Handle& handle, const int priority) {
        if (!handle) {
            return false;
        }

        std::lock_guard lock(mutex);
        if (handle->done.load(std::memory_order_acquire) ||
            handle->canceled.load(std::memory_order_acquire) ||
            handle->active.load(std::memory_order_acquire)) {
            return false;
        }

        const auto it = std::find_if(
            pending.begin(), pending.end(),
            [&](const PendingTask& task) { return task.handle == handle; });
        if (it == pending.end()) {
            return false;
        }
        it->priority = priority;
        return true;
    }

    std::vector<std::thread> workers;
    std::mutex mutex;
    std::condition_variable wake;
    std::vector<PendingTask> pending;
    std::atomic<std::size_t> queuedCount{0};
    std::atomic<std::size_t> activeCount{0};
    std::uint64_t nextSequence = 0;
    bool stopping = false;
};

PriorityTaskPool::PriorityTaskPool(const unsigned workerCount)
    : m_impl(std::make_unique<Impl>(resolveWorkerCount(workerCount))) {}

PriorityTaskPool::~PriorityTaskPool() = default;

PriorityTaskPool::Handle PriorityTaskPool::submit(const int priority, Task task) {
    return m_impl->submit(priority, std::move(task));
}

bool PriorityTaskPool::cancel(const Handle& handle) {
    return m_impl->cancel(handle);
}

bool PriorityTaskPool::reprioritize(const Handle& handle, const int priority) {
    return m_impl->reprioritize(handle, priority);
}

unsigned PriorityTaskPool::workerCount() const noexcept {
    return static_cast<unsigned>(m_impl->workers.size());
}

std::size_t PriorityTaskPool::queued() const noexcept {
    return m_impl->queuedCount.load(std::memory_order_relaxed);
}

std::size_t PriorityTaskPool::active() const noexcept {
    return m_impl->activeCount.load(std::memory_order_relaxed);
}

bool PriorityTaskPool::isCanceled(const Handle& handle) noexcept {
    return handle && handle->canceled.load(std::memory_order_acquire);
}

bool PriorityTaskPool::isDone(const Handle& handle) noexcept {
    return handle && handle->done.load(std::memory_order_acquire);
}

} // namespace hbg::ecs_asset

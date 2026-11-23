#include "ecs_render/parallel_for.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace hbg::ecs_render {
namespace {

unsigned resolveWorkerCount(const unsigned requested) {
    unsigned count = requested;
    if (count == 0) {
        count = std::thread::hardware_concurrency();
    }
    return std::clamp(count, 1u, 32u);
}

} // namespace

struct ParallelExecutor::Impl {
    explicit Impl(const unsigned workerCount) {
        workers.reserve(workerCount);
        for (unsigned index = 0; index < workerCount; ++index) {
            workers.emplace_back([this, index]() { workerLoop(index); });
        }
    }

    ~Impl() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
            ++generation;
        }
        wake.notify_all();
        for (std::thread& worker : workers) {
            if (worker.joinable()) {
                worker.join();
            }
        }
    }

    void workerLoop(const unsigned workerIndex) {
        std::uint64_t localGeneration = 0;
        for (;;) {
            Task localTask;
            std::size_t localCount = 0;
            std::size_t localGrain = 1;
            unsigned localActiveWorkers = 0;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [&]() { return stopping || generation != localGeneration; });
                if (stopping) {
                    return;
                }
                localGeneration = generation;
                localTask = task;
                localCount = count;
                localGrain = grain;
                localActiveWorkers = activeWorkers;
            }

            if (workerIndex >= localActiveWorkers) {
                continue;
            }

            try {
                for (;;) {
                    const std::size_t begin = next.fetch_add(localGrain, std::memory_order_relaxed);
                    if (begin >= localCount) {
                        break;
                    }
                    localTask(workerIndex, begin, std::min(begin + localGrain, localCount));
                }
            } catch (...) {
                std::lock_guard lock(mutex);
                if (error == nullptr) {
                    error = std::current_exception();
                }
            }

            {
                std::lock_guard lock(mutex);
                if (--active == 0) {
                    done.notify_all();
                }
            }
        }
    }

    std::vector<std::thread> workers;
    std::mutex mutex;
    std::condition_variable wake;
    std::condition_variable done;
    Task task;
    std::size_t count = 0;
    std::size_t grain = 1;
    std::atomic<std::size_t> next{0};
    unsigned active = 0;
    unsigned activeWorkers = 0;
    std::uint64_t generation = 0;
    bool stopping = false;
    std::exception_ptr error;
};

ParallelExecutor::ParallelExecutor(const unsigned workerCount)
    : m_impl(std::make_unique<Impl>(resolveWorkerCount(workerCount))) {}

ParallelExecutor::~ParallelExecutor() = default;

unsigned ParallelExecutor::workerCount() const noexcept {
    return static_cast<unsigned>(m_impl->workers.size());
}

void ParallelExecutor::parallelFor(const std::size_t count, const Task& task,
                                   const unsigned maxWorkers) {
    if (count == 0 || !task) {
        return;
    }

    const unsigned workerTotal = workerCount();
    const unsigned requested = maxWorkers == 0 ? workerTotal : maxWorkers;
    const unsigned activeWorkers = std::min(workerTotal, requested);
    if (count == 1 || activeWorkers <= 1) {
        task(0, 0, count);
        return;
    }

    {
        std::lock_guard lock(m_impl->mutex);
        m_impl->task = task;
        m_impl->count = count;
        m_impl->grain = std::max<std::size_t>(1, count / (activeWorkers * 4));
        m_impl->next.store(0, std::memory_order_relaxed);
        m_impl->active = activeWorkers;
        m_impl->activeWorkers = activeWorkers;
        m_impl->error = nullptr;
        ++m_impl->generation;
    }
    m_impl->wake.notify_all();

    std::exception_ptr error;
    {
        std::unique_lock lock(m_impl->mutex);
        m_impl->done.wait(lock, [&]() { return m_impl->active == 0; });
        error = m_impl->error;
        m_impl->error = nullptr;
    }
    if (error != nullptr) {
        std::rethrow_exception(error);
    }
}

} // namespace hbg::ecs_render

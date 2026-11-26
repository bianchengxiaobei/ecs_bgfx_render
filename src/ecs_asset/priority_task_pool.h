#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

namespace hbg::ecs_asset {

class PriorityTaskPool {
public:
    struct TaskState {
        std::atomic<bool> canceled{false};
        std::atomic<bool> done{false};
        std::atomic<bool> active{false};
    };

    using Handle = std::shared_ptr<TaskState>;
    using Task = std::function<void()>;

    explicit PriorityTaskPool(unsigned workerCount = 0);
    ~PriorityTaskPool();

    PriorityTaskPool(const PriorityTaskPool&) = delete;
    PriorityTaskPool& operator=(const PriorityTaskPool&) = delete;

    Handle submit(int priority, Task task);
    bool cancel(const Handle& handle);
    bool reprioritize(const Handle& handle, int priority);

    unsigned workerCount() const noexcept;
    std::size_t queued() const noexcept;
    std::size_t active() const noexcept;

    static bool isCanceled(const Handle& handle) noexcept;
    static bool isDone(const Handle& handle) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace hbg::ecs_asset

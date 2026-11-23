#pragma once

#include <cstddef>
#include <functional>
#include <memory>

namespace hbg::ecs_render {

class ParallelExecutor {
public:
    using Task = std::function<void(unsigned workerIndex, std::size_t begin, std::size_t end)>;

    explicit ParallelExecutor(unsigned workerCount = 0);
    ~ParallelExecutor();

    ParallelExecutor(const ParallelExecutor&) = delete;
    ParallelExecutor& operator=(const ParallelExecutor&) = delete;

    unsigned workerCount() const noexcept;

    void parallelFor(std::size_t count, const Task& task, unsigned maxWorkers = 0);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace hbg::ecs_render

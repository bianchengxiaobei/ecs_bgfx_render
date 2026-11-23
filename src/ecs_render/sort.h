#pragma once

#include <cstdint>
#include <functional>
#include <span>

namespace hbg::ecs_render {

struct SortEntry64 {
    std::uint64_t key = 0;
    std::uint32_t value = 0;
};

using SortTieBreaker = std::function<bool(std::uint32_t lhs, std::uint32_t rhs)>;

void sortEntries64(std::span<SortEntry64> entries, const SortTieBreaker& tieBreaker = {},
                   unsigned sliceCount = 4);

} // namespace hbg::ecs_render

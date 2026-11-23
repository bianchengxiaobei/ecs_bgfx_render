#include "ecs_render/sort.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <vector>

using namespace hbg::ecs_render;

namespace {

std::uint32_t nextRandom(std::uint32_t& state) {
    state = state * 1664525u + 1013904223u;
    return state;
}

std::vector<SortEntry64> makeEntries(const std::uint32_t count) {
    std::uint32_t state = 123456789u;
    std::vector<SortEntry64> entries(count);
    for (std::uint32_t index = 0; index < count; ++index) {
        entries[index].key = nextRandom(state) % 37u;
        entries[index].value = index;
    }
    return entries;
}

bool sortedByKeyThenDescendingValue(const std::vector<SortEntry64>& entries) {
    for (std::size_t index = 1; index < entries.size(); ++index) {
        const SortEntry64& previous = entries[index - 1];
        const SortEntry64& current = entries[index];
        if (previous.key > current.key) {
            return false;
        }
        if (previous.key == current.key && previous.value < current.value) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST_CASE("sortEntries64 sorts by key and tie-breaker") {
    std::vector<SortEntry64> entries = makeEntries(10000);
    const SortTieBreaker descendingValue = [](const std::uint32_t lhs, const std::uint32_t rhs) {
        return lhs > rhs;
    };

    sortEntries64(entries, descendingValue);
    CHECK(sortedByKeyThenDescendingValue(entries));
    CHECK(entries.size() == 10000);
}

TEST_CASE("sortEntries64 slice count does not change the result") {
    std::vector<SortEntry64> sequential = makeEntries(5000);
    std::vector<SortEntry64> sliced = sequential;
    const SortTieBreaker descendingValue = [](const std::uint32_t lhs, const std::uint32_t rhs) {
        return lhs > rhs;
    };

    sortEntries64(sequential, descendingValue, 1);
    sortEntries64(sliced, descendingValue, 4);

    REQUIRE(sequential.size() == sliced.size());
    for (std::size_t index = 0; index < sequential.size(); ++index) {
        CHECK(sequential[index].key == sliced[index].key);
        CHECK(sequential[index].value == sliced[index].value);
    }
}

TEST_CASE("sortEntries64 radix path matches sequential sort") {
    std::vector<SortEntry64> base(100000);
    std::uint32_t state = 987654321u;
    for (std::uint32_t index = 0; index < base.size(); ++index) {
        base[index].key = (static_cast<std::uint64_t>(nextRandom(state)) << 32u) |
                          (nextRandom(state) % 37u);
        base[index].value = index;
    }

    std::vector<SortEntry64> sequential = base;
    std::vector<SortEntry64> parallel = base;
    const SortTieBreaker descendingValue = [](const std::uint32_t lhs, const std::uint32_t rhs) {
        return lhs > rhs;
    };

    sortEntries64(sequential, descendingValue, 1);
    sortEntries64(parallel, descendingValue, 4);

    REQUIRE(sequential.size() == parallel.size());
    bool same = true;
    for (std::size_t index = 0; index < sequential.size(); ++index) {
        if (sequential[index].key != parallel[index].key ||
            sequential[index].value != parallel[index].value) {
            same = false;
            break;
        }
    }
    CHECK(same);
}

TEST_CASE("sortEntries64 handles empty and singleton input") {
    std::vector<SortEntry64> empty;
    sortEntries64(empty);

    std::vector<SortEntry64> singleton = {{42, 7}};
    sortEntries64(singleton);
    CHECK(singleton.front().key == 42);
    CHECK(singleton.front().value == 7);
}

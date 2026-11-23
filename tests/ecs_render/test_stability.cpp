#include "ecs_render/batch_table.h"
#include "ecs_render/render_world.h"

#include <doctest/doctest.h>

#include <vector>

using namespace hbg;
using namespace hbg::ecs_render;

namespace {

BatchKey makeStressKey(const std::uint16_t filter) {
    BatchKey key;
    key.meshId = 1;
    key.materialId = 1;
    key.filterIndex = filter;
    return key;
}

} // namespace

TEST_CASE("RenderWorld churns one million render slots") {
    RenderWorld renderWorld;
    renderWorld.reserve(1000000);

    std::vector<entt::entity> entities;
    entities.reserve(1000000);
    bool slotsMatch = true;
    for (std::uint32_t index = 0; index < 1000000; ++index) {
        const entt::entity entity = static_cast<entt::entity>(index + 1);
        entities.push_back(entity);
        if (renderWorld.add(entity) != index) {
            slotsMatch = false;
            break;
        }
    }
    CHECK(slotsMatch);
    CHECK(renderWorld.liveCount() == 1000000);
    CHECK(renderWorld.slotCount() == 1000000);

    bool removedAll = true;
    for (const entt::entity entity : entities) {
        if (!renderWorld.remove(entity)) {
            removedAll = false;
            break;
        }
    }
    CHECK(removedAll);
    CHECK(renderWorld.empty());
    CHECK(renderWorld.slotCount() == 1000000);
    CHECK(renderWorld.retiredBatchSlots().empty());

    const entt::entity reused = static_cast<entt::entity>(1000001);
    const std::uint32_t reusedSlot = renderWorld.add(reused);
    CHECK(reusedSlot < 1000000);
    CHECK(renderWorld.liveCount() == 1);
    CHECK(renderWorld.slotCount() == 1000000);
    CHECK(renderWorld.find(reused) == reusedSlot);
}

TEST_CASE("BatchTable churns one million slots and reuses ranges") {
    BatchTable table(BatchTableConfig{65536, 2, nullptr});
    std::vector<BatchSlot> slots;
    slots.reserve(1000000);

    bool acquiredAll = true;
    for (std::uint32_t index = 0; index < 1000000; ++index) {
        const BatchSlot slot = table.acquire(makeStressKey(0), 65536);
        if (!slot.valid()) {
            acquiredAll = false;
            break;
        }
        slots.push_back(slot);
    }
    CHECK(acquiredAll);
    REQUIRE(slots.size() == 1000000);

    BatchTableStats stats = table.stats();
    CHECK(stats.liveInstances == 1000000);
    CHECK(stats.activeBatches == 16);
    CHECK(stats.totalCapacity == 16ull * 65536ull);
    CHECK(table.instanceIndex(slots.front()) == 0);
    CHECK(table.instanceIndex(slots.back()) == 999999);

    bool releasedAll = true;
    for (const BatchSlot slot : slots) {
        if (!table.release(slot)) {
            releasedAll = false;
            break;
        }
    }
    CHECK(releasedAll);
    CHECK(table.stats().liveInstances == 0);

    table.endFrame();
    table.endFrame();
    CHECK(table.collectGarbage() == 16);
    stats = table.stats();
    CHECK(stats.activeBatches == 0);
    CHECK(stats.totalCapacity == 0);

    slots.clear();
    acquiredAll = true;
    for (std::uint32_t index = 0; index < 1000000; ++index) {
        const BatchSlot slot = table.acquire(makeStressKey(0), 65536);
        if (!slot.valid()) {
            acquiredAll = false;
            break;
        }
        slots.push_back(slot);
    }
    CHECK(acquiredAll);
    stats = table.stats();
    CHECK(stats.liveInstances == 1000000);
    CHECK(stats.activeBatches == 16);
    CHECK(table.instanceIndex(slots.front()) == 0);
    CHECK(table.instanceIndex(slots.back()) == 999999);
}

TEST_CASE("BatchTable reclaims batches during structural churn") {
    BatchTable table(BatchTableConfig{1024, 2, nullptr});

    bool churnValid = true;
    for (std::uint16_t cycle = 0; cycle < 32 && churnValid; ++cycle) {
        std::vector<BatchSlot> slots;
        slots.reserve(4096);
        for (std::uint16_t filter = 0; filter < 4; ++filter) {
            for (std::uint32_t index = 0; index < 1024; ++index) {
                const BatchSlot slot = table.acquire(makeStressKey(filter), 1024);
                if (!slot.valid()) {
                    churnValid = false;
                    break;
                }
                slots.push_back(slot);
            }
        }
        if (table.stats().activeBatches != 4) {
            churnValid = false;
        }
        for (const BatchSlot slot : slots) {
            if (!table.release(slot)) {
                churnValid = false;
                break;
            }
        }

        table.endFrame();
        table.endFrame();
        if (table.collectGarbage() != 4) {
            churnValid = false;
        }
        const BatchTableStats stats = table.stats();
        if (stats.activeBatches != 0 || stats.liveInstances != 0 ||
            stats.totalCapacity != 0) {
            churnValid = false;
        }
    }
    CHECK(churnValid);
}


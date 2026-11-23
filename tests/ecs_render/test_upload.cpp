#include "ecs_render/upload.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <vector>

using namespace hbg::ecs_render;
namespace gfx = hbg::gfx;

namespace {

gfx::VertexLayout makeLayout() {
    gfx::VertexLayout layout;
    layout.add(bgfx::Attrib::TexCoord0, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord1, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord2, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord3, 4, bgfx::AttribType::Float)
        .end();
    return layout;
}

InstanceStoreConfig storeConfig() {
    InstanceStoreConfig config;
    config.allocatorBytes = 1024;
    config.initialBufferBytes = 256;
    config.maxBufferBytes = 1024;
    config.copyChunkBytes = 64;
    config.name = "test.uploadStore";
    return config;
}

std::vector<std::byte> bytes(const std::size_t size, const std::uint8_t value) {
    return std::vector<std::byte>(size, static_cast<std::byte>(value));
}

} // namespace

TEST_CASE("UploadQueue merges contiguous ranges and writes shadow data") {
    InstanceStore store;
    const gfx::VertexLayout layout = makeLayout();
    REQUIRE(store.initialize(nullptr, layout, storeConfig()));

    UploadQueue queue(store, 3);
    const auto first = bytes(64, 0x11);
    const auto second = bytes(64, 0x22);
    const auto third = bytes(64, 0x33);
    REQUIRE(queue.enqueue(0, first.data(), first.size()));
    REQUIRE(queue.enqueue(64, second.data(), second.size()));
    REQUIRE(queue.enqueue(192, third.data(), third.size()));

    UploadStats stats = queue.stats();
    CHECK(stats.pendingBytes == 192);
    CHECK(stats.pendingRanges == 3);

    REQUIRE(queue.flush());
    stats = queue.stats();
    CHECK(stats.pendingBytes == 0);
    CHECK(stats.pendingRanges == 0);
    CHECK(stats.uploadedBytes == 192);
    CHECK(stats.uploadedRanges == 2);
    CHECK(stats.maxFrameBytes == 192);
    CHECK(stats.inFlightBytes == 192);
    CHECK(stats.inFlightFrames == 1);

    CHECK(store.cpuData().size() == 256);
    CHECK(store.cpuData()[0] == std::byte{0x11});
    CHECK(store.cpuData()[63] == std::byte{0x11});
    CHECK(store.cpuData()[64] == std::byte{0x22});
    CHECK(store.cpuData()[127] == std::byte{0x22});
    CHECK(store.cpuData()[128] == std::byte{0x00});
    CHECK(store.cpuData()[192] == std::byte{0x33});
    CHECK(store.cpuData()[255] == std::byte{0x33});

    queue.endFrame();
    queue.endFrame();
    CHECK(queue.stats().inFlightBytes == 192);
    queue.endFrame();
    CHECK(queue.stats().inFlightBytes == 0);
    CHECK(queue.stats().inFlightFrames == 0);
}

TEST_CASE("UploadQueue rejects overlapping ranges before uploading") {
    InstanceStore store;
    const gfx::VertexLayout layout = makeLayout();
    REQUIRE(store.initialize(nullptr, layout, storeConfig()));

    UploadQueue queue(store, 2);
    const auto data = bytes(128, 0x44);
    REQUIRE(queue.enqueue(0, data.data(), 128));
    REQUIRE(queue.enqueue(64, data.data(), 64));

    CHECK_FALSE(queue.flush());
    CHECK(store.cpuData().empty());
    CHECK(queue.stats().pendingRanges == 2);

    queue.reset();
    CHECK(queue.stats().pendingRanges == 0);
    CHECK(queue.stats().pendingBytes == 0);
    CHECK(queue.stats().uploadedBytes == 0);
    CHECK(queue.frame() == 0);
}

TEST_CASE("UploadQueue validates stride alignment and destination range") {
    InstanceStore store;
    const gfx::VertexLayout layout = makeLayout();
    REQUIRE(store.initialize(nullptr, layout, storeConfig()));

    UploadQueue queue(store);
    const auto data = bytes(64, 0x55);
    CHECK_FALSE(queue.enqueue(16, data.data(), 64));
    CHECK_FALSE(queue.enqueue(0, data.data(), 32));
    CHECK_FALSE(queue.enqueue(256, data.data(), 64));
    CHECK_FALSE(queue.enqueue(0, nullptr, 64));
    CHECK(queue.enqueue(0, data.data(), 0));
    CHECK(queue.stats().pendingRanges == 0);
    CHECK(queue.flush());
}

TEST_CASE("UploadQueue accepts four-byte-aligned raw property ranges") {
    InstanceStore store;
    const gfx::VertexLayout layout = makeLayout();
    REQUIRE(store.initialize(nullptr, layout, storeConfig()));

    UploadQueue queue(store);
    const auto data = bytes(16, 0x77);
    CHECK_FALSE(queue.enqueueRaw(18, data.data(), data.size()));
    CHECK_FALSE(queue.enqueueRaw(16, data.data(), 6));
    REQUIRE(queue.enqueueRaw(16, data.data(), data.size()));
    REQUIRE(queue.flush());
    CHECK(store.cpuData()[16] == std::byte{0x77});
    CHECK(store.cpuData()[31] == std::byte{0x77});
    CHECK(queue.stats().uploadedBytes == 16);
}

TEST_CASE("UploadQueue recycles staged frames after the configured delay") {
    InstanceStore store;
    const gfx::VertexLayout layout = makeLayout();
    REQUIRE(store.initialize(nullptr, layout, storeConfig()));

    UploadQueue queue(store, 1);
    const auto data = bytes(64, 0x66);
    REQUIRE(queue.enqueue(0, data.data(), data.size()));
    REQUIRE(queue.flush());
    CHECK(queue.stats().inFlightFrames == 1);

    queue.endFrame();
    CHECK(queue.stats().inFlightFrames == 0);
    CHECK(queue.stats().inFlightBytes == 0);

    REQUIRE(queue.enqueue(64, data.data(), data.size()));
    REQUIRE(queue.flush());
    CHECK(queue.stats().uploadedBytes == 128);
    CHECK(queue.stats().uploadedRanges == 2);
    CHECK(queue.stats().inFlightFrames == 1);
    CHECK(store.cpuData()[64] == std::byte{0x66});
}

TEST_CASE("UploadQueue does nothing for an empty flush") {
    InstanceStore store;
    const gfx::VertexLayout layout = makeLayout();
    REQUIRE(store.initialize(nullptr, layout, storeConfig()));

    UploadQueue queue(store);
    CHECK(queue.flush());
    CHECK(queue.stats().uploadedBytes == 0);
    CHECK(queue.stats().uploadedRanges == 0);
    CHECK(queue.stats().inFlightFrames == 0);
}

TEST_CASE("UploadQueue coalesces contiguous builder ranges at enqueue") {
    InstanceStore store;
    REQUIRE(store.initialize(nullptr, makeLayout(), storeConfig()));

    UploadQueue queue(store, 3);
    const auto first = bytes(64, 0x11);
    const auto second = bytes(64, 0x22);
    const auto third = bytes(64, 0x33);
    REQUIRE(queue.enqueueCoalesced(0, first.data(), first.size()));
    REQUIRE(queue.enqueueCoalesced(64, second.data(), second.size()));
    REQUIRE(queue.enqueueCoalesced(128, third.data(), third.size()));

    UploadStats stats = queue.stats();
    CHECK(stats.pendingBytes == 192);
    CHECK(stats.pendingRanges == 1);

    REQUIRE(queue.flush());
    stats = queue.stats();
    CHECK(stats.uploadedBytes == 192);
    CHECK(stats.uploadedRanges == 1);
    CHECK(store.cpuData()[0] == std::byte{0x11});
    CHECK(store.cpuData()[64] == std::byte{0x22});
    CHECK(store.cpuData()[128] == std::byte{0x33});
}

#pragma once

#include <cstdint>

namespace hbg::render {

inline constexpr std::uint32_t kSkinningThreads = 64;

struct SkinningDispatch {
    std::uint32_t vertexCount = 0;
    std::uint32_t instanceCount = 0;
    std::uint32_t groups = 0;

    bool valid() const { return vertexCount != 0 && instanceCount != 0 && groups != 0; }
};

inline SkinningDispatch makeSkinningDispatch(const std::uint32_t vertexCount,
                                             const std::uint32_t instanceCount) {
    if (vertexCount == 0 || instanceCount == 0) {
        return {};
    }
    const std::uint64_t total =
        static_cast<std::uint64_t>(vertexCount) * static_cast<std::uint64_t>(instanceCount);
    if (total == 0 || total > UINT32_MAX) {
        return {};
    }
    return SkinningDispatch{vertexCount, instanceCount,
                            static_cast<std::uint32_t>((total + kSkinningThreads - 1u) / kSkinningThreads)};
}

} // namespace hbg::render

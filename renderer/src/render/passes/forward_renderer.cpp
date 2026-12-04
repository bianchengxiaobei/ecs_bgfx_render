#include "render/passes/forward_renderer.h"
#include "render/deformation/deformation_dispatch.h"

#include "asset/texture_loader.h"
#include "core/log.h"
#include "gfx/encoder.h"
#include "gfx/state.h"
#include "render/culling/draw_source.h"
#include "render/lighting/ltc_lut.h"
#include "render/passes/prepass_utils.h"
#include "render/scene/planar_light_style.h"
#include "render/scene/planar_shadow.h"
#include "render/scene/sprite_sort.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <tuple>
#include <unordered_set>

#ifndef HBG_SHADER_ROOT
#define HBG_SHADER_ROOT ""
#endif

namespace hbg::render {
namespace {

struct FullscreenVertex {
    float position[3];
};

constexpr FullscreenVertex kFullscreenVertices[] = {
    {{-1.0f, -1.0f, 0.0f}},
    {{3.0f, -1.0f, 0.0f}},
    {{-1.0f, 3.0f, 0.0f}},
};

struct SpritePassVertex {
    float x;
    float y;
    float z;
    float u;
    float v;
    std::uint32_t color;
    float alphaCutoff;
    float alphaClip;
    float softDistance;
    float secondaryMask;
    float tangentX;
    float tangentY;
    float tangentZ;
    float normalStrength;
    float bitangentX;
    float bitangentY;
    float bitangentZ;
    float normalSign;
};

bgfx::VertexLayout spritePassLayout() {
    bgfx::VertexLayout layout;
    layout.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Uint8, true)
        .add(bgfx::Attrib::TexCoord1, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord2, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord3, 4, bgfx::AttribType::Float)
        .end();
    return layout;
}

const bgfx::VertexLayout kSpritePassLayout = spritePassLayout();

bgfx::VertexLayout planarLightPassLayout() {
    bgfx::VertexLayout layout;
    layout.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .end();
    return layout;
}

const bgfx::VertexLayout kPlanarLightPassLayout = planarLightPassLayout();

struct PlanarLightPassVertex {
    float x;
    float y;
    float z;
    float r;
    float g;
    float b;
    float a;
    float u;
    float v;
};

bgfx::VertexLayout planarShadowPassLayout() {
    bgfx::VertexLayout layout;
    layout.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .end();
    return layout;
}

const bgfx::VertexLayout kPlanarShadowPassLayout = planarShadowPassLayout();

struct PlanarShadowPassVertex {
    float x;
    float y;
    float z;
};

constexpr std::uint32_t kPlanarShadowStencilMask = 0x01u;
constexpr std::uint32_t kPlanarShadowMarkStencil =
    BGFX_STENCIL_TEST_ALWAYS | BGFX_STENCIL_FUNC_REF(1) | BGFX_STENCIL_FUNC_RMASK(kPlanarShadowStencilMask) |
    BGFX_STENCIL_OP_FAIL_S_KEEP | BGFX_STENCIL_OP_FAIL_Z_KEEP | BGFX_STENCIL_OP_PASS_Z_REPLACE;
constexpr std::uint32_t kPlanarShadowClearStencil =
    BGFX_STENCIL_TEST_ALWAYS | BGFX_STENCIL_FUNC_REF(0) | BGFX_STENCIL_FUNC_RMASK(kPlanarShadowStencilMask) |
    BGFX_STENCIL_OP_FAIL_S_KEEP | BGFX_STENCIL_OP_FAIL_Z_KEEP | BGFX_STENCIL_OP_PASS_Z_REPLACE;
constexpr std::uint32_t kPlanarShadowProjectedStencil =
    BGFX_STENCIL_TEST_NOTEQUAL | BGFX_STENCIL_FUNC_REF(1) | BGFX_STENCIL_FUNC_RMASK(kPlanarShadowStencilMask) |
    BGFX_STENCIL_OP_FAIL_S_KEEP | BGFX_STENCIL_OP_FAIL_Z_KEEP | BGFX_STENCIL_OP_PASS_Z_KEEP;
constexpr std::uint32_t kPlanarShadowUnshadowStencil =
    BGFX_STENCIL_TEST_EQUAL | BGFX_STENCIL_FUNC_REF(1) | BGFX_STENCIL_FUNC_RMASK(kPlanarShadowStencilMask) |
    BGFX_STENCIL_OP_FAIL_S_KEEP | BGFX_STENCIL_OP_FAIL_Z_KEEP | BGFX_STENCIL_OP_PASS_Z_KEEP;

bool planarCasterAffectsLight(const PlanarShadowCaster& caster, const PlanarLight& light) {
    if (!caster.castsShadows && !caster.selfShadows) {
        return false;
    }
    return (caster.lightLayerMask & light.lightLayerMask) != 0;
}

float planarLightShadowRadius(const RenderScene& scene, const PlanarLight& light) {
    const Vec2 center(light.world.values[12], light.world.values[13]);
    float radius = std::isfinite(light.falloffDistance) ? std::max(light.falloffDistance, 0.0f) : 0.0f;
    if (light.shape == PlanarLightShape::Point && std::isfinite(light.pointOuterRadius)) {
        radius = std::max(radius, light.pointOuterRadius);
    }
    const std::uint64_t vertexEnd = static_cast<std::uint64_t>(light.vertexOffset) + light.vertexCount;
    if (vertexEnd <= scene.planarLightVertices.size()) {
        for (std::uint32_t index = 0; index < light.vertexCount; ++index) {
            const Vec3 world = transformPoint(light.world, scene.planarLightVertices[light.vertexOffset + index].position);
            const float dx = world.x - center.x;
            const float dy = world.y - center.y;
            radius = std::max(radius, std::sqrt(dx * dx + dy * dy));
        }
    }
    return radius;
}

std::uint32_t packSpriteColor(const Vec4& color) {
    const auto channel = [](const float value) {
        return static_cast<std::uint32_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    return channel(color.x) | (channel(color.y) << 8u) | (channel(color.z) << 16u) | (channel(color.w) << 24u);
}

void writeSpriteQuad(SpritePassVertex* vertices, std::uint32_t* indices, const Sprite& sprite,
                     const std::uint32_t secondaryMask, const bool maskPass,
                     const std::uint32_t baseVertex) {
    const float x0 = -sprite.pivot.x * sprite.size.x;
    const float x1 = (1.0f - sprite.pivot.x) * sprite.size.x;
    const float y0 = -sprite.pivot.y * sprite.size.y;
    const float y1 = (1.0f - sprite.pivot.y) * sprite.size.y;
    Vec3 corners[4];
    if (sprite.customGeometry) {
        for (std::size_t corner = 0; corner < 4; ++corner) {
            corners[corner] = sprite.vertices[corner];
        }
    } else {
        corners[0] = transformPoint(sprite.world, Vec3{x0, y0, 0.0f});
        corners[1] = transformPoint(sprite.world, Vec3{x1, y0, 0.0f});
        corners[2] = transformPoint(sprite.world, Vec3{x1, y1, 0.0f});
        corners[3] = transformPoint(sprite.world, Vec3{x0, y1, 0.0f});
    }
    const float u0 = sprite.uvRect.x;
    const float v0 = sprite.uvRect.y;
    const float u1 = sprite.uvRect.z;
    const float v1 = sprite.uvRect.w;
    const float uvs[4][2] = {{u0, v1}, {u1, v1}, {u1, v0}, {u0, v0}};
    const std::uint32_t color = packSpriteColor(sprite.color);
    const float clip = maskPass || sprite.alphaClip ? 1.0f : 0.0f;
    const float cutoff = maskPass ? sprite.maskCutoff : sprite.alphaCutoff;

    Vec3 tangent = sprite.customGeometry ? corners[1] - corners[0]
                                         : transformDirection(sprite.world, Vec3{1.0f, 0.0f, 0.0f});
    Vec3 bitangent = sprite.customGeometry ? corners[3] - corners[0]
                                           : transformDirection(sprite.world, Vec3{0.0f, 1.0f, 0.0f});
    if (length(tangent) < 1.0e-8f) {
        tangent = Vec3{1.0f, 0.0f, 0.0f};
    } else {
        tangent = normalize(tangent);
    }
    if (length(bitangent) < 1.0e-8f) {
        bitangent = Vec3{0.0f, 1.0f, 0.0f};
    } else {
        bitangent = normalize(bitangent);
    }
    float normalSign = 1.0f;
    const Vec3 worldNormal = normalize(transformDirection(sprite.world, Vec3{0.0f, 0.0f, 1.0f}));
    if (dot(cross(tangent, bitangent), worldNormal) < 0.0f) {
        normalSign = -1.0f;
    }
    const float normalStrength =
        sprite.normalImageIndex >= 0 ? std::max(sprite.normalMapStrength, 0.0f) : 0.0f;

    for (int corner = 0; corner < 4; ++corner) {
        SpritePassVertex& vertex = vertices[corner];
        vertex.x = corners[corner].x;
        vertex.y = corners[corner].y;
        vertex.z = corners[corner].z;
        vertex.u = uvs[corner][0];
        vertex.v = uvs[corner][1];
        vertex.color = color;
        vertex.alphaCutoff = cutoff;
        vertex.alphaClip = clip;
        vertex.softDistance = sprite.softDistance;
        vertex.secondaryMask = static_cast<float>(secondaryMask);
        vertex.tangentX = tangent.x;
        vertex.tangentY = tangent.y;
        vertex.tangentZ = tangent.z;
        vertex.normalStrength = normalStrength;
        vertex.bitangentX = bitangent.x;
        vertex.bitangentY = bitangent.y;
        vertex.bitangentZ = bitangent.z;
        vertex.normalSign = normalSign;
    }
    indices[0] = baseVertex;
    indices[1] = baseVertex + 1U;
    indices[2] = baseVertex + 2U;
    indices[3] = baseVertex;
    indices[4] = baseVertex + 2U;
    indices[5] = baseVertex + 3U;
}

constexpr uint16_t kInstanceStride = static_cast<uint16_t>(sizeof(float) * 16);
constexpr uint32_t kPickInstanceFloatCount = 20;
constexpr uint16_t kPickInstanceStride = static_cast<uint16_t>(sizeof(float) * kPickInstanceFloatCount);
constexpr uint32_t kInstancePropertyMask = 0xffu;
constexpr uint32_t kInstanceLightmapPropertyMask = 1u << 5;
constexpr uint32_t kInstanceSHPropertyMask = 1u << 6;
constexpr uint32_t kPickIdMask = 0x00ffffffu;

float pickAlphaThreshold(const EcsPickInstance& instance) {
    if (instance.baseColorFactor.w <= 0.0f) {
        return instance.alphaCutoff > 0.0f ? 2.0f : 0.0f;
    }
    const float cutoff = instance.alphaCutoff / instance.baseColorFactor.w;
    const float remapMin = std::min(instance.alphaRemapMin, instance.alphaRemapMax);
    const float remapMax = std::max(instance.alphaRemapMin, instance.alphaRemapMax);
    if (remapMax > remapMin) {
        return (cutoff - remapMin) / (remapMax - remapMin);
    }
    return remapMin < cutoff ? 2.0f : 0.0f;
}

constexpr uint64_t kMaxEcsShadowGpuBytes = 128ull << 20;
constexpr uint32_t kFallbackMaxTextureSize = 16384u;
constexpr uint32_t kMaxTextureUploadWidth = 65535u / sizeof(uint32_t);
constexpr bgfx::ViewId kClusterStatsBlitView = 4093;
constexpr bgfx::ViewId kProbeCaptureShadowViewBase = 3000;
constexpr bgfx::ViewId kProbeAtlasConvolveView = 3990;
constexpr bgfx::ViewId kProbeCaptureViewBase = 4000;
constexpr bgfx::ViewId kProbeCaptureBlitViewBase = 4010;
constexpr bgfx::ViewId kProbeCaptureMipViewBase = 4020;
constexpr uint32_t kProbeCaptureMaxResolution = 256;
constexpr uint32_t kProbeCaptureFaceCount = 6;

bool makeLightmapBudgetKey(const asset::LightmapSet& set, LightmapBudgetKey& key) {
    if (!set.contentHashValid || set.colors.empty()) {
        return false;
    }
    const asset::ImageAsset& first = set.colors.front();
    if (!first.valid()) {
        return false;
    }
    key = LightmapBudgetKey(set.contentHash, first.width, first.height,
                            set.textureLayerCount(),
                            static_cast<std::uint32_t>(asset::lightmapSetTargetFormat(set)),
                            set.layerStride(), set.hasDirections(), set.hasShadowMask());
    return true;
}

std::uint64_t lightmapTextureBytes(const gfx::TextureDesc& desc) {
    const std::uint64_t texelBytes =
        desc.format == gfx::TextureFormat::RGBA32F ? 16ull
                                                   : (desc.format == gfx::TextureFormat::RGBA8 ? 4ull : 0ull);
    if (texelBytes == 0 || desc.width == 0 || desc.height == 0 || desc.layers == 0) {
        return 0;
    }
    return static_cast<std::uint64_t>(desc.width) * desc.height * desc.layers * texelBytes;
}

std::uint32_t reserveLightmapAtlasCapacity(const std::uint32_t usedLayers) {
    if (usedLayers == 0) {
        return 0;
    }
    std::uint32_t capacity = 1;
    while (capacity <= usedLayers && capacity < kLightmapAtlasMaxLayers) {
        capacity <<= 1;
    }
    return capacity;
}

std::vector<std::uint64_t> lightmapLayerHashesForSet(const asset::LightmapSet& set,
                                                     const std::uint64_t hash) {
    if (set.packed && set.packed->valid && set.packed->contentHash == hash &&
        set.packed->layerHashes.size() == set.textureLayerCount()) {
        return set.packed->layerHashes;
    }
    return asset::computeLightmapSetLayerHashes(set);
}

bool makeLightmapTextureKey(const std::uint64_t hash, const Vec4& layout,
                            const gfx::TextureDesc& desc, LightmapBudgetKey& key) {
    if (hash == 0 || desc.width == 0 || desc.height == 0 || desc.layers == 0) {
        return false;
    }
    key = LightmapBudgetKey(hash, desc.width, desc.height, desc.layers,
                            static_cast<std::uint32_t>(desc.format),
                            static_cast<std::uint32_t>(layout.x + 0.5f), layout.y > 0.5f,
                            layout.z > 0.5f);
    return true;
}

uint8_t probeCaptureMipCount(const uint32_t resolution) {
    if (resolution == 0) {
        return 1;
    }
    uint8_t mips = 1;
    while (mips < kProbeCaptureMaxMips && (resolution >> mips) > 0) {
        ++mips;
    }
    return mips;
}

ForwardRenderer::ClusterStats summarizeClusterOffsets(const std::vector<uint32_t>& offsets) {
    ForwardRenderer::ClusterStats stats;
    if (offsets.size() < kLightCategoryCount) {
        return stats;
    }
    stats.valid = true;
    stats.clusters = static_cast<uint32_t>(offsets.size() / kLightCategoryCount);
    for (uint32_t cluster = 0; cluster < stats.clusters; ++cluster) {
        const uint32_t count = unpackClusterCount(offsets[cluster]);
        stats.activeClusters += count > 0 ? 1u : 0u;
        stats.maxLights = std::max(stats.maxLights, count);
    }
    return stats;
}

uint32_t packClearColor(const Vec3& color) {
    const auto channel = [](float value) {
        return static_cast<uint32_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    return (channel(color.x) << 24u) | (channel(color.y) << 16u) | (channel(color.z) << 8u) | 0xffu;
}

uint32_t packPlanarColor(const Vec4& color) {
    const auto channel = [](float value) {
        return static_cast<std::uint32_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
    };
    return (channel(color.x) << 24u) | (channel(color.y) << 16u) | (channel(color.z) << 8u) |
           channel(color.w);
}

Vec2 planarBlendFactors(PlanarLightBlendMode mode) {
    switch (mode) {
    case PlanarLightBlendMode::Additive:
        return Vec2(0.0f, 1.0f);
    case PlanarLightBlendMode::Multiply:
        return Vec2(1.0f, 0.0f);
    case PlanarLightBlendMode::Subtractive:
        return Vec2(0.0f, -1.0f);
    }
    return Vec2(1.0f, 0.0f);
}

uint32_t backendMaxTextureSize() {
    const bgfx::Caps* caps = bgfx::getCaps();
    return caps != nullptr && caps->limits.maxTextureSize != 0 ? caps->limits.maxTextureSize : kFallbackMaxTextureSize;
}

Vec4 lightListCapacityParams(uint32_t capacity) {
    const float listCapacity = static_cast<float>(capacity);
    return Vec4(static_cast<float>(lightListStrideFor(capacity)), listCapacity, listCapacity, listCapacity);
}

uint64_t transparentDepth(float distance) {
    const float clamped = std::clamp(distance, 0.0f, 100000.0f);
    return static_cast<uint64_t>(clamped * 100.0f);
}

shader::PassId forwardProgramPass(const asset::Material& material, bool instanced, bool propertyInstanced = false,
                                  bool propertyTexture = false, bool lightmapped = false) {
    const bool alphaClip = material.alphaMode == asset::AlphaMode::Mask;
    if (material.type == asset::MaterialType::Unlit) {
        if (instanced && propertyInstanced) {
            if (propertyTexture) {
                return alphaClip ? shader::PassId::ForwardUnlitPropertyAlphaClipTextureInstanced
                                 : shader::PassId::ForwardUnlitPropertyTextureInstanced;
            }
            return alphaClip ? shader::PassId::ForwardUnlitPropertyAlphaClipInstanced
                             : shader::PassId::ForwardUnlitBaseColorInstanced;
        }
        return instanced ? shader::PassId::ForwardUnlitInstanced : shader::PassId::ForwardUnlit;
    }
    if (instanced && propertyInstanced) {
        if (propertyTexture) {
            if (lightmapped) {
                return shader::PassId::ForwardLightmapTextureInstanced;
            }
            return alphaClip ? shader::PassId::ForwardPropertyAlphaClipTextureInstanced
                             : shader::PassId::ForwardPropertyTextureInstanced;
        }
        return alphaClip ? shader::PassId::ForwardPropertyAlphaClipInstanced
                         : shader::PassId::ForwardBaseColorInstanced;
    }
    return instanced ? shader::PassId::ForwardInstanced : shader::PassId::Forward;
}

float forwardMaterialFlags(uint64_t variantKey) {
    float flags = (variantKey & shader::MaterialVariantDoubleSided) != 0 ? 1.0f : 0.0f;
    if ((variantKey & shader::MaterialVariantNormalMap) != 0) {
        flags += 2.0f;
    }
    return flags;
}

shader::PassId shadowProgramPass(const asset::Material& material, uint32_t propertyMask, bool propertyTexture = false) {
    if (material.alphaMode == asset::AlphaMode::Mask && (propertyMask & kInstancePropertyMask) != 0) {
        return propertyTexture ? shader::PassId::ShadowPropertyTextureInstanced
                               : shader::PassId::ShadowPropertyInstanced;
    }
    return shader::PassId::ShadowInstanced;
}

uint64_t applyWindingState(uint64_t state, bool flipWinding, bool forceNoCull) {
    if (forceNoCull) {
        return state & ~(BGFX_STATE_CULL_CW | BGFX_STATE_CULL_CCW);
    }
    if (!flipWinding) {
        return state;
    }
    if ((state & BGFX_STATE_CULL_CW) != 0) {
        return (state & ~BGFX_STATE_CULL_CW) | BGFX_STATE_CULL_CCW;
    }
    if ((state & BGFX_STATE_CULL_CCW) != 0) {
        return (state & ~BGFX_STATE_CULL_CCW) | BGFX_STATE_CULL_CW;
    }
    return state;
}

uint64_t applyMaterialCullState(uint64_t state, asset::CullMode cullMode, bool flipWinding, bool forceNoCull) {
    state &= ~(BGFX_STATE_CULL_CW | BGFX_STATE_CULL_CCW);
    if (!forceNoCull) {
        if (cullMode == asset::CullMode::Back) {
            state |= BGFX_STATE_CULL_CW;
        } else if (cullMode == asset::CullMode::Front) {
            state |= BGFX_STATE_CULL_CCW;
        }
    }
    return applyWindingState(state, flipWinding, false);
}

uint64_t pickState(asset::CullMode cullMode, bool flipWinding) {
    return applyMaterialCullState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_DEPTH_TEST_LEQUAL, cullMode,
                                  flipWinding, false);
}

bool pickFlipWinding(const EcsPickInstance& instance) {
    return instance.cullMode != asset::CullMode::Off && hasNegativeDeterminant(instance.world);
}

uint64_t forwardState(const asset::Material& material, bool transparent, bool depthPrepass, bool flipWinding = false,
                      bool forceNoCull = false) {
    uint64_t state = gfx::state::kOpaqueNoCull;
    if (transparent) {
        state = gfx::state::kTransparent & ~BGFX_STATE_CULL_CW;
    } else if (depthPrepass) {
        state = gfx::state::kForwardOpaqueNoCull;
    } else if (material.alphaMode == asset::AlphaMode::Mask) {
        state = gfx::state::kAlphaTest & ~BGFX_STATE_CULL_CW;
    }
    return applyMaterialCullState(state, material.cullMode, flipWinding, forceNoCull);
}

uint64_t prepassState(const asset::Material& material, bool flipWinding = false, bool forceNoCull = false) {
    return applyMaterialCullState(gfx::state::kPrepassNoCull, material.cullMode, flipWinding, forceNoCull);
}

uint64_t prepassDepthState(const asset::Material& material, bool flipWinding = false, bool forceNoCull = false) {
    return applyMaterialCullState(gfx::state::kDepthOnly & ~BGFX_STATE_CULL_CW, material.cullMode, flipWinding,
                                  forceNoCull);
}

uint64_t gbufferState(const asset::Material& material, bool flipWinding = false, bool forceNoCull = false) {
    return applyMaterialCullState(gfx::state::kGBufferNoCull, material.cullMode, flipWinding, forceNoCull);
}

uint64_t motionVectorState(const asset::Material& material, bool flipWinding = false, bool forceNoCull = false) {
    return applyMaterialCullState(gfx::state::kMotionVectorsNoCull, material.cullMode, flipWinding, forceNoCull);
}

uint64_t shadowState(const asset::Material& material, bool forceDoubleSided = false, bool flipWinding = false,
                     bool forceNoCull = false) {
    const asset::CullMode cullMode = forceDoubleSided ? asset::CullMode::Off : material.cullMode;
    return applyMaterialCullState(gfx::state::kShadowCaster & ~BGFX_STATE_CULL_CW, cullMode, flipWinding, forceNoCull);
}

uint64_t debugMaterialState(const asset::Material& material, bool flipWinding = false, bool forceNoCull = false) {
    return applyMaterialCullState(gfx::state::kDebugMaterialNoCull, material.cullMode, flipWinding, forceNoCull);
}

bool isMaterialDebug(DebugDisplayMode mode) {
    return mode == DebugDisplayMode::Albedo || mode == DebugDisplayMode::Roughness;
}

bool isApvDebug(DebugDisplayMode mode) {
    return mode == DebugDisplayMode::ApvBrickLevel ||
           mode == DebugDisplayMode::ApvProbeValidity ||
           mode == DebugDisplayMode::ApvSkyOcclusion;
}

float apvDebugChannel(DebugDisplayMode mode) {
    switch (mode) {
    case DebugDisplayMode::ApvBrickLevel:
        return 0.0f;
    case DebugDisplayMode::ApvProbeValidity:
        return 1.0f;
    case DebugDisplayMode::ApvSkyOcclusion:
        return 2.0f;
    default:
        return 0.0f;
    }
}
bool isGbufferDebug(DebugDisplayMode mode) {
    return mode == DebugDisplayMode::Albedo || mode == DebugDisplayMode::Roughness ||
           mode == DebugDisplayMode::Metallic || mode == DebugDisplayMode::AmbientOcclusion ||
           mode == DebugDisplayMode::Emissive;
}

float gbufferDebugMode(DebugDisplayMode mode) {
    switch (mode) {
    case DebugDisplayMode::Albedo:
        return 0.0f;
    case DebugDisplayMode::Roughness:
        return 1.0f;
    case DebugDisplayMode::Metallic:
        return 2.0f;
    case DebugDisplayMode::AmbientOcclusion:
        return 3.0f;
    case DebugDisplayMode::Emissive:
        return 4.0f;
    default:
        return 0.0f;
    }
}

bool framebufferFormatSupported(gfx::TextureFormat format) {
    const bgfx::Caps* caps = bgfx::getCaps();
    if (caps == nullptr) {
        return false;
    }
    const bgfx::TextureFormat::Enum native = gfx::toBgfx(format);
    return native != bgfx::TextureFormat::Count && (caps->formats[native] & BGFX_CAPS_FORMAT_TEXTURE_FRAMEBUFFER) != 0;
}

gfx::TextureHandle createSolidTexture(gfx::ResourceManager& resources, uint8_t red, uint8_t green, uint8_t blue,
                                      uint8_t alpha, const char* name) {
    const std::array<uint8_t, 4> pixel = {red, green, blue, alpha};
    gfx::TextureDesc desc;
    desc.width = 1;
    desc.height = 1;
    desc.format = gfx::TextureFormat::RGBA8;
    desc.data = pixel.data();
    desc.dataSize = static_cast<uint32_t>(pixel.size());
    desc.flags = BGFX_SAMPLER_UVW_CLAMP;
    desc.name = name;
    return resources.createTexture(desc);
}

Camera fallbackCamera(const RenderScene& scene, float aspect) {
    const Bounds& bounds = scene.bounds;
    const Vec3 center = bounds.valid() ? (bounds.min + bounds.max) * 0.5f : Vec3(0.0f, 0.0f, 0.0f);
    const float radius = bounds.valid() ? std::max(length(bounds.max - bounds.min) * 0.5f, 0.1f) : 1.0f;
    const float fov = 0.78539816339f;
    const float distance = radius / std::tan(fov * 0.5f) * 1.15f;
    const Vec3 position = center + Vec3(0.0f, 0.0f, distance);
    const Mat4 view = lookAtRH(position, center, Vec3(0.0f, 1.0f, 0.0f));

    Camera camera;
    camera.world = inverse(view);
    camera.yfov = fov;
    camera.aspect = aspect;
    camera.nearClip = std::max(radius * 0.01f, 0.01f);
    camera.farClip = radius * 20.0f + distance;
    return camera;
}

} // namespace

bool ForwardRenderer::shadowsActive() const {
    return m_shadowsEnabled && m_frameSettings.isEnabled(FrameSettingsField::ShadowMaps);
}

bool ForwardRenderer::contactShadowsActive() const {
    return shadowsActive() && m_shadowSettings.contactShadows.enabled &&
           m_frameSettings.resolveMsaaSamples(m_pipelineSettings) == MSAASamples::None &&
           m_frameSettings.isEnabled(FrameSettingsField::ContactShadows) && m_pipelineSettings.supportContactShadows;
}

bool ForwardRenderer::motionVectorsActive() const {
    return m_frameSettings.isEnabled(FrameSettingsField::MotionVectors);
}

bool ForwardRenderer::objectMotionVectorsActive() const {
    return motionVectorsActive() && m_frameSettings.isEnabled(FrameSettingsField::ObjectMotionVectors);
}

const char* ForwardRenderer::deferredUnavailableReason() const {
    if (m_frameSettings.litShaderMode() != LitShaderMode::Deferred) {
        return "lit shader mode is forward";
    }
    if (m_pipelineSettings.supportedLitShaderMode == SupportedLitShaderMode::ForwardOnly) {
        return "pipeline supports forward only";
    }
    if (m_frameSettings.resolveMsaaSamples(m_pipelineSettings) != MSAASamples::None) {
        return "MSAA is not supported in deferred v1";
    }

    const bgfx::Caps* caps = bgfx::getCaps();
    if (caps == nullptr) {
        return "bgfx capabilities are unavailable";
    }
    if (caps->limits.maxFBAttachments < 5) {
        return "backend supports fewer than five framebuffer attachments";
    }
    if (selectDepthFormat() != gfx::TextureFormat::D24S8) {
        return "D24S8 depth-stencil is unavailable";
    }

    constexpr std::array<gfx::TextureFormat, 4> kGBufferFormats = {
        gfx::TextureFormat::RGBA8,
        gfx::TextureFormat::RGBA8,
        gfx::TextureFormat::RGBA8,
        gfx::TextureFormat::RGBA16F,
    };
    for (gfx::TextureFormat format : kGBufferFormats) {
        if (!framebufferFormatSupported(format)) {
            return "one or more GBuffer formats are not framebuffer-capable";
        }
    }
    return nullptr;
}

bool ForwardRenderer::ensureGBufferTextures(uint16_t renderWidth, uint16_t renderHeight) {
    if (m_resources == nullptr || renderWidth == 0 || renderHeight == 0) {
        return false;
    }
    m_deferredLightLayersActive = m_pipelineSettings.supportLightLayers;
    if (m_gbufferWidth == renderWidth && m_gbufferHeight == renderHeight && m_gbufferLightmapTexture.valid() &&
        m_gbufferShadowMaskTexture.valid() &&
        std::all_of(m_gbufferTextures.begin(), m_gbufferTextures.end(),
                    [](gfx::TextureHandle texture) { return texture.valid(); })) {
        return true;
    }

    releaseGBufferTextures();
    constexpr std::array<gfx::TextureFormat, 4> kFormats = {
        gfx::TextureFormat::RGBA8,
        gfx::TextureFormat::RGBA8,
        gfx::TextureFormat::RGBA8,
        gfx::TextureFormat::RGBA16F,
    };
    constexpr std::array<const char*, 4> kNames = {
        "gbuffer.baseColor",
        "gbuffer.material",
        "gbuffer.normal",
        "gbuffer.emissive",
    };
    for (std::size_t index = 0; index < m_gbufferTextures.size(); ++index) {
        gfx::TextureDesc desc;
        desc.width = renderWidth;
        desc.height = renderHeight;
        desc.format = kFormats[index];
        desc.renderTarget = true;
        desc.computeWrite = index == 1;
        desc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
        desc.name = kNames[index];
        m_gbufferTextures[index] = m_resources->createTexture(desc);
        if (!m_gbufferTextures[index].valid()) {
            HBG_LOGE("forward renderer: failed to create GBuffer target '{}'", kNames[index]);
            releaseGBufferTextures();
            return false;
        }
    }
    gfx::TextureDesc lightmapDesc;
    lightmapDesc.width = renderWidth;
    lightmapDesc.height = renderHeight;
    lightmapDesc.format = gfx::TextureFormat::RGBA16F;
    lightmapDesc.renderTarget = true;
    lightmapDesc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    lightmapDesc.name = "gbuffer.lightmap";
    m_gbufferLightmapTexture = m_resources->createTexture(lightmapDesc);
    if (!m_gbufferLightmapTexture.valid()) {
        HBG_LOGE("forward renderer: failed to create GBuffer lightmap target");
        releaseGBufferTextures();
        return false;
    }
    gfx::TextureDesc shadowMaskDesc;
    shadowMaskDesc.width = renderWidth;
    shadowMaskDesc.height = renderHeight;
    shadowMaskDesc.format = gfx::TextureFormat::RGBA16F;
    shadowMaskDesc.renderTarget = true;
    shadowMaskDesc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    shadowMaskDesc.name = "gbuffer.shadowMask";
    m_gbufferShadowMaskTexture = m_resources->createTexture(shadowMaskDesc);
    if (!m_gbufferShadowMaskTexture.valid()) {
        HBG_LOGE("forward renderer: failed to create GBuffer shadow mask target");
        releaseGBufferTextures();
        return false;
    }
    m_deferredLightLayersActive = m_pipelineSettings.supportLightLayers;
    m_gbufferWidth = renderWidth;
    m_gbufferHeight = renderHeight;
    return true;
}

void ForwardRenderer::releaseGBufferTextures() {
    if (m_resources != nullptr) {
        for (gfx::TextureHandle& texture : m_gbufferTextures) {
            if (texture.valid()) {
                m_resources->destroyTexture(texture);
            }
            texture = {};
        }
        if (m_gbufferLightmapTexture.valid()) {
            m_resources->destroyTexture(m_gbufferLightmapTexture);
        }
        if (m_gbufferShadowMaskTexture.valid()) {
            m_resources->destroyTexture(m_gbufferShadowMaskTexture);
        }
    } else {
        m_gbufferTextures.fill({});
    }
    m_gbufferLightmapTexture = {};
    m_gbufferShadowMaskTexture = {};
    m_deferredLightLayersActive = false;
    m_deferredStaticShadowMaskActive = false;
    m_gbufferWidth = 0;
    m_gbufferHeight = 0;
}

bool ForwardRenderer::ensureDecalTextures(uint16_t renderWidth, uint16_t renderHeight) {
    if (m_resources == nullptr || renderWidth == 0 || renderHeight == 0) {
        return false;
    }
    if (m_decalWidth == renderWidth && m_decalHeight == renderHeight &&
        std::all_of(m_decalTextures.begin(), m_decalTextures.end(),
                    [](gfx::TextureHandle texture) { return texture.valid(); })) {
        return true;
    }

    releaseDecalTextures();
    constexpr std::array<const char*, 3> kNames = {
        "decal.dbuffer0",
        "decal.dbuffer1",
        "decal.dbuffer2",
    };
    for (std::size_t index = 0; index < m_decalTextures.size(); ++index) {
        gfx::TextureDesc desc;
        desc.width = renderWidth;
        desc.height = renderHeight;
        desc.format = gfx::TextureFormat::RGBA8;
        desc.renderTarget = true;
        desc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
        desc.name = kNames[index];
        m_decalTextures[index] = m_resources->createTexture(desc);
        if (!m_decalTextures[index].valid()) {
            HBG_LOGE("forward renderer: failed to create DBuffer target '{}'", kNames[index]);
            releaseDecalTextures();
            return false;
        }
    }
    m_decalWidth = renderWidth;
    m_decalHeight = renderHeight;
    return true;
}

void ForwardRenderer::releaseDecalTextures() {
    if (m_resources != nullptr) {
        for (gfx::TextureHandle& texture : m_decalTextures) {
            if (texture.valid()) {
                m_resources->destroyTexture(texture);
            }
            texture = {};
        }
    } else {
        m_decalTextures.fill({});
    }
    m_decalWidth = 0;
    m_decalHeight = 0;
}

gfx::TextureFormat ForwardRenderer::selectHdrFormat() const {
    const gfx::TextureFormat requested = m_pipelineSettings.colorBufferFormat == ColorBufferFormat::R16G16B16A16F
                                             ? gfx::TextureFormat::RGBA16F
                                             : gfx::TextureFormat::RG11B10F;
    if (framebufferFormatSupported(requested)) {
        return requested;
    }
    const gfx::TextureFormat fallback =
        requested == gfx::TextureFormat::RG11B10F ? gfx::TextureFormat::RGBA16F : gfx::TextureFormat::RG11B10F;
    if (!m_formatWarningLogged) {
        HBG_LOGW("pipeline color buffer format {} is not framebuffer-capable; using {}",
                 gfx::textureFormatName(requested), gfx::textureFormatName(fallback));
        m_formatWarningLogged = true;
    }
    return fallback;
}

gfx::TextureFormat ForwardRenderer::selectDepthFormat() const {
    gfx::TextureFormat requested = gfx::TextureFormat::D24S8;
    switch (m_pipelineSettings.depthBufferFormat) {
    case DepthBufferFormat::Auto:
    case DepthBufferFormat::D24S8:
        requested = gfx::TextureFormat::D24S8;
        break;
    case DepthBufferFormat::D32F:
        requested = gfx::TextureFormat::D32F;
        break;
    case DepthBufferFormat::D16:
        requested = gfx::TextureFormat::D16;
        break;
    }
    if (framebufferFormatSupported(requested)) {
        return requested;
    }
    constexpr std::array<gfx::TextureFormat, 3> kFallbacks = {
        gfx::TextureFormat::D24S8,
        gfx::TextureFormat::D32F,
        gfx::TextureFormat::D16,
    };
    for (gfx::TextureFormat format : kFallbacks) {
        if (framebufferFormatSupported(format)) {
            if (!m_formatWarningLogged) {
                HBG_LOGW("pipeline depth buffer format {} is not framebuffer-capable; using {}",
                         gfx::textureFormatName(requested), gfx::textureFormatName(format));
                m_formatWarningLogged = true;
            }
            return format;
        }
    }
    return requested;
}

gfx::TextureFormat ForwardRenderer::selectNormalFormat() const {
    if (framebufferFormatSupported(gfx::TextureFormat::RGBA8)) {
        return gfx::TextureFormat::RGBA8;
    }
    HBG_LOGW("RGBA8 normal buffer is not framebuffer-capable; using RGBA16F");
    return gfx::TextureFormat::RGBA16F;
}

gfx::TextureFormat ForwardRenderer::selectMotionVectorFormat() const {
    if (framebufferFormatSupported(gfx::TextureFormat::RG16F)) {
        return gfx::TextureFormat::RG16F;
    }
    HBG_LOGW("RG16F motion-vector buffer is not framebuffer-capable; using RGBA16F");
    return gfx::TextureFormat::RGBA16F;
}

gfx::TextureFormat ForwardRenderer::selectDepthPyramidFormat() const {
    if (framebufferFormatSupported(gfx::TextureFormat::RG32F)) {
        return gfx::TextureFormat::RG32F;
    }
    HBG_LOGW("RG32F depth pyramid is not framebuffer-capable; using RGBA32F");
    return gfx::TextureFormat::RGBA32F;
}

gfx::TextureFormat ForwardRenderer::selectSsaoFormat() const {
    if (framebufferFormatSupported(gfx::TextureFormat::R8)) {
        return gfx::TextureFormat::R8;
    }
    HBG_LOGW("R8 SSAO target is not framebuffer-capable; using RGBA8");
    return gfx::TextureFormat::RGBA8;
}

void ForwardRenderer::syncTaaJitter() {
    const TaaSettings& taa = m_postProcessChain.settings().taa;
    m_viewState.setJitterScale(taa.jitterScale);
    m_jitterEnabled = taa.enabled;
}

void ForwardRenderer::setExternalVfxPassCallback(ExternalVfxPassCallback callback) {
    m_externalVfxPassCallback = std::move(callback);
}

void ForwardRenderer::setExternalVideoPassCallback(ExternalVideoPassCallback callback) {
    m_externalVideoPassCallback = std::move(callback);
}

void ForwardRenderer::setExternalDebugPassCallback(ExternalDebugPassCallback callback) {
    m_externalDebugPassCallback = std::move(callback);
}

void ForwardRenderer::setExternalDynamicMeshPassCallback(ExternalDynamicMeshPassCallback callback) {
    m_externalDynamicMeshPassCallback = std::move(callback);
}

void ForwardRenderer::setExternalTerrainSplatPassCallback(
    ExternalTerrainSplatPassCallback callback) {
    m_externalTerrainSplatPassCallback = std::move(callback);
}

void ForwardRenderer::setDrawSource(const EcsDrawSource* source) {
    if (m_ecsDrawSource == source) {
        return;
    }
    if (m_ecsDrawSource != nullptr) {
        m_ecsDrawSource->clearOcclusionData();
    }
    m_ecsDrawSource = source;
    m_hiZReady = false;
    m_hiZReadyDepth.clear();
    m_pickInstances.clear();
    m_pickResult = {};
    m_pickRequested = false;
    m_pickQueued = false;
    m_pickPassRecorded = false;
    m_pickMode = PickMode::None;
    m_queuedPickMode = PickMode::None;
    m_pickReadbackBox = false;
    m_pickSceneObjects = false;
    m_selectedPickSlot = UINT32_MAX;
    m_selectedPickValid = false;
    m_selectedPick = {};
}

void ForwardRenderer::setEcsOcclusionEnabled(bool enabled) {
    if (m_ecsOcclusionEnabled == enabled) {
        return;
    }
    m_ecsOcclusionEnabled = enabled;
    if (!enabled) {
        if (m_ecsDrawSource != nullptr) {
            m_ecsDrawSource->clearOcclusionData();
        }
        m_hiZMaxRecorded = false;
        m_hiZReady = false;
        m_hiZReadyDepth.clear();
    }
}

void ForwardRenderer::requestPick(const float normalizedX, const float normalizedY) {
    m_pickX = std::clamp(normalizedX, 0.0f, 1.0f);
    m_pickY = std::clamp(normalizedY, 0.0f, 1.0f);
    m_pickMode = PickMode::Point;
    m_pickSceneObjects = false;
    m_scenePickObjectLimit = UINT32_MAX;
    m_pickResult = {};
    if (m_pickRequested || m_pickPassRecorded || m_pickReadbackPending) {
        m_pickQueued = true;
        m_queuedPickMode = PickMode::Point;
        return;
    }
    m_pickRequested = true;
}

void ForwardRenderer::requestScenePick(const float normalizedX, const float normalizedY, const uint32_t objectCount) {
    m_pickX = std::clamp(normalizedX, 0.0f, 1.0f);
    m_pickY = std::clamp(normalizedY, 0.0f, 1.0f);
    m_pickMode = PickMode::Point;
    m_pickSceneObjects = true;
    m_scenePickObjectLimit = objectCount;
    m_pickResult = {};
    if (m_pickRequested || m_pickPassRecorded || m_pickReadbackPending) {
        m_pickQueued = true;
        m_queuedPickMode = PickMode::Point;
        return;
    }
    m_pickRequested = true;
}

void ForwardRenderer::requestBoxPick(const float normalizedX0, const float normalizedY0, const float normalizedX1,
                                     const float normalizedY1) {
    const float x0 = std::clamp(normalizedX0, 0.0f, 1.0f);
    const float y0 = std::clamp(normalizedY0, 0.0f, 1.0f);
    const float x1 = std::clamp(normalizedX1, 0.0f, 1.0f);
    const float y1 = std::clamp(normalizedY1, 0.0f, 1.0f);
    m_pickBoxX0 = std::min(x0, x1);
    m_pickBoxY0 = std::min(y0, y1);
    m_pickBoxX1 = std::max(x0, x1);
    m_pickBoxY1 = std::max(y0, y1);
    m_pickMode = PickMode::Box;
    m_pickSceneObjects = false;
    m_scenePickObjectLimit = UINT32_MAX;
    m_pickResult = {};
    if (m_pickRequested || m_pickPassRecorded || m_pickReadbackPending) {
        m_pickQueued = true;
        m_queuedPickMode = PickMode::Box;
        return;
    }
    m_pickRequested = true;
}

void ForwardRenderer::clearPickResult() {
    m_pickResult = {};
}

void ForwardRenderer::setSelectedPickSlot(const uint32_t slot) {
    if (m_selectedPickSlot == slot) {
        return;
    }
    m_selectedPickSlot = slot;
    m_selectedPickValid = false;
    m_selectedPick = {};
}

void ForwardRenderer::setGpuLightListEnabled(bool enabled) {
    if (m_gpuLightListEnabled == enabled) {
        return;
    }
    m_gpuLightListEnabled = enabled;
    m_pipelineSettings.supportGpuLightList = enabled;
    m_gpuLightListWarningLogged = false;
}

void ForwardRenderer::setGpuLightListBufferEnabled(bool enabled) {
    if (m_gpuLightListBufferEnabled == enabled) {
        return;
    }
    m_gpuLightListBufferEnabled = enabled;
    m_pipelineSettings.supportGpuLightListBuffers = enabled;
    m_gpuLightListWarningLogged = false;
}

void ForwardRenderer::setSettings(const PipelineSettings& pipelineSettings, const FrameSettings& frameSettings) {
    m_pipelineSettings = pipelineSettings;
    m_pipelineSettings.lightListCapacity = sanitizeLightListCapacity(m_pipelineSettings.lightListCapacity);
    m_cookieAtlas.configure(m_pipelineSettings.cookieAtlasSize, m_pipelineSettings.supportCookieAtlas);
    m_lightListCapacity = m_pipelineSettings.lightListCapacity;
    m_lightListTextureCapacity = m_lightListCapacity;
    m_lightListEffectiveCapacity = m_lightListCapacity;
    m_lightListCapacityWarningLogged = false;
    m_objectUniforms.lightLayerMask = Vec4(static_cast<float>(kRenderingLayersMask), 0.0f, 0.0f, 0.0f);
    m_frameSettings = frameSettings;
    m_frameSettings.sanitize(m_pipelineSettings);
    setGpuLightListEnabled(m_pipelineSettings.supportGpuLightList);
    setGpuLightListBufferEnabled(m_pipelineSettings.supportGpuLightListBuffers);
    m_postProcessChain.setSettings(m_postProcessSettings, m_pipelineSettings, m_frameSettings);
    syncTaaJitter();
    m_formatWarningLogged = false;
    m_deferredFallbackLogged = false;
    m_decalFallbackLogged = false;
    HBG_LOGI("frame settings: lit={} shadows={} opaque={} transparent={} postprocess={} motionVectors={} "
             "lightLayers={}",
             m_frameSettings.litShaderMode() == LitShaderMode::Deferred ? "deferred" : "forward",
             m_frameSettings.isEnabled(FrameSettingsField::ShadowMaps),
             m_frameSettings.isEnabled(FrameSettingsField::OpaqueObjects),
             m_frameSettings.isEnabled(FrameSettingsField::TransparentObjects),
             m_frameSettings.isEnabled(FrameSettingsField::Postprocess),
             m_frameSettings.isEnabled(FrameSettingsField::MotionVectors),
             m_pipelineSettings.supportLightLayers ? "true" : "false");
}

bool ForwardRenderer::setShadowSettings(const ShadowSettings& settings) {
    m_shadowSettings = settings;
    sanitizeShadowSettings(m_shadowSettings);
    updateContactShadowUniforms();
    if (!m_valid) {
        return true;
    }
    const bool mainReady = m_shadowManager.setSettings(m_shadowSettings);
    if (m_probeCaptureShadowReady) {
        destroyProbeCaptureShadowFramebuffers();
        ShadowSettings captureSettings = m_shadowSettings;
        captureSettings.cachedPunctualShadows = false;
        captureSettings.cachedAreaShadows = false;
        if (!m_probeCaptureShadowManager.setSettings(captureSettings)) {
            releaseProbeCaptureShadowResources();
            HBG_LOGW("probes: per-face capture shadow atlas update failed; using main shadow bindings");
        } else {
            createProbeCaptureShadowFramebuffers();
            if (!m_probeCaptureDirectionalShadowFrameBuffer.valid() ||
                !m_probeCapturePunctualShadowFrameBuffer.valid() || !m_probeCaptureAreaShadowFrameBuffer.valid()) {
                releaseProbeCaptureShadowResources();
                HBG_LOGW("probes: per-face capture shadow framebuffer update failed; using main shadow bindings");
            }
        }
    }
    return mainReady;
}

void ForwardRenderer::updateContactShadowUniforms() {
    const ContactShadowSettings& contact = m_shadowSettings.contactShadows;
    m_contactUniforms.params =
        Vec4(contact.length, contact.distanceScaleFactor, contact.minDistance, contact.maxDistance);
    m_contactUniforms.params2 =
        Vec4(contact.fadeDistance, contact.fadeInDistance, contact.rayBias, contact.thicknessScale);
    m_contactUniforms.params3 = Vec4(static_cast<float>(contact.sampleCount), contact.opacity,
                                     contact.directionalOnly ? 1.0f : 0.0f, contact.halfResolution ? 1.0f : 0.0f);
    m_contactUniforms.params4 = Vec4(0.0f, 0.0f, 0.0f, 0.0f);
}

void ForwardRenderer::setPostProcessSettings(const PostProcessSettings& settings) {
    m_postProcessSettings = settings;
    sanitizePostProcessSettings(m_postProcessSettings);
    m_postProcessChain.setSettings(m_postProcessSettings, m_pipelineSettings, m_frameSettings);
    syncTaaJitter();
}

void ForwardRenderer::setPostProcessProfile(const PostProcessProfile& profile) {
    m_postProcessSettings = profile.settings;
    sanitizePostProcessSettings(m_postProcessSettings);
    m_postProcessChain.setProfile(profile, m_pipelineSettings, m_frameSettings);
    syncTaaJitter();
}

void ForwardRenderer::setSsaoSettings(const SsaoSettings& settings) {
    const bool temporalChanged = m_ssaoSettings.temporalAccumulation != settings.temporalAccumulation;
    m_ssaoSettings = settings;
    sanitizeSsaoSettings(m_ssaoSettings);
    if (temporalChanged || !m_ssaoSettings.temporalAccumulation) {
        releaseSsaoHistory();
        m_ssaoTemporalFallbackLogged = false;
    }
}

void ForwardRenderer::setSsrSettings(const SsrSettings& settings) {
    const bool temporalChanged = m_ssrSettings.temporalAccumulation != settings.temporalAccumulation;
    m_ssrSettings = settings;
    sanitizeSsrSettings(m_ssrSettings);
    if (temporalChanged || !m_ssrSettings.temporalAccumulation) {
        releaseSsrHistory();
    }
}

void ForwardRenderer::setSsgiSettings(const SsgiSettings& settings) {
    const bool temporalChanged = m_ssgiSettings.temporalAccumulation != settings.temporalAccumulation;
    m_ssgiSettings = settings;
    sanitizeSsgiSettings(m_ssgiSettings);
    if (temporalChanged || !m_ssgiSettings.temporalAccumulation) {
        releaseSsgiHistory();
    }
}

void ForwardRenderer::setVolumetricFogSettings(const VolumetricFogSettings& settings) {
    m_volumetricFogSettings = settings;
    sanitizeVolumetricFogSettings(m_volumetricFogSettings);
    m_volumetricFogLogged = false;
    releaseVolumetricFogHistory();
    m_volumetricFogActive = false;
    m_volumetricFogSteps = 0;
    m_volumetricFogWidth = 0;
    m_volumetricFogHeight = 0;
    m_volumetricFogTemporalActive = false;
    m_volumetricFogPunctualLights = 0;
    m_volumetricFogLocalVolumes = 0;
    m_volumetricFogLocalMasks = 0;
}

void ForwardRenderer::setRenderScale(float scale) {
    const float sanitized = std::clamp(scale, 0.1f, 1.0f);
    if (sanitized == m_renderScale) {
        return;
    }
    m_renderScale = sanitized;
    m_viewState.resetHistory();
    m_postProcessChain.resetHistory();
}

bool ForwardRenderer::init(gfx::ResourceManager& resources, const RenderScene& scene, uint16_t width, uint16_t height) {
    m_resources = &resources;
    m_width = width;
    m_height = height;
    m_sceneAssetSyncFailed = false;
    m_postProcessWallTotalMs = 0.0;
    m_postProcessWallFrames = 0;
    m_probeGpuAtlasFailureLogged = false;
    m_lightmapActiveSetMask.clear();
    m_lightmapResidentSetMask.clear();
    m_lightmapLastActiveFrame.clear();
    m_lightmapResidentRestoreStalled = false;
    m_lightmapResidentBytes = 0;
    m_lightmapResidentPendingBytes = 0;
    setSettings(PipelineSettings::defaults(), FrameSettings::defaults(FrameSettingsRenderType::Camera));

    if (!m_materialSystem.init(resources, scene)) {
        HBG_LOGE("forward renderer: material system initialization failed");
        return false;
    }
    m_materialSamplers = m_materialSystem.samplers();
    const bool deferredLightmapUpload = !scene.lightmapSets.empty() && m_lightmapResidentSetBudget != 0;
    if (!deferredLightmapUpload && !ensureLightmapTexture(resources, scene)) {
        HBG_LOGW("lightmap: texture array upload failed; lightmapped entities will be dark");
    }
    m_lightmapRevision = scene.lightmapRevision;
    m_lightmapResidencyDirty = deferredLightmapUpload;

    if (!ensureLocalFogMaskTextures(resources, scene)) {
        HBG_LOGW("local fog: mask texture upload failed; masked volumes will use constant density");
    }

    if (!m_shaderLibrary.init(resources, HBG_SHADER_ROOT)) {
        HBG_LOGE("forward renderer: shader library initialization failed (root='{}')", HBG_SHADER_ROOT);
        return false;
    }
    if (!m_globalBinder.init(resources) || !m_passBinder.init(resources) || !m_clusterBinder.init(resources) ||
        !m_ssaoBinder.init(resources) || !m_ssrBinder.init(resources) || !m_ssgiBinder.init(resources) ||
        !m_decalBinder.init(resources) || !m_materialBinder.init(resources) || !m_objectBinder.init(resources) ||
        !m_prepassBinder.init(resources) || !m_environmentBinder.init(resources) || !m_probeBinder.init(resources) ||
        !m_apvBinder.init(resources) || !m_debugBinder.init(resources) || !m_fogBinder.init(resources) ||
        !m_contactBinder.init(resources)) {
        HBG_LOGE("forward renderer: uniform block initialization failed");
        return false;
    }
    std::string apvError;
    if (!m_apvGpu.init(resources, &apvError)) {
        HBG_LOGW("forward renderer: APV GPU initialization failed: {}", apvError);
    }
    sanitizeShadowSettings(m_shadowSettings);
    if (!m_shadowManager.init(resources, m_shadowSettings)) {
        HBG_LOGE("forward renderer: shadow manager initialization failed");
        return false;
    }

    gfx::TextureDesc lightDataDesc;
    lightDataDesc.width = static_cast<uint16_t>(kLightDataTextureWidth);
    lightDataDesc.height = static_cast<uint16_t>(kLightDataTextureRows);
    lightDataDesc.format = gfx::TextureFormat::RGBA32F;
    lightDataDesc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    lightDataDesc.name = "lighting.lightData";
    m_lightDataTexture = resources.createTexture(lightDataDesc);

    gfx::TextureDesc lightScreenBoundsDesc;
    lightScreenBoundsDesc.width = static_cast<uint16_t>(kMaxGpuLights * 2u);
    lightScreenBoundsDesc.height = 1;
    lightScreenBoundsDesc.format = gfx::TextureFormat::RGBA32F;
    lightScreenBoundsDesc.computeWrite = true;
    lightScreenBoundsDesc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    lightScreenBoundsDesc.name = "lighting.lightScreenBounds";
    m_lightScreenBoundsTexture = resources.createTexture(lightScreenBoundsDesc);

    gfx::TextureDesc lightViewRowsDesc;
    lightViewRowsDesc.width = 6;
    lightViewRowsDesc.height = 1;
    lightViewRowsDesc.format = gfx::TextureFormat::RGBA32F;
    lightViewRowsDesc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    lightViewRowsDesc.name = "lighting.lightViewRows";
    m_lightViewRowsTexture = resources.createTexture(lightViewRowsDesc);

    m_lightDataSampler = resources.createUniform({"s_lightData", gfx::UniformType::Sampler, 1});
    m_lightListSampler = resources.createUniform({"s_lightList", gfx::UniformType::Sampler, 1});
    m_lightScreenBoundsSampler = resources.createUniform({"s_lightScreenBounds", gfx::UniformType::Sampler, 1});
    m_lightBigTileSampler = resources.createUniform({"s_lightBigTileList", gfx::UniformType::Sampler, 1});
    m_lightViewRowsSampler = resources.createUniform({"s_lightViewRows", gfx::UniformType::Sampler, 1});
    m_shadowCullParamsUniform = resources.createUniform({"u_shadowCullParams", gfx::UniformType::Vec4, 1});
    m_shadowSampler = resources.createUniform({"s_shadowMap", gfx::UniformType::Sampler, 1});
    m_shadowPunctualSampler = resources.createUniform({"s_shadowMapPunctual", gfx::UniformType::Sampler, 1});
    m_shadowPointSampler = resources.createUniform({"s_shadowMapPoint", gfx::UniformType::Sampler, 1});
    m_shadowPointPunctualSampler = resources.createUniform({"s_shadowMapPointPunctual", gfx::UniformType::Sampler, 1});
    m_depthSourceSampler = resources.createUniform({"s_depthSource", gfx::UniformType::Sampler, 1});
    for (std::size_t index = 0; index < m_spriteSecondarySamplers.size(); ++index) {
        const std::string name = "s_secondary" + std::to_string(index);
        m_spriteSecondarySamplers[index] = resources.createUniform({name.c_str(), gfx::UniformType::Sampler, 1});
    }
    m_planarColorUniform = resources.createUniform({"u_planarColor", gfx::UniformType::Vec4, 1});
    m_planarParamsUniform = resources.createUniform({"u_planarParams", gfx::UniformType::Vec4, 1});
    m_planarPointUniform = resources.createUniform({"u_planarPoint", gfx::UniformType::Vec4, 1});
    m_planarPositionUniform = resources.createUniform({"u_planarPosition", gfx::UniformType::Vec4, 1});
    m_planarNormalParamsUniform = resources.createUniform({"u_planarNormal", gfx::UniformType::Vec4, 1});
    m_planarNormalSampler = resources.createUniform({"s_planarNormal", gfx::UniformType::Sampler, 1});
    m_planarCookieUniform = resources.createUniform({"u_planarCookie", gfx::UniformType::Vec4, 1});
    m_planarCookieParamsUniform = resources.createUniform({"u_planarCookieParams", gfx::UniformType::Vec4, 1});
    m_planarCookieSampler = resources.createUniform({"s_planarCookie", gfx::UniformType::Sampler, 1});
    m_planarShadowParamsUniform = resources.createUniform({"u_planarShadow", gfx::UniformType::Vec4, 1});
    m_planarShadowSampler = resources.createUniform({"s_planarShadow", gfx::UniformType::Sampler, 1});
    m_planarModelUniform = resources.createUniform({"u_planarModel", gfx::UniformType::Mat4, 1});
    m_planarWorldToLightUniform = resources.createUniform({"u_planarWorldToLight", gfx::UniformType::Mat4, 1});
    for (std::size_t index = 0; index < m_planarStyleSamplers.size(); ++index) {
        const std::string samplerName = "s_planarStyle" + std::to_string(index);
        const std::string uniformName = "u_planarStyle" + std::to_string(index);
        m_planarStyleSamplers[index] = resources.createUniform({samplerName.c_str(), gfx::UniformType::Sampler, 1});
        m_planarStyleUniforms[index] = resources.createUniform({uniformName.c_str(), gfx::UniformType::Vec4, 1});
    }
    m_contactShadowSampler = resources.createUniform({"s_contactShadow", gfx::UniformType::Sampler, 1});
    m_skinMatrices = resources.createUniform({"u_skinMatrices", gfx::UniformType::Mat4, 64});
    m_skinPrevMatrices = resources.createUniform({"u_skinPrevMatrices", gfx::UniformType::Mat4, 64});
    m_deformParams = resources.createUniform({"u_deformParams", gfx::UniformType::Vec4, 1});
    m_deformOffsets = resources.createUniform({"u_deformOffsets", gfx::UniformType::Vec4, 1});
    m_morphParams = resources.createUniform({"u_morphParams", gfx::UniformType::Vec4, 1});
    m_deformDrawParams = resources.createUniform({"u_deformDrawParams", gfx::UniformType::Vec4, 1});
    m_deformBoundsParams = resources.createUniform({"u_boundsParams", gfx::UniformType::Vec4, 1});
    if (!m_deformationBuffers.init(resources)) {
        HBG_LOGE("forward renderer: failed to initialize ECS deformation buffers");
        return false;
    }
    m_normalSampler = resources.createUniform({"s_normalBuffer", gfx::UniformType::Sampler, 1});
    m_motionVectorSampler = resources.createUniform({"s_motionVectors", gfx::UniformType::Sampler, 1});
    m_depthPyramidSampler = resources.createUniform({"s_depthPyramid", gfx::UniformType::Sampler, 1});
    m_depthDebugSampler = resources.createUniform({"s_depthDebug", gfx::UniformType::Sampler, 1});
    m_pickViewProjUniform = resources.createUniform({"u_pickViewProj", gfx::UniformType::Mat4, 1});
    m_pickModelUniform = resources.createUniform({"u_pickModel", gfx::UniformType::Mat4, 1});
    m_pickIdUniform = resources.createUniform({"u_pickId", gfx::UniformType::Vec4, 1});
    m_pickAlphaClipUniform = resources.createUniform({"u_pickAlphaClip", gfx::UniformType::Vec4, 1});
    m_shadowAtlasSampler = resources.createUniform({"s_shadowAtlas", gfx::UniformType::Sampler, 1});
    m_fogSourceSampler = resources.createUniform({"s_fogSource", gfx::UniformType::Sampler, 1});
    m_fogHistorySampler = resources.createUniform({"s_fogHistory", gfx::UniformType::Sampler, 1});
    m_fogLowResSampler = resources.createUniform({"s_fogLowRes", gfx::UniformType::Sampler, 1});
    constexpr std::array<const char*, kMaxLocalFogMasks> kFogMaskSamplerNames = {
        "s_fogMask0",
        "s_fogMask1",
        "s_fogMask2",
        "s_fogMask3",
    };
    for (std::size_t index = 0; index < m_fogMaskSamplers.size(); ++index) {
        m_fogMaskSamplers[index] = resources.createUniform({kFogMaskSamplerNames[index], gfx::UniformType::Sampler, 1});
    }
    m_environmentSampler = resources.createUniform({"s_environmentMap", gfx::UniformType::Sampler, 1});
    m_lightmapSampler = resources.createUniform({"s_lightmapColor", gfx::UniformType::Sampler, 1});
    for (std::size_t index = 0; index < m_lightmapSetSamplers.size(); ++index) {
        const std::string name = "s_lightmapColor" + std::to_string(index + 1);
        m_lightmapSetSamplers[index] = resources.createUniform({name.c_str(), gfx::UniformType::Sampler, 1});
    }
    m_probeArraySampler = resources.createUniform({"s_probeMaps", gfx::UniformType::Sampler, 1});
    for (std::size_t face = 0; face < m_probeCaptureSamplers.size(); ++face) {
        const std::string name = "s_probeCaptureFace" + std::to_string(face);
        m_probeCaptureSamplers[face] = resources.createUniform({name.c_str(), gfx::UniformType::Sampler, 1});
    }
    m_probeMipParams = resources.createUniform({"u_probeMipParams", gfx::UniformType::Vec4, 1});
    m_probeConvolveParams = resources.createUniform({"u_probeConvolveParams", gfx::UniformType::Vec4, 1});
    m_probeConvolveParams2 = resources.createUniform({"u_probeConvolveParams2", gfx::UniformType::Vec4, 1});
    m_cookieAtlasSampler = resources.createUniform({"s_cookieAtlas", gfx::UniformType::Sampler, 1});
    m_instancePropertyTextureSampler =
        resources.createUniform({"s_instancePropertyTexture", gfx::UniformType::Sampler, 1});
    m_instancePropertyTextureParams =
        resources.createUniform({"u_instance_propertyTextureParams", gfx::UniformType::Vec4, 1});
    m_ssaoSampler = resources.createUniform({"s_ssao", gfx::UniformType::Sampler, 1});
    m_ssaoInputSampler = resources.createUniform({"s_ssaoInput", gfx::UniformType::Sampler, 1});
    m_ssaoHistorySampler = resources.createUniform({"s_ssaoHistory", gfx::UniformType::Sampler, 1});
    m_ssrSampler = resources.createUniform({"s_ssr", gfx::UniformType::Sampler, 1});
    m_ssrHistorySampler = resources.createUniform({"s_ssrHistory", gfx::UniformType::Sampler, 1});
    m_ssgiSampler = resources.createUniform({"s_ssgi", gfx::UniformType::Sampler, 1});
    m_ssgiRawSampler = resources.createUniform({"s_ssgiRaw", gfx::UniformType::Sampler, 1});
    m_ssgiHistorySampler = resources.createUniform({"s_ssgiHistory", gfx::UniformType::Sampler, 1});
    m_ssgiHistoryDepthSampler = resources.createUniform({"s_ssgiHistoryDepth", gfx::UniformType::Sampler, 1});
    m_ssgiHistoryNormalSampler = resources.createUniform({"s_ssgiHistoryNormal", gfx::UniformType::Sampler, 1});
    m_decalAlbedoSampler = resources.createUniform({"s_decalAlbedo", gfx::UniformType::Sampler, 1});
    m_decalNormalSampler = resources.createUniform({"s_decalNormal", gfx::UniformType::Sampler, 1});
    m_decalMaskSampler = resources.createUniform({"s_decalMask", gfx::UniformType::Sampler, 1});
    constexpr std::array<const char*, 3> kDecalSamplerNames = {
        "s_decal0",
        "s_decal1",
        "s_decal2",
    };
    for (std::size_t index = 0; index < m_decalSamplers.size(); ++index) {
        m_decalSamplers[index] = resources.createUniform({kDecalSamplerNames[index], gfx::UniformType::Sampler, 1});
    }
    constexpr std::array<const char*, 4> kGBufferSamplerNames = {
        "s_gbuffer0",
        "s_gbuffer1",
        "s_gbuffer2",
        "s_gbuffer3",
    };
    for (std::size_t index = 0; index < m_gbufferSamplers.size(); ++index) {
        m_gbufferSamplers[index] = resources.createUniform({kGBufferSamplerNames[index], gfx::UniformType::Sampler, 1});
    }
    m_gbufferLightmapSampler = resources.createUniform({"s_gbuffer4", gfx::UniformType::Sampler, 1});
    constexpr std::array<float, 4> kBlackPixel = {0.0f, 0.0f, 0.0f, 1.0f};
    gfx::TextureDesc environmentFallbackDesc;
    environmentFallbackDesc.width = 1;
    environmentFallbackDesc.height = 1;
    environmentFallbackDesc.format = gfx::TextureFormat::RGBA32F;
    environmentFallbackDesc.flags = BGFX_SAMPLER_UVW_CLAMP;
    environmentFallbackDesc.data = kBlackPixel.data();
    environmentFallbackDesc.dataSize = static_cast<uint32_t>(sizeof(kBlackPixel));
    environmentFallbackDesc.name = "sky.fallback";
    m_environmentFallback = resources.createTexture(environmentFallbackDesc);

    constexpr std::array<float, 4> kWhiteFloatPixel = {1.0f, 1.0f, 1.0f, 1.0f};
    gfx::TextureDesc probeArrayFallbackDesc;
    probeArrayFallbackDesc.width = 1;
    probeArrayFallbackDesc.height = 1;
    probeArrayFallbackDesc.layers = 1;
    probeArrayFallbackDesc.format = gfx::TextureFormat::RGBA32F;
    probeArrayFallbackDesc.flags = BGFX_SAMPLER_UVW_CLAMP;
    probeArrayFallbackDesc.data = kWhiteFloatPixel.data();
    probeArrayFallbackDesc.dataSize = static_cast<uint32_t>(sizeof(kWhiteFloatPixel));
    probeArrayFallbackDesc.name = "probe.fallbackArray";
    m_probeArrayFallback = resources.createTexture(probeArrayFallbackDesc);
    gfx::TextureDesc lightmapFallbackDesc = probeArrayFallbackDesc;
    lightmapFallbackDesc.name = "lightmap.fallbackArray";
    m_lightmapFallback = resources.createTexture(lightmapFallbackDesc);
    m_cookieAtlasFallback = createSolidTexture(resources, 255, 255, 255, 255, "cookieAtlas.fallback");

    const bgfx::Caps* probeCaps = bgfx::getCaps();
    bool probeUniformsReady =
        m_probeMipParams.valid() && m_probeConvolveParams.valid() && m_probeConvolveParams2.valid();
    for (const gfx::UniformHandle sampler : m_probeCaptureSamplers) {
        probeUniformsReady = probeUniformsReady && sampler.valid();
    }
    const bool probeComputeCaps =
        probeCaps != nullptr && (probeCaps->supported & BGFX_CAPS_COMPUTE) != 0 &&
        (probeCaps->supported & BGFX_CAPS_IMAGE_RW) != 0 &&
        (probeCaps->formats[bgfx::TextureFormat::RGBA32F] & BGFX_CAPS_FORMAT_TEXTURE_IMAGE_WRITE) != 0;
    const gfx::ProgramHandle probeConvolveProgram =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::ProbeConvolve, 0, 0});
    m_probeGpuAtlasSupported =
        m_probeGpuAtlasRequested && probeComputeCaps && probeUniformsReady && probeConvolveProgram.valid();
    m_probeManager.setGpuAtlasEnabled(m_probeGpuAtlasSupported);
    if (m_probeGpuAtlasRequested && !m_probeGpuAtlasSupported && !m_probeGpuAtlasFailureLogged) {
        HBG_LOGW("probes: GPU atlas convolve unavailable (compute={}, imageRW={}, rgba32fWrite={}, uniforms={}, "
                 "program={}); using CPU atlas",
                 probeCaps != nullptr && (probeCaps->supported & BGFX_CAPS_COMPUTE) != 0,
                 probeCaps != nullptr && (probeCaps->supported & BGFX_CAPS_IMAGE_RW) != 0,
                 probeCaps != nullptr &&
                     (probeCaps->formats[bgfx::TextureFormat::RGBA32F] & BGFX_CAPS_FORMAT_TEXTURE_IMAGE_WRITE) != 0,
                 probeUniformsReady, probeConvolveProgram.valid());
        m_probeGpuAtlasFailureLogged = true;
    } else if (m_probeGpuAtlasSupported) {
        HBG_LOGI("probes: GPU octahedral atlas convolution enabled");
    }

    std::string probeError;
    if (!m_probeManager.load(resources, scene.probes, scene.images, &probeError)) {
        HBG_LOGW("probes: static reflection probe upload failed: {}", probeError);
    }

    constexpr std::array<uint8_t, 4> kWhitePixel = {255, 255, 255, 255};
    gfx::TextureDesc ssaoFallbackDesc;
    ssaoFallbackDesc.width = 1;
    ssaoFallbackDesc.height = 1;
    ssaoFallbackDesc.format = gfx::TextureFormat::RGBA8;
    ssaoFallbackDesc.flags = BGFX_SAMPLER_UVW_CLAMP;
    ssaoFallbackDesc.data = kWhitePixel.data();
    ssaoFallbackDesc.dataSize = static_cast<uint32_t>(sizeof(kWhitePixel));
    ssaoFallbackDesc.name = "ssao.fallback";
    m_ssaoFallback = resources.createTexture(ssaoFallbackDesc);
    m_contactShadowFallback = createSolidTexture(resources, 0, 0, 0, 0, "contactShadow.fallback");

    m_decalFallbackTextures[0] = createSolidTexture(resources, 255, 255, 255, 255, "decal.fallback.albedo");
    m_decalFallbackTextures[1] = createSolidTexture(resources, 128, 128, 255, 255, "decal.fallback.normal");
    m_decalFallbackTextures[2] = createSolidTexture(resources, 255, 255, 255, 255, "decal.fallback.mask");

    if (!m_lightDataTexture.valid() || !m_lightDataSampler.valid() || !m_lightListSampler.valid() ||
        !m_lightScreenBoundsSampler.valid() || !m_lightBigTileSampler.valid() || !m_lightViewRowsSampler.valid() ||
        !m_lightViewRowsTexture.valid() || !m_shadowSampler.valid() || !m_shadowPunctualSampler.valid() ||
        !m_shadowPointSampler.valid() || !m_shadowPointPunctualSampler.valid() || !m_depthSourceSampler.valid() ||
        !std::all_of(m_spriteSecondarySamplers.begin(), m_spriteSecondarySamplers.end(),
                     [](gfx::UniformHandle uniform) { return uniform.valid(); }) ||
        !m_planarColorUniform.valid() || !m_planarParamsUniform.valid() || !m_planarPointUniform.valid() ||
        !m_planarPositionUniform.valid() || !m_planarNormalParamsUniform.valid() ||
        !m_planarNormalSampler.valid() || !m_planarCookieUniform.valid() ||
        !m_planarCookieParamsUniform.valid() || !m_planarCookieSampler.valid() ||
        !m_planarShadowParamsUniform.valid() || !m_planarShadowSampler.valid() ||
        !m_normalSampler.valid() || !m_motionVectorSampler.valid() ||
        !m_depthPyramidSampler.valid() ||
        !m_depthDebugSampler.valid() || !m_shadowAtlasSampler.valid() || !m_pickViewProjUniform.valid() ||
        !m_pickModelUniform.valid() || !m_pickIdUniform.valid() || !m_pickAlphaClipUniform.valid() ||
        !m_fogSourceSampler.valid() || !m_fogHistorySampler.valid() || !m_fogLowResSampler.valid() ||
        !std::all_of(m_fogMaskSamplers.begin(), m_fogMaskSamplers.end(),
                     [](gfx::UniformHandle uniform) { return uniform.valid(); }) ||
        !m_environmentSampler.valid() || !m_environmentFallback.valid() || !m_lightmapSampler.valid() ||
        !m_lightmapFallback.valid() || !m_probeArraySampler.valid() || !m_probeArrayFallback.valid() ||
        !m_cookieAtlasSampler.valid() || !m_cookieAtlasFallback.valid() || !m_instancePropertyTextureSampler.valid() ||
        !m_instancePropertyTextureParams.valid() || !m_deformParams.valid() || !m_deformOffsets.valid() ||
        !m_morphParams.valid() || !m_deformBoundsParams.valid() || !m_ssaoSampler.valid() || !m_ssaoInputSampler.valid() ||
        !m_ssaoHistorySampler.valid() || !m_ssaoFallback.valid() || !m_contactShadowFallback.valid() ||
        !m_contactShadowSampler.valid() || !m_ssrSampler.valid() || !m_ssrHistorySampler.valid() ||
        !m_ssgiSampler.valid() || !m_ssgiRawSampler.valid() || !m_ssgiHistorySampler.valid() ||
        !m_ssgiHistoryDepthSampler.valid() || !m_ssgiHistoryNormalSampler.valid() || !m_decalAlbedoSampler.valid() ||
        !m_decalNormalSampler.valid() || !m_decalMaskSampler.valid() ||
        !std::all_of(m_decalSamplers.begin(), m_decalSamplers.end(),
                     [](gfx::UniformHandle uniform) { return uniform.valid(); }) ||
        !std::all_of(m_decalFallbackTextures.begin(), m_decalFallbackTextures.end(),
                     [](gfx::TextureHandle texture) { return texture.valid(); }) ||
        !std::all_of(m_gbufferSamplers.begin(), m_gbufferSamplers.end(),
                     [](gfx::UniformHandle uniform) { return uniform.valid(); }) ||
        !m_gbufferLightmapSampler.valid()) {
        HBG_LOGE("forward renderer: failed to create light/shadow/prepass/environment/postprocess bindings");
        return false;
    }
    if (!m_lightScreenBoundsTexture.valid()) {
        HBG_LOGW("gpu light list: failed to create screen-bounds texture; the CPU list remains active");
    }

    gfx::VertexLayout fullscreenLayout;
    fullscreenLayout.position().end();
    gfx::BufferDesc fullscreenDesc;
    fullscreenDesc.type = gfx::BufferType::Vertex;
    fullscreenDesc.data = kFullscreenVertices;
    fullscreenDesc.size = sizeof(kFullscreenVertices);
    fullscreenDesc.count = 3;
    fullscreenDesc.layout = &fullscreenLayout;
    fullscreenDesc.name = "tonemap.fullscreen";
    m_fullscreenVertexBuffer = resources.createBuffer(fullscreenDesc);
    m_hdrSampler = resources.createUniform({"s_hdrColor", gfx::UniformType::Sampler, 1});
    if (!m_fullscreenVertexBuffer.valid() || !m_hdrSampler.valid()) {
        HBG_LOGE("forward renderer: failed to create tonemap resources");
        return false;
    }
    if (!m_postProcessChain.init(resources, m_shaderLibrary, width, height)) {
        HBG_LOGE("forward renderer: post-process chain initialization failed");
        return false;
    }
    m_postProcessChain.setSettings(m_postProcessSettings, m_pipelineSettings, m_frameSettings);

    sanitizeSsaoSettings(m_ssaoSettings);
    sanitizeSsrSettings(m_ssrSettings);
    sanitizeSsgiSettings(m_ssgiSettings);
    updateCamera(scene, width, height);
    ensureLightListTexture(m_viewState.renderWidth(), m_viewState.renderHeight());
    if (m_gpuLightListEnabled) {
        ensureLightBigTileTexture(m_viewState.renderWidth(), m_viewState.renderHeight());
    }
    ensureClusterLightListTextures(m_viewState.renderWidth(), m_viewState.renderHeight());
    if (m_gpuLightListEnabled && m_gpuLightListBufferEnabled) {
        ensureLightListBuffers(m_viewState.renderWidth(), m_viewState.renderHeight());
    }
    updateLights(scene);
    buildDrawLists(scene);
    m_valid = true;
    HBG_LOGI("forward renderer ready: {}x{}, opaque={} forwardOnly={} transparent={} shadow={} prepass={} "
             "gbuffer={} motion={} wireframe={} draw items, render graph",
             width, height, m_opaqueDrawList.size(), m_forwardOpaqueDrawList.size(), m_transparentDrawList.size(),
             m_shadowDrawList.size(), m_prepassDrawList.size(), m_gbufferDrawList.size(), m_motionVectorDrawList.size(),
             m_wireframeDrawList.size());
    return true;
}

bool ForwardRenderer::setSky(const std::string& path, float intensity, float rotationDegrees) {
    if (m_resources == nullptr) {
        return false;
    }
    if (path.empty()) {
        m_skyManager.shutdown(*m_resources);
        updateEnvironmentUniforms();
        return true;
    }

    std::string error;
    if (!m_skyManager.load(*m_resources, path, intensity, rotationDegrees, &error)) {
        HBG_LOGE("sky load failed: {}", error);
        updateEnvironmentUniforms();
        return false;
    }
    updateEnvironmentUniforms();
    return true;
}

void ForwardRenderer::resize(uint16_t width, uint16_t height) {
    if (width == 0 || height == 0) {
        return;
    }
    if (width != m_width || height != m_height) {
        HBG_LOGI("forward renderer resize: {}x{} -> {}x{}", m_width, m_height, width, height);
        if (m_resources != nullptr) {
            m_renderGraph.shutdown(*m_resources);
        }
        releaseGBufferTextures();
        releaseDecalTextures();
        releaseHiZReadbackTexture();
        if (m_ecsDrawSource != nullptr) {
            m_ecsDrawSource->clearOcclusionData();
        }
    }
    m_width = width;
    m_height = height;
    m_postProcessChain.resize(width, height);
}

void ForwardRenderer::updateCamera(const RenderScene& scene, uint16_t width, uint16_t height) {
    const float aspect = height > 0 ? static_cast<float>(width) / static_cast<float>(height) : 1.7777778f;
    m_camera = scene.cameras.empty() ? fallbackCamera(scene, aspect) : scene.cameras.front();
    m_debugUniforms.depthParams = Vec4(m_camera.nearClip, m_camera.farClip, 0.0f, 0.0f);
    m_debugUniforms.clusterParams = Vec4(static_cast<float>(m_debugLightClusterSlice), 0.0f, 0.0f, 0.0f);

    const bool homogeneousDepth = bgfx::getCaps() != nullptr && bgfx::getCaps()->homogeneousDepth;
    m_viewState.update(m_camera, width, height, m_renderScale, m_jitterEnabled, homogeneousDepth);
    m_cameraPosition = m_viewState.cameraPosition();
    m_cameraForward = m_viewState.cameraForward();
    updateGlobalUniforms();
}

void ForwardRenderer::updateGlobalUniforms() {
    const ViewConstants& constants = m_viewState.constants();
    m_globalUniforms.view = constants.view;
    m_globalUniforms.invView = constants.invView;
    m_globalUniforms.proj = constants.proj;
    m_globalUniforms.invProj = constants.invProj;
    m_globalUniforms.viewProj = constants.viewProj;
    m_globalUniforms.invViewProj = constants.invViewProj;
    m_globalUniforms.nonJitteredViewProj = constants.nonJitteredViewProj;
    m_globalUniforms.nonJitteredInvViewProj = constants.nonJitteredInvViewProj;
    m_globalUniforms.prevViewProj = constants.prevViewProj;
    m_globalUniforms.prevInvViewProj = constants.prevInvViewProj;
    m_globalUniforms.screenSize = m_viewState.screenSize();
    m_globalUniforms.cameraPos =
        Vec4(constants.worldSpaceCameraPos.x, constants.worldSpaceCameraPos.y, constants.worldSpaceCameraPos.z, 1.0f);
    m_globalUniforms.prevCameraPos = Vec4(constants.prevWorldSpaceCameraPos.x, constants.prevWorldSpaceCameraPos.y,
                                          constants.prevWorldSpaceCameraPos.z, 1.0f);
    m_globalUniforms.taaJitter = m_viewState.taaJitter();
    m_globalUniforms.taaFrameInfo = m_viewState.taaFrameInfo();
    m_globalUniforms.rtScale = m_viewState.rtScale();
    m_globalUniforms.dynamicResolutionScale = m_viewState.dynamicResolutionScale();
    m_globalUniforms.frustumPlanes = constants.frustumPlanes;
}

void ForwardRenderer::updateLights(const RenderScene& scene) {
    m_lightBuilder.build(scene, m_cameraPosition, m_cameraForward, m_camera.farClip, contactShadowsActive(),
                         m_shadowSettings.contactShadows.directionalOnly, &m_shadowSettings, m_lightListCapacity,
                         m_pipelineSettings.supportLightLayers);

    uint64_t cookieSignature = 1469598103934665603ull;
    const auto& selectedLights = m_lightBuilder.selectedLights();
    std::vector<uint32_t> cookieOrder;
    cookieOrder.reserve(selectedLights.size());
    for (uint32_t index = 0; index < selectedLights.size(); ++index) {
        const Light* light = selectedLights[index];
        if (light == nullptr || light->cookieMode == LightCookieMode::None) {
            continue;
        }
        cookieOrder.push_back(index);
        const auto mix = [&cookieSignature](uint64_t value) {
            cookieSignature ^= value;
            cookieSignature *= 1099511628211ull;
        };
        mix(reinterpret_cast<uintptr_t>(light));
        mix(reinterpret_cast<uintptr_t>(light->cookieNative.data()));
        mix(light->cookieNativeWidth);
        mix(light->cookieNativeHeight);
        mix(light->cookieNative.size());
        mix(static_cast<uint64_t>(light->cookieMode));
    }
    std::stable_sort(cookieOrder.begin(), cookieOrder.end(), [&](uint32_t first, uint32_t second) {
        const uint32_t firstSize = m_cookieAtlas.requiredTileSize(*selectedLights[first]);
        const uint32_t secondSize = m_cookieAtlas.requiredTileSize(*selectedLights[second]);
        if (firstSize != secondSize) {
            return firstSize > secondSize;
        }
        return first < second;
    });
    m_cookieAtlas.beginFrame(cookieSignature);
    for (uint32_t index : cookieOrder) {
        uint32_t tileIndex = 0;
        Vec4 atlasScaleOffset;
        if (m_cookieAtlas.allocate(*selectedLights[index], &tileIndex, &atlasScaleOffset)) {
            m_lightBuilder.setCookieAtlas(index, tileIndex, atlasScaleOffset);
        }
    }

    const GpuLightData& lightData = m_lightBuilder.data();
    if (m_frameIndex == 0) {
        HBG_LOGI("cookie atlas: tiles={}/{} native={} size={} mips={} lights={}", m_cookieAtlas.tileCount(),
                 kCookieAtlasTileCapacity, m_cookieAtlas.nativeTileCount(), m_cookieAtlas.size(),
                 m_cookieAtlas.mipCount(), selectedLights.size());
    }

    m_passUniforms = {};
    m_passUniforms.lightmapParams = m_lightmapParams;
    m_passUniforms.cookieAtlasParams =
        Vec4(static_cast<float>(m_cookieAtlas.size()),
             static_cast<float>(m_cookieAtlas.padding()) / static_cast<float>(m_cookieAtlas.size()),
             static_cast<float>(m_cookieAtlas.mipCount() - 1u), 0.0f);
    m_passUniforms.lightDirection = Vec4(lightData.primaryDirection.x, lightData.primaryDirection.y,
                                         lightData.primaryDirection.z, lightData.primaryIntensity);
    m_passUniforms.lightColor =
        Vec4(lightData.primaryColor.x, lightData.primaryColor.y, lightData.primaryColor.z, 0.0f);
    m_passUniforms.ambientColor = Vec4(m_ambientColor.x, m_ambientColor.y, m_ambientColor.z, 1.0f);
    m_passUniforms.lightCounts =
        Vec4(static_cast<float>(lightData.lightCount), static_cast<float>(lightData.directionalCount),
             static_cast<float>(lightData.punctualCount), static_cast<float>(lightData.shadowedCount));

    bool shadowValid = false;
    if (shadowsActive()) {
        shadowValid = m_shadowManager.update(scene, m_viewState.constants(), m_camera, m_lightBuilder);
    } else {
        m_shadowManager.invalidate();
    }

    if (shadowValid) {
        const ShadowRequest& shadow = m_shadowManager.requests().front();
        m_passUniforms.shadowMatrix = shadow.worldToShadow;
        m_passUniforms.shadowViewProj = shadow.viewProj;
        m_passUniforms.shadowCascadeSplits = m_shadowManager.cascadeSplits();
        m_passUniforms.shadowParams = Vec4(1.0f, 0.0f, m_shadowManager.directionalRequestCount() > 0 ? 1.0f : 0.0f,
                                           static_cast<float>(m_shadowManager.directionalRequestCount()));
    } else {
        m_passUniforms.shadowMatrix = Mat4::identity();
        m_passUniforms.shadowViewProj = Mat4::identity();
        m_passUniforms.shadowCascadeSplits = Vec4(0.0f, 0.0f, 0.0f, 0.0f);
        m_passUniforms.shadowParams = Vec4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    m_passUniforms.shadowParams.y = m_shadowSettings.microShadows ? m_shadowSettings.microShadowOpacity : 0.0f;
    m_passUniforms.lightCounts.w = shadowValid ? static_cast<float>(m_shadowManager.shadowedLightCount()) : 0.0f;
    if (m_frameIndex == 0) {
        HBG_LOGI("shadows: requests={} directional={} punctual={} area={} splits=({}, {}, {}, {})",
                 m_shadowManager.requests().size(), m_shadowManager.directionalRequestCount(),
                 m_shadowManager.punctualRequestCount(), m_shadowManager.areaRequestCount(),
                 m_passUniforms.shadowCascadeSplits.x, m_passUniforms.shadowCascadeSplits.y,
                 m_passUniforms.shadowCascadeSplits.z, m_passUniforms.shadowCascadeSplits.w);
        HBG_LOGI("shadow cache: punctual_active={} punctual_cached={} area_active={} area_cached={} "
                 "area_dynamic_atlas={} area_mixed={} area_dirty={}",
                 m_shadowManager.cacheActive() ? "true" : "false", m_shadowManager.cachedRequestCount(),
                 m_shadowManager.areaCacheActive() ? "true" : "false", m_shadowManager.cachedAreaRequestCount(),
                 m_shadowManager.areaCacheUsesDynamicAtlas() ? "true" : "false",
                 m_shadowManager.areaCacheMixed() ? "true" : "false",
                 m_shadowManager.areaCacheDirty() ? "true" : "false");
    }

    uploadLightData();
    uploadCookieAtlas();
    updateLightList();
    m_passUniforms.lightListParams2.w = m_shadowManager.areaRequestCount() > 0 ? 1.0f : 0.0f;
    updateEnvironmentUniforms();
}

void ForwardRenderer::updateEnvironmentUniforms() {
    const bool skyReflection = m_frameSettings.isEnabled(FrameSettingsField::SkyReflection);
    const bool probesEnabled = m_frameSettings.isEnabled(FrameSettingsField::ReflectionProbe);
    if (m_resources != nullptr) {
        m_probeManager.select(*m_resources, m_cameraPosition, probesEnabled, skyReflection);
    }
    m_probeUniforms = m_probeManager.uniforms();

    m_environmentUniforms = {};
    if (!m_skyManager.valid()) {
        m_environmentUniforms.skyParams = Vec4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    m_environmentUniforms = m_skyManager.uniforms();
    m_environmentUniforms.skyParams.z = 1.0f;
    m_environmentUniforms.skyParams.w = skyReflection ? 1.0f : 0.0f;
}

void ForwardRenderer::updateApv(const RenderScene& scene) {
    const bool requested =
        m_frameSettings.isEnabled(FrameSettingsField::AdaptiveProbeVolume) && m_pipelineSettings.supportProbeVolume;
    if (!requested) {
        m_apvGpuActive = false;
        m_apvUniforms = {};
        return;
    }

    ApvGpuBudget budget;
    budget.maxBricks = m_pipelineSettings.probeVolumeMaxBricks;
    budget.maxPoolBytes = m_pipelineSettings.probeVolumeMaxPoolBytes;
    const bool budgetChanged =
        budget.maxBricks != m_apvBudget.maxBricks ||
        budget.maxPoolBytes != m_apvBudget.maxPoolBytes;
    if (budgetChanged) {
        m_apvBudget = budget;
        m_apvGpuBuilt = false;
    }
    std::string budgetError;
    if (!m_apvGpu.setBudget(budget, &budgetError)) {
        if (!m_apvGpuFailureLogged) {
            HBG_LOGW("APV GPU budget rejected: {}", budgetError);
            m_apvGpuFailureLogged = true;
        }
    }
    if (!m_apvGpuBuilt || scene.apvRevision != m_apvRevision) {
        m_apvGpuBuilt = true;
        m_apvRevision = scene.apvRevision;
        std::string error;
        const auto updateBegin = std::chrono::steady_clock::now();
        const bool updated = m_apvGpu.update(scene.apvVolumes, &error);
        m_apvLastUpdateMs =
            std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - updateBegin)
                .count();
        if (!updated) {
            if (!m_apvGpuFailureLogged) {
                HBG_LOGW("APV GPU upload failed: {}", error);
                m_apvGpuFailureLogged = true;
            }
        } else {
            m_apvGpuFailureLogged = false;
            if (m_apvGpu.active()) {
                const ApvGpuStats& apv = m_apvGpu.stats();
                HBG_LOGI("APV GPU: volumes={} cells={} residentCells={} residentBricks={} "
                         "bricks={} probes={} pool={}x{}x{} slots={} bytes={} reuses={} defrags={}",
                         apv.volumes, apv.cells, apv.residentCells, apv.residentBricks, apv.bricks, apv.probes,
                         apv.poolWidth, apv.poolHeight, apv.poolDepth, apv.slotCapacity, apv.poolBytes, apv.slotReuses,
                         apv.slotDefrags);
            }
        }
    }
    m_apvGpuActive = m_apvGpu.active();
    m_apvUniforms = m_apvGpuActive ? m_apvGpu.uniforms() : gfx::generated::ApvUniforms{};
    m_apvUniforms.sampling =
        Vec4(std::clamp(m_pipelineSettings.probeVolumeNormalBias, 0.0f, 2.0f),
             std::clamp(m_pipelineSettings.probeVolumeViewBias, 0.0f, 2.0f),
             m_pipelineSettings.probeVolumeScaleBiasWithMinProbeDistance ? 1.0f : 0.0f,
             m_pipelineSettings.probeVolumeSkyShadingDirection ? 1.0f : 0.0f);
    const float brickBlend = m_pipelineSettings.probeVolumeBrickBlend ? 1.0f : 0.0f;
    for (Vec4& volumeParams : m_apvUniforms.volumeParams) {
        volumeParams.w = brickBlend;
    }
}

void ForwardRenderer::bindProbeTextures(gfx::Encoder& encoder) const {
    const gfx::TextureHandle probeArray = m_probeManager.textureArray();
    encoder.setTexture(14, m_probeArraySampler, probeArray.valid() ? probeArray : m_probeArrayFallback,
                       BGFX_SAMPLER_V_CLAMP);
    bindCookieAtlas(encoder);
}

bool ForwardRenderer::takeCachedLightmapTexture(const LightmapBudgetKey& key,
                                                gfx::TextureHandle& texture) {
    const auto found = m_lightmapTextureCache.find(key);
    if (found == m_lightmapTextureCache.end()) {
        return false;
    }
    texture = found->second.texture;
    const std::uint64_t cachedBytes = found->second.bytes;
    m_lightmapTextureCacheBytes =
        cachedBytes <= m_lightmapTextureCacheBytes
            ? m_lightmapTextureCacheBytes - cachedBytes
            : 0;
    m_lightmapTextureCache.erase(found);
    if (!texture.valid()) {
        return false;
    }
    ++m_lightmapTextureCacheHits;
    return true;
}

bool ForwardRenderer::evictOldestCachedLightmapTexture(
    gfx::ResourceManager& resources) {
    auto oldest = m_lightmapTextureCache.end();
    for (auto it = m_lightmapTextureCache.begin();
         it != m_lightmapTextureCache.end(); ++it) {
        if (oldest == m_lightmapTextureCache.end() ||
            it->second.lastUsedFrame < oldest->second.lastUsedFrame ||
            (it->second.lastUsedFrame == oldest->second.lastUsedFrame &&
             it->first < oldest->first)) {
            oldest = it;
        }
    }
    if (oldest == m_lightmapTextureCache.end()) {
        return false;
    }
    resources.destroyTexture(oldest->second.texture);
    ++m_lightmapTextureReleases;
    ++m_lightmapTextureCacheEvictions;
    m_lightmapTextureCacheBytes =
        oldest->second.bytes <= m_lightmapTextureCacheBytes
            ? m_lightmapTextureCacheBytes - oldest->second.bytes
            : 0;
    m_lightmapTextureCache.erase(oldest);
    return true;
}

void ForwardRenderer::trimLightmapTextureCache(gfx::ResourceManager& resources) {
    if (m_lightmapTextureCacheSetBudget == 0) {
        clearLightmapTextureCache(resources);
        return;
    }
    while (!m_lightmapTextureCache.empty() &&
           (m_lightmapTextureCache.size() > m_lightmapTextureCacheSetBudget ||
            (m_lightmapTextureCacheByteBudget != 0 &&
             m_lightmapTextureCacheBytes > m_lightmapTextureCacheByteBudget))) {
        if (!evictOldestCachedLightmapTexture(resources)) {
            break;
        }
    }
}

bool ForwardRenderer::cacheLightmapTexture(gfx::ResourceManager& resources,
                                           const LightmapBudgetKey& key,
                                           gfx::TextureHandle texture,
                                           std::uint64_t bytes) {
    if (!texture.valid() || m_lightmapTextureCacheSetBudget == 0 || bytes == 0) {
        return false;
    }
    if (m_lightmapTextureCacheByteBudget != 0 &&
        bytes > m_lightmapTextureCacheByteBudget) {
        return false;
    }
    const auto existing = m_lightmapTextureCache.find(key);
    if (existing != m_lightmapTextureCache.end()) {
        return existing->second.texture == texture;
    }
    while (!m_lightmapTextureCache.empty() &&
           (m_lightmapTextureCache.size() >= m_lightmapTextureCacheSetBudget ||
            (m_lightmapTextureCacheByteBudget != 0 &&
             bytes + m_lightmapTextureCacheBytes > m_lightmapTextureCacheByteBudget))) {
        if (!evictOldestCachedLightmapTexture(resources)) {
            break;
        }
    }
    m_lightmapTextureCache.emplace(
        key, LightmapTextureCacheEntry{texture, bytes, m_frameIndex});
    m_lightmapTextureCacheBytes += bytes;
    return true;
}

bool ForwardRenderer::cacheOrDestroyLightmapTexture(gfx::ResourceManager& resources,
                                                    gfx::TextureHandle texture,
                                                    std::uint64_t hash,
                                                    const Vec4& layout) {
    if (!texture.valid()) {
        return false;
    }
    const gfx::Texture* oldTexture = resources.texture(texture);
    if (oldTexture == nullptr) {
        return false;
    }
    const gfx::TextureDesc& desc = oldTexture->desc();
    LightmapBudgetKey key;
    if (!makeLightmapTextureKey(hash, layout, desc, key)) {
        return false;
    }
    const std::uint64_t storageBytes = oldTexture->sizeBytes();
    return cacheLightmapTexture(resources, key, texture,
                                storageBytes != 0 ? storageBytes : lightmapTextureBytes(desc));
}

void ForwardRenderer::clearLightmapTextureCache(gfx::ResourceManager& resources) {
    for (const auto& entry : m_lightmapTextureCache) {
        if (entry.second.texture.valid()) {
            resources.destroyTexture(entry.second.texture);
        }
    }
    m_lightmapTextureCache.clear();
    m_lightmapTextureCacheBytes = 0;
}

std::uint64_t ForwardRenderer::lightmapAtlasBytes(gfx::ResourceManager& resources,
                                                  const LightmapAtlasState& atlas) const {
    if (atlas.texture.valid()) {
        const gfx::Texture* texture = resources.texture(atlas.texture);
        if (texture != nullptr && texture->sizeBytes() != 0) {
            return texture->sizeBytes();
        }
    }
    gfx::TextureDesc desc;
    desc.width = atlas.width;
    desc.height = atlas.height;
    desc.layers = atlas.capacity != 0 ? atlas.capacity : atlas.layers;
    desc.format = atlas.format;
    return lightmapTextureBytes(desc);
}

bool ForwardRenderer::queueLightmapAtlasUpload(
    gfx::ResourceManager& resources, const gfx::TextureHandle texture,
    const std::uint8_t* data, const std::shared_ptr<const void>& owner,
    const std::uint32_t size, const std::uint16_t width, const std::uint16_t height,
    const std::uint16_t pitch, const std::uint16_t layer) {
    if (!m_lightmapAtlasAsyncUploadEnabled) {
        return resources.updateTexture(texture, data, size, width, height, pitch, layer, 0, 0,
                                       0, owner);
    }
    if (!texture.valid() || data == nullptr) {
        return false;
    }
    for (PendingLightmapAtlasUpload& pending : m_lightmapAtlasUploads) {
        if (pending.texture == texture && pending.layer == layer) {
            pending.data = data;
            pending.owner = owner;
            pending.size = size;
            pending.width = width;
            pending.height = height;
            pending.pitch = pitch;
            return true;
        }
    }
    if (m_lightmapAtlasUploads.size() >= kMaxPendingLightmapAtlasUploads) {
        flushLightmapAtlasUploads(resources, true);
    }
    m_lightmapAtlasUploads.push_back(PendingLightmapAtlasUpload{
        texture, data, owner, size, width, height, pitch, layer});
    ++m_lightmapAtlasDeferredUploads;
    return true;
}

void ForwardRenderer::flushLightmapAtlasUploads(gfx::ResourceManager& resources,
                                                const bool flushAll) {
    std::uint32_t budget = flushAll ? UINT32_MAX : m_lightmapAtlasAsyncUploadBudget;
    std::uint64_t uploadedBytes = 0;
    bool uploadedAny = false;
    while (budget != 0 && !m_lightmapAtlasUploads.empty()) {
        if (!flushAll && uploadedAny &&
            uploadedBytes + m_lightmapAtlasUploads.front().size >
                m_lightmapAtlasAsyncUploadBytes) {
            break;
        }
        PendingLightmapAtlasUpload upload = std::move(m_lightmapAtlasUploads.front());
        m_lightmapAtlasUploads.pop_front();
        --budget;
        uploadedBytes += upload.size;
        uploadedAny = true;
        if (upload.texture.valid()) {
            resources.updateTexture(upload.texture, upload.data, upload.size, upload.width,
                                    upload.height, upload.pitch, upload.layer, 0, 0, 0,
                                    upload.owner);
        }
    }
}

void ForwardRenderer::cacheLightmapAtlases() {
    for (LightmapAtlasState& atlas : m_lightmapAtlases) {
        if (!atlas.texture.valid()) {
            continue;
        }
        LightmapAtlasState cached = std::move(atlas);
        cached.setIndices.clear();
        cached.layerBases.clear();
        cached.setLayers.clear();
        cached.layers = 0;
        cached.layerHashes.assign(cached.capacity, 0);
        m_lightmapAtlasCache.push_back(
            LightmapAtlasCacheEntry{std::move(cached), m_frameIndex});
    }
    m_lightmapAtlases.clear();
}

void ForwardRenderer::trimLightmapAtlasCache(gfx::ResourceManager& resources) {
    m_lightmapAtlasCacheTrimPending = false;
    m_lightmapAtlasCacheBytes = 0;
    for (const LightmapAtlasCacheEntry& entry : m_lightmapAtlasCache) {
        m_lightmapAtlasCacheBytes += lightmapAtlasBytes(resources, entry.atlas);
    }
    while (!m_lightmapAtlasCache.empty() &&
           (m_lightmapAtlasCache.size() > m_lightmapAtlasCacheSetBudget ||
            m_lightmapAtlasCacheBytes > m_lightmapAtlasCacheByteBudget)) {
        std::size_t oldest = 0;
        for (std::size_t index = 1; index < m_lightmapAtlasCache.size(); ++index) {
            if (m_lightmapAtlasCache[index].lastUsedFrame <
                m_lightmapAtlasCache[oldest].lastUsedFrame) {
                oldest = index;
            }
        }
        LightmapAtlasCacheEntry& entry = m_lightmapAtlasCache[oldest];
        m_lightmapAtlasCacheBytes =
            m_lightmapAtlasCacheBytes >= lightmapAtlasBytes(resources, entry.atlas)
                ? m_lightmapAtlasCacheBytes - lightmapAtlasBytes(resources, entry.atlas)
                : 0;
        if (entry.atlas.texture.valid()) {
            resources.destroyTexture(entry.atlas.texture);
            ++m_lightmapTextureReleases;
        }
        m_lightmapAtlasCache.erase(m_lightmapAtlasCache.begin() +
                                   static_cast<std::ptrdiff_t>(oldest));
        ++m_lightmapAtlasCacheEvictions;
    }
}

void ForwardRenderer::clearLightmapAtlasCache(gfx::ResourceManager& resources) {
    for (LightmapAtlasCacheEntry& entry : m_lightmapAtlasCache) {
        if (entry.atlas.texture.valid()) {
            resources.destroyTexture(entry.atlas.texture);
        }
    }
    m_lightmapAtlasCache.clear();
    m_lightmapAtlasCacheBytes = 0;
    m_lightmapAtlasCacheTrimPending = false;
}

bool ForwardRenderer::lightmapAtlasEligible(const std::size_t setCount) const {
    if (!m_lightmapAtlasEnabled || setCount == 0) {
        return false;
    }
    return m_lightmapResidentSetBudget == 0 || setCount <= m_lightmapResidentSetBudget;
}

void ForwardRenderer::updateLightmapAtlasByteStats(gfx::ResourceManager& resources) {
    m_lightmapResidentBytes = 0;
    m_lightmapResidentPendingBytes = 0;
    std::unordered_set<gfx::TextureHandle, HandleHash> counted;
    for (const LightmapAtlasState& atlas : m_lightmapAtlases) {
        if (!atlas.texture.valid() || !counted.insert(atlas.texture).second) {
            continue;
        }
        const gfx::Texture* texture = resources.texture(atlas.texture);
        if (texture != nullptr && texture->sizeBytes() != 0) {
            m_lightmapResidentBytes += texture->sizeBytes();
        } else {
            gfx::TextureDesc desc;
            desc.width = atlas.width;
            desc.height = atlas.height;
            desc.layers = atlas.capacity != 0 ? atlas.capacity : atlas.layers;
            desc.format = atlas.format;
            m_lightmapResidentBytes += lightmapTextureBytes(desc);
        }
    }
}

bool ForwardRenderer::ensureLightmapAtlas(
    gfx::ResourceManager& resources,
    const std::vector<const asset::LightmapSet*>& sets) {
    struct PendingAtlasSet {
        const asset::LightmapSet* set = nullptr;
        const std::uint8_t* data = nullptr;
        std::shared_ptr<const void> owner;
        std::shared_ptr<std::vector<std::uint8_t>> fallbackStorage;
        std::vector<std::uint64_t> layerHashes;
        std::uint64_t hash = 0;
        std::uint32_t layers = 0;
        std::uint32_t stride = 1;
        std::uint32_t atlasOrdinal = UINT32_MAX;
        std::uint32_t layerBase = 0;
        std::uint16_t width = 0;
        std::uint16_t height = 0;
        gfx::TextureFormat format = gfx::TextureFormat::RGBA8;
        bool empty = true;
        bool hasDirections = false;
        bool hasShadowMask = false;
    };

    const std::size_t totalSets = sets.size();
    if (!m_lightmapAtlasUploads.empty()) {
        flushLightmapAtlasUploads(resources, true);
    }
    std::vector<PendingAtlasSet> pending(totalSets);
    std::vector<gfx::TextureHandle> createdTextures;
    const auto atlasFail = [&]() {
        for (const gfx::TextureHandle texture : createdTextures) {
            if (texture.valid()) {
                resources.destroyTexture(texture);
            }
        }
        return false;
    };

    for (std::size_t index = 0; index < totalSets; ++index) {
        const asset::LightmapSet* setPtr = sets[index];
        PendingAtlasSet& item = pending[index];
        item.set = setPtr;
        if (setPtr == nullptr || setPtr->colors.empty()) {
            continue;
        }
        const asset::LightmapSet& set = *setPtr;
        if (set.hasDirections() && set.directions.size() != set.colors.size()) {
            HBG_LOGW("lightmap atlas: directional layer count does not match colors in set {}", index);
            return atlasFail();
        }
        if (set.hasShadowMask() && set.shadowMasks.size() != set.colors.size()) {
            HBG_LOGW("lightmap atlas: shadow mask layer count does not match colors in set {}", index);
            return atlasFail();
        }
        const asset::ImageAsset& first = set.colors.front();
        if (!first.valid() || first.width > UINT16_MAX || first.height > UINT16_MAX ||
            set.textureLayerCount() == 0 || set.textureLayerCount() > UINT16_MAX ||
            (first.format != gfx::TextureFormat::RGBA8 && first.format != gfx::TextureFormat::RGBA32F)) {
            HBG_LOGW("lightmap atlas: set {} has invalid dimensions or format", index);
            return atlasFail();
        }
        item.empty = false;
        item.width = static_cast<std::uint16_t>(first.width);
        item.height = static_cast<std::uint16_t>(first.height);
        item.format = asset::lightmapSetTargetFormat(set);
        item.layers = set.textureLayerCount();
        item.stride = set.layerStride();
        item.hasDirections = set.hasDirections();
        item.hasShadowMask = set.hasShadowMask();
        item.hash = set.contentHashValid ? set.contentHash
                                         : asset::computeLightmapSetContentHash(set);
        if (set.contentHashValid) {
            ++m_lightmapHashReuses;
        } else {
            ++m_lightmapHashComputes;
        }
        item.layerHashes = lightmapLayerHashesForSet(set, item.hash);

        const std::vector<std::uint8_t>* packedPixels = nullptr;
        if (set.packed && set.packed->valid && set.packed->contentHash == item.hash &&
            set.packed->format == item.format) {
            packedPixels = &set.packed->pixels;
            item.owner = set.packed;
            ++m_lightmapPackReuses;
        } else {
            ++m_lightmapPackComputes;
            item.fallbackStorage = std::make_shared<std::vector<std::uint8_t>>();
            if (!asset::packLightmapSet(set, item.format, *item.fallbackStorage)) {
                HBG_LOGW("lightmap atlas: failed to pack layers for set {}", index);
                return atlasFail();
            }
            packedPixels = item.fallbackStorage.get();
            item.owner = item.fallbackStorage;
        }
        const std::uint32_t texelBytes = item.format == gfx::TextureFormat::RGBA32F ? 16u : 4u;
        const std::uint64_t layerBytes =
            static_cast<std::uint64_t>(item.width) * item.height * texelBytes;
        if (layerBytes == 0 || layerBytes > UINT32_MAX ||
            static_cast<std::uint64_t>(item.width) * texelBytes > UINT16_MAX ||
            packedPixels->size() != layerBytes * item.layers) {
            HBG_LOGW("lightmap atlas: set {} has an invalid packed size", index);
            return atlasFail();
        }
        if (item.layerHashes.size() != item.layers) {
            HBG_LOGW("lightmap atlas: set {} layer hash count does not match layers", index);
            return atlasFail();
        }
        item.data = packedPixels->data();
    }

    using AtlasBucketKey = std::tuple<std::uint16_t, std::uint16_t, std::uint32_t>;
    std::map<AtlasBucketKey, std::vector<std::size_t>> buckets;
    for (std::size_t index = 0; index < totalSets; ++index) {
        if (!pending[index].empty) {
            buckets[AtlasBucketKey(pending[index].width, pending[index].height,
                                   static_cast<std::uint32_t>(pending[index].format))]
                .push_back(index);
        }
    }

    std::vector<LightmapAtlasState> next;
    for (const auto& bucket : buckets) {
        const AtlasBucketKey& key = bucket.first;
        const std::vector<std::size_t>& indices = bucket.second;
        LightmapAtlasState current;
        bool open = false;
        const auto openAtlas = [&]() {
            current = LightmapAtlasState{};
            current.width = std::get<0>(key);
            current.height = std::get<1>(key);
            current.format = static_cast<gfx::TextureFormat>(std::get<2>(key));
            open = true;
        };
        for (const std::size_t index : indices) {
            PendingAtlasSet& item = pending[index];
            if (!open) {
                openAtlas();
            } else if (static_cast<std::uint32_t>(current.layers) + item.layers >
                       kLightmapAtlasMaxLayers) {
                next.push_back(std::move(current));
                openAtlas();
            }
            if (item.layers > kLightmapAtlasMaxLayers) {
                return atlasFail();
            }
            item.atlasOrdinal = static_cast<std::uint32_t>(next.size());
            item.layerBase = current.layers;
            current.setIndices.push_back(static_cast<std::uint32_t>(index));
            current.layerBases.push_back(item.layerBase);
            current.setLayers.push_back(static_cast<std::uint16_t>(item.layers));
            current.layers = static_cast<std::uint16_t>(current.layers + item.layers);
        }
        if (open) {
            next.push_back(std::move(current));
        }
    }

    const auto sameBucket = [](const LightmapAtlasState& lhs, const LightmapAtlasState& rhs) {
        return lhs.width == rhs.width && lhs.height == rhs.height &&
               lhs.format == rhs.format;
    };

    std::uint64_t createdCount = 0;
    std::uint64_t updatedSets = 0;
    const auto reuseCachedAtlas = [&](LightmapAtlasState& atlas) -> bool {
        std::size_t cachedIndex = m_lightmapAtlasCache.size();
        for (std::size_t index = 0; index < m_lightmapAtlasCache.size(); ++index) {
            const LightmapAtlasState& cached = m_lightmapAtlasCache[index].atlas;
            if (!cached.texture.valid() || !sameBucket(cached, atlas) ||
                cached.capacity < atlas.layers) {
                continue;
            }
            if (cachedIndex == m_lightmapAtlasCache.size() ||
                m_lightmapAtlasCache[index].lastUsedFrame <
                    m_lightmapAtlasCache[cachedIndex].lastUsedFrame) {
                cachedIndex = index;
            }
        }
        if (cachedIndex == m_lightmapAtlasCache.size()) {
            return false;
        }

        LightmapAtlasState cached = std::move(m_lightmapAtlasCache[cachedIndex].atlas);
        const std::uint64_t cachedBytes = lightmapAtlasBytes(resources, cached);
        m_lightmapAtlasCache.erase(m_lightmapAtlasCache.begin() +
                                   static_cast<std::ptrdiff_t>(cachedIndex));
        m_lightmapAtlasCacheBytes =
            m_lightmapAtlasCacheBytes >= cachedBytes ? m_lightmapAtlasCacheBytes - cachedBytes : 0;

        const std::size_t setCount = atlas.setIndices.size();
        std::vector<std::uint32_t> bases(setCount, 0);
        std::vector<std::uint64_t> layerHashes(cached.capacity, 0);
        const std::uint32_t texelBytes =
            atlas.format == gfx::TextureFormat::RGBA32F ? 16u : 4u;
        const std::uint64_t layerBytes =
            static_cast<std::uint64_t>(atlas.width) * atlas.height * texelBytes;
        const std::uint64_t rowBytes =
            static_cast<std::uint64_t>(atlas.width) * texelBytes;
        std::uint32_t base = 0;
        bool uploadSucceeded =
            layerBytes != 0 && layerBytes <= UINT32_MAX && rowBytes <= UINT16_MAX;
        for (std::size_t ordinal = 0; ordinal < setCount && uploadSucceeded; ++ordinal) {
            const std::uint32_t setIndex = atlas.setIndices[ordinal];
            const PendingAtlasSet& item = pending[setIndex];
            if (item.data == nullptr || item.layers == 0 ||
                base + item.layers > cached.capacity) {
                uploadSucceeded = false;
                break;
            }
            bases[ordinal] = base;
            for (std::uint32_t localLayer = 0; localLayer < item.layers; ++localLayer) {
                if (!resources.updateTexture(
                        cached.texture,
                        item.data + static_cast<std::size_t>(localLayer) *
                                        static_cast<std::size_t>(layerBytes),
                        static_cast<std::uint32_t>(layerBytes), item.width, item.height,
                        static_cast<std::uint16_t>(rowBytes),
                        static_cast<std::uint16_t>(base + localLayer), 0, 0, 0,
                        item.owner)) {
                    uploadSucceeded = false;
                    break;
                }
            }
            for (std::uint32_t localLayer = 0; localLayer < item.layers; ++localLayer) {
                layerHashes[base + localLayer] = item.layerHashes[localLayer];
            }
            base += item.layers;
        }
        if (!uploadSucceeded) {
            resources.destroyTexture(cached.texture);
            return false;
        }

        atlas.texture = cached.texture;
        atlas.capacity = cached.capacity;
        atlas.layerBases = std::move(bases);
        atlas.layerHashes = std::move(layerHashes);
        for (std::size_t ordinal = 0; ordinal < setCount; ++ordinal) {
            pending[atlas.setIndices[ordinal]].layerBase = atlas.layerBases[ordinal];
        }
        ++m_lightmapAtlasCacheHits;
        ++m_lightmapAtlasUpdates;
        ++updatedSets;
        m_lightmapAtlasUpdatedLayers += atlas.layers;
        m_lightmapUploadLayers += atlas.layers;
        m_lightmapUploadZeroCopy += atlas.layers;
        return true;
    };

    std::vector<std::uint8_t> reused(m_lightmapAtlases.size(), 0);
    for (LightmapAtlasState& atlas : next) {
        const LightmapAtlasState* oldAtlas = nullptr;
        std::size_t oldIndex = m_lightmapAtlases.size();
        for (std::size_t index = 0; index < m_lightmapAtlases.size(); ++index) {
            if (!reused[index] && m_lightmapAtlases[index].texture.valid() &&
                sameBucket(m_lightmapAtlases[index], atlas) &&
                m_lightmapAtlases[index].capacity >= atlas.layers) {
                oldAtlas = &m_lightmapAtlases[index];
                oldIndex = index;
                break;
            }
        }
        if (oldAtlas == nullptr) {
            for (std::size_t index = 0; index < m_lightmapAtlases.size(); ++index) {
                if (!reused[index] && m_lightmapAtlases[index].texture.valid() &&
                    sameBucket(m_lightmapAtlases[index], atlas)) {
                    oldAtlas = &m_lightmapAtlases[index];
                    oldIndex = index;
                    break;
                }
            }
        }
        if (oldAtlas != nullptr) {
            const std::size_t setCount = atlas.setIndices.size();
            const std::size_t oldSetCount = oldAtlas->setIndices.size();
            bool canReuse = oldAtlas->capacity != 0 &&
                            oldAtlas->layerBases.size() == oldSetCount &&
                            oldAtlas->setLayers.size() == oldSetCount &&
                            atlas.layerBases.size() == setCount &&
                            atlas.setLayers.size() == setCount;
            std::vector<std::uint32_t> bases(setCount, 0);
            std::vector<std::uint8_t> assigned(setCount, 0);
            std::vector<std::uint8_t> occupied(oldAtlas->capacity, 0);
            std::vector<std::uint8_t> oldUsed(oldSetCount, 0);
            const auto rangeFree = [&](const std::uint32_t base,
                                       const std::uint16_t layers) {
                if (layers == 0 || base + layers > oldAtlas->capacity) {
                    return false;
                }
                for (std::uint16_t offset = 0; offset < layers; ++offset) {
                    if (occupied[base + offset] != 0) {
                        return false;
                    }
                }
                return true;
            };
            const auto assignRange = [&](const std::size_t ordinal,
                                         const std::uint32_t base,
                                         const std::uint16_t layers) {
                bases[ordinal] = base;
                assigned[ordinal] = 1;
                for (std::uint16_t offset = 0; offset < layers; ++offset) {
                    occupied[base + offset] = 1;
                }
            };
            if (canReuse) {
                for (std::size_t ordinal = 0; ordinal < setCount; ++ordinal) {
                    const PendingAtlasSet& item = pending[atlas.setIndices[ordinal]];
                    for (std::size_t oldOrdinal = 0; oldOrdinal < oldSetCount; ++oldOrdinal) {
                        if (oldUsed[oldOrdinal] != 0 ||
                            oldAtlas->setLayers[oldOrdinal] != item.layers) {
                            continue;
                        }
                        const std::uint32_t oldSetIndex = oldAtlas->setIndices[oldOrdinal];
                        const std::uint64_t oldHash =
                            oldSetIndex < m_lightmapSetHashes.size()
                                ? m_lightmapSetHashes[oldSetIndex]
                                : 0;
                        if (oldHash != item.hash) {
                            continue;
                        }
                        const std::uint32_t base = oldAtlas->layerBases[oldOrdinal];
                        if (!rangeFree(base, static_cast<std::uint16_t>(item.layers))) {
                            continue;
                        }
                        assignRange(ordinal, base, static_cast<std::uint16_t>(item.layers));
                        oldUsed[oldOrdinal] = 1;
                        break;
                    }
                }
                for (std::size_t ordinal = 0; ordinal < setCount; ++ordinal) {
                    if (assigned[ordinal] != 0) {
                        continue;
                    }
                    const PendingAtlasSet& item = pending[atlas.setIndices[ordinal]];
                    for (std::size_t oldOrdinal = 0; oldOrdinal < oldSetCount; ++oldOrdinal) {
                        if (oldUsed[oldOrdinal] != 0 ||
                            oldAtlas->setLayers[oldOrdinal] != item.layers ||
                            oldAtlas->setIndices[oldOrdinal] != atlas.setIndices[ordinal]) {
                            continue;
                        }
                        const std::uint32_t base = oldAtlas->layerBases[oldOrdinal];
                        if (!rangeFree(base, static_cast<std::uint16_t>(item.layers))) {
                            continue;
                        }
                        assignRange(ordinal, base, static_cast<std::uint16_t>(item.layers));
                        oldUsed[oldOrdinal] = 1;
                        break;
                    }
                }
                for (std::size_t ordinal = 0; ordinal < setCount; ++ordinal) {
                    if (assigned[ordinal] != 0) {
                        continue;
                    }
                    const PendingAtlasSet& item = pending[atlas.setIndices[ordinal]];
                    for (std::uint32_t base = 0; base + item.layers <= oldAtlas->capacity;
                         ++base) {
                        if (!rangeFree(base, static_cast<std::uint16_t>(item.layers))) {
                            continue;
                        }
                        assignRange(ordinal, base, static_cast<std::uint16_t>(item.layers));
                        break;
                    }
                }
                for (std::size_t ordinal = 0; ordinal < setCount; ++ordinal) {
                    if (assigned[ordinal] != 0) {
                        continue;
                    }
                    canReuse = false;
                    break;
                }
                if (!canReuse) {
                    std::fill(occupied.begin(), occupied.end(), 0);
                    bool compactFits = true;
                    std::uint32_t compactBase = 0;
                    for (std::size_t ordinal = 0; ordinal < setCount; ++ordinal) {
                        const PendingAtlasSet& item = pending[atlas.setIndices[ordinal]];
                        if (compactBase + item.layers > oldAtlas->capacity) {
                            compactFits = false;
                            break;
                        }
                        assignRange(ordinal, compactBase,
                                    static_cast<std::uint16_t>(item.layers));
                        compactBase += item.layers;
                    }
                    canReuse = compactFits;
                }
            }
            if (canReuse) {
                const std::uint32_t texelBytes =
                    atlas.format == gfx::TextureFormat::RGBA32F ? 16u : 4u;
                const std::uint64_t layerBytes =
                    static_cast<std::uint64_t>(atlas.width) * atlas.height * texelBytes;
                const std::uint64_t rowBytes =
                    static_cast<std::uint64_t>(atlas.width) * texelBytes;
                std::vector<std::uint64_t> newLayerHashes(oldAtlas->capacity, 0);
                std::uint64_t updatedLayers = 0;
                std::uint64_t skippedLayers = 0;
                std::uint64_t zeroCopyUploads = 0;
                std::uint64_t copiedUploads = 0;
                bool updateSucceeded = layerBytes != 0 && layerBytes <= UINT32_MAX &&
                                       rowBytes <= UINT16_MAX;
                if (updateSucceeded) {
                    for (std::size_t ordinal = 0; ordinal < setCount; ++ordinal) {
                        const PendingAtlasSet& item = pending[atlas.setIndices[ordinal]];
                        if (item.data == nullptr || item.layers == 0) {
                            updateSucceeded = false;
                            break;
                        }
                        for (std::uint32_t localLayer = 0; localLayer < item.layers;
                             ++localLayer) {
                            const std::uint32_t globalLayer = bases[ordinal] + localLayer;
                            if (globalLayer >= newLayerHashes.size()) {
                                updateSucceeded = false;
                                break;
                            }
                            const std::uint64_t layerHash = item.layerHashes[localLayer];
                            newLayerHashes[globalLayer] = layerHash;
                            const std::uint64_t oldHash =
                                globalLayer < oldAtlas->layerHashes.size()
                                    ? oldAtlas->layerHashes[globalLayer]
                                    : 0;
                            if (oldHash == layerHash) {
                                ++skippedLayers;
                                continue;
                            }
                            if (!queueLightmapAtlasUpload(
                                    resources, oldAtlas->texture,
                                    item.data + static_cast<std::size_t>(localLayer) *
                                                    static_cast<std::size_t>(layerBytes),
                                    item.owner, static_cast<std::uint32_t>(layerBytes),
                                    item.width, item.height,
                                    static_cast<std::uint16_t>(rowBytes),
                                    static_cast<std::uint16_t>(globalLayer))) {
                                updateSucceeded = false;
                                break;
                            }
                            ++updatedLayers;
                            if (item.owner) {
                                ++zeroCopyUploads;
                            } else {
                                ++copiedUploads;
                            }
                        }
                        if (!updateSucceeded) {
                            break;
                        }
                    }
                }
                if (updateSucceeded) {
                    reused[oldIndex] = 1;
                    atlas.texture = oldAtlas->texture;
                    atlas.capacity = oldAtlas->capacity;
                    for (std::size_t ordinal = 0; ordinal < setCount; ++ordinal) {
                        pending[atlas.setIndices[ordinal]].layerBase = bases[ordinal];
                    }
                    atlas.layerBases = std::move(bases);
                    atlas.layerHashes = std::move(newLayerHashes);
                    if (updatedLayers != 0) {
                        ++m_lightmapAtlasUpdates;
                        m_lightmapAtlasUpdatedLayers += updatedLayers;
                        m_lightmapAtlasSkippedLayers += skippedLayers;
                        m_lightmapUploadLayers += updatedLayers;
                        m_lightmapUploadSkippedLayers += skippedLayers;
                        m_lightmapUploadZeroCopy += zeroCopyUploads;
                        m_lightmapUploadCopied += copiedUploads;
                        ++updatedSets;
                    }
                    continue;
                }
                if (updatedLayers != 0) {
                    HBG_LOGW("lightmap atlas: layer placement update failed; rebuilding the atlas");
                }
            }
        }

        if (oldAtlas == nullptr || oldAtlas->capacity < atlas.layers) {
            if (reuseCachedAtlas(atlas)) {
                continue;
            }
        }

        const bool growthNeeded =
            oldAtlas != nullptr && oldAtlas->capacity < atlas.layers;
        atlas.capacity = growthNeeded
                             ? reserveLightmapAtlasCapacity(atlas.layers)
                             : atlas.layers;
        atlas.layerHashes.assign(atlas.capacity, 0);
        const std::uint32_t texelBytes =
            atlas.format == gfx::TextureFormat::RGBA32F ? 16u : 4u;
        const std::uint64_t layerBytes =
            static_cast<std::uint64_t>(atlas.width) * atlas.height * texelBytes;
        const std::uint64_t totalBytes = layerBytes * atlas.capacity;
        if (totalBytes == 0 || totalBytes > UINT32_MAX) {
            HBG_LOGW("lightmap atlas: atlas exceeds the upload size limit");
            return atlasFail();
        }
        auto combined = std::make_shared<std::vector<std::uint8_t>>(
            static_cast<std::size_t>(totalBytes));
        for (std::size_t ordinal = 0; ordinal < atlas.setIndices.size(); ++ordinal) {
            const std::uint32_t setIndex = atlas.setIndices[ordinal];
            const PendingAtlasSet& item = pending[setIndex];
            const std::uint32_t base = atlas.layerBases[ordinal];
            const std::uint64_t bytes = layerBytes * item.layers;
            std::memcpy(combined->data() + static_cast<std::size_t>(base) *
                                             static_cast<std::size_t>(layerBytes),
                        item.data, static_cast<std::size_t>(bytes));
            for (std::uint32_t localLayer = 0; localLayer < item.layers; ++localLayer) {
                atlas.layerHashes[base + localLayer] = item.layerHashes[localLayer];
            }
        }
        gfx::TextureDesc desc;
        desc.width = atlas.width;
        desc.height = atlas.height;
        desc.layers = atlas.capacity;
        desc.format = atlas.format;
        desc.data = combined->data();
        desc.dataSize = static_cast<std::uint32_t>(combined->size());
        desc.dataOwner = combined;
        desc.flags = BGFX_TEXTURE_NONE | BGFX_SAMPLER_UVW_CLAMP;
        desc.name = "lightmap.atlas." + std::to_string(next.size());
        atlas.texture = resources.createTexture(desc);
        if (!atlas.texture.valid()) {
            HBG_LOGW("lightmap atlas: failed to create a {}x{}x{} atlas", atlas.width,
                     atlas.height, atlas.capacity);
            return atlasFail();
        }
        createdTextures.push_back(atlas.texture);
        ++createdCount;
        ++m_lightmapTextureCreates;
        ++m_lightmapUploadZeroCopy;
        m_lightmapUploadLayers += atlas.layers;
    }

    std::unordered_set<gfx::TextureHandle, HandleHash> newHandles;
    for (const LightmapAtlasState& atlas : next) {
        if (atlas.texture.valid()) {
            newHandles.insert(atlas.texture);
        }
    }
    std::unordered_set<gfx::TextureHandle, HandleHash> oldHandles;
    for (const gfx::TextureHandle texture : m_lightmapTextures) {
        if (texture.valid()) {
            oldHandles.insert(texture);
        }
    }
    for (const LightmapAtlasState& atlas : m_lightmapAtlases) {
        if (atlas.texture.valid()) {
            oldHandles.insert(atlas.texture);
        }
    }
    std::unordered_set<gfx::TextureHandle, HandleHash> cachedHandles;
    for (LightmapAtlasState& atlas : m_lightmapAtlases) {
        if (!atlas.texture.valid() || newHandles.find(atlas.texture) != newHandles.end()) {
            continue;
        }
        const gfx::TextureHandle texture = atlas.texture;
        LightmapAtlasState cached = std::move(atlas);
        cached.setIndices.clear();
        cached.layerBases.clear();
        cached.setLayers.clear();
        cached.layers = 0;
        cached.layerHashes.assign(cached.capacity, 0);
        m_lightmapAtlasCache.push_back(
            LightmapAtlasCacheEntry{std::move(cached), m_frameIndex});
        cachedHandles.insert(texture);
    }
    std::uint64_t releasedCount = 0;
    for (const gfx::TextureHandle texture : oldHandles) {
        if (newHandles.find(texture) == newHandles.end() &&
            cachedHandles.find(texture) == cachedHandles.end()) {
            resources.destroyTexture(texture);
            ++releasedCount;
        }
    }

    m_lightmapTextures.assign(totalSets, gfx::TextureHandle{});
    m_lightmapSetLayouts.assign(totalSets, Vec4{});
    m_lightmapSetHashes.assign(totalSets, 0);
    m_lightmapSetLayerHashes.assign(totalSets, {});
    float maxStride = 1.0f;
    bool hasDirections = false;
    bool hasShadowMask = false;
    for (std::size_t index = 0; index < totalSets; ++index) {
        const PendingAtlasSet& item = pending[index];
        if (item.empty) {
            continue;
        }
        const LightmapAtlasState& atlas = next[item.atlasOrdinal];
        m_lightmapTextures[index] = atlas.texture;
        m_lightmapSetLayouts[index] =
            Vec4(static_cast<float>(item.stride), item.hasDirections ? 1.0f : 0.0f,
                 item.hasShadowMask ? 1.0f : 0.0f, static_cast<float>(item.layerBase));
        m_lightmapSetHashes[index] = item.hash;
        m_lightmapSetLayerHashes[index] = item.layerHashes;
        maxStride = std::max(maxStride, static_cast<float>(item.stride));
        hasDirections = hasDirections || item.hasDirections;
        hasShadowMask = hasShadowMask || item.hasShadowMask;
    }
    m_lightmapTextureUpdates += updatedSets;
    m_lightmapParams = Vec4(maxStride, hasDirections ? 1.0f : 0.0f,
                            hasShadowMask ? 1.0f : 0.0f, static_cast<float>(totalSets));
    m_lightmapAtlases = std::move(next);
    trimLightmapAtlasCache(resources);
    m_lightmapTextureReleases += releasedCount;
    HBG_LOGI("lightmap: GPU atlas ready sets={} atlases={} layers={} created={} updated={} "
             "released={} cache={} cache_bytes={}",
             totalSets, m_lightmapAtlases.size(), m_lightmapUploadLayers,
             createdCount, updatedSets, releasedCount, m_lightmapAtlasCache.size(),
             m_lightmapAtlasCacheBytes);
    return true;
}

bool ForwardRenderer::ensureLightmapTexture(gfx::ResourceManager& resources, const RenderScene& scene) {
    std::vector<const asset::LightmapSet*> sets;
    if (!scene.lightmapSets.empty()) {
        sets.reserve(scene.lightmapSets.size());
        for (const asset::LightmapSet& set : scene.lightmapSets) {
            sets.push_back(&set);
        }
    } else if (!scene.lightmaps.colors.empty()) {
        sets.push_back(&scene.lightmaps);
    }
    return ensureLightmapTexture(resources, sets);
}

bool ForwardRenderer::ensureLightmapTexture(gfx::ResourceManager& resources,
                                            const std::vector<const asset::LightmapSet*>& sets) {
    if (lightmapAtlasEligible(sets.size())) {
        if (ensureLightmapAtlas(resources, sets)) {
            return true;
        }
        m_lightmapAtlases.clear();
    }
    if (sets.empty()) {
        cacheLightmapAtlases();
        std::unordered_set<gfx::TextureHandle, HandleHash> cachedHandles;
        for (const LightmapAtlasCacheEntry& entry : m_lightmapAtlasCache) {
            if (entry.atlas.texture.valid()) {
                cachedHandles.insert(entry.atlas.texture);
            }
        }
        std::uint64_t released = 0;
        std::unordered_set<gfx::TextureHandle, HandleHash> releasedTextures;
        for (std::size_t index = 0; index < m_lightmapTextures.size(); ++index) {
            const gfx::TextureHandle texture = m_lightmapTextures[index];
            if (!texture.valid() || !releasedTextures.insert(texture).second ||
                cachedHandles.find(texture) != cachedHandles.end()) {
                continue;
            }
            const Vec4 layout = index < m_lightmapSetLayouts.size()
                                    ? m_lightmapSetLayouts[index]
                                    : Vec4{};
            const std::uint64_t hash =
                index < m_lightmapSetHashes.size() ? m_lightmapSetHashes[index] : 0;
            if (!cacheOrDestroyLightmapTexture(resources, texture, hash, layout)) {
                resources.destroyTexture(texture);
                ++released;
            }
        }
        m_lightmapTextureReleases += released;
        m_lightmapTextures.clear();
        m_lightmapSetLayouts.clear();
        m_lightmapSetHashes.clear();
        m_lightmapSetLayerHashes.clear();
        trimLightmapAtlasCache(resources);
        m_lightmapParams = {};
        return true;
    }

    std::vector<gfx::TextureHandle> textures;
    std::vector<Vec4> layouts;
    std::vector<std::uint64_t> hashes;
    std::vector<std::vector<std::uint64_t>> layerHashes;
    std::vector<bool> reusedOld(m_lightmapTextures.size(), false);
    std::vector<gfx::TextureHandle> created;
    std::vector<gfx::TextureHandle> adopted;
    textures.reserve(sets.size());
    layouts.reserve(sets.size());
    hashes.reserve(sets.size());
    layerHashes.reserve(sets.size());
    created.reserve(sets.size());
    adopted.reserve(sets.size());

    const auto fail = [&]() {
        for (const gfx::TextureHandle texture : created) {
            if (texture.valid()) {
                resources.destroyTexture(texture);
            }
        }
        for (const gfx::TextureHandle texture : adopted) {
            if (texture.valid()) {
                resources.destroyTexture(texture);
            }
        }
        std::uint64_t released = 0;
        std::unordered_set<gfx::TextureHandle, HandleHash> releasedTextures;
        for (const gfx::TextureHandle texture : m_lightmapTextures) {
            if (texture.valid() && releasedTextures.insert(texture).second) {
                resources.destroyTexture(texture);
                ++released;
            }
        }
        m_lightmapTextureReleases += released;
        m_lightmapTextures.clear();
        m_lightmapSetLayouts.clear();
        m_lightmapSetHashes.clear();
        m_lightmapSetLayerHashes.clear();
        m_lightmapAtlases.clear();
        m_lightmapParams = {};
        return false;
    };

    struct PendingLightmapSet {
        const asset::LightmapSet* set = nullptr;
        Vec4 layout{};
        std::uint64_t hash = 0;
        gfx::TextureFormat targetFormat = gfx::TextureFormat::RGBA8;
        std::uint32_t stride = 1;
        std::size_t oldIndex = 0;
        bool empty = true;
        bool exactReuse = false;
        bool hasDirections = false;
        bool hasShadowMask = false;
    };

    using LightmapAliasKey = std::tuple<std::uint64_t, std::uint16_t, std::uint16_t,
                                        std::uint16_t, std::uint32_t, std::uint32_t, bool, bool>;
    const auto aliasKey = [](const std::uint64_t hash, const asset::LightmapSet& set,
                             const PendingLightmapSet& item) {
        return LightmapAliasKey(hash, static_cast<std::uint16_t>(set.colors.front().width),
                                static_cast<std::uint16_t>(set.colors.front().height),
                                static_cast<std::uint16_t>(set.textureLayerCount()),
                                static_cast<std::uint32_t>(item.targetFormat), item.stride,
                                item.hasDirections, item.hasShadowMask);
    };
    std::map<LightmapAliasKey, gfx::TextureHandle> resolvedAliases;

    std::uint64_t createdCount = 0;
    std::uint64_t updatedCount = 0;
    std::uint64_t reusedCount = 0;
    std::uint64_t aliasCount = 0;
    std::uint64_t releasedCount = 0;
    bool hasDirections = false;
    bool hasShadowMask = false;
    std::uint32_t maxStride = 1;
    std::vector<PendingLightmapSet> pending;
    pending.reserve(sets.size());

    for (std::size_t setIndex = 0; setIndex < sets.size(); ++setIndex) {
        const asset::LightmapSet* setPtr = sets[setIndex];
        if (setPtr == nullptr || setPtr->colors.empty()) {
            pending.push_back(PendingLightmapSet{});
            continue;
        }
        const asset::LightmapSet& set = *setPtr;
        PendingLightmapSet item;
        item.set = &set;
        item.layout = {};
        if (set.colors.empty()) {
            pending.push_back(item);
            continue;
        }

        item.empty = false;
        const bool setHasDirections = set.hasDirections();
        const bool setHasShadowMask = set.hasShadowMask();
        const std::uint32_t stride = set.layerStride();
        item.stride = stride;
        item.hasDirections = setHasDirections;
        item.hasShadowMask = setHasShadowMask;
        item.layout =
            Vec4(static_cast<float>(stride), setHasDirections ? 1.0f : 0.0f, setHasShadowMask ? 1.0f : 0.0f, 0.0f);
        hasDirections = hasDirections || setHasDirections;
        hasShadowMask = hasShadowMask || setHasShadowMask;
        maxStride = std::max(maxStride, stride);
        if (setHasDirections && set.directions.size() != set.colors.size()) {
            HBG_LOGW("lightmap: directional layer count does not match colors in set {}", setIndex);
            return fail();
        }
        if (setHasShadowMask && set.shadowMasks.size() != set.colors.size()) {
            HBG_LOGW("lightmap: shadow mask layer count does not match colors in set {}", setIndex);
            return fail();
        }

        const asset::ImageAsset& first = set.colors.front();
        if (!first.valid() || first.width > UINT16_MAX || first.height > UINT16_MAX || set.colors.size() > UINT16_MAX ||
            set.textureLayerCount() > UINT16_MAX ||
            (first.format != gfx::TextureFormat::RGBA8 && first.format != gfx::TextureFormat::RGBA32F)) {
            HBG_LOGW("lightmap: set {} has invalid dimensions or format", setIndex);
            return fail();
        }

        const bool cachedHash = set.contentHashValid;
        item.hash = cachedHash ? set.contentHash : asset::computeLightmapSetContentHash(set);
        if (cachedHash) {
            ++m_lightmapHashReuses;
        } else {
            ++m_lightmapHashComputes;
        }
        item.targetFormat = asset::lightmapSetTargetFormat(set);
        for (std::size_t oldIndex = 0; oldIndex < m_lightmapTextures.size(); ++oldIndex) {
            if (!reusedOld[oldIndex] && oldIndex < m_lightmapSetHashes.size() &&
                m_lightmapSetHashes[oldIndex] == item.hash && m_lightmapTextures[oldIndex].valid()) {
                item.oldIndex = oldIndex;
                item.exactReuse = true;
                reusedOld[oldIndex] = true;
                break;
            }
        }
        pending.push_back(item);
    }

    std::unordered_set<gfx::TextureHandle, HandleHash> reservedTextures;
    for (const PendingLightmapSet& item : pending) {
        if (item.exactReuse && item.oldIndex < m_lightmapTextures.size()) {
            const gfx::TextureHandle texture = m_lightmapTextures[item.oldIndex];
            if (texture.valid()) {
                reservedTextures.insert(texture);
            }
        }
    }
    std::unordered_set<gfx::TextureHandle, HandleHash> updatedTextures;

    for (std::size_t setIndex = 0; setIndex < pending.size(); ++setIndex) {
        const PendingLightmapSet& item = pending[setIndex];
        if (item.empty) {
            textures.push_back({});
            layouts.push_back({});
            hashes.push_back(0);
            layerHashes.emplace_back();
            continue;
        }
        const asset::LightmapSet& set = *item.set;
        const LightmapAliasKey alias = aliasKey(item.hash, set, item);
        const auto resolved = resolvedAliases.find(alias);
        if (resolved != resolvedAliases.end()) {
            textures.push_back(resolved->second);
            layouts.push_back(item.layout);
            hashes.push_back(item.hash);
            layerHashes.emplace_back();
            ++aliasCount;
            continue;
        }
        if (item.exactReuse) {
            textures.push_back(m_lightmapTextures[item.oldIndex]);
            layouts.push_back(item.layout);
            hashes.push_back(item.hash);
            layerHashes.push_back(item.oldIndex < m_lightmapSetLayerHashes.size()
                                       ? m_lightmapSetLayerHashes[item.oldIndex]
                                       : std::vector<std::uint64_t>{});
            resolvedAliases.emplace(alias, textures.back());
            ++reusedCount;
            continue;
        }

        const LightmapBudgetKey cacheKey(
            item.hash, set.colors.front().width, set.colors.front().height,
            set.textureLayerCount(), static_cast<std::uint32_t>(item.targetFormat),
            item.stride, item.hasDirections, item.hasShadowMask);
        gfx::TextureHandle cachedTexture;
        if (takeCachedLightmapTexture(cacheKey, cachedTexture)) {
            textures.push_back(cachedTexture);
            layouts.push_back(item.layout);
            hashes.push_back(item.hash);
            layerHashes.push_back(lightmapLayerHashesForSet(set, item.hash));
            resolvedAliases.emplace(alias, cachedTexture);
            adopted.push_back(cachedTexture);
            continue;
        }

        const std::vector<std::uint8_t>* packedPixels = nullptr;
        std::shared_ptr<std::vector<std::uint8_t>> fallbackStorage;
        std::shared_ptr<const void> packedOwner;
        if (set.packed && set.packed->valid && set.packed->contentHash == item.hash &&
            set.packed->format == item.targetFormat) {
            packedPixels = &set.packed->pixels;
            packedOwner = set.packed;
            ++m_lightmapPackReuses;
        } else {
            ++m_lightmapPackComputes;
            fallbackStorage = std::make_shared<std::vector<std::uint8_t>>();
            if (!asset::packLightmapSet(set, item.targetFormat, *fallbackStorage)) {
                HBG_LOGW("lightmap: failed to pack layers for set {}", setIndex);
                return fail();
            }
            packedPixels = fallbackStorage.get();
            packedOwner = fallbackStorage;
        }
        if (packedPixels->size() > UINT32_MAX) {
            HBG_LOGW("lightmap: set {} exceeds the upload size limit", setIndex);
            return fail();
        }

        const std::uint32_t texelBytes = item.targetFormat == gfx::TextureFormat::RGBA32F ? 16u : 4u;
        const std::uint64_t rowBytes = static_cast<std::uint64_t>(set.colors.front().width) * texelBytes;
        std::size_t updateIndex = m_lightmapTextures.size();
        if (rowBytes <= UINT16_MAX && set.textureLayerCount() != 0 &&
            packedPixels->size() % set.textureLayerCount() == 0) {
            for (std::size_t oldIndex = 0; oldIndex < m_lightmapTextures.size(); ++oldIndex) {
                const gfx::TextureHandle candidate = m_lightmapTextures[oldIndex];
                if (reusedOld[oldIndex] || !candidate.valid() ||
                    reservedTextures.find(candidate) != reservedTextures.end() ||
                    updatedTextures.find(candidate) != updatedTextures.end()) {
                    continue;
                }
                const gfx::Texture* oldTexture = resources.texture(candidate);
                if (oldTexture == nullptr) {
                    continue;
                }
                const gfx::TextureDesc& oldDesc = oldTexture->desc();
                if (oldDesc.width == set.colors.front().width && oldDesc.height == set.colors.front().height &&
                    oldDesc.layers == set.textureLayerCount() && oldDesc.format == item.targetFormat) {
                    updateIndex = oldIndex;
                    break;
                }
            }
        }
        if (updateIndex < m_lightmapTextures.size()) {
            const gfx::TextureHandle texture = m_lightmapTextures[updateIndex];
            const std::size_t layerBytes = packedPixels->size() / static_cast<std::size_t>(set.textureLayerCount());
            const std::vector<std::uint64_t> newLayerHashes =
                lightmapLayerHashesForSet(set, item.hash);
            const std::vector<std::uint64_t>* oldLayerHashes =
                updateIndex < m_lightmapSetLayerHashes.size()
                    ? &m_lightmapSetLayerHashes[updateIndex]
                    : nullptr;
            const bool canSkipUnchangedLayers =
                oldLayerHashes != nullptr &&
                newLayerHashes.size() == set.textureLayerCount();
            const std::vector<std::uint8_t> uploadMask =
                canSkipUnchangedLayers
                    ? asset::lightmapLayerUploadMask(*oldLayerHashes, newLayerHashes)
                    : std::vector<std::uint8_t>(set.textureLayerCount(), 1);
            if (packedOwner) {
                ++m_lightmapUploadZeroCopy;
            } else {
                ++m_lightmapUploadCopied;
            }
            bool updated = true;
            std::uint64_t updatedLayers = 0;
            std::uint64_t skippedLayers = 0;
            for (std::size_t layer = 0; layer < set.textureLayerCount(); ++layer) {
                if (!uploadMask[layer]) {
                    ++skippedLayers;
                    continue;
                }
                if (!resources.updateTexture(texture, packedPixels->data() + layer * layerBytes,
                                             static_cast<std::uint32_t>(layerBytes), set.colors.front().width,
                                             set.colors.front().height, static_cast<std::uint16_t>(rowBytes),
                                             static_cast<std::uint16_t>(layer), 0, 0, 0, packedOwner)) {
                    updated = false;
                    break;
                }
                ++updatedLayers;
            }
            if (!updated) {
                HBG_LOGW("lightmap: failed to update the packed texture array for set {}", setIndex);
                return fail();
            }
            m_lightmapUploadLayers += updatedLayers;
            m_lightmapUploadSkippedLayers += skippedLayers;
            updatedTextures.insert(texture);
            reusedOld[updateIndex] = true;
            textures.push_back(texture);
            layouts.push_back(item.layout);
            hashes.push_back(item.hash);
            layerHashes.push_back(newLayerHashes);
            resolvedAliases.emplace(alias, texture);
            ++updatedCount;
            HBG_LOGI("lightmap: packed array updated set={} colors={} directions={} "
                     "shadowMasks={} stride={} layers={} uploaded={} skipped={} size={}x{}",
                     setIndex, set.colors.size(), item.hasDirections ? set.directions.size() : 0u,
                     item.hasShadowMask ? set.shadowMasks.size() : 0u, item.stride, set.textureLayerCount(),
                     updatedLayers, skippedLayers, set.colors.front().width, set.colors.front().height);
            continue;
        }

        gfx::TextureDesc desc;
        desc.width = static_cast<uint16_t>(set.colors.front().width);
        desc.height = static_cast<uint16_t>(set.colors.front().height);
        desc.layers = static_cast<uint16_t>(set.textureLayerCount());
        desc.format = item.targetFormat;
        desc.data = packedPixels->data();
        desc.dataSize = static_cast<uint32_t>(packedPixels->size());
        desc.dataOwner = packedOwner;
        desc.flags = BGFX_TEXTURE_NONE | BGFX_SAMPLER_UVW_CLAMP;
        desc.name = "lightmap.packed." + std::to_string(setIndex);
        if (packedOwner) {
            ++m_lightmapUploadZeroCopy;
        } else {
            ++m_lightmapUploadCopied;
        }
        const gfx::TextureHandle texture = resources.createTexture(desc);
        if (!texture.valid()) {
            HBG_LOGW("lightmap: failed to create the packed texture array for set {}", setIndex);
            return fail();
        }
        created.push_back(texture);
        textures.push_back(texture);
        layouts.push_back(item.layout);
        hashes.push_back(item.hash);
        layerHashes.push_back(lightmapLayerHashesForSet(set, item.hash));
        m_lightmapUploadLayers += desc.layers;
        resolvedAliases.emplace(alias, texture);
        ++createdCount;
        HBG_LOGI("lightmap: packed array ready set={} colors={} directions={} shadowMasks={} "
                 "stride={} layers={} size={}x{}",
                 setIndex, set.colors.size(), item.hasDirections ? set.directions.size() : 0u,
                 item.hasShadowMask ? set.shadowMasks.size() : 0u, item.stride, desc.layers, desc.width, desc.height);
    }

    std::unordered_set<gfx::TextureHandle, HandleHash> keptTextures;
    for (const gfx::TextureHandle texture : textures) {
        if (texture.valid()) {
            keptTextures.insert(texture);
        }
    }
    std::unordered_set<gfx::TextureHandle, HandleHash> releasedTextures;
    for (std::size_t index = 0; index < m_lightmapTextures.size(); ++index) {
        const gfx::TextureHandle texture = m_lightmapTextures[index];
        if (!texture.valid() || keptTextures.find(texture) != keptTextures.end() ||
            !releasedTextures.insert(texture).second) {
            continue;
        }
        const Vec4 layout = index < m_lightmapSetLayouts.size()
                                ? m_lightmapSetLayouts[index]
                                : Vec4{};
        const std::uint64_t hash =
            index < m_lightmapSetHashes.size() ? m_lightmapSetHashes[index] : 0;
        if (!cacheOrDestroyLightmapTexture(resources, texture, hash, layout)) {
            resources.destroyTexture(texture);
            ++releasedCount;
        }
    }
    m_lightmapTextureCreates += createdCount;
    m_lightmapTextureUpdates += updatedCount;
    m_lightmapTextureReuses += reusedCount;
    m_lightmapTextureAliases += aliasCount;
    m_lightmapTextureReleases += releasedCount;
    m_lightmapTextures = std::move(textures);
    m_lightmapSetLayouts = std::move(layouts);
    m_lightmapSetHashes = std::move(hashes);
    m_lightmapSetLayerHashes = std::move(layerHashes);
    m_lightmapParams = Vec4(static_cast<float>(maxStride), hasDirections ? 1.0f : 0.0f, hasShadowMask ? 1.0f : 0.0f,
                            static_cast<float>(sets.size()));
    HBG_LOGI("lightmap: packed arrays ready sets={} created={} updated={} reused={} aliased={} released={}",
             sets.size(), createdCount, updatedCount, reusedCount, aliasCount, releasedCount);
    return true;
}

bool ForwardRenderer::uploadLightmapResidencyIncremental(gfx::ResourceManager& resources,
                                                         const std::vector<const asset::LightmapSet*>& sets) {
    const std::size_t totalSets = sets.size();
    if (totalSets == 0 || m_lightmapTextures.size() != totalSets || m_lightmapSetLayouts.size() != totalSets ||
        m_lightmapSetHashes.size() != totalSets) {
        return false;
    }
    if (m_lightmapSetLayerHashes.size() != totalSets) {
        m_lightmapSetLayerHashes.resize(totalSets);
    }

    struct PendingUpload {
        std::size_t index = 0;
        gfx::TextureHandle texture{};
        Vec4 layout{};
        std::uint64_t hash = 0;
        std::vector<std::uint64_t> layerHashes;
        bool owns = false;
        bool created = false;
    };
    using IncrementalAliasKey = std::tuple<std::uint64_t, std::uint16_t, std::uint16_t,
                                           std::uint16_t, std::uint32_t, std::uint32_t, bool, bool>;
    const auto aliasKey = [](const std::uint64_t hash, const asset::LightmapSet& set,
                             const Vec4& layout) {
        return IncrementalAliasKey(
            hash, static_cast<std::uint16_t>(set.colors.front().width),
            static_cast<std::uint16_t>(set.colors.front().height),
            static_cast<std::uint16_t>(set.textureLayerCount()),
            static_cast<std::uint32_t>(asset::lightmapSetTargetFormat(set)),
            static_cast<std::uint32_t>(layout.x + 0.5f), layout.y > 0.5f, layout.z > 0.5f);
    };
    std::map<IncrementalAliasKey, gfx::TextureHandle> resolvedAliases;
    for (std::size_t index = 0; index < totalSets; ++index) {
        const asset::LightmapSet* setPtr = sets[index];
        if (setPtr == nullptr || setPtr->colors.empty() || !m_lightmapTextures[index].valid()) {
            continue;
        }
        resolvedAliases.emplace(aliasKey(m_lightmapSetHashes[index], *setPtr,
                                         m_lightmapSetLayouts[index]),
                                m_lightmapTextures[index]);
    }
    std::vector<PendingUpload> pending;
    pending.reserve(totalSets);
    const auto fail = [&]() {
        for (const PendingUpload& upload : pending) {
            if (upload.owns && upload.texture.valid()) {
                resources.destroyTexture(upload.texture);
            }
        }
        return false;
    };

    for (std::size_t index = 0; index < totalSets; ++index) {
        const asset::LightmapSet* setPtr = sets[index];
        if (setPtr == nullptr || setPtr->colors.empty()) {
            continue;
        }
        if (m_lightmapTextures[index].valid()) {
            continue;
        }
        const asset::LightmapSet& set = *setPtr;
        const bool cachedHash = set.contentHashValid;
        const std::uint64_t hash = cachedHash ? set.contentHash : asset::computeLightmapSetContentHash(set);
        if (cachedHash) {
            ++m_lightmapHashReuses;
        } else {
            ++m_lightmapHashComputes;
        }
        const gfx::TextureFormat targetFormat = asset::lightmapSetTargetFormat(set);
        const asset::ImageAsset& first = set.colors.front();
        if (!first.valid() || first.width > UINT16_MAX || first.height > UINT16_MAX ||
            set.textureLayerCount() > UINT16_MAX ||
            (first.format != gfx::TextureFormat::RGBA8 && first.format != gfx::TextureFormat::RGBA32F) ||
            (set.hasDirections() && set.directions.size() != set.colors.size()) ||
            (set.hasShadowMask() && set.shadowMasks.size() != set.colors.size())) {
            HBG_LOGW("lightmap: incremental set {} has invalid dimensions or layout", index);
            return fail();
        }

        const Vec4 layout = Vec4(static_cast<float>(set.layerStride()),
                                 set.hasDirections() ? 1.0f : 0.0f,
                                 set.hasShadowMask() ? 1.0f : 0.0f, 0.0f);
        const IncrementalAliasKey alias = aliasKey(hash, set, layout);
        const auto resolved = resolvedAliases.find(alias);
        if (resolved != resolvedAliases.end()) {
            PendingUpload upload;
            upload.index = index;
            upload.texture = resolved->second;
            upload.layout = layout;
            upload.hash = hash;
            upload.layerHashes = lightmapLayerHashesForSet(set, hash);
            pending.push_back(upload);
            ++m_lightmapTextureAliases;
            continue;
        }

        const LightmapBudgetKey cacheKey(
            hash, first.width, first.height, set.textureLayerCount(),
            static_cast<std::uint32_t>(targetFormat),
            static_cast<std::uint32_t>(layout.x + 0.5f), layout.y > 0.5f,
            layout.z > 0.5f);
        gfx::TextureHandle cachedTexture;
        if (takeCachedLightmapTexture(cacheKey, cachedTexture)) {
            PendingUpload upload;
            upload.index = index;
            upload.texture = cachedTexture;
            upload.layout = layout;
            upload.hash = hash;
            upload.layerHashes = lightmapLayerHashesForSet(set, hash);
            upload.owns = true;
            resolvedAliases.emplace(alias, cachedTexture);
            pending.push_back(upload);
            continue;
        }

        const std::vector<std::uint8_t>* packedPixels = nullptr;
        std::shared_ptr<std::vector<std::uint8_t>> fallbackStorage;
        std::shared_ptr<const void> packedOwner;
        if (set.packed && set.packed->valid && set.packed->contentHash == hash && set.packed->format == targetFormat) {
            packedPixels = &set.packed->pixels;
            packedOwner = set.packed;
            ++m_lightmapPackReuses;
        } else {
            ++m_lightmapPackComputes;
            fallbackStorage = std::make_shared<std::vector<std::uint8_t>>();
            if (!asset::packLightmapSet(set, targetFormat, *fallbackStorage)) {
                HBG_LOGW("lightmap: failed to pack layers for incremental set {}", index);
                return fail();
            }
            packedPixels = fallbackStorage.get();
            packedOwner = fallbackStorage;
        }
        if (packedPixels->size() > UINT32_MAX || set.textureLayerCount() == 0 ||
            packedPixels->size() % set.textureLayerCount() != 0) {
            HBG_LOGW("lightmap: incremental set {} exceeds the upload size limit", index);
            return fail();
        }

        gfx::TextureDesc desc;
        desc.width = static_cast<uint16_t>(first.width);
        desc.height = static_cast<uint16_t>(first.height);
        desc.layers = static_cast<uint16_t>(set.textureLayerCount());
        desc.format = targetFormat;
        desc.data = packedPixels->data();
        desc.dataSize = static_cast<uint32_t>(packedPixels->size());
        desc.dataOwner = packedOwner;
        desc.flags = BGFX_TEXTURE_NONE | BGFX_SAMPLER_UVW_CLAMP;
        desc.name = "lightmap.packed." + std::to_string(index);
        if (packedOwner) {
            ++m_lightmapUploadZeroCopy;
        } else {
            ++m_lightmapUploadCopied;
        }
        const gfx::TextureHandle texture = resources.createTexture(desc);
        if (!texture.valid()) {
            HBG_LOGW("lightmap: failed to create incremental packed texture for set {}", index);
            return fail();
        }
        PendingUpload upload;
        upload.index = index;
        upload.texture = texture;
        upload.layout = layout;
        upload.hash = hash;
        upload.layerHashes = lightmapLayerHashesForSet(set, hash);
        upload.owns = true;
        upload.created = true;
        resolvedAliases.emplace(alias, texture);
        m_lightmapUploadLayers += desc.layers;
        pending.push_back(upload);
    }

    for (const PendingUpload& upload : pending) {
        m_lightmapTextures[upload.index] = upload.texture;
        m_lightmapSetLayouts[upload.index] = upload.layout;
        m_lightmapSetHashes[upload.index] = upload.hash;
        m_lightmapSetLayerHashes[upload.index] = upload.layerHashes;
    }
    std::uint64_t createdCount = 0;
    for (const PendingUpload& upload : pending) {
        createdCount += upload.created ? 1u : 0u;
    }
    m_lightmapTextureCreates += createdCount;
    ++m_lightmapResidentIncrementalUploads;

    float maxStride = 1.0f;
    bool hasDirections = false;
    bool hasShadowMask = false;
    for (const Vec4& layout : m_lightmapSetLayouts) {
        maxStride = std::max(maxStride, layout.x);
        hasDirections = hasDirections || layout.y > 0.5f;
        hasShadowMask = hasShadowMask || layout.z > 0.5f;
    }
    m_lightmapParams =
        Vec4(maxStride, hasDirections ? 1.0f : 0.0f, hasShadowMask ? 1.0f : 0.0f, static_cast<float>(totalSets));
    if (!pending.empty()) {
        HBG_LOGI("lightmap: residency incremental upload created={} aliased={} sets={}",
                 createdCount, pending.size() - createdCount, totalSets);
    }
    return true;
}

void ForwardRenderer::remapLightmapResidencyState(const RenderScene& scene) {
    const std::size_t totalSets = scene.lightmapSets.size();
    if (totalSets == 0) {
        m_lightmapActiveSetMask.clear();
        m_lightmapResidentSetMask.clear();
        m_lightmapLastActiveFrame.clear();
        return;
    }

    std::map<std::uint64_t, std::size_t> oldIndexByHash;
    for (std::size_t index = 0; index < m_lightmapSetHashes.size(); ++index) {
        const std::uint64_t hash = m_lightmapSetHashes[index];
        if (hash != 0 && oldIndexByHash.find(hash) == oldIndexByHash.end()) {
            oldIndexByHash.emplace(hash, index);
        }
    }
    const std::size_t oldStateCount =
        std::min({m_lightmapSetHashes.size(), m_lightmapLastActiveFrame.size(),
                  m_lightmapResidentSetMask.size(), m_lightmapActiveSetMask.size()});
    std::vector<std::uint64_t> lastActive(
        totalSets, std::numeric_limits<std::uint64_t>::max());
    std::vector<std::uint8_t> resident(totalSets, 0);
    std::vector<std::uint8_t> active(totalSets, 0);
    for (std::size_t index = 0; index < totalSets; ++index) {
        const asset::LightmapSet& set = scene.lightmapSets[index];
        if (!set.contentHashValid || set.contentHash == 0) {
            continue;
        }
        const auto found = oldIndexByHash.find(set.contentHash);
        if (found == oldIndexByHash.end() || found->second >= oldStateCount) {
            continue;
        }
        const std::size_t oldIndex = found->second;
        lastActive[index] = m_lightmapLastActiveFrame[oldIndex];
        resident[index] = m_lightmapResidentSetMask[oldIndex];
        active[index] = m_lightmapActiveSetMask[oldIndex];
    }
    m_lightmapLastActiveFrame = std::move(lastActive);
    m_lightmapResidentSetMask = std::move(resident);
    m_lightmapActiveSetMask = std::move(active);
}

void ForwardRenderer::updateLightmapResidencyByteStats(gfx::ResourceManager& resources,
                                                       const RenderScene& scene) {
    m_lightmapResidentBytes = 0;
    m_lightmapResidentPendingBytes = 0;
    struct Entry {
        std::uint64_t bytes = 0;
        bool resident = false;
    };
    std::map<LightmapBudgetKey, Entry> unique;
    std::vector<Entry> unkeyed;
    const std::size_t totalSets = std::min(scene.lightmapSets.size(), m_lightmapResidentSetMask.size());
    for (std::size_t index = 0; index < totalSets; ++index) {
        if (m_lightmapResidentSetMask[index] == 0) {
            continue;
        }
        const asset::LightmapSet& set = scene.lightmapSets[index];
        std::uint64_t bytes = asset::lightmapSetUploadByteSize(set);
        const bool resident =
            index < m_lightmapTextures.size() && m_lightmapTextures[index].valid();
        if (resident) {
            const gfx::Texture* texture = resources.texture(m_lightmapTextures[index]);
            if (texture != nullptr && texture->sizeBytes() != 0) {
                bytes = texture->sizeBytes();
            }
        }
        LightmapBudgetKey key;
        if (makeLightmapBudgetKey(set, key)) {
            Entry& entry = unique[key];
            if (resident || !entry.resident) {
                entry.bytes = bytes;
            }
            entry.resident = entry.resident || resident;
        } else {
            unkeyed.push_back(Entry{bytes, resident});
        }
    }
    const auto account = [&](const Entry& entry) {
        if (entry.resident) {
            m_lightmapResidentBytes += entry.bytes;
        } else {
            m_lightmapResidentPendingBytes += entry.bytes;
        }
    };
    for (const auto& item : unique) {
        account(item.second);
    }
    for (const Entry& entry : unkeyed) {
        account(entry);
    }
}

void ForwardRenderer::updateLightmapResidency(gfx::ResourceManager& resources, const RenderScene& scene) {
    if (m_lightmapTextureCacheTrimPending) {
        trimLightmapTextureCache(resources);
        m_lightmapTextureCacheTrimPending = false;
    }
    if (m_lightmapAtlasCacheTrimPending) {
        trimLightmapAtlasCache(resources);
    }
    if (scene.lightmapSets.empty()) {
        m_lightmapActiveSetMask.clear();
        m_lightmapResidentSetMask.clear();
        m_lightmapLastActiveFrame.clear();
        m_lightmapResidencyDirty = false;
        m_lightmapResidentRestoreStalled = false;
        m_lightmapResidentBytes = 0;
        m_lightmapResidentPendingBytes = 0;
        return;
    }

    const std::size_t totalSets = scene.lightmapSets.size();
    if (lightmapAtlasEligible(totalSets)) {
        bool missing = m_lightmapTextures.size() != totalSets;
        for (std::size_t index = 0; index < totalSets && !missing; ++index) {
            if (!scene.lightmapSets[index].valid()) {
                continue;
            }
            if (!m_lightmapTextures[index].valid()) {
                missing = true;
            }
        }
        if (m_lightmapResidencyDirty || missing || m_lightmapAtlases.empty()) {
            std::vector<const asset::LightmapSet*> atlasSets;
            atlasSets.reserve(totalSets);
            for (const asset::LightmapSet& set : scene.lightmapSets) {
                atlasSets.push_back(&set);
            }
            if (ensureLightmapAtlas(resources, atlasSets)) {
                m_lightmapActiveSetMask.assign(totalSets, 0);
                m_lightmapResidentSetMask.assign(totalSets, 0);
                m_lightmapLastActiveFrame.assign(
                    totalSets, std::numeric_limits<std::uint64_t>::max());
                for (std::size_t index = 0; index < totalSets; ++index) {
                    if (!scene.lightmapSets[index].valid()) {
                        continue;
                    }
                    m_lightmapActiveSetMask[index] = 1;
                    m_lightmapResidentSetMask[index] = 1;
                    m_lightmapLastActiveFrame[index] = m_frameIndex;
                }
                m_lightmapResidencyDirty = false;
                m_lightmapResidentRestoreStalled = false;
                updateLightmapAtlasByteStats(resources);
                return;
            }
            HBG_LOGW("lightmap: GPU atlas upload failed; falling back to per-set textures");
            m_lightmapAtlases.clear();
        } else {
            m_lightmapActiveSetMask.assign(totalSets, 0);
            m_lightmapResidentSetMask.assign(totalSets, 0);
            m_lightmapLastActiveFrame.assign(
                totalSets, std::numeric_limits<std::uint64_t>::max());
            for (std::size_t index = 0; index < totalSets; ++index) {
                if (!scene.lightmapSets[index].valid()) {
                    continue;
                }
                m_lightmapActiveSetMask[index] = 1;
                m_lightmapResidentSetMask[index] = 1;
                m_lightmapLastActiveFrame[index] = m_frameIndex;
            }
            m_lightmapResidencyDirty = false;
            m_lightmapResidentRestoreStalled = false;
            updateLightmapAtlasByteStats(resources);
            return;
        }
    } else if (!m_lightmapAtlases.empty()) {
        m_lightmapAtlases.clear();
    }
    if (m_lightmapResidentSetBudget == 0) {
        bool missing = false;
        for (std::size_t index = 0; index < totalSets && !missing; ++index) {
            if (index >= m_lightmapTextures.size() || !m_lightmapTextures[index].valid()) {
                missing = true;
            }
        }
        if (m_lightmapResidencyDirty || missing) {
            if (!ensureLightmapTexture(resources, scene)) {
                HBG_LOGW("lightmap: residency upload failed");
            }
        }
        m_lightmapActiveSetMask.assign(totalSets, 1);
        m_lightmapResidentSetMask.assign(totalSets, 1);
        m_lightmapResidencyDirty = false;
        m_lightmapResidentRestoreStalled = false;
        updateLightmapResidencyByteStats(resources, scene);
        return;
    }

    std::vector<std::uint8_t> active(totalSets, 0);
    const auto markActive = [&](const DrawList& list) {
        for (const DrawItem& item : list.items()) {
            if ((item.instancePropertyMask & kInstanceLightmapPropertyMask) == 0 || !item.instancePropertyTexture ||
                item.lightmapSet >= totalSets) {
                continue;
            }
            active[item.lightmapSet] = 1;
        }
    };
    markActive(m_gbufferDrawList);
    markActive(m_transparentDrawList);

    if (m_lightmapLastActiveFrame.size() != totalSets) {
        m_lightmapLastActiveFrame.resize(totalSets, std::numeric_limits<std::uint64_t>::max());
    }
    for (std::size_t index = 0; index < totalSets; ++index) {
        if (active[index] != 0) {
            m_lightmapLastActiveFrame[index] = m_frameIndex;
        }
    }

    const std::uint64_t neverActive = std::numeric_limits<std::uint64_t>::max();
    const auto moreRecentlyActive = [&](const std::size_t lhs, const std::size_t rhs) {
        const std::uint64_t lhsFrame = m_lightmapLastActiveFrame[lhs];
        const std::uint64_t rhsFrame = m_lightmapLastActiveFrame[rhs];
        if (lhsFrame == neverActive || rhsFrame == neverActive) {
            if (lhsFrame == neverActive && rhsFrame == neverActive) {
                return lhs < rhs;
            }
            return rhsFrame == neverActive;
        }
        if (lhsFrame != rhsFrame) {
            return lhsFrame > rhsFrame;
        }
        return lhs < rhs;
    };

    bool pendingResident = false;
    if (m_lightmapResidentSetMask.size() == totalSets) {
        for (std::size_t index = 0; index < totalSets && !pendingResident; ++index) {
            if (m_lightmapResidentSetMask[index] != 0 &&
                (index >= m_lightmapTextures.size() || !m_lightmapTextures[index].valid())) {
                pendingResident = true;
            }
        }
    }
    bool retentionExpired = false;
    if (m_lightmapResidentRetentionFrames != 0 &&
        m_lightmapResidentSetMask.size() == totalSets) {
        std::size_t activeCount = 0;
        std::size_t residentCount = 0;
        for (std::size_t index = 0; index < totalSets; ++index) {
            activeCount += active[index] != 0 ? 1u : 0u;
            residentCount += m_lightmapResidentSetMask[index] != 0 ? 1u : 0u;
        }
        const std::size_t normalTarget = std::min<std::size_t>(
            totalSets, std::max<std::size_t>(activeCount, m_lightmapResidentSetBudget));
        if (residentCount > normalTarget) {
            for (std::size_t index = 0; index < totalSets; ++index) {
                if (m_lightmapResidentSetMask[index] == 0 || active[index] != 0) {
                    continue;
                }
                const std::uint64_t lastActive = m_lightmapLastActiveFrame[index];
                if (lastActive != neverActive && lastActive <= m_frameIndex &&
                    m_frameIndex - lastActive > m_lightmapResidentRetentionFrames) {
                    retentionExpired = true;
                    break;
                }
            }
        }
    }
    if (!m_lightmapResidencyDirty && active == m_lightmapActiveSetMask &&
        m_lightmapResidentSetMask.size() == totalSets && !pendingResident &&
        !retentionExpired) {
        m_lightmapResidentRestoreStalled = false;
        return;
    }
    if (m_lightmapResidentRestoreStalled && !m_lightmapResidencyDirty &&
        active == m_lightmapActiveSetMask &&
        m_lightmapResidentSetMask.size() == totalSets && !retentionExpired) {
        return;
    }

    const bool activeChanged = active != m_lightmapActiveSetMask;
    if (m_lightmapResidencyDirty || activeChanged || retentionExpired) {
        m_lightmapResidentRestoreStalled = false;
    }
    const bool recomputeResident =
        m_lightmapResidencyDirty || active != m_lightmapActiveSetMask ||
        m_lightmapResidentSetMask.size() != totalSets || retentionExpired;
    std::vector<std::uint8_t> resident;
    const auto residentBytes = [&](const std::size_t index) -> std::uint64_t {
        if (index < m_lightmapTextures.size() && m_lightmapTextures[index].valid()) {
            const gfx::Texture* texture = resources.texture(m_lightmapTextures[index]);
            if (texture != nullptr && texture->sizeBytes() != 0) {
                return texture->sizeBytes();
            }
        }
        return asset::lightmapSetUploadByteSize(scene.lightmapSets[index]);
    };
    if (recomputeResident) {
        resident.assign(totalSets, 0);
        std::size_t activeCount = 0;
        std::uint64_t activeBytes = 0;
        std::map<LightmapBudgetKey, bool> accountedKeys;
        for (std::size_t index = 0; index < totalSets; ++index) {
            resident[index] = active[index];
            if (active[index] != 0) {
                ++activeCount;
                std::uint64_t bytes = residentBytes(index);
                LightmapBudgetKey key;
                if (makeLightmapBudgetKey(scene.lightmapSets[index], key) &&
                    !accountedKeys.emplace(key, true).second) {
                    bytes = 0;
                }
                activeBytes += bytes;
            }
        }
        if (activeCount < m_lightmapResidentSetBudget || m_lightmapResidentRetentionFrames != 0) {
            std::vector<std::size_t> inactive;
            for (std::size_t index = 0; index < totalSets; ++index) {
                if (active[index] == 0) {
                    inactive.push_back(index);
                }
            }
            std::sort(inactive.begin(), inactive.end(), moreRecentlyActive);
            const std::size_t maxRetain = activeCount < m_lightmapResidentSetBudget
                                              ? static_cast<std::size_t>(m_lightmapResidentSetBudget) - activeCount
                                              : 0;
            std::size_t retained = 0;
            std::uint64_t retainedBytes = activeBytes;
            for (const std::size_t index : inactive) {
                const std::uint64_t lastActive = m_lightmapLastActiveFrame[index];
                const bool recent = m_lightmapResidentRetentionFrames != 0 && lastActive != neverActive &&
                                    lastActive <= m_frameIndex &&
                                    m_frameIndex - lastActive <= m_lightmapResidentRetentionFrames;
                if (!recent && retained >= maxRetain) {
                    break;
                }
                const std::uint64_t bytes = residentBytes(index);
                LightmapBudgetKey key;
                const bool duplicate = makeLightmapBudgetKey(scene.lightmapSets[index], key) &&
                                       accountedKeys.find(key) != accountedKeys.end();
                if (!duplicate && m_lightmapResidentByteBudget != 0) {
                    if (retainedBytes >= m_lightmapResidentByteBudget) {
                        break;
                    }
                    if (bytes > m_lightmapResidentByteBudget - retainedBytes) {
                        continue;
                    }
                    retainedBytes += bytes;
                }
                if (!duplicate && makeLightmapBudgetKey(scene.lightmapSets[index], key)) {
                    accountedKeys.emplace(key, true);
                }
                resident[index] = 1;
                ++retained;
            }
        }
        m_lightmapResidentSetMask = resident;
    } else {
        resident = m_lightmapResidentSetMask;
    }

    std::vector<const asset::LightmapSet*> uploadSets(totalSets, nullptr);
    std::size_t activeCount = 0;
    std::size_t residentCount = 0;
    std::size_t pendingBefore = 0;
    bool hasStaleTexture = false;
    bool activeMissing = false;
    std::vector<std::size_t> restoreCandidates;
    for (std::size_t index = 0; index < totalSets; ++index) {
        activeCount += active[index] != 0 ? 1u : 0u;
        const bool valid = index < m_lightmapTextures.size() && m_lightmapTextures[index].valid();
        if (resident[index] == 0) {
            hasStaleTexture = hasStaleTexture || valid;
            continue;
        }
        ++residentCount;
        if (valid || active[index] != 0) {
            uploadSets[index] = &scene.lightmapSets[index];
            if (!valid && active[index] != 0) {
                activeMissing = true;
            }
        } else {
            restoreCandidates.push_back(index);
        }
        if (!valid) {
            ++pendingBefore;
        }
    }
    std::sort(restoreCandidates.begin(), restoreCandidates.end(), moreRecentlyActive);
    std::uint64_t restoredBytes = 0;
    std::size_t restores = 0;
    for (const std::size_t index : restoreCandidates) {
        if (m_lightmapResidentUploadBudget != 0 && restores >= m_lightmapResidentUploadBudget) {
            break;
        }
        const std::uint64_t setBytes = asset::lightmapSetUploadByteSize(scene.lightmapSets[index]);
        if (m_lightmapResidentUploadByteBudget != 0 && setBytes > m_lightmapResidentUploadByteBudget - restoredBytes) {
            continue;
        }
        uploadSets[index] = &scene.lightmapSets[index];
        restoredBytes += setBytes;
        ++restores;
    }
    if (restores == 0 && !activeMissing && !hasStaleTexture && !m_lightmapResidencyDirty) {
        m_lightmapActiveSetMask = std::move(active);
        m_lightmapResidencyDirty = false;
        m_lightmapResidentRestoreStalled = pendingBefore != 0;
        updateLightmapResidencyByteStats(resources, scene);
        return;
    }
    bool incrementalEligible = !m_lightmapResidencyDirty && m_lightmapTextures.size() == totalSets &&
                               m_lightmapSetLayouts.size() == totalSets && m_lightmapSetHashes.size() == totalSets;
    if (incrementalEligible) {
        for (std::size_t index = 0; index < totalSets; ++index) {
            if (uploadSets[index] == nullptr && m_lightmapTextures[index].valid()) {
                incrementalEligible = false;
                break;
            }
        }
    }
    bool residencyUploaded = false;
    if (incrementalEligible) {
        residencyUploaded = uploadLightmapResidencyIncremental(resources, uploadSets);
    }
    if (!residencyUploaded && !ensureLightmapTexture(resources, uploadSets)) {
        HBG_LOGW("lightmap: residency upload failed");
    }
    m_lightmapActiveSetMask = std::move(active);
    m_lightmapResidencyDirty = false;

    std::size_t pendingAfter = 0;
    for (std::size_t index = 0; index < totalSets; ++index) {
        if (resident[index] != 0 && (index >= m_lightmapTextures.size() || !m_lightmapTextures[index].valid())) {
            ++pendingAfter;
        }
    }
    m_lightmapResidentRestoreStalled = pendingAfter > 0 && pendingAfter >= pendingBefore;
    updateLightmapResidencyByteStats(resources, scene);
    HBG_LOGI("lightmap: residency sets={} active={} resident={} pending={} budget={}", totalSets, activeCount,
             residentCount, pendingAfter, m_lightmapResidentSetBudget);
}

gfx::TextureHandle ForwardRenderer::lightmapTexture(uint32_t lightmapSet) const {
    return lightmapSet < m_lightmapTextures.size() ? m_lightmapTextures[lightmapSet] : gfx::TextureHandle{};
}

bool ForwardRenderer::isLightmapGroupActive(uint32_t group) const {
    const std::size_t totalSets = m_lightmapTextures.size();
    if (totalSets == 0) {
        return false;
    }
    for (const DrawItem& item : m_gbufferDrawList.items()) {
        if ((item.instancePropertyMask & kInstanceLightmapPropertyMask) == 0 || !item.instancePropertyTexture ||
            item.lightmapSet >= totalSets) {
            continue;
        }
        if (item.lightmapSet / kLightmapSetsPerGroup == group) {
            return true;
        }
    }
    return false;
}

uint32_t ForwardRenderer::lightmapActiveGroupCount() const {
    const std::size_t totalSets = m_lightmapTextures.size();
    if (totalSets == 0) {
        return 0;
    }
    const std::size_t groupCount = (totalSets + kLightmapSetsPerGroup - 1) / kLightmapSetsPerGroup;
    uint32_t activeGroups = 0;
    for (std::size_t group = 0; group < groupCount; ++group) {
        if (isLightmapGroupActive(static_cast<uint32_t>(group))) {
            ++activeGroups;
        }
    }
    return activeGroups;
}

void ForwardRenderer::bindLightmapTexture(gfx::Encoder& encoder, uint8_t stage, uint32_t lightmapSet) const {
    if (!m_lightmapSampler.valid()) {
        return;
    }
    const gfx::TextureHandle texture = lightmapTexture(lightmapSet);
    encoder.setTexture(stage, m_lightmapSampler, texture.valid() ? texture : m_lightmapFallback,
                       BGFX_SAMPLER_UVW_CLAMP);
}

void ForwardRenderer::bindLightmapSetTextures(gfx::Encoder& encoder, uint32_t baseSet, uint32_t setCount) const {
    if (!m_lightmapSampler.valid()) {
        return;
    }
    constexpr std::array<uint8_t, kLightmapSetsPerGroup - 1> kStages = {7, 8, 9, 10, 11, 12, 13};
    for (uint32_t localSet = 0; localSet < kLightmapSetsPerGroup; ++localSet) {
        const uint32_t absoluteSet = baseSet + localSet;
        const gfx::TextureHandle texture = localSet < setCount ? lightmapTexture(absoluteSet) : gfx::TextureHandle{};
        if (localSet == 0) {
            encoder.setTexture(5, m_lightmapSampler, texture.valid() ? texture : m_lightmapFallback,
                               BGFX_SAMPLER_UVW_CLAMP);
            continue;
        }
        const std::size_t samplerIndex = localSet - 1;
        if (!m_lightmapSetSamplers[samplerIndex].valid()) {
            continue;
        }
        encoder.setTexture(kStages[samplerIndex], m_lightmapSetSamplers[samplerIndex],
                           texture.valid() ? texture : m_lightmapFallback, BGFX_SAMPLER_UVW_CLAMP);
    }
}

void ForwardRenderer::bindCookieAtlas(gfx::Encoder& encoder) const {
    const gfx::TextureHandle texture = m_cookieAtlasTexture.valid() ? m_cookieAtlasTexture : m_cookieAtlasFallback;
    const uint32_t flags = BGFX_SAMPLER_UVW_CLAMP | (m_cookieAtlas.native() ? 0u : BGFX_SAMPLER_POINT);
    encoder.setTexture(15, m_cookieAtlasSampler, texture, flags);
}

bool ForwardRenderer::bindInstancePropertyTexture(gfx::Encoder& encoder, const DrawItem& item) const {
    if (!item.instancePropertyTexture || m_ecsDrawSource == nullptr || !m_instancePropertyTextureSampler.valid() ||
        !m_instancePropertyTextureParams.valid()) {
        return false;
    }
    const gfx::TextureHandle texture = m_ecsDrawSource->instancePropertyTexture(item.batchKey);
    if (!texture.valid()) {
        return false;
    }
    const float params[4] = {item.instancePropertyParams.x, item.instancePropertyParams.y,
                             item.instancePropertyParams.z, item.instancePropertyParams.w};
    encoder.setUniform(m_instancePropertyTextureParams, params, 1);
    encoder.setTexture(15, m_instancePropertyTextureSampler, texture, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    return true;
}

gfx::ProgramHandle ForwardRenderer::lightListProgram(shader::PassId pass, uint64_t materialKey,
                                                     bool apv) {
    const uint64_t pipelineKey =
        (m_gpuLightListBufferActive ? shader::kLightListBufferProgramKey : 0) |
        (apv ? shader::kApvProgramKey : 0);
    return m_shaderLibrary.program(shader::ProgramKey{pass, materialKey, pipelineKey});
}

void ForwardRenderer::bindLightListTexture(gfx::Encoder& encoder, bool cluster) const {
    const gfx::TextureHandle texture = cluster && m_clusterTexture.valid() ? m_clusterTexture : m_lightListTexture;
    if (texture.valid()) {
        encoder.setTexture(7, m_lightListSampler, texture, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    }
}

void ForwardRenderer::bindLightList(gfx::Encoder& encoder, bool cluster) const {
    bindLightListTexture(encoder, cluster);
    if (m_gpuLightListBufferActive) {
        const gfx::BufferHandle buffer =
            cluster && m_lightClusterBuffer.valid() ? m_lightClusterBuffer : m_activeLightListBuffer;
        if (buffer.valid()) {
            encoder.setStorageBuffer(7, buffer, bgfx::Access::Read);
        }
    }
}

void ForwardRenderer::updatePostProcessUniforms() {
    const bool postProcessEnabled = m_frameSettings.isEnabled(FrameSettingsField::Postprocess);
    const bool exposureEnabled = postProcessEnabled && m_frameSettings.isEnabled(FrameSettingsField::ExposureControl);
    const bool tonemappingEnabled = postProcessEnabled && m_frameSettings.isEnabled(FrameSettingsField::Tonemapping);
    const PostProcessSettings& settings = m_postProcessSettings;

    float exposureMode = 2.0f;
    float fixedExposure = 1.0f;
    if (exposureEnabled) {
        if (m_postProcessChain.exposureApplied()) {
            exposureMode = 2.0f;
        } else if (settings.exposureMode != ExposureMode::Fixed) {
            exposureMode = 1.0f;
        } else {
            exposureMode = 0.0f;
            fixedExposure = fixedExposureMultiplier(settings);
        }
    }

    const TonemappingMode tonemapping = tonemappingEnabled ? settings.tonemapping : TonemappingMode::None;
    m_postProcessUniforms.exposureParams = Vec4(
        exposureMode, fixedExposure, settings.compensation + settings.debugExposure, lensImperfectionExposureScale());
    m_postProcessUniforms.autoExposureParams = Vec4(settings.limitMin, settings.limitMax, 0.0f, 0.0f);
    m_postProcessUniforms.tonemapParams = Vec4(static_cast<float>(tonemapping), 0.0f, 0.0f, 0.0f);
    m_postProcessUniforms.frameParams = Vec4(
        postProcessEnabled ? 1.0f : 0.0f, settings.hasAdvancedEffects() ? 1.0f : 0.0f,
        m_postProcessChain.exposureApplied() ? 1.0f : 0.0f, m_postProcessChain.exposureHistoryValid() ? 1.0f : 0.0f);
    m_postProcessUniforms.screenParams =
        Vec4(static_cast<float>(m_viewState.renderWidth()), static_cast<float>(m_viewState.renderHeight()),
             static_cast<float>(m_width), static_cast<float>(m_height));
}

void ForwardRenderer::updateSsaoUniforms(bool enabled) {
    m_ssaoUniforms = {};
    m_ssaoUniforms.params =
        Vec4(m_ssaoSettings.radius, m_ssaoSettings.intensity, m_ssaoSettings.bias, m_ssaoSettings.thickness);
    m_ssaoUniforms.params2 = Vec4(m_ssaoSettings.falloff, static_cast<float>(m_ssaoSettings.stepCount),
                                  m_ssaoSettings.halfResolution ? 1.0f : 0.0f, enabled ? 1.0f : 0.0f);
}

void ForwardRenderer::updateSsrUniforms(bool enabled) {
    m_ssrUniforms = {};
    m_ssrUniforms.params = Vec4(m_ssrSettings.maxDistance, static_cast<float>(m_ssrSettings.maxSteps),
                                m_ssrSettings.thickness, m_ssrSettings.roughnessFade);
    m_ssrUniforms.params2 = Vec4(m_ssrSettings.edgeFade, m_ssrSettings.intensity, enabled ? 1.0f : 0.0f, 0.0f);
    m_ssrUniforms.params3 = Vec4(0.0f, m_ssrSettings.temporalWeight, 32.0f, 0.0f);
}

void ForwardRenderer::updateSsgiUniforms(bool enabled) {
    m_ssgiUniforms = {};
    m_ssgiUniforms.params =
        Vec4(m_ssgiSettings.intensity, m_ssgiSettings.maxDistance, static_cast<float>(m_ssgiSettings.maxSteps),
             static_cast<float>(m_ssgiSettings.rayCount));
    m_ssgiUniforms.params2 = Vec4(m_ssgiSettings.falloff, m_ssgiSettings.thickness,
                                  m_ssgiSettings.halfResolution ? 1.0f : 0.0f, enabled ? 1.0f : 0.0f);
    m_ssgiUniforms.params3 = Vec4(m_ssgiSettings.ambientBias, 0.0f, 0.0f, 0.0f);
    m_ssgiUniforms.params4 = Vec4(0.0f, 0.02f, 8.0f, 0.0f);
}

void ForwardRenderer::updateVolumetricFogUniforms(bool enabled, bool historyValid, bool temporalActive,
                                                  bool punctualLights, uint16_t fogWidth, uint16_t fogHeight) {
    m_fogUniforms = {};
    const float scaleHeight = std::max(m_volumetricFogSettings.scaleHeight(), 0.01f);
    m_fogUniforms.params = Vec4(m_volumetricFogSettings.baseHeight, 1.0f / scaleHeight,
                                m_volumetricFogSettings.extinction(), m_volumetricFogSettings.anisotropy);
    m_fogUniforms.params2 =
        Vec4(m_volumetricFogSettings.depthExtent, static_cast<float>(m_volumetricFogSettings.stepCount),
             enabled ? 1.0f : 0.0f, m_volumetricFogSettings.globalLightProbeDimmer);
    m_fogUniforms.albedo = Vec4(m_volumetricFogSettings.albedo.x, m_volumetricFogSettings.albedo.y,
                                m_volumetricFogSettings.albedo.z, 1.0f);
    m_fogUniforms.params3 = Vec4(m_volumetricFogSettings.directionalShadows ? 1.0f : 0.0f, punctualLights ? 1.0f : 0.0f,
                                 temporalActive ? 1.0f : 0.0f, m_volumetricFogSettings.punctualShadows ? 1.0f : 0.0f);
    m_fogUniforms.params4 = Vec4(static_cast<float>(fogWidth), static_cast<float>(fogHeight),
                                 m_volumetricFogSettings.temporalHistoryWeight, historyValid ? 1.0f : 0.0f);
    m_fogUniforms.params5 = Vec4(static_cast<float>(m_volumetricFogSettings.maxPunctualLights),
                                 m_volumetricFogSettings.temporalJitter ? 1.0f : 0.0f, 0.0f, 0.0f);
}

void ForwardRenderer::updateLocalFogUniforms(const RenderScene& scene, uint32_t& localVolumeCount) {
    localVolumeCount = 0;
    if (!m_volumetricFogSettings.localVolumes) {
        m_fogUniforms.params6 =
            Vec4(0.0f, static_cast<float>(m_localFogMaskCount), 0.0f, static_cast<float>(kMaxLocalFogVolumes));
        return;
    }

    for (std::size_t index = 0; index < scene.localFogVolumes.size(); ++index) {
        if (localVolumeCount >= kMaxLocalFogVolumes) {
            if (!m_localFogVolumeWarningLogged) {
                HBG_LOGW("local fog: only the first {} enabled volumes are uploaded", kMaxLocalFogVolumes);
                m_localFogVolumeWarningLogged = true;
            }
            break;
        }

        LocalFogVolume volume = scene.localFogVolumes[index];
        if (!volume.enabled) {
            continue;
        }
        sanitizeLocalFogVolume(volume);

        const Mat4 rotation = volume.rotationMatrix();
        const Vec3 right(rotation[0], rotation[1], rotation[2]);
        const Vec3 up(rotation[4], rotation[5], rotation[6]);
        const Vec3 halfSize(volume.size.x * 0.5f, volume.size.y * 0.5f, volume.size.z * 0.5f);
        const int maskSlot = index < m_localFogMaskSlots.size() ? m_localFogMaskSlots[index] : -1;
        const float maskIntensity = maskSlot >= 0 ? volume.maskIntensity : 0.0f;
        const float distanceFadeLength = volume.distanceFadeLength();

        m_fogUniforms.localObbRight[localVolumeCount] =
            Vec4(right.x, right.y, right.z, volume.shape == LocalFogShape::Sphere ? 1.0f : 0.0f);
        m_fogUniforms.localObbUp[localVolumeCount] = Vec4(up.x, up.y, up.z, static_cast<float>(maskSlot));
        m_fogUniforms.localObbExtents[localVolumeCount] = Vec4(halfSize.x, halfSize.y, halfSize.z, 0.0f);
        m_fogUniforms.localObbCenter[localVolumeCount] = Vec4(volume.center.x, volume.center.y, volume.center.z, 0.0f);
        const Vec3 scattering = volume.scattering();
        m_fogUniforms.localScattering[localVolumeCount] =
            Vec4(scattering.x, scattering.y, scattering.z, volume.extinction());
        m_fogUniforms.localFaceFadePos[localVolumeCount] =
            Vec4(1.0f / std::max(volume.positiveFade.x, 1.0e-4f), 1.0f / std::max(volume.positiveFade.y, 1.0e-4f),
                 1.0f / std::max(volume.positiveFade.z, 1.0e-4f), volume.invertFade ? 1.0f : 0.0f);
        m_fogUniforms.localFaceFadeNeg[localVolumeCount] =
            Vec4(1.0f / std::max(volume.negativeFade.x, 1.0e-4f), 1.0f / std::max(volume.negativeFade.y, 1.0e-4f),
                 1.0f / std::max(volume.negativeFade.z, 1.0e-4f),
                 volume.falloff == LocalFogFalloff::Exponential ? 1.0f : 0.0f);
        m_fogUniforms.localDistanceFade[localVolumeCount] =
            Vec4(1.0f / distanceFadeLength, volume.endTimesRcpDistanceFadeLength(), 0.0f, 0.0f);
        m_fogUniforms.localMaskTiling[localVolumeCount] =
            Vec4(volume.maskTiling.x, volume.maskTiling.y, maskIntensity,
                 static_cast<float>(static_cast<uint32_t>(volume.maskPlane)));
        m_fogUniforms.localMaskScroll[localVolumeCount] =
            Vec4(volume.maskScroll.x, volume.maskScroll.y, volume.maskInvert ? 1.0f : 0.0f, 0.0f);
        ++localVolumeCount;
    }

    m_fogUniforms.params6 = Vec4(static_cast<float>(localVolumeCount), static_cast<float>(m_localFogMaskCount), 1.0f,
                                 static_cast<float>(kMaxLocalFogVolumes));
}

bool ForwardRenderer::ensureLocalFogMaskTextures(gfx::ResourceManager& resources, const RenderScene& scene) {
    releaseLocalFogMaskTextures(resources);
    m_localFogMaskSlots.assign(scene.localFogVolumes.size(), -1);
    std::array<int, kMaxLocalFogMasks> slotImages{};
    slotImages.fill(-1);

    uint32_t maskCount = 0;
    for (std::size_t index = 0; index < scene.localFogVolumes.size(); ++index) {
        if (!scene.localFogVolumes[index].enabled) {
            continue;
        }
        const int imageIndex = scene.localFogVolumes[index].maskImage;
        if (imageIndex < 0) {
            continue;
        }
        if (static_cast<std::size_t>(imageIndex) >= scene.images.size()) {
            HBG_LOGW("local fog '{}': mask image index {} is invalid", scene.localFogVolumes[index].name, imageIndex);
            continue;
        }

        int slot = -1;
        for (uint32_t existing = 0; existing < maskCount; ++existing) {
            if (slotImages[existing] == imageIndex) {
                slot = static_cast<int>(existing);
                break;
            }
        }
        if (slot < 0) {
            if (maskCount >= kMaxLocalFogMasks) {
                if (!m_localFogVolumeWarningLogged) {
                    HBG_LOGW("local fog: only the first {} unique density masks are supported", kMaxLocalFogMasks);
                    m_localFogVolumeWarningLogged = true;
                }
                continue;
            }
            const asset::ImageAsset& image = scene.images[static_cast<std::size_t>(imageIndex)];
            gfx::TextureHandle texture = asset::TextureLoader::createTexture(
                resources, image, false, "localFog.mask." + std::to_string(maskCount));
            if (!texture.valid()) {
                HBG_LOGW("local fog '{}': failed to upload mask '{}'", scene.localFogVolumes[index].name, image.name);
                continue;
            }
            slot = static_cast<int>(maskCount);
            slotImages[maskCount] = imageIndex;
            m_fogMaskTextures[maskCount] = texture;
            ++maskCount;
        }
        m_localFogMaskSlots[index] = slot;
    }

    m_localFogMaskCount = maskCount;
    m_fogMaskFallback = createSolidTexture(resources, 255, 255, 255, 255, "localFog.mask.fallback");
    if (!m_fogMaskFallback.valid()) {
        m_localFogMaskSlots.assign(scene.localFogVolumes.size(), -1);
        m_localFogMaskCount = 0;
        return false;
    }
    return true;
}

void ForwardRenderer::releaseLocalFogMaskTextures(gfx::ResourceManager& resources) {
    for (gfx::TextureHandle& texture : m_fogMaskTextures) {
        if (texture.valid()) {
            resources.destroyTexture(texture);
        }
        texture = {};
    }
    if (m_fogMaskFallback.valid()) {
        resources.destroyTexture(m_fogMaskFallback);
        m_fogMaskFallback = {};
    }
    m_localFogMaskSlots.clear();
    m_localFogMaskCount = 0;
}

bool ForwardRenderer::ensureVolumetricFogHistory(uint16_t fogWidth, uint16_t fogHeight) {
    if (m_resources == nullptr || fogWidth == 0 || fogHeight == 0) {
        return false;
    }
    if (m_fogHistoryTextures[0].valid() && m_fogHistoryTextures[1].valid() && m_fogHistoryWidth == fogWidth &&
        m_fogHistoryHeight == fogHeight) {
        return true;
    }

    releaseVolumetricFogHistory();
    gfx::TextureDesc desc;
    desc.width = fogWidth;
    desc.height = fogHeight;
    desc.format = gfx::TextureFormat::RGBA16F;
    desc.renderTarget = true;
    desc.flags = BGFX_SAMPLER_UVW_CLAMP;
    for (uint32_t index = 0; index < m_fogHistoryTextures.size(); ++index) {
        desc.name = "atmosphere.volumetricFog.history." + std::to_string(index);
        m_fogHistoryTextures[index] = m_resources->createTexture(desc);
        if (!m_fogHistoryTextures[index].valid()) {
            HBG_LOGE("volumetric fog: failed to create history texture ({}x{})", fogWidth, fogHeight);
            releaseVolumetricFogHistory();
            return false;
        }
    }
    m_fogHistoryWidth = fogWidth;
    m_fogHistoryHeight = fogHeight;
    m_fogHistoryIndex = 0;
    m_fogHistoryFrame = 0;
    m_fogHistoryValid = false;
    return true;
}

void ForwardRenderer::releaseVolumetricFogHistory() {
    if (m_resources != nullptr) {
        for (gfx::TextureHandle& texture : m_fogHistoryTextures) {
            if (texture.valid()) {
                m_resources->destroyTexture(texture);
            }
            texture = {};
        }
    } else {
        for (gfx::TextureHandle& texture : m_fogHistoryTextures) {
            texture = {};
        }
    }
    m_fogHistoryWidth = 0;
    m_fogHistoryHeight = 0;
    m_fogHistoryIndex = 0;
    m_fogHistoryFrame = 0;
    m_fogHistoryValid = false;
}

bool ForwardRenderer::ensureSsaoHistory(uint16_t width, uint16_t height) {
    if (m_resources == nullptr || width == 0 || height == 0) {
        return false;
    }
    if (m_ssaoHistoryTextures[0].valid() && m_ssaoHistoryTextures[1].valid() && m_ssaoHistoryWidth == width &&
        m_ssaoHistoryHeight == height) {
        return true;
    }

    releaseSsaoHistory();
    gfx::TextureDesc desc;
    desc.width = width;
    desc.height = height;
    desc.format = gfx::TextureFormat::RGBA8;
    desc.renderTarget = true;
    desc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    for (uint32_t index = 0; index < m_ssaoHistoryTextures.size(); ++index) {
        desc.name = "ssao.history." + std::to_string(index);
        m_ssaoHistoryTextures[index] = m_resources->createTexture(desc);
        if (!m_ssaoHistoryTextures[index].valid()) {
            HBG_LOGE("ssao: failed to create history texture ({}x{})", width, height);
            releaseSsaoHistory();
            return false;
        }
    }
    m_ssaoHistoryWidth = width;
    m_ssaoHistoryHeight = height;
    m_ssaoHistoryIndex = 0;
    m_ssaoHistoryFrame = 0;
    m_ssaoHistoryValid = false;
    HBG_LOGI("ssao: history created {}x{} RGBA8", width, height);
    return true;
}

void ForwardRenderer::releaseSsaoHistory() {
    if (m_resources != nullptr) {
        for (gfx::TextureHandle& texture : m_ssaoHistoryTextures) {
            if (texture.valid()) {
                m_resources->destroyTexture(texture);
            }
            texture = {};
        }
    } else {
        for (gfx::TextureHandle& texture : m_ssaoHistoryTextures) {
            texture = {};
        }
    }
    m_ssaoHistoryWidth = 0;
    m_ssaoHistoryHeight = 0;
    m_ssaoHistoryIndex = 0;
    m_ssaoHistoryFrame = 0;
    m_ssaoHistoryValid = false;
}

bool ForwardRenderer::ensureSsrHistory(uint16_t width, uint16_t height) {
    if (m_resources == nullptr || width == 0 || height == 0) {
        return false;
    }
    if (m_ssrHistoryTextures[0].valid() && m_ssrHistoryTextures[1].valid() && m_ssrHistoryWidth == width &&
        m_ssrHistoryHeight == height) {
        return true;
    }

    releaseSsrHistory();
    gfx::TextureDesc desc;
    desc.width = width;
    desc.height = height;
    desc.format = gfx::TextureFormat::RGBA16F;
    desc.renderTarget = true;
    desc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    for (uint32_t index = 0; index < m_ssrHistoryTextures.size(); ++index) {
        desc.name = "ssr.history." + std::to_string(index);
        m_ssrHistoryTextures[index] = m_resources->createTexture(desc);
        if (!m_ssrHistoryTextures[index].valid()) {
            HBG_LOGE("ssr: failed to create history texture ({}x{})", width, height);
            releaseSsrHistory();
            return false;
        }
    }
    m_ssrHistoryWidth = width;
    m_ssrHistoryHeight = height;
    m_ssrHistoryIndex = 0;
    m_ssrHistoryFrame = 0;
    m_ssrHistoryValid = false;
    HBG_LOGI("ssr: history created {}x{} {}", width, height, gfx::textureFormatName(desc.format));
    return true;
}

void ForwardRenderer::releaseSsrHistory() {
    if (m_resources != nullptr) {
        for (gfx::TextureHandle& texture : m_ssrHistoryTextures) {
            if (texture.valid()) {
                m_resources->destroyTexture(texture);
            }
            texture = {};
        }
    } else {
        for (gfx::TextureHandle& texture : m_ssrHistoryTextures) {
            texture = {};
        }
    }
    m_ssrHistoryWidth = 0;
    m_ssrHistoryHeight = 0;
    m_ssrHistoryIndex = 0;
    m_ssrHistoryFrame = 0;
    m_ssrHistoryValid = false;
}

bool ForwardRenderer::ensureSsgiHistory(uint16_t width, uint16_t height) {
    if (m_resources == nullptr || width == 0 || height == 0) {
        return false;
    }
    if (m_ssgiHistoryTextures[0].valid() && m_ssgiHistoryTextures[1].valid() && m_ssgiHistoryDepthTextures[0].valid() &&
        m_ssgiHistoryDepthTextures[1].valid() && m_ssgiHistoryNormalTextures[0].valid() &&
        m_ssgiHistoryNormalTextures[1].valid() && m_ssgiHistoryWidth == width && m_ssgiHistoryHeight == height) {
        return true;
    }

    releaseSsgiHistory();
    gfx::TextureDesc colorDesc;
    colorDesc.width = width;
    colorDesc.height = height;
    colorDesc.format = gfx::TextureFormat::RGBA16F;
    colorDesc.renderTarget = true;
    colorDesc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;

    gfx::TextureDesc depthDesc = colorDesc;
    depthDesc.format = gfx::TextureFormat::R32F;

    gfx::TextureDesc normalDesc = colorDesc;
    normalDesc.format = gfx::TextureFormat::RGBA8;

    for (uint32_t index = 0; index < m_ssgiHistoryTextures.size(); ++index) {
        colorDesc.name = "ssgi.history." + std::to_string(index);
        m_ssgiHistoryTextures[index] = m_resources->createTexture(colorDesc);
        depthDesc.name = "ssgi.historyDepth." + std::to_string(index);
        m_ssgiHistoryDepthTextures[index] = m_resources->createTexture(depthDesc);
        normalDesc.name = "ssgi.historyNormal." + std::to_string(index);
        m_ssgiHistoryNormalTextures[index] = m_resources->createTexture(normalDesc);
        if (!m_ssgiHistoryTextures[index].valid() || !m_ssgiHistoryDepthTextures[index].valid() ||
            !m_ssgiHistoryNormalTextures[index].valid()) {
            HBG_LOGE("ssgi: failed to create history textures ({}x{})", width, height);
            releaseSsgiHistory();
            return false;
        }
    }
    m_ssgiHistoryWidth = width;
    m_ssgiHistoryHeight = height;
    m_ssgiHistoryIndex = 0;
    m_ssgiHistoryFrame = 0;
    m_ssgiHistoryValid = false;
    HBG_LOGI("ssgi: history created {}x{} {} + R32F + RGBA8", width, height, gfx::textureFormatName(colorDesc.format));
    return true;
}

void ForwardRenderer::releaseSsgiHistory() {
    if (m_resources != nullptr) {
        for (gfx::TextureHandle& texture : m_ssgiHistoryTextures) {
            if (texture.valid()) {
                m_resources->destroyTexture(texture);
            }
            texture = {};
        }
        for (gfx::TextureHandle& texture : m_ssgiHistoryDepthTextures) {
            if (texture.valid()) {
                m_resources->destroyTexture(texture);
            }
            texture = {};
        }
        for (gfx::TextureHandle& texture : m_ssgiHistoryNormalTextures) {
            if (texture.valid()) {
                m_resources->destroyTexture(texture);
            }
            texture = {};
        }
    } else {
        for (gfx::TextureHandle& texture : m_ssgiHistoryTextures) {
            texture = {};
        }
        for (gfx::TextureHandle& texture : m_ssgiHistoryDepthTextures) {
            texture = {};
        }
        for (gfx::TextureHandle& texture : m_ssgiHistoryNormalTextures) {
            texture = {};
        }
    }
    m_ssgiHistoryWidth = 0;
    m_ssgiHistoryHeight = 0;
    m_ssgiHistoryIndex = 0;
    m_ssgiHistoryFrame = 0;
    m_ssgiHistoryValid = false;
}

bool ForwardRenderer::ensureLightDataTexture() {
    if (m_resources == nullptr) {
        return false;
    }
    const gfx::Texture* texture = m_resources->texture(m_lightDataTexture);
    if (texture != nullptr && texture->desc().width == kLightDataTextureWidth &&
        texture->desc().height == kLightDataTextureRows) {
        return true;
    }
    if (m_lightDataTexture.valid()) {
        m_resources->destroyTexture(m_lightDataTexture);
        m_lightDataTexture = {};
    }
    gfx::TextureDesc desc;
    desc.width = static_cast<uint16_t>(kLightDataTextureWidth);
    desc.height = static_cast<uint16_t>(kLightDataTextureRows);
    desc.format = gfx::TextureFormat::RGBA32F;
    desc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    desc.name = "lighting.lightData";
    m_lightDataTexture = m_resources->createTexture(desc);
    if (!m_lightDataTexture.valid()) {
        HBG_LOGE("forward renderer: failed to create light-data texture ({}x{})", kLightDataTextureWidth,
                 kLightDataTextureRows);
        return false;
    }
    return true;
}

bool ForwardRenderer::ensureCookieAtlasTexture() {
    if (m_resources == nullptr) {
        return false;
    }
    const gfx::Texture* current = m_resources->texture(m_cookieAtlasTexture);
    if (current != nullptr && current->desc().width == m_cookieAtlas.size() &&
        current->desc().height == m_cookieAtlas.size() && current->desc().mipCount == m_cookieAtlas.mipCount()) {
        return true;
    }
    if (m_cookieAtlasTexture.valid()) {
        m_resources->destroyTexture(m_cookieAtlasTexture);
        m_cookieAtlasTexture = {};
    }
    m_cookieAtlasUploaded = false;

    gfx::TextureDesc desc;
    desc.width = static_cast<uint16_t>(m_cookieAtlas.size());
    desc.height = static_cast<uint16_t>(m_cookieAtlas.size());
    desc.mipCount = static_cast<uint8_t>(m_cookieAtlas.mipCount());
    desc.format = gfx::TextureFormat::RGBA8;
    desc.flags = BGFX_SAMPLER_UVW_CLAMP;
    desc.name = "lighting.cookieAtlas";
    m_cookieAtlasTexture = m_resources->createTexture(desc);
    if (!m_cookieAtlasTexture.valid()) {
        HBG_LOGE("forward renderer: failed to create cookie atlas texture ({}x{}, mips={})", desc.width, desc.height,
                 desc.mipCount);
        return false;
    }
    return true;
}

void ForwardRenderer::uploadCookieAtlas() {
    if (!ensureCookieAtlasTexture()) {
        return;
    }
    if (m_cookieAtlasUploaded && m_cookieAtlasUploadHash == m_cookieAtlas.contentHash()) {
        m_cookieAtlas.clearDirty();
        return;
    }
    for (uint32_t mip = 0; mip < m_cookieAtlas.mipCount(); ++mip) {
        const uint32_t mipSize = std::max(1u, m_cookieAtlas.size() >> mip);
        const std::vector<uint8_t>& data = m_cookieAtlas.mipData(mip);
        if (data.size() != static_cast<std::size_t>(mipSize) * mipSize * 4u) {
            HBG_LOGE("forward renderer: cookie atlas mip {} has an invalid size", mip);
            return;
        }
        if (!m_resources->updateTexture(m_cookieAtlasTexture, data.data(), static_cast<uint32_t>(data.size()),
                                        static_cast<uint16_t>(mipSize), static_cast<uint16_t>(mipSize),
                                        static_cast<uint16_t>(mipSize * 4u), 0, static_cast<uint8_t>(mip))) {
            HBG_LOGE("forward renderer: failed to upload cookie atlas mip {}", mip);
            return;
        }
    }
    m_cookieAtlasUploadHash = m_cookieAtlas.contentHash();
    m_cookieAtlasUploaded = true;
    m_cookieAtlas.clearDirty();
}

void ForwardRenderer::uploadLightData() {
    uploadLightData(m_lightBuilder.data());
}

void ForwardRenderer::uploadLightData(const GpuLightData& lightData) {
    if (!ensureLightDataTexture()) {
        return;
    }
    const std::size_t textureTexels = static_cast<std::size_t>(kLightDataTextureRows) * kLightDataTextureWidth;
    if (m_lightDataUpload.size() != textureTexels) {
        m_lightDataUpload.assign(textureTexels, Vec4());
    }
    for (uint32_t row = 0; row < kMaxGpuLights; ++row) {
        const auto source = lightData.texels.begin() + static_cast<std::size_t>(row) * kGpuLightTexels;
        auto target = m_lightDataUpload.begin() + static_cast<std::size_t>(row) * kLightDataTextureWidth;
        std::copy_n(source, kGpuLightTexels, target);
    }
    const auto& ltc = ltcGgxTable();
    for (uint32_t index = 0; index < kLtcLutTexelCount; ++index) {
        const uint32_t row = index / kLtcLutSize;
        const uint32_t column = index - row * kLtcLutSize;
        m_lightDataUpload[static_cast<std::size_t>(kMaxGpuLights + row) * kLightDataTextureWidth + column] = ltc[index];
    }
    m_resources->updateTexture(
        m_lightDataTexture, m_lightDataUpload.data(), static_cast<uint32_t>(m_lightDataUpload.size() * sizeof(Vec4)),
        static_cast<uint16_t>(kLightDataTextureWidth), static_cast<uint16_t>(kLightDataTextureRows),
        static_cast<uint16_t>(kLightDataTextureWidth * sizeof(Vec4)));
}

bool ForwardRenderer::ensureLightListTexture(uint16_t renderWidth, uint16_t renderHeight) {
    if (m_resources == nullptr) {
        return false;
    }

    const uint32_t maxTextureSize = backendMaxTextureSize();
    const uint32_t capacity =
        LightListBuilder::textureCapacityFor(renderWidth, renderHeight, m_lightListCapacity, maxTextureSize);
    if (capacity != 0 && m_lightListTextureCapacity != 0 && capacity != m_lightListTextureCapacity) {
        HBG_LOGI("light list texture capacity: {} -> {} at {}x{} (maxTextureSize={})", m_lightListTextureCapacity,
                 capacity, renderWidth, renderHeight, maxTextureSize);
    }
    m_lightListTextureCapacity = capacity;
    if (capacity == 0) {
        releaseLightListTexture();
        return false;
    }

    const uint16_t width = LightListBuilder::textureWidthFor(renderWidth, capacity);
    const uint16_t height = LightListBuilder::textureHeightFor(renderHeight);
    if (width == 0 || height == 0 || width > maxTextureSize || width > kMaxTextureUploadWidth ||
        height > maxTextureSize) {
        releaseLightListTexture();
        return false;
    }
    const gfx::Texture* currentTexture = m_resources->texture(m_lightListTexture);
    if (currentTexture != nullptr && currentTexture->desc().width == width && currentTexture->desc().height == height) {
        return true;
    }

    releaseLightListTexture();
    gfx::TextureDesc desc;
    desc.width = width;
    desc.height = height;
    desc.format = gfx::TextureFormat::R32U;
    desc.computeWrite = true;
    desc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    desc.name = "lighting.lightList";
    m_lightListTexture = m_resources->createTexture(desc);
    if (!m_lightListTexture.valid()) {
        HBG_LOGE("forward renderer: failed to create light-list texture ({}x{})", width, height);
        m_lightListBuilder.clear();
        return false;
    }
    return true;
}

bool ForwardRenderer::ensureLightBigTileTexture(uint16_t renderWidth, uint16_t renderHeight) {
    if (m_resources == nullptr) {
        return false;
    }

    const uint32_t maxTextureSize = backendMaxTextureSize();
    const uint16_t width = LightListBuilder::bigTileTextureWidthFor(renderWidth, m_lightListTextureCapacity);
    const uint16_t height = LightListBuilder::bigTileTextureHeightFor(renderHeight);
    if (m_lightListTextureCapacity == 0 || width == 0 || height == 0 || width > maxTextureSize ||
        height > maxTextureSize) {
        releaseLightBigTileTexture();
        return false;
    }
    const gfx::Texture* currentTexture = m_resources->texture(m_lightBigTileTexture);
    if (currentTexture != nullptr && currentTexture->desc().width == width && currentTexture->desc().height == height) {
        return true;
    }

    releaseLightBigTileTexture();
    gfx::TextureDesc desc;
    desc.width = width;
    desc.height = height;
    desc.format = gfx::TextureFormat::R32U;
    desc.computeWrite = true;
    desc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    desc.name = "lighting.lightBigTileList";
    m_lightBigTileTexture = m_resources->createTexture(desc);
    if (!m_lightBigTileTexture.valid()) {
        HBG_LOGE("forward renderer: failed to create big-tile light-list texture ({}x{})", width, height);
        return false;
    }
    return true;
}

bool ForwardRenderer::ensureClusterLightListTextures(uint16_t renderWidth, uint16_t renderHeight) {
    if (m_resources == nullptr) {
        return false;
    }

    const uint32_t maxTextureSize = backendMaxTextureSize();
    const uint32_t capacity =
        LightListBuilder::clusterCapacityFor(renderWidth, renderHeight, m_lightListTextureCapacity);
    const uint32_t indexCapacity =
        LightListBuilder::clusterIndexCountFor(renderWidth, renderHeight, m_lightListTextureCapacity);
    const uint32_t clusterTileCount =
        static_cast<uint32_t>(LightListBuilder::tileCount(renderWidth, kClusterTileSize)) *
        LightListBuilder::tileCount(renderHeight, kClusterTileSize);
    const uint32_t offsetCount = clusterTileCount * kClusterSliceCount * kLightCategoryCount;
    const uint32_t combinedCount = offsetCount + indexCapacity + clusterTileCount;
    const uint16_t width = LightListBuilder::clusterIndexTextureWidthFor(combinedCount);
    const uint16_t height = LightListBuilder::clusterIndexTextureHeightFor(combinedCount);
    if (capacity == 0 || width == 0 || height == 0 || width > maxTextureSize || width > kMaxTextureUploadWidth ||
        height > maxTextureSize) {
        m_clusterCapacity = 0;
        m_clusterIndexCapacity = 0;
        m_clusterTextureWidth = 0;
        releaseClusterLightListTextures();
        return false;
    }
    m_clusterCapacity = capacity;
    m_clusterIndexCapacity = indexCapacity;
    m_clusterTextureWidth = width;

    const gfx::Texture* current = m_resources->texture(m_clusterTexture);
    if (current != nullptr && current->desc().width == width && current->desc().height == height) {
        return true;
    }

    releaseClusterLightListTextures();
    gfx::TextureDesc desc;
    desc.width = width;
    desc.height = height;
    desc.format = gfx::TextureFormat::R32U;
    desc.computeWrite = true;
    desc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    desc.name = "lighting.clusterLightList";
    m_clusterTexture = m_resources->createTexture(desc);

    if (!m_clusterTexture.valid()) {
        HBG_LOGE("forward renderer: failed to create cluster light-list texture ({}x{})", width, height);
        releaseClusterLightListTextures();
        m_lightListBuilder.clear();
        return false;
    }
    return true;
}

bool ForwardRenderer::ensureLightListBuffers(uint16_t renderWidth, uint16_t renderHeight) {
    if (m_resources == nullptr) {
        return false;
    }
    const uint16_t tileCountX = LightListBuilder::tileCount(renderWidth, kLightTileSize);
    const uint16_t tileCountY = LightListBuilder::tileCount(renderHeight, kLightTileSize);
    const uint16_t bigTileCountX = LightListBuilder::tileCount(renderWidth, kLightBigTileSize);
    const uint16_t bigTileCountY = LightListBuilder::tileCount(renderHeight, kLightBigTileSize);
    const uint16_t clusterTileCountX = LightListBuilder::tileCount(renderWidth, kClusterTileSize);
    const uint16_t clusterTileCountY = LightListBuilder::tileCount(renderHeight, kClusterTileSize);
    if (tileCountX == 0 || tileCountY == 0 || bigTileCountX == 0 || bigTileCountY == 0 || clusterTileCountX == 0 ||
        clusterTileCountY == 0) {
        releaseLightListBuffers();
        return false;
    }

    const uint32_t screenBoundsCount = kMaxGpuLights * 2u;
    const uint32_t listStride = lightListStrideFor(m_lightListCapacity);
    const uint32_t bigTileCount =
        static_cast<uint32_t>(bigTileCountX) * bigTileCountY * listStride * kLightCategoryCount;
    const uint32_t fptlCount = static_cast<uint32_t>(tileCountX) * tileCountY * listStride * kLightCategoryCount;
    const uint32_t clusterCount = static_cast<uint32_t>(clusterTileCountX) * clusterTileCountY * kClusterSliceCount;
    const uint32_t clusterCapacity =
        LightListBuilder::clusterCapacityFor(renderWidth, renderHeight, m_lightListCapacity);
    const uint32_t clusterIndexCapacity =
        LightListBuilder::clusterIndexCountFor(renderWidth, renderHeight, m_lightListCapacity);
    const uint32_t clusterOffsetCount = clusterCount * kLightCategoryCount;
    const uint32_t clusterFlagCount = static_cast<uint32_t>(clusterTileCountX) * clusterTileCountY;
    const uint32_t clusterCombinedCount = clusterOffsetCount + clusterIndexCapacity + clusterFlagCount;
    if (clusterCapacity == 0 || clusterIndexCapacity == 0) {
        releaseLightListBuffers();
        return false;
    }

    const auto needsRecreate = [this](gfx::BufferHandle handle, uint32_t count) {
        const gfx::Buffer* buffer = m_resources->buffer(handle);
        return buffer == nullptr || !buffer->valid() || buffer->count() != count;
    };
    const bool indirectReady = !m_pipelineSettings.supportGpuLightListIndirect || m_lightIndirectArgsBuffer.valid();
    if (!needsRecreate(m_lightScreenBoundsBuffer, screenBoundsCount) &&
        !needsRecreate(m_lightBigTileBuffer, bigTileCount) && !needsRecreate(m_lightFptlBuffer, fptlCount) &&
        !needsRecreate(m_lightClusterBuffer, clusterCombinedCount) && indirectReady) {
        m_clusterCapacity = clusterCapacity;
        m_clusterIndexCapacity = clusterIndexCapacity;
        return true;
    }

    releaseLightListBuffers();

    gfx::VertexLayout boundsLayout;
    boundsLayout.add(bgfx::Attrib::TexCoord0, 4, bgfx::AttribType::Float).end();

    gfx::BufferDesc boundsDesc;
    boundsDesc.type = gfx::BufferType::StorageVertex;
    boundsDesc.count = screenBoundsCount;
    boundsDesc.layout = &boundsLayout;
    boundsDesc.flags = BGFX_BUFFER_COMPUTE_READ_WRITE;
    boundsDesc.name = "lighting.lightScreenBoundsBuffer";
    m_lightScreenBoundsBuffer = m_resources->createBuffer(boundsDesc);

    gfx::BufferDesc bigDesc;
    bigDesc.type = gfx::BufferType::Storage;
    bigDesc.count = bigTileCount;
    bigDesc.flags = BGFX_BUFFER_COMPUTE_READ_WRITE;
    bigDesc.name = "lighting.lightBigTileBuffer";
    m_lightBigTileBuffer = m_resources->createBuffer(bigDesc);

    gfx::BufferDesc fptlDesc;
    fptlDesc.type = gfx::BufferType::Storage;
    fptlDesc.count = fptlCount;
    fptlDesc.flags = BGFX_BUFFER_COMPUTE_READ_WRITE;
    fptlDesc.name = "lighting.lightFptlBuffer";
    m_lightFptlBuffer = m_resources->createBuffer(fptlDesc);

    gfx::BufferDesc clusterOffsetDesc;
    clusterOffsetDesc.type = gfx::BufferType::Storage;
    clusterOffsetDesc.count = clusterCombinedCount;
    clusterOffsetDesc.flags = BGFX_BUFFER_COMPUTE_READ_WRITE;
    clusterOffsetDesc.name = "lighting.lightClusterBuffer";
    m_lightClusterBuffer = m_resources->createBuffer(clusterOffsetDesc);

    if (m_pipelineSettings.supportGpuLightListIndirect) {
        gfx::BufferDesc indirectDesc;
        indirectDesc.type = gfx::BufferType::Indirect;
        indirectDesc.count = 1;
        indirectDesc.name = "lighting.lightIndirectArgs";
        m_lightIndirectArgsBuffer = m_resources->createBuffer(indirectDesc);
    }

    if (!m_lightScreenBoundsBuffer.valid() || !m_lightBigTileBuffer.valid() || !m_lightFptlBuffer.valid() ||
        !m_lightClusterBuffer.valid()) {
        HBG_LOGE("gpu light list: failed to create storage buffers");
        releaseLightListBuffers();
        return false;
    }
    m_clusterCapacity = clusterCapacity;
    m_clusterIndexCapacity = clusterIndexCapacity;
    const uint64_t boundsBytes = static_cast<uint64_t>(screenBoundsCount) * sizeof(Vec4);
    const uint64_t bigBytes = static_cast<uint64_t>(bigTileCount) * sizeof(uint32_t);
    const uint64_t fptlBytes = static_cast<uint64_t>(fptlCount) * sizeof(uint32_t);
    const uint64_t clusterOffsetBytes = static_cast<uint64_t>(clusterOffsetCount) * sizeof(uint32_t);
    const uint64_t clusterIndexBytes = static_cast<uint64_t>(clusterIndexCapacity) * sizeof(uint32_t);
    HBG_LOGI("light list buffers: capacity={} cluster_capacity={} stride={} bounds={} vec4 ({} B), "
             "big={} uints ({} B), fptl={} uints ({} B), cluster_offsets={} uints ({} B), "
             "cluster_indices={} uints ({} B), total={} B",
             m_lightListCapacity, clusterCapacity, listStride, screenBoundsCount, boundsBytes, bigTileCount, bigBytes,
             fptlCount, fptlBytes, clusterOffsetCount, clusterOffsetBytes, clusterIndexCapacity, clusterIndexBytes,
             boundsBytes + bigBytes + fptlBytes + clusterOffsetBytes + clusterIndexBytes);
    return true;
}

void ForwardRenderer::releaseLightListBuffers() {
    if (m_resources != nullptr) {
        if (m_lightScreenBoundsBuffer.valid()) {
            m_resources->destroyBuffer(m_lightScreenBoundsBuffer);
        }
        if (m_lightBigTileBuffer.valid()) {
            m_resources->destroyBuffer(m_lightBigTileBuffer);
        }
        if (m_lightFptlBuffer.valid()) {
            m_resources->destroyBuffer(m_lightFptlBuffer);
        }
        if (m_lightClusterBuffer.valid()) {
            m_resources->destroyBuffer(m_lightClusterBuffer);
        }
        if (m_lightIndirectArgsBuffer.valid()) {
            m_resources->destroyBuffer(m_lightIndirectArgsBuffer);
        }
    }
    m_lightScreenBoundsBuffer = {};
    m_lightBigTileBuffer = {};
    m_lightFptlBuffer = {};
    m_lightClusterBuffer = {};
    m_lightIndirectArgsBuffer = {};
    m_activeLightListBuffer = {};
}

bool ForwardRenderer::ensureShadowGpuBuffers(uint32_t requestCount, uint32_t casterCount, uint32_t batchCount,
                                             bool ecsMode) {
    if (m_resources == nullptr || requestCount == 0 || casterCount == 0 || batchCount == 0) {
        releaseShadowGpuBuffers();
        return false;
    }

    const uint32_t requestElements = requestCount * 6u;
    const uint32_t casterElements = ecsMode ? casterCount : casterCount * 7u;
    const uint32_t batchElements = 4u + batchCount * 4u;
    const uint32_t boundsElements = ecsMode ? batchCount * 2u : 0u;
    const uint32_t recordCount = ecsMode ? batchCount : requestCount * batchCount;
    const uint32_t instanceCount = ecsMode ? casterCount : requestCount * casterCount;
    const uint32_t statsElements = recordCount * 2u;
    const uint32_t instanceVec4 = ecsMode ? 5u : 4u;

    const auto matches = [this](gfx::BufferHandle handle, uint32_t count) {
        const gfx::Buffer* buffer = m_resources->buffer(handle);
        return buffer != nullptr && buffer->valid() && buffer->count() == count;
    };
    if (m_shadowGpuEcsMode == ecsMode && matches(m_shadowRequestBuffer, requestElements) &&
        matches(m_shadowCasterBuffer, casterElements) && matches(m_shadowBatchBuffer, batchElements) &&
        matches(m_shadowInstanceBuffer, instanceCount * instanceVec4) && matches(m_shadowIndirectBuffer, recordCount) &&
        matches(m_shadowStatsBuffer, statsElements) &&
        (!ecsMode || matches(m_shadowBatchBoundsBuffer, boundsElements))) {
        return true;
    }

    releaseShadowGpuBuffers();

    gfx::VertexLayout dataLayout;
    dataLayout.add(bgfx::Attrib::TexCoord0, 4, bgfx::AttribType::Float).end();

    gfx::BufferDesc requestDesc;
    requestDesc.type = gfx::BufferType::StorageVertex;
    requestDesc.count = requestElements;
    requestDesc.layout = &dataLayout;
    requestDesc.flags = BGFX_BUFFER_COMPUTE_READ;
    requestDesc.name = "shadow.requests";
    m_shadowRequestBuffer = m_resources->createBuffer(requestDesc);

    gfx::BufferDesc casterDesc;
    casterDesc.count = casterElements;
    casterDesc.flags = BGFX_BUFFER_COMPUTE_READ;
    if (ecsMode) {
        casterDesc.type = gfx::BufferType::Storage;
        casterDesc.name = "shadow.casterIndices";
    } else {
        casterDesc.type = gfx::BufferType::StorageVertex;
        casterDesc.layout = &dataLayout;
        casterDesc.name = "shadow.casters";
    }
    m_shadowCasterBuffer = m_resources->createBuffer(casterDesc);

    gfx::BufferDesc batchDesc;
    batchDesc.type = gfx::BufferType::Storage;
    batchDesc.count = batchElements;
    batchDesc.flags = BGFX_BUFFER_COMPUTE_READ;
    batchDesc.name = "shadow.batches";
    m_shadowBatchBuffer = m_resources->createBuffer(batchDesc);

    if (ecsMode) {
        gfx::BufferDesc boundsDesc;
        boundsDesc.type = gfx::BufferType::StorageVertex;
        boundsDesc.count = boundsElements;
        boundsDesc.layout = &dataLayout;
        boundsDesc.flags = BGFX_BUFFER_COMPUTE_READ;
        boundsDesc.name = "shadow.batchBounds";
        m_shadowBatchBoundsBuffer = m_resources->createBuffer(boundsDesc);
    }

    gfx::VertexLayout instanceLayout;
    instanceLayout.add(bgfx::Attrib::TexCoord0, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord1, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord2, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord3, 4, bgfx::AttribType::Float);
    if (ecsMode) {
        instanceLayout.add(bgfx::Attrib::TexCoord4, 4, bgfx::AttribType::Float);
    }
    instanceLayout.end();
    gfx::BufferDesc instanceDesc;
    instanceDesc.type = gfx::BufferType::StorageVertex;
    instanceDesc.count = instanceCount * instanceVec4;
    instanceDesc.layout = &instanceLayout;
    instanceDesc.flags = BGFX_BUFFER_COMPUTE_READ_WRITE;
    instanceDesc.name = "shadow.instances";
    m_shadowInstanceBuffer = m_resources->createBuffer(instanceDesc);

    gfx::BufferDesc indirectDesc;
    indirectDesc.type = gfx::BufferType::Indirect;
    indirectDesc.count = recordCount;
    indirectDesc.name = "shadow.indirectArgs";
    m_shadowIndirectBuffer = m_resources->createBuffer(indirectDesc);

    gfx::BufferDesc statsDesc;
    statsDesc.type = gfx::BufferType::Storage;
    statsDesc.count = statsElements;
    statsDesc.flags = BGFX_BUFFER_COMPUTE_READ_WRITE;
    statsDesc.name = "shadow.cullStats";
    m_shadowStatsBuffer = m_resources->createBuffer(statsDesc);

    if (!m_shadowRequestBuffer.valid() || !m_shadowCasterBuffer.valid() || !m_shadowBatchBuffer.valid() ||
        !m_shadowInstanceBuffer.valid() || !m_shadowIndirectBuffer.valid() || !m_shadowStatsBuffer.valid() ||
        (ecsMode && !m_shadowBatchBoundsBuffer.valid())) {
        HBG_LOGE("gpu shadow: failed to create GPU culling buffers");
        releaseShadowGpuBuffers();
        return false;
    }
    m_shadowGpuEcsMode = ecsMode;
    m_shadowGpuInstanceStrideVec4 = instanceVec4;
    return true;
}

void ForwardRenderer::releaseShadowGpuBuffers() {
    if (m_resources != nullptr) {
        for (gfx::BufferHandle* handle :
             {&m_shadowRequestBuffer, &m_shadowCasterBuffer, &m_shadowBatchBuffer, &m_shadowBatchBoundsBuffer,
              &m_shadowInstanceBuffer, &m_shadowIndirectBuffer, &m_shadowStatsBuffer}) {
            if (handle->valid()) {
                m_resources->destroyBuffer(*handle);
            }
            *handle = {};
        }
    } else {
        m_shadowRequestBuffer = {};
        m_shadowCasterBuffer = {};
        m_shadowBatchBuffer = {};
        m_shadowBatchBoundsBuffer = {};
        m_shadowInstanceBuffer = {};
        m_shadowIndirectBuffer = {};
        m_shadowStatsBuffer = {};
    }
    m_shadowGpuRequestCount = 0;
    m_shadowGpuCasterCount = 0;
    m_shadowGpuBatchCount = 0;
    m_shadowGpuInstanceStrideVec4 = 4;
    m_shadowGpuEcsMode = false;
    m_shadowGpuBatchFirstCaster.clear();
    m_shadowGpuBatchCasterCounts.clear();
    m_shadowGpuCullingActive = false;
    m_shadowGpuIndirectActive = false;
}

bool ForwardRenderer::updateShadowGpuData(const RenderScene& scene) {
    (void)scene;
    m_shadowGpuCullingActive = false;
    m_shadowGpuIndirectActive = false;
    m_shadowGpuCullDispatches = 0;
    m_shadowIndirectDraws = 0;
    m_shadowGpuBatchFirstCaster.clear();
    m_shadowGpuBatchCasterCounts.clear();

    if (!m_pipelineSettings.supportGpuShadowCulling || !m_pipelineSettings.supportGpuShadowIndirect ||
        !m_shadowsEnabled || !shadowsActive() || !m_shadowManager.valid() || m_shadowDrawList.empty()) {
        return false;
    }
    const bgfx::Caps* caps = bgfx::getCaps();
    if (caps == nullptr || (caps->supported & BGFX_CAPS_COMPUTE) == 0 ||
        (caps->supported & BGFX_CAPS_DRAW_INDIRECT) == 0) {
        return false;
    }

    const bool ecsMode = m_ecsDrawSource != nullptr;
    if (ecsMode && !m_ecsDrawSource->instanceBuffer().valid()) {
        return false;
    }
    const gfx::ProgramHandle cullProgram = m_shaderLibrary.program(
        shader::ProgramKey{ecsMode ? shader::PassId::EcsShadowCull : shader::PassId::ShadowCull, 0, 0});
    if (!cullProgram.valid()) {
        if (!m_shadowGpuWarningLogged) {
            HBG_LOGW("gpu shadow: culling program is unavailable; using CPU shadow culling");
            m_shadowGpuWarningLogged = true;
        }
        return false;
    }

    const std::vector<ShadowRequest>& requests = m_shadowManager.requests();
    const std::vector<DrawBatch>& batches = m_shadowDrawList.batches();
    const auto items = m_shadowDrawList.items();
    const uint32_t requestCount = static_cast<uint32_t>(requests.size());
    uint32_t casterCount = 0;
    uint32_t batchCount = 0;
    std::vector<uint32_t> casterIndices;
    std::vector<EcsShadowBatch> ecsBatches;
    if (ecsMode) {
        if (!m_ecsDrawSource->buildShadowGpuData(items, casterIndices, ecsBatches)) {
            return false;
        }
        casterCount = static_cast<uint32_t>(casterIndices.size());
        batchCount = static_cast<uint32_t>(ecsBatches.size());
        if (batchCount != items.size()) {
            return false;
        }
    } else {
        casterCount = static_cast<uint32_t>(m_shadowDrawList.size());
        batchCount = static_cast<uint32_t>(batches.size());
    }
    if (casterCount == 0 || batchCount == 0 ||
        (ecsMode && static_cast<uint64_t>(casterCount) * 80ull > kMaxEcsShadowGpuBytes) ||
        (ecsMode && !m_shadowCullParamsUniform.valid()) ||
        !ensureShadowGpuBuffers(requestCount, casterCount, batchCount, ecsMode)) {
        if (!m_shadowGpuWarningLogged) {
            HBG_LOGW("gpu shadow: setup rejected (casters={}, batches={}, ecs={})", casterCount, batchCount, ecsMode);
            m_shadowGpuWarningLogged = true;
        }
        return false;
    }

    std::vector<Vec4> requestData(static_cast<std::size_t>(requestCount) * 6u);
    for (uint32_t requestIndex = 0; requestIndex < requestCount; ++requestIndex) {
        for (uint32_t planeIndex = 0; planeIndex < 6u; ++planeIndex) {
            requestData[static_cast<std::size_t>(requestIndex) * 6u + planeIndex] =
                requests[requestIndex].frustumPlanes[planeIndex];
        }
    }

    std::vector<uint32_t> batchData(static_cast<std::size_t>(4u + batchCount * 4u), 0u);
    batchData[0] = requestCount;
    batchData[1] = batchCount;
    batchData[2] = casterCount;
    m_shadowGpuBatchFirstCaster.resize(batchCount);
    m_shadowGpuBatchCasterCounts.resize(batchCount);

    bool updated = m_resources->updateBuffer(m_shadowRequestBuffer, requestData.data(),
                                             static_cast<uint32_t>(requestData.size() * sizeof(Vec4)));
    if (ecsMode) {
        std::vector<Vec4> boundsData(static_cast<std::size_t>(batchCount) * 2u);
        for (uint32_t batchIndex = 0; batchIndex < batchCount; ++batchIndex) {
            const EcsShadowBatch& batch = ecsBatches[batchIndex];
            const std::size_t base = 4u + static_cast<std::size_t>(batchIndex) * 4u;
            batchData[base + 0u] = batch.firstCaster;
            batchData[base + 1u] = batch.casterCount;
            batchData[base + 2u] = batch.indexOffset;
            batchData[base + 3u] = batch.indexCount;
            boundsData[static_cast<std::size_t>(batchIndex) * 2u + 0u] = batch.localCenter;
            boundsData[static_cast<std::size_t>(batchIndex) * 2u + 1u] = batch.localExtents;
            m_shadowGpuBatchFirstCaster[batchIndex] = batch.firstCaster;
            m_shadowGpuBatchCasterCounts[batchIndex] = batch.casterCount;
        }
        updated = updated &&
                  m_resources->updateBuffer(m_shadowCasterBuffer, casterIndices.data(),
                                            static_cast<uint32_t>(casterIndices.size() * sizeof(uint32_t))) &&
                  m_resources->updateBuffer(m_shadowBatchBuffer, batchData.data(),
                                            static_cast<uint32_t>(batchData.size() * sizeof(uint32_t))) &&
                  m_resources->updateBuffer(m_shadowBatchBoundsBuffer, boundsData.data(),
                                            static_cast<uint32_t>(boundsData.size() * sizeof(Vec4)));
    } else {
        std::vector<Vec4> casterData(static_cast<std::size_t>(casterCount) * 7u);
        for (uint32_t casterIndex = 0; casterIndex < casterCount; ++casterIndex) {
            const DrawItem& item = items[casterIndex];
            const std::size_t base = static_cast<std::size_t>(casterIndex) * 7u;
            casterData[base + 0u] = Vec4(item.world[0], item.world[1], item.world[2], item.world[3]);
            casterData[base + 1u] = Vec4(item.world[4], item.world[5], item.world[6], item.world[7]);
            casterData[base + 2u] = Vec4(item.world[8], item.world[9], item.world[10], item.world[11]);
            casterData[base + 3u] = Vec4(item.world[12], item.world[13], item.world[14], item.world[15]);
            const bool valid = item.worldBounds.valid();
            const Vec3 center =
                valid ? item.worldBounds.center() : Vec3(item.world[12], item.world[13], item.world[14]);
            const Vec3 extents = valid ? item.worldBounds.extents() : Vec3(0.0f, 0.0f, 0.0f);
            casterData[base + 4u] = Vec4(center.x, center.y, center.z, 0.0f);
            casterData[base + 5u] = Vec4(extents.x, extents.y, extents.z, 0.0f);
            casterData[base + 6u] = Vec4(valid ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
        }
        for (uint32_t batchIndex = 0; batchIndex < batchCount; ++batchIndex) {
            const DrawBatch& batch = batches[batchIndex];
            const std::size_t base = 4u + static_cast<std::size_t>(batchIndex) * 4u;
            const DrawItem& first = items[batch.firstItem];
            batchData[base + 0u] = batch.firstItem;
            batchData[base + 1u] = batch.itemCount;
            batchData[base + 2u] = first.indexOffset;
            batchData[base + 3u] = first.indexCount;
            m_shadowGpuBatchFirstCaster[batchIndex] = batch.firstItem;
            m_shadowGpuBatchCasterCounts[batchIndex] = batch.itemCount;
        }
        updated = updated &&
                  m_resources->updateBuffer(m_shadowCasterBuffer, casterData.data(),
                                            static_cast<uint32_t>(casterData.size() * sizeof(Vec4))) &&
                  m_resources->updateBuffer(m_shadowBatchBuffer, batchData.data(),
                                            static_cast<uint32_t>(batchData.size() * sizeof(uint32_t)));
    }

    if (!updated) {
        if (!m_shadowGpuWarningLogged) {
            HBG_LOGW("gpu shadow: failed to upload culling data; using CPU shadow culling");
            m_shadowGpuWarningLogged = true;
        }
        return false;
    }

    m_shadowGpuRequestCount = requestCount;
    m_shadowGpuCasterCount = casterCount;
    m_shadowGpuBatchCount = batchCount;
    m_shadowGpuCullDispatches = requestCount * batchCount;
    m_shadowGpuCullingActive = true;
    m_shadowGpuIndirectActive = true;
    return true;
}

void ForwardRenderer::prepareEcsGpuCompaction() {
    m_ecsGpuCompactionActive = false;
    m_ecsGpuCompactionCount = 0;
    if (m_resources == nullptr || m_ecsDrawSource == nullptr || !m_ecsDrawSource->gpuCompactionActive()) {
        return;
    }
    if (!m_ecsDrawSource->instanceBuffer().valid() || !m_ecsDrawSource->compactionIndexBuffer().valid() ||
        !m_ecsDrawSource->commandInstanceBuffer().valid()) {
        return;
    }
    m_ecsGpuCompactionCount = m_ecsDrawSource->compactedInstanceCount();
    m_ecsGpuCompactionActive = m_ecsGpuCompactionCount != 0;
}

bool ForwardRenderer::prepareEcsIndirectCommands() {
    m_ecsIndirectActive = false;
    m_ecsNonForwardIndirectActive = false;
    m_ecsIndirectCpuUpload = false;
    m_ecsIndirectRecordCount = 0;
    m_ecsIndirectDraws = 0;
    if (m_resources == nullptr || m_ecsDrawSource == nullptr || !m_ecsDrawSource->commandPathActive()) {
        releaseEcsIndirectBuffers();
        return false;
    }

    const bgfx::Caps* caps = bgfx::getCaps();
    if (caps == nullptr || (caps->supported & BGFX_CAPS_COMPUTE) == 0 ||
        (caps->supported & BGFX_CAPS_DRAW_INDIRECT) == 0) {
        releaseEcsIndirectBuffers();
        return false;
    }

    const auto commands = m_ecsDrawSource->commands();
    const auto items = m_ecsDrawSource->items();
    if (commands.empty()) {
        releaseEcsIndirectBuffers();
        return false;
    }

    const std::uint32_t recordCount = static_cast<std::uint32_t>(commands.size());
    if (recordCount > UINT32_MAX / 8u) {
        return false;
    }
    for (const EcsDrawCommand& command : commands) {
        if (command.itemIndex >= items.size() || command.instanceCount == 0) {
            return false;
        }
        const DrawItem& item = items[command.itemIndex];
        if (item.indexCount == 0 || item.meshIndex == UINT32_MAX) {
            return false;
        }
    }

    const std::uint32_t commandUintCount = recordCount * 8u;
    const bool useCpuArgs = bgfx::getRendererType() == bgfx::RendererType::Direct3D11;
    const auto needsRecreate = [this](gfx::BufferHandle handle, uint32_t count) {
        const gfx::Buffer* buffer = m_resources->buffer(handle);
        return buffer == nullptr || !buffer->valid() || buffer->count() != count;
    };
    const gfx::Buffer* indirect = m_resources->buffer(m_ecsIndirectBuffer);
    if (needsRecreate(m_ecsCommandBuffer, commandUintCount) || indirect == nullptr ||
        indirect->count() != recordCount || (useCpuArgs && needsRecreate(m_ecsIndirectCpuBuffer, commandUintCount))) {
        releaseEcsIndirectBuffers();

        gfx::BufferDesc commandDesc;
        commandDesc.type = gfx::BufferType::Storage;
        commandDesc.count = commandUintCount;
        commandDesc.flags = BGFX_BUFFER_COMPUTE_READ;
        commandDesc.name = "ecs.commands";
        m_ecsCommandBuffer = m_resources->createBuffer(commandDesc);

        gfx::BufferDesc indirectDesc;
        indirectDesc.type = gfx::BufferType::Indirect;
        indirectDesc.count = recordCount;
        indirectDesc.name = "ecs.indirectArgs";
        m_ecsIndirectBuffer = m_resources->createBuffer(indirectDesc);

        if (useCpuArgs) {
            gfx::BufferDesc cpuDesc;
            cpuDesc.type = gfx::BufferType::Storage;
            cpuDesc.count = commandUintCount;
            cpuDesc.flags = BGFX_BUFFER_COMPUTE_READ;
            cpuDesc.name = "ecs.indirectArgsCpu";
            m_ecsIndirectCpuBuffer = m_resources->createBuffer(cpuDesc);
        }
    }
    if (!m_ecsCommandBuffer.valid() || !m_ecsIndirectBuffer.valid() ||
        (useCpuArgs && !m_ecsIndirectCpuBuffer.valid())) {
        releaseEcsIndirectBuffers();
        return false;
    }

    std::vector<std::uint32_t> commandData(commandUintCount, 0u);
    for (std::uint32_t record = 0; record < recordCount; ++record) {
        const EcsDrawCommand& command = commands[record];
        const DrawItem& item = items[command.itemIndex];
        const std::size_t base = static_cast<std::size_t>(record) * 8u;
        commandData[base + 0u] = item.indexCount;
        commandData[base + 1u] = command.instanceCount;
        commandData[base + 2u] = item.indexOffset;
        commandData[base + 3u] = 0u;
        commandData[base + 4u] = command.firstInstance;
        commandData[base + 5u] = 0u;
        commandData[base + 6u] = 0u;
        commandData[base + 7u] = 0u;
    }
    if (!m_resources->updateBuffer(m_ecsCommandBuffer, commandData.data(),
                                   static_cast<std::uint32_t>(commandData.size() * sizeof(std::uint32_t)))) {
        releaseEcsIndirectBuffers();
        return false;
    }
    if (useCpuArgs &&
        !m_resources->updateBuffer(m_ecsIndirectCpuBuffer, commandData.data(),
                                   static_cast<std::uint32_t>(commandData.size() * sizeof(std::uint32_t)))) {
        releaseEcsIndirectBuffers();
        return false;
    }

    m_ecsIndirectRecordCount = recordCount;
    m_ecsIndirectCpuUpload = useCpuArgs;
    m_ecsIndirectActive = true;
    m_ecsNonForwardIndirectActive = true;
    return true;
}

void ForwardRenderer::releaseEcsIndirectBuffers() {
    if (m_resources != nullptr) {
        if (m_ecsCommandBuffer.valid()) {
            m_resources->destroyBuffer(m_ecsCommandBuffer);
        }
        if (m_ecsIndirectBuffer.valid()) {
            m_resources->destroyBuffer(m_ecsIndirectBuffer);
        }
        if (m_ecsIndirectCpuBuffer.valid()) {
            m_resources->destroyBuffer(m_ecsIndirectCpuBuffer);
        }
    }
    m_ecsCommandBuffer = {};
    m_ecsIndirectBuffer = {};
    m_ecsIndirectCpuBuffer = {};
    m_ecsIndirectRecordCount = 0;
    m_ecsIndirectActive = false;
    m_ecsNonForwardIndirectActive = false;
    m_ecsIndirectCpuUpload = false;
    m_ecsIndirectDraws = 0;
}

void ForwardRenderer::addEcsIndirectArgsPass(RenderGraph& graph, const FramePassResources& resources) {
    if (!m_ecsIndirectActive || m_ecsIndirectRecordCount == 0) {
        return;
    }
    if (m_ecsIndirectCpuUpload) {
        if (!resources.ecsIndirectCpuBuffer.valid() || !resources.ecsIndirectBuffer.valid() ||
            m_ecsIndirectRecordCount > UINT32_MAX / 32u) {
            m_ecsIndirectActive = false;
            return;
        }
        const std::uint32_t byteCount = m_ecsIndirectRecordCount * 32u;
        graph.addComputePass("ECS Indirect Args CPU")
            .readBuffer(resources.ecsIndirectCpuBuffer)
            .writeBuffer(resources.ecsIndirectBuffer)
            .allowCulling(false)
            .setRenderFunc([this, resources, byteCount](RenderGraphContext& context) {
                const gfx::Buffer* source = m_resources->buffer(context.buffer(resources.ecsIndirectCpuBuffer));
                const gfx::Buffer* destination = m_resources->buffer(context.buffer(resources.ecsIndirectBuffer));
                if (source == nullptr || destination == nullptr) {
                    return;
                }
                bgfx::BufferRegion srcRegion;
                srcRegion.init(source->native(), 0, byteCount);
                bgfx::BufferRegion dstRegion;
                dstRegion.init(destination->native(), 0, byteCount);
                bgfx::blit(context.viewId(), dstRegion, srcRegion);
            });
        return;
    }

    const gfx::ProgramHandle program =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::EcsIndirectArgs, 0, 0});
    if (!program.valid() || !resources.ecsCommandBuffer.valid() || !resources.ecsIndirectBuffer.valid()) {
        m_ecsIndirectActive = false;
        return;
    }

    const std::uint32_t recordCount = m_ecsIndirectRecordCount;
    graph.addComputePass("ECS Indirect Args")
        .readBuffer(resources.ecsCommandBuffer)
        .writeBuffer(resources.ecsIndirectBuffer)
        .allowCulling(false)
        .setRenderFunc([this, resources, program, recordCount](RenderGraphContext& context) {
            gfx::Encoder& encoder = context.encoder();
            encoder.setViewRect(context.viewId(), 0, 0, context.width(), context.height());
            encoder.setViewFrameBuffer(context.viewId(), {});
            encoder.setStorageBuffer(0, context.buffer(resources.ecsCommandBuffer), bgfx::Access::Read);
            encoder.setStorageBuffer(1, context.buffer(resources.ecsIndirectBuffer), bgfx::Access::Write);
            encoder.dispatch(context.viewId(), program, recordCount, 1, 1);
        });
}

void ForwardRenderer::addEcsGpuCompactionPass(RenderGraph& graph, const FramePassResources& resources) {
    if (!m_ecsGpuCompactionActive || m_ecsGpuCompactionCount == 0) {
        return;
    }
    const gfx::ProgramHandle program =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::EcsCompactInstances, 0, 0});
    if (!program.valid() || !resources.ecsSourceInstanceBuffer.valid() || !resources.ecsCompactionIndexBuffer.valid() ||
        !resources.ecsCompactInstanceBuffer.valid()) {
        m_ecsGpuCompactionActive = false;
        return;
    }

    const std::uint32_t count = m_ecsGpuCompactionCount;
    if (count > UINT32_MAX - 63u) {
        m_ecsGpuCompactionActive = false;
        return;
    }
    const std::uint32_t groups = (count + 63u) / 64u;
    graph.addComputePass("ECS GPU Compaction")
        .readBuffer(resources.ecsSourceInstanceBuffer)
        .readBuffer(resources.ecsCompactionIndexBuffer)
        .writeBuffer(resources.ecsCompactInstanceBuffer)
        .allowCulling(false)
        .setRenderFunc([this, resources, program, groups](RenderGraphContext& context) {
            gfx::Encoder& encoder = context.encoder();
            encoder.setViewRect(context.viewId(), 0, 0, context.width(), context.height());
            encoder.setViewFrameBuffer(context.viewId(), {});
            encoder.setStorageBuffer(0, context.buffer(resources.ecsSourceInstanceBuffer), bgfx::Access::Read);
            encoder.setStorageBuffer(1, context.buffer(resources.ecsCompactionIndexBuffer), bgfx::Access::Read);
            encoder.setStorageBuffer(2, context.buffer(resources.ecsCompactInstanceBuffer), bgfx::Access::Write);
            encoder.dispatch(context.viewId(), program, groups, 1, 1);
        });
}

void ForwardRenderer::addGpuShadowCullPass(RenderGraph& graph, const FramePassResources& resources,
                                           uint32_t requestIndex) {
    if (!m_shadowGpuCullingActive) {
        return;
    }
    if (m_shadowGpuEcsMode && (requestIndex >= m_shadowGpuRequestCount || !m_shadowCullParamsUniform.valid())) {
        m_shadowGpuCullingActive = false;
        m_shadowGpuIndirectActive = false;
        return;
    }
    const gfx::ProgramHandle program = m_shaderLibrary.program(
        shader::ProgramKey{m_shadowGpuEcsMode ? shader::PassId::EcsShadowCull : shader::PassId::ShadowCull, 0, 0});
    if (!program.valid() || !resources.shadowRequestBuffer.valid() || !resources.shadowCasterBuffer.valid() ||
        !resources.shadowBatchBuffer.valid() || !resources.shadowInstanceBuffer.valid() ||
        !resources.shadowIndirectBuffer.valid() || !resources.shadowStatsBuffer.valid() ||
        (m_shadowGpuEcsMode &&
         (!resources.shadowBatchBoundsBuffer.valid() || !resources.ecsSourceInstanceBuffer.valid()))) {
        if (!m_shadowGpuWarningLogged) {
            HBG_LOGW("gpu shadow: cull pass rejected (program={}, buffers={})", program.valid(),
                     resources.shadowInstanceBuffer.valid());
            m_shadowGpuWarningLogged = true;
        }
        m_shadowGpuCullingActive = false;
        m_shadowGpuIndirectActive = false;
        return;
    }

    if (m_shadowGpuEcsMode) {
        const float sourceStride =
            m_ecsDrawSource != nullptr ? static_cast<float>(m_ecsDrawSource->instanceStride() / 16u) : 8.0f;
        graph.addComputePass("GPU Shadow Caster Culling " + std::to_string(requestIndex))
            .readBuffer(resources.shadowRequestBuffer)
            .readBuffer(resources.shadowCasterBuffer)
            .readBuffer(resources.shadowBatchBuffer)
            .readBuffer(resources.shadowBatchBoundsBuffer)
            .readBuffer(resources.ecsSourceInstanceBuffer)
            .writeBuffer(resources.shadowInstanceBuffer)
            .writeBuffer(resources.shadowIndirectBuffer)
            .writeBuffer(resources.shadowStatsBuffer)
            .allowCulling(false)
            .setRenderFunc([this, resources, program, requestIndex, sourceStride](RenderGraphContext& context) {
                gfx::Encoder& encoder = context.encoder();
                encoder.setViewRect(context.viewId(), 0, 0, context.width(), context.height());
                encoder.setViewFrameBuffer(context.viewId(), {});
                const float requestParams[4] = {static_cast<float>(requestIndex), sourceStride, 0.0f, 0.0f};
                encoder.setUniform(m_shadowCullParamsUniform, requestParams, 1);
                encoder.setStorageBuffer(0, context.buffer(resources.shadowRequestBuffer), bgfx::Access::Read);
                encoder.setStorageBuffer(1, context.buffer(resources.shadowCasterBuffer), bgfx::Access::Read);
                encoder.setStorageBuffer(2, context.buffer(resources.ecsSourceInstanceBuffer), bgfx::Access::Read);
                encoder.setStorageBuffer(3, context.buffer(resources.shadowBatchBuffer), bgfx::Access::Read);
                encoder.setStorageBuffer(4, context.buffer(resources.shadowBatchBoundsBuffer), bgfx::Access::Read);
                encoder.setStorageBuffer(5, context.buffer(resources.shadowInstanceBuffer), bgfx::Access::Write);
                encoder.setStorageBuffer(6, context.buffer(resources.shadowIndirectBuffer), bgfx::Access::Write);
                encoder.setStorageBuffer(7, context.buffer(resources.shadowStatsBuffer), bgfx::Access::Write);
                encoder.dispatch(context.viewId(), program, m_shadowGpuBatchCount, 1, 1);
            });
        return;
    }

    graph.addComputePass("GPU Shadow Caster Culling")
        .readBuffer(resources.shadowRequestBuffer)
        .readBuffer(resources.shadowCasterBuffer)
        .readBuffer(resources.shadowBatchBuffer)
        .writeBuffer(resources.shadowInstanceBuffer)
        .writeBuffer(resources.shadowIndirectBuffer)
        .writeBuffer(resources.shadowStatsBuffer)
        .allowCulling(false)
        .setRenderFunc([this, resources, program](RenderGraphContext& context) {
            gfx::Encoder& encoder = context.encoder();
            encoder.setViewRect(context.viewId(), 0, 0, context.width(), context.height());
            encoder.setViewFrameBuffer(context.viewId(), {});
            encoder.setStorageBuffer(0, context.buffer(resources.shadowRequestBuffer), bgfx::Access::Read);
            encoder.setStorageBuffer(1, context.buffer(resources.shadowCasterBuffer), bgfx::Access::Read);
            encoder.setStorageBuffer(2, context.buffer(resources.shadowInstanceBuffer), bgfx::Access::Write);
            encoder.setStorageBuffer(3, context.buffer(resources.shadowBatchBuffer), bgfx::Access::Read);
            encoder.setStorageBuffer(4, context.buffer(resources.shadowIndirectBuffer), bgfx::Access::Write);
            encoder.setStorageBuffer(5, context.buffer(resources.shadowStatsBuffer), bgfx::Access::Write);
            encoder.dispatch(context.viewId(), program, m_shadowGpuBatchCount, m_shadowGpuRequestCount, 1);
        });
}

bool ForwardRenderer::gpuLightListPathAvailable() {
    if (!m_gpuLightListEnabled || m_resources == nullptr) {
        return false;
    }
    const bgfx::Caps* caps = bgfx::getCaps();
    if (caps == nullptr || (caps->supported & BGFX_CAPS_COMPUTE) == 0 || (caps->supported & BGFX_CAPS_IMAGE_RW) == 0) {
        return false;
    }
    if (!m_lightDataTexture.valid() || !m_lightScreenBoundsTexture.valid() || !m_lightListTexture.valid() ||
        !m_lightBigTileTexture.valid() || !m_lightViewRowsTexture.valid() || !m_lightDataSampler.valid() ||
        !m_lightListSampler.valid() || !m_lightScreenBoundsSampler.valid() || !m_lightBigTileSampler.valid() ||
        !m_lightViewRowsSampler.valid()) {
        return false;
    }
    const bool clusterProgramValid =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::LightCluster, 0, 0}).valid();
    if (m_lightClusterEnabled && (!m_clusterTexture.valid() || !clusterProgramValid)) {
        return false;
    }
    return m_shaderLibrary.program(shader::ProgramKey{shader::PassId::LightScreenAABB, 0, 0}).valid() &&
           m_shaderLibrary.program(shader::ProgramKey{shader::PassId::LightBigTile, 0, 0}).valid() &&
           m_shaderLibrary.program(shader::ProgramKey{shader::PassId::LightFptl, 0, 0}).valid() &&
           (!m_lightClusterEnabled || clusterProgramValid);
}

void ForwardRenderer::updateLightList() {
    m_lightListCpuMs = 0.0;
    m_gpuLightListActive = false;
    m_gpuLightListBufferActive = false;
    m_gpuLightListIndirectActive = false;
    if (m_pipelineSettings.supportAsyncGpuLightList && !m_asyncGpuLightListWarningLogged) {
        HBG_LOGW("gpu light list: async compute is unavailable in bgfx; keeping the light list synchronous");
        m_asyncGpuLightListWarningLogged = true;
    }
    m_activeLightListBuffer = {};

    const ViewConstants& constants = m_viewState.constants();
    if (m_resources != nullptr && m_lightViewRowsTexture.valid()) {
        const Mat4& viewProj = constants.viewProj;
        const Mat4& view = constants.view;
        const std::array<Vec4, 6> rows = {
            Vec4(viewProj[0], viewProj[4], viewProj[8], viewProj[12]),
            Vec4(viewProj[1], viewProj[5], viewProj[9], viewProj[13]),
            Vec4(viewProj[2], viewProj[6], viewProj[10], viewProj[14]),
            Vec4(viewProj[3], viewProj[7], viewProj[11], viewProj[15]),
            Vec4(view[2], view[6], view[10], view[14]),
            Vec4(0.0f, 0.0f, 0.0f, 0.0f),
        };
        m_resources->updateTexture(m_lightViewRowsTexture, rows.data(), static_cast<uint32_t>(sizeof(rows)), 6, 1,
                                   static_cast<uint16_t>(6 * sizeof(Vec4)));
    }

    const uint16_t renderWidth = m_viewState.renderWidth();
    const uint16_t renderHeight = m_viewState.renderHeight();
    const uint16_t tileCountX = LightListBuilder::tileCount(renderWidth, kLightTileSize);
    const uint16_t tileCountY = LightListBuilder::tileCount(renderHeight, kLightTileSize);
    const uint16_t clusterTileCountX = LightListBuilder::tileCount(renderWidth, kClusterTileSize);
    const uint16_t clusterTileCountY = LightListBuilder::tileCount(renderHeight, kClusterTileSize);
    const bool clusterRequested = m_lightClusterEnabled;
    const bgfx::Caps* caps = bgfx::getCaps();
    const bool computeSupported = caps != nullptr && (caps->supported & BGFX_CAPS_COMPUTE) != 0;
    const auto bufferCount = [this](gfx::BufferHandle handle) {
        const gfx::Buffer* buffer = m_resources != nullptr ? m_resources->buffer(handle) : nullptr;
        return buffer != nullptr && buffer->valid() ? buffer->count() : 0u;
    };

    const gfx::ProgramHandle aabbBufferProgram =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::LightScreenAABBBuffer, 0, 0});
    const gfx::ProgramHandle bigTileBufferProgram =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::LightBigTileBuffer, 0, 0});
    const gfx::ProgramHandle fptlBufferProgram =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::LightFptlBuffer, 0, 0});
    const gfx::ProgramHandle clusterBufferProgram =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::LightClusterBuffer, 0, 0});
    const gfx::ProgramHandle indirectArgsProgram =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::LightIndirectArgs, 0, 0});
    const bool indirectRequested = m_gpuLightListBufferEnabled && m_pipelineSettings.supportGpuLightListIndirect;
    const bool indirectReady = !indirectRequested || (m_lightIndirectArgsBuffer.valid() && indirectArgsProgram.valid());
    const uint32_t listStride = lightListStrideFor(m_lightListCapacity);
    const uint32_t bufferClusterCapacity =
        LightListBuilder::clusterCapacityFor(renderWidth, renderHeight, m_lightListCapacity);
    const uint32_t bufferClusterIndexCapacity =
        LightListBuilder::clusterIndexCountFor(renderWidth, renderHeight, m_lightListCapacity);
    const uint32_t bufferClusterOffsetCount =
        static_cast<uint32_t>(clusterTileCountX) * clusterTileCountY * kClusterSliceCount * kLightCategoryCount;
    const uint32_t bufferClusterFlagCount = static_cast<uint32_t>(clusterTileCountX) * clusterTileCountY;
    const bool bufferAvailable =
        m_gpuLightListEnabled && m_gpuLightListBufferEnabled && computeSupported && m_resources != nullptr &&
        m_lightDataTexture.valid() && m_lightViewRowsTexture.valid() && m_lightScreenBoundsBuffer.valid() &&
        m_lightBigTileBuffer.valid() && m_lightFptlBuffer.valid() &&
        (bufferCount(m_lightScreenBoundsBuffer) == kMaxGpuLights * 2u) &&
        (bufferCount(m_lightBigTileBuffer) ==
         static_cast<uint32_t>(LightListBuilder::tileCount(renderWidth, kLightBigTileSize)) *
             LightListBuilder::tileCount(renderHeight, kLightBigTileSize) * listStride * kLightCategoryCount) &&
        (bufferCount(m_lightFptlBuffer) ==
         static_cast<uint32_t>(tileCountX) * tileCountY * listStride * kLightCategoryCount) &&
        (!clusterRequested || (m_lightClusterBuffer.valid() && bufferClusterCapacity != 0 &&
                               bufferCount(m_lightClusterBuffer) ==
                                   bufferClusterOffsetCount + bufferClusterIndexCapacity + bufferClusterFlagCount)) &&
        aabbBufferProgram.valid() && bigTileBufferProgram.valid() && fptlBufferProgram.valid() &&
        (!clusterRequested || clusterBufferProgram.valid()) && indirectReady && tileCountX > 0 && tileCountY > 0 &&
        clusterTileCountX > 0 && clusterTileCountY > 0;

    const uint32_t textureCapacity = m_lightListTextureCapacity;
    const uint32_t textureClusterCapacity =
        LightListBuilder::clusterCapacityFor(renderWidth, renderHeight, textureCapacity);
    const uint32_t textureClusterIndexCapacity =
        LightListBuilder::clusterIndexCountFor(renderWidth, renderHeight, textureCapacity);
    const uint32_t textureClusterOffsetCount =
        static_cast<uint32_t>(clusterTileCountX) * clusterTileCountY * kClusterSliceCount * kLightCategoryCount;
    const uint32_t textureClusterFlagCount = static_cast<uint32_t>(clusterTileCountX) * clusterTileCountY;
    const gfx::Texture* lightListTexture = m_resources != nullptr ? m_resources->texture(m_lightListTexture) : nullptr;
    const gfx::Texture* bigTileTexture = m_resources != nullptr ? m_resources->texture(m_lightBigTileTexture) : nullptr;
    const gfx::Texture* clusterLightList = m_resources != nullptr ? m_resources->texture(m_clusterTexture) : nullptr;
    const bool textureAvailable =
        gpuLightListPathAvailable() && textureCapacity > 0 && lightListTexture != nullptr &&
        bigTileTexture != nullptr && tileCountX > 0 && tileCountY > 0 && clusterTileCountX > 0 &&
        clusterTileCountY > 0 &&
        lightListTexture->desc().width == LightListBuilder::textureWidthFor(renderWidth, textureCapacity) &&
        lightListTexture->desc().height == LightListBuilder::textureHeightFor(renderHeight) &&
        bigTileTexture->desc().width == LightListBuilder::bigTileTextureWidthFor(renderWidth, textureCapacity) &&
        bigTileTexture->desc().height == LightListBuilder::bigTileTextureHeightFor(renderHeight) &&
        (!clusterRequested ||
         (clusterLightList != nullptr && textureClusterCapacity != 0 &&
          clusterLightList->desc().width ==
              LightListBuilder::clusterIndexTextureWidthFor(textureClusterOffsetCount + textureClusterIndexCapacity +
                                                            textureClusterFlagCount) &&
          clusterLightList->desc().height ==
              LightListBuilder::clusterIndexTextureHeightFor(textureClusterOffsetCount + textureClusterIndexCapacity +
                                                             textureClusterFlagCount)));

    const bool gpuAvailable = bufferAvailable || textureAvailable;
    const uint32_t effectiveCapacity = bufferAvailable ? m_lightListCapacity : textureCapacity;
    if (!bufferAvailable) {
        if (textureCapacity == 0 && !m_lightListCapacityWarningLogged) {
            HBG_LOGW("light list: no texture tier fits {}x{} with maxTextureSize={} and uploadWidthLimit={}; "
                     "texture/CPU path unavailable",
                     renderWidth, renderHeight, backendMaxTextureSize(), kMaxTextureUploadWidth);
            m_lightListCapacityWarningLogged = true;
        } else if (textureCapacity != m_lightListCapacity && !m_lightListCapacityWarningLogged) {
            HBG_LOGW("light list: texture capacity clamped {} -> {} at {}x{} (maxTextureSize={}, "
                     "uploadWidthLimit={})",
                     m_lightListCapacity, textureCapacity, renderWidth, renderHeight, backendMaxTextureSize(),
                     kMaxTextureUploadWidth);
            m_lightListCapacityWarningLogged = true;
        } else if (textureCapacity == m_lightListCapacity) {
            m_lightListCapacityWarningLogged = false;
        }
    } else {
        m_lightListCapacityWarningLogged = false;
    }
    m_lightListEffectiveCapacity = effectiveCapacity;
    m_gpuLightListActive = gpuAvailable;
    m_gpuLightListBufferActive = bufferAvailable;
    m_gpuLightListIndirectActive = bufferAvailable && indirectRequested;

    if (gpuAvailable) {
        m_lightListBuilder.clear();
        m_passUniforms.lightListParams = Vec4(static_cast<float>(kLightTileSize), static_cast<float>(tileCountX),
                                              static_cast<float>(tileCountY), 1.0f);
        m_passUniforms.lightListParams2 = lightListCapacityParams(effectiveCapacity);
        const float width = static_cast<float>(renderWidth);
        const float height = static_cast<float>(renderHeight);
        m_passUniforms.lightScreenSize = Vec4(width, height, 1.0f / width, 1.0f / height);
        m_clusterUniforms = {};
        m_clusterUniforms.params = Vec4(static_cast<float>(kClusterTileSize), static_cast<float>(clusterTileCountX),
                                        static_cast<float>(clusterTileCountY), static_cast<float>(kClusterSliceCount));
        m_clusterUniforms.depthParams = Vec4(m_camera.nearClip, m_camera.farClip, LightListBuilder::clusterLogBase(),
                                             clusterRequested ? 1.0f : 0.0f);
        m_clusterUniforms.lightCounts = m_passUniforms.lightCounts;
        m_clusterUniforms.screenSize = m_passUniforms.lightScreenSize;
        const uint32_t effectiveClusterCapacity = bufferAvailable ? bufferClusterCapacity : textureClusterCapacity;
        const uint32_t effectiveClusterIndexCapacity =
            bufferAvailable ? bufferClusterIndexCapacity : textureClusterIndexCapacity;
        const uint32_t effectiveClusterOffsetCount =
            bufferAvailable ? bufferClusterOffsetCount : textureClusterOffsetCount;
        const uint16_t effectiveClusterWidth = LightListBuilder::clusterIndexTextureWidthFor(
            effectiveClusterOffsetCount + effectiveClusterIndexCapacity + bufferClusterFlagCount);
        m_clusterCapacity = effectiveClusterCapacity;
        m_clusterIndexCapacity = effectiveClusterIndexCapacity;
        m_clusterOffsetCount = effectiveClusterOffsetCount;
        m_clusterTextureWidth = effectiveClusterWidth;
        m_clusterUniforms.lightListParams2 = Vec4(
            static_cast<float>(lightListStrideFor(effectiveCapacity)), static_cast<float>(effectiveClusterCapacity),
            static_cast<float>(effectiveCapacity), static_cast<float>(effectiveCapacity));
        m_clusterUniforms.params2 =
            Vec4(static_cast<float>(effectiveClusterWidth), static_cast<float>(effectiveClusterOffsetCount),
                 static_cast<float>(effectiveClusterIndexCapacity), static_cast<float>(kLightCategoryCount));
        if (bufferAvailable) {
            m_activeLightListBuffer = m_lightFptlBuffer;
        }
        if (m_frameIndex == 0) {
            HBG_LOGI("light list: {}x{} tiles, {}x{} big tiles, source={}, path={}, capacity={}/{}, "
                     "cluster_capacity={}, cluster_indices={}, gpu_cluster={}",
                     tileCountX, tileCountY, LightListBuilder::tileCount(renderWidth, kLightBigTileSize),
                     LightListBuilder::tileCount(renderHeight, kLightBigTileSize), bufferAvailable ? "gpu" : "gpu",
                     bufferAvailable ? "buffer" : "texture", effectiveCapacity, m_lightListCapacity,
                     effectiveClusterCapacity, effectiveClusterIndexCapacity, clusterRequested ? "true" : "false");
        }
    } else {
        updateCpuLightList();
    }

    if (m_gpuLightListEnabled && !bufferAvailable && m_gpuLightListBufferEnabled && textureAvailable &&
        !m_gpuLightListWarningLogged) {
        HBG_LOGW("gpu light list: buffer path unavailable; using the texture path");
        m_gpuLightListWarningLogged = true;
    }
    if (m_gpuLightListEnabled && !gpuAvailable && !m_gpuLightListWarningLogged) {
        HBG_LOGW("gpu light list: requested but compute/program/texture unavailable; using CPU fallback");
        m_gpuLightListWarningLogged = true;
    }
    updateLightListFeatureFlags();
}

void ForwardRenderer::updateLightListFeatureFlags() {
    const bool available = m_pipelineSettings.supportLightListFeatureFlags && m_passUniforms.lightListParams.w > 0.5f &&
                           (m_gpuLightListActive || m_lightListBuilder.data().enabled);
    m_passUniforms.lightListParams2.z = available ? 1.0f : 0.0f;
}

void ForwardRenderer::updateCpuLightList() {
    if (m_lightListTextureCapacity == 0) {
        m_lightListBuilder.clear();
        m_lightListEffectiveCapacity = 0;
        m_passUniforms.lightListParams = Vec4(static_cast<float>(kLightTileSize), 0.0f, 0.0f, 0.0f);
        m_passUniforms.lightListParams2 = lightListCapacityParams(0);
        updateLightListFeatureFlags();
        return;
    }
    m_lightListEffectiveCapacity = m_lightListTextureCapacity;
    const float width = static_cast<float>(m_viewState.renderWidth());
    const float height = static_cast<float>(m_viewState.renderHeight());
    m_passUniforms.lightScreenSize =
        Vec4(width, height, width > 0.0f ? 1.0f / width : 0.0f, height > 0.0f ? 1.0f / height : 0.0f);
    const ViewConstants& constants = m_viewState.constants();
    const auto buildStart = std::chrono::steady_clock::now();
    m_lightListBuilder.build(m_lightBuilder.data(), constants.viewProj, constants.view, m_camera.nearClip,
                             m_camera.farClip, m_viewState.renderWidth(), m_viewState.renderHeight(),
                             m_lightListTextureCapacity);
    const auto buildEnd = std::chrono::steady_clock::now();
    m_lightListCpuMs += std::chrono::duration<double, std::milli>(buildEnd - buildStart).count();
    uploadCpuLightList();
    uploadClusterLightList();
    updateClusterStatsFromCpu();
    updateLightListFeatureFlags();
    const GpuLightListData& list = m_lightListBuilder.data();
    if (m_frameIndex == 0 && m_passUniforms.lightListParams.w > 0.5f && list.enabled) {
        HBG_LOGI("light list: {}x{} tiles, {}x{} big tiles, max lights tile={}, big tile={}, source={}",
                 list.tileCountX, list.tileCountY, list.bigTileCountX, list.bigTileCountY, list.maxLightsPerTile,
                 list.maxLightsPerBigTile, m_gpuLightListEnabled ? "cpu_fallback" : "cpu");
    }
}

bool ForwardRenderer::uploadCpuLightList() {
    const GpuLightListData& list = m_lightListBuilder.data();
    const gfx::Texture* lightListTexture = m_resources != nullptr ? m_resources->texture(m_lightListTexture) : nullptr;
    const uint32_t capacity = list.capacity != 0 ? list.capacity : m_lightListTextureCapacity;
    m_passUniforms.lightListParams2 = lightListCapacityParams(capacity);
    if (!list.enabled || lightListTexture == nullptr || list.width != lightListTexture->desc().width ||
        list.height != lightListTexture->desc().height) {
        m_passUniforms.lightListParams = Vec4(static_cast<float>(kLightTileSize), 0.0f, 0.0f, 0.0f);
        return false;
    }

    const uint16_t pitch = static_cast<uint16_t>(list.width * sizeof(uint32_t));
    if (!m_resources->updateTexture(m_lightListTexture, list.texels.data(),
                                    static_cast<uint32_t>(list.texels.size() * sizeof(uint32_t)), list.width,
                                    list.height, pitch)) {
        m_passUniforms.lightListParams = Vec4(static_cast<float>(kLightTileSize), 0.0f, 0.0f, 0.0f);
        return false;
    }

    m_passUniforms.lightListParams = Vec4(static_cast<float>(kLightTileSize), static_cast<float>(list.tileCountX),
                                          static_cast<float>(list.tileCountY), 1.0f);
    return true;
}

void ForwardRenderer::uploadClusterLightList() {
    const GpuLightClusterData& cluster = m_lightListBuilder.clusterData();
    const gfx::Texture* clusterTexture = m_resources != nullptr ? m_resources->texture(m_clusterTexture) : nullptr;
    const uint32_t capacity =
        m_lightListTextureCapacity != 0 ? m_lightListTextureCapacity : m_lightListBuilder.data().capacity;
    const auto disableCluster = [this, capacity]() {
        m_clusterUniforms = {};
        m_clusterUniforms.params =
            Vec4(static_cast<float>(kClusterTileSize), 0.0f, 0.0f, static_cast<float>(kClusterSliceCount));
        m_clusterUniforms.depthParams =
            Vec4(m_camera.nearClip, m_camera.farClip, LightListBuilder::clusterLogBase(), 0.0f);
        m_clusterUniforms.lightListParams2 = lightListCapacityParams(capacity);
    };
    if (!cluster.enabled || clusterTexture == nullptr || cluster.offsets.empty()) {
        disableCluster();
        return;
    }

    const uint16_t width = clusterTexture->desc().width;
    const uint32_t offsetCount = static_cast<uint32_t>(cluster.offsets.size());
    const uint32_t flagCount = static_cast<uint32_t>(cluster.tileCountX) * cluster.tileCountY;
    const uint32_t combinedCount = offsetCount + cluster.indexCapacity + flagCount;
    const uint16_t height = static_cast<uint16_t>((combinedCount + width - 1u) / width);
    std::vector<uint32_t> words(static_cast<std::size_t>(width) * height, 0u);
    std::copy(cluster.offsets.begin(), cluster.offsets.end(), words.begin());
    std::copy(cluster.indices.begin(), cluster.indices.end(), words.begin() + offsetCount);
    if (cluster.tileFeatureFlags.size() == flagCount) {
        std::copy(cluster.tileFeatureFlags.begin(), cluster.tileFeatureFlags.end(),
                  words.begin() + offsetCount + cluster.indexCapacity);
    }
    if (!m_resources->updateTexture(m_clusterTexture, words.data(),
                                    static_cast<uint32_t>(words.size() * sizeof(uint32_t)), width, height,
                                    static_cast<uint16_t>(width * sizeof(uint32_t)))) {
        disableCluster();
        return;
    }

    m_clusterCapacity = cluster.capacity;
    m_clusterIndexCapacity = cluster.indexCapacity;
    m_clusterOffsetCount = offsetCount;
    m_clusterTextureWidth = width;
    m_clusterUniforms.params = Vec4(static_cast<float>(kClusterTileSize), static_cast<float>(cluster.tileCountX),
                                    static_cast<float>(cluster.tileCountY), static_cast<float>(kClusterSliceCount));
    m_clusterUniforms.depthParams = Vec4(m_camera.nearClip, m_camera.farClip, LightListBuilder::clusterLogBase(), 1.0f);
    m_clusterUniforms.lightCounts = m_passUniforms.lightCounts;
    m_clusterUniforms.screenSize = m_passUniforms.lightScreenSize;
    m_clusterUniforms.lightListParams2 =
        Vec4(static_cast<float>(lightListStrideFor(capacity)), static_cast<float>(cluster.capacity),
             static_cast<float>(capacity), static_cast<float>(capacity));
    m_clusterUniforms.params2 =
        Vec4(static_cast<float>(width), static_cast<float>(offsetCount), static_cast<float>(cluster.indexCapacity),
             static_cast<float>(kLightCategoryCount));
    if (m_frameIndex == 0) {
        HBG_LOGI("light cluster: {}x{} tiles x {} slices, texture={}x{}, used={}/{}, max lights cluster={}, "
                 "truncated clusters={}",
                 cluster.tileCountX, cluster.tileCountY, kClusterSliceCount, width, height, cluster.usedIndexCount,
                 cluster.indexCapacity, cluster.maxLightsPerCluster, cluster.truncatedClusters);
    }
}

void ForwardRenderer::requestClusterStatsReadback() {
    if (m_clusterStatsReadbackPending) {
        return;
    }
    m_clusterStatsReadbackRequested = true;
    m_clusterStatsReferenceValid = false;
}

void ForwardRenderer::updateClusterStatsFromCpu() {
    const GpuLightClusterData& cluster = m_lightListBuilder.clusterData();
    if (!cluster.enabled) {
        m_clusterStats = {};
        return;
    }
    m_clusterStats = summarizeClusterOffsets(cluster.offsets);
    m_clusterStats.gpu = false;
}

void ForwardRenderer::pollClusterStatsReadback() {
    if (!m_clusterStatsReadbackPending || m_frameIndex < m_clusterStatsReadbackFrame) {
        return;
    }
    if (m_clusterStatsReadbackData.size() > m_clusterStatsReadbackTotalCount) {
        m_clusterStatsReadbackData.resize(m_clusterStatsReadbackTotalCount);
    }
    const std::size_t offsetCount =
        std::min<std::size_t>(m_clusterStatsReadbackOffsetCount, m_clusterStatsReadbackData.size());
    const std::vector<uint32_t> offsets(m_clusterStatsReadbackData.begin(),
                                        m_clusterStatsReadbackData.begin() + offsetCount);
    m_clusterStats = summarizeClusterOffsets(offsets);
    m_clusterStats.gpu = true;
    m_clusterStatsReadbackPending = false;
    m_clusterStatsReadbackRequested = false;
    m_clusterStatsReadbackFrame = 0;
    m_clusterStatsReferenceValid = false;
    if (m_clusterStats.valid) {
        uint32_t offsetMismatch = 0;
        for (uint32_t cluster = 0; cluster < m_clusterStats.clusters; ++cluster) {
            const uint32_t packed = m_clusterStatsReadbackData[cluster];
            const uint32_t count = unpackClusterCount(packed);
            const uint32_t offset = unpackClusterOffset(packed);
            if (count > 0 && offset != cluster * m_clusterCapacity) {
                ++offsetMismatch;
            }
        }
        const GpuLightClusterData& reference = m_clusterStatsReferenceBuilder.clusterData();
        uint32_t flagMismatch = 0;
        uint32_t flagsChecked = 0;
        if (m_clusterStatsReadbackFlagCount > 0 &&
            m_clusterStatsReadbackFlagOffset + m_clusterStatsReadbackFlagCount <= m_clusterStatsReadbackData.size() &&
            reference.tileFeatureFlags.size() >= m_clusterStatsReadbackFlagCount) {
            flagsChecked = m_clusterStatsReadbackFlagCount;
            for (uint32_t index = 0; index < flagsChecked; ++index) {
                if (m_clusterStatsReadbackData[m_clusterStatsReadbackFlagOffset + index] !=
                    reference.tileFeatureFlags[index]) {
                    ++flagMismatch;
                }
            }
        }
        m_clusterStats.featureFlagsChecked = flagsChecked;
        m_clusterStats.featureFlagMismatch = flagMismatch;
        HBG_LOGI("cluster stats readback: path={} clusters={} active={} max_lights={} offset_mismatch={} "
                 "feature_flags_checked={} feature_flag_mismatch={}",
                 m_clusterStatsReadbackTexturePath ? "gpu_texture" : "gpu_buffer", m_clusterStats.clusters,
                 m_clusterStats.activeClusters, m_clusterStats.maxLights, offsetMismatch, flagsChecked, flagMismatch);
    }
}

bool ForwardRenderer::ensureClusterStatsReadbackTexture(uint16_t width, uint16_t height) {
    if (m_resources == nullptr || width == 0 || height == 0) {
        return false;
    }
    const gfx::Texture* current = m_resources->texture(m_clusterStatsReadbackTexture);
    if (current != nullptr && current->desc().width == width && current->desc().height == height) {
        return true;
    }
    releaseClusterStatsReadbackTexture();
    gfx::TextureDesc desc;
    desc.width = width;
    desc.height = height;
    desc.format = gfx::TextureFormat::R32U;
    desc.flags = BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK | BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    desc.name = "lighting.clusterStatsReadback";
    m_clusterStatsReadbackTexture = m_resources->createTexture(desc);
    if (!m_clusterStatsReadbackTexture.valid()) {
        HBG_LOGE("light list: failed to create cluster stats readback texture ({}x{})", width, height);
        return false;
    }
    return true;
}

void ForwardRenderer::releaseClusterStatsReadbackTexture() {
    if (m_resources != nullptr && m_clusterStatsReadbackTexture.valid()) {
        m_resources->destroyTexture(m_clusterStatsReadbackTexture);
    }
    m_clusterStatsReadbackTexture = {};
}

bool ForwardRenderer::ensureHiZReadbackTexture(const uint16_t width, const uint16_t height) {
    if (m_resources == nullptr || width == 0 || height == 0) {
        return false;
    }
    const gfx::TextureFormat format = selectDepthPyramidFormat();
    const gfx::Texture* current = m_resources->texture(m_hiZReadbackTexture);
    const gfx::Texture* debugCurrent = m_resources->texture(m_hiZDebugTexture);
    if (current != nullptr && current->desc().width == width && current->desc().height == height &&
        current->desc().format == format && debugCurrent != nullptr && debugCurrent->desc().width == width &&
        debugCurrent->desc().height == height && debugCurrent->desc().format == format) {
        return true;
    }

    if (m_hiZReadbackTexture.valid() || m_hiZDebugTexture.valid()) {
        releaseHiZReadbackTexture();
    }

    gfx::TextureDesc desc;
    desc.width = width;
    desc.height = height;
    desc.format = format;
    desc.flags = BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK | BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    desc.name = "ecs.hiZReadback";
    m_hiZReadbackTexture = m_resources->createTexture(desc);
    if (!m_hiZReadbackTexture.valid()) {
        HBG_LOGW("Hi-Z: failed to create {}x{} readback texture", width, height);
        return false;
    }

    gfx::TextureDesc debugDesc = desc;
    debugDesc.flags = BGFX_TEXTURE_BLIT_DST | BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    debugDesc.name = "ecs.hiZDebug";
    m_hiZDebugTexture = m_resources->createTexture(debugDesc);
    if (!m_hiZDebugTexture.valid()) {
        HBG_LOGW("Hi-Z: failed to create {}x{} debug texture", width, height);
    }
    m_hiZReadbackFormat = format;
    m_hiZReadbackComponents = format == gfx::TextureFormat::RG32F ? 2u : 4u;
    m_hiZReadbackWidth = width;
    m_hiZReadbackHeight = height;
    return true;
}

void ForwardRenderer::releaseHiZReadbackTexture() {
    if (m_resources != nullptr && m_hiZReadbackTexture.valid()) {
        m_resources->destroyTexture(m_hiZReadbackTexture);
    }
    if (m_resources != nullptr && m_hiZDebugTexture.valid()) {
        m_resources->destroyTexture(m_hiZDebugTexture);
    }
    m_hiZReadbackTexture = {};
    m_hiZDebugTexture = {};
    m_hiZReadbackWidth = 0;
    m_hiZReadbackHeight = 0;
    m_hiZMaxRecorded = false;
    m_hiZReady = false;
    m_hiZDebugValid = false;
    if (!m_hiZReadbackPending) {
        m_hiZReadbackFrame = 0;
        m_hiZReadbackData.clear();
    }
    m_hiZReadyDepth.clear();
    m_hiZReadbackSnapshot = {};
    m_hiZReadySnapshot = {};
}

void ForwardRenderer::pollHiZReadback() {
    if (!m_hiZReadbackPending || m_frameIndex < m_hiZReadbackFrame) {
        return;
    }
    m_hiZReadbackPending = false;
    m_hiZReadbackFrame = 0;

    const std::size_t texelCount = static_cast<std::size_t>(m_hiZReadbackWidth) * m_hiZReadbackHeight;
    const std::size_t components = m_hiZReadbackComponents;
    if (texelCount == 0 || components == 0 || m_hiZReadbackData.size() < texelCount * components) {
        m_hiZReadbackData.clear();
        return;
    }

    m_hiZReadyDepth.resize(texelCount);
    for (std::size_t index = 0; index < texelCount; ++index) {
        m_hiZReadyDepth[index] = m_hiZReadbackData[index * components];
    }
    const auto maxDepthIt = std::max_element(m_hiZReadyDepth.begin(), m_hiZReadyDepth.end());
    if (maxDepthIt == m_hiZReadyDepth.end() || *maxDepthIt <= 0.0f) {
        if (!m_hiZInvalidDepthLogged) {
            HBG_LOGW("Hi-Z: readback contained no valid depth; occlusion disabled");
            m_hiZInvalidDepthLogged = true;
        }
        m_hiZReadyDepth.clear();
        m_hiZReadbackData.clear();
        return;
    }
    m_hiZInvalidDepthLogged = false;

    EcsOcclusionSnapshot snapshot = m_hiZReadbackSnapshot;
    snapshot.width = m_hiZReadbackWidth;
    snapshot.height = m_hiZReadbackHeight;
    snapshot.sequence = ++m_hiZSequence;
    m_hiZReadySnapshot = snapshot;
    m_hiZReady = true;
    if (m_hiZSequence == 1) {
        const auto [minDepth, maxDepth] = std::minmax_element(m_hiZReadyDepth.begin(), m_hiZReadyDepth.end());
        HBG_LOGI("Hi-Z: GPU max-depth readback active ({}x{}, {} components, depth {}..{})", snapshot.width,
                 snapshot.height, components, minDepth != m_hiZReadyDepth.end() ? *minDepth : 0.0f,
                 maxDepth != m_hiZReadyDepth.end() ? *maxDepth : 0.0f);
    }
}

void ForwardRenderer::releaseProbeCaptureResources() {
    if (m_resources == nullptr) {
        m_probeCapture = {};
        return;
    }
    for (gfx::FrameBufferHandle& frameBuffer : m_probeCapture.frameBuffers) {
        if (frameBuffer.valid()) {
            m_resources->destroyFrameBuffer(frameBuffer);
        }
        frameBuffer = {};
    }
    for (std::array<gfx::FrameBufferHandle, kProbeCaptureMaxMips>& faceMips : m_probeCapture.mipFrameBuffers) {
        for (gfx::FrameBufferHandle& frameBuffer : faceMips) {
            if (frameBuffer.valid()) {
                m_resources->destroyFrameBuffer(frameBuffer);
            }
            frameBuffer = {};
        }
    }
    m_probeCapture.faceMipCount = 1;
    for (gfx::TextureHandle& texture : m_probeCapture.color) {
        if (texture.valid()) {
            m_resources->destroyTexture(texture);
        }
        texture = {};
    }
    for (gfx::TextureHandle& texture : m_probeCapture.readback) {
        if (texture.valid()) {
            m_resources->destroyTexture(texture);
        }
        texture = {};
    }
    if (m_probeCapture.depth.valid()) {
        m_resources->destroyTexture(m_probeCapture.depth);
    }
    m_probeCapture.depth = {};
    m_probeCapture.resolution = 0;
    m_probeCapture.resourcesReady = false;
    m_probeCapture.active = false;
    m_probeCapture.gpuDirect = false;
    m_probeCapture.readbackPending = {};
    m_probeCapture.awaitingBlit = {};
    m_probeCapture.faceReady = {};
    m_probeCapture.shadowedLights = 0;
    m_probeCapture.cookieLights = 0;
    m_probeCapture.cookieBindings.clear();
    m_probeCapture.gpuAtlasPending = false;
    m_probeCapture.gpuAtlasPendingProbe = 0;
    m_probeCapture.gpuAtlasPendingSlot = -1;
    m_probeCapture.gpuAtlasPendingFrame = 0;
}

bool ForwardRenderer::ensureProbeCaptureShadowResources() {
    if (m_probeCaptureShadowReady) {
        return true;
    }
    if (m_resources == nullptr || !shadowsActive()) {
        return false;
    }

    m_probeCaptureShadowManager.shutdown(*m_resources);
    ShadowSettings captureSettings = m_shadowSettings;
    captureSettings.cachedPunctualShadows = false;
    captureSettings.cachedAreaShadows = false;
    if (!m_probeCaptureShadowManager.init(*m_resources, captureSettings)) {
        if (!m_probeCaptureShadowWarningLogged) {
            HBG_LOGW("probes: per-face capture shadow atlas initialization failed; using main shadow bindings");
            m_probeCaptureShadowWarningLogged = true;
        }
        m_probeCaptureShadowManager.shutdown(*m_resources);
        return false;
    }

    createProbeCaptureShadowFramebuffers();
    if (!m_probeCaptureDirectionalShadowFrameBuffer.valid() || !m_probeCapturePunctualShadowFrameBuffer.valid() ||
        !m_probeCaptureAreaShadowFrameBuffer.valid()) {
        if (!m_probeCaptureShadowWarningLogged) {
            HBG_LOGW("probes: per-face capture shadow framebuffer creation failed; using main shadow bindings");
            m_probeCaptureShadowWarningLogged = true;
        }
        releaseProbeCaptureShadowResources();
        return false;
    }

    m_probeCaptureShadowReady = true;
    HBG_LOGI("probes: per-face capture shadow atlases {}x{} / {}x{} (area {}x{})",
             m_probeCaptureShadowManager.directionalAtlasSize(), m_probeCaptureShadowManager.directionalAtlasSize(),
             m_probeCaptureShadowManager.punctualAtlasSize(), m_probeCaptureShadowManager.punctualAtlasSize(),
             m_probeCaptureShadowManager.areaAtlasSize(), m_probeCaptureShadowManager.areaAtlasSize());
    return true;
}

void ForwardRenderer::createProbeCaptureShadowFramebuffers() {
    destroyProbeCaptureShadowFramebuffers();
    if (m_resources == nullptr) {
        return;
    }

    const auto createFrameBuffer = [this](gfx::TextureHandle texture, const char* name) {
        if (!texture.valid()) {
            return gfx::FrameBufferHandle{};
        }
        gfx::FrameBufferKey key;
        key.attachments = {texture};
        return m_resources->createFrameBuffer(key, name);
    };
    m_probeCaptureDirectionalShadowFrameBuffer =
        createFrameBuffer(m_probeCaptureShadowManager.directionalTexture(), "probes.captureShadowDirectional");
    m_probeCapturePunctualShadowFrameBuffer =
        createFrameBuffer(m_probeCaptureShadowManager.punctualTexture(), "probes.captureShadowPunctual");
    m_probeCaptureAreaShadowFrameBuffer =
        createFrameBuffer(m_probeCaptureShadowManager.areaTexture(), "probes.captureShadowArea");
}

void ForwardRenderer::destroyProbeCaptureShadowFramebuffers() {
    if (m_resources != nullptr) {
        for (gfx::FrameBufferHandle* frameBuffer :
             {&m_probeCaptureDirectionalShadowFrameBuffer, &m_probeCapturePunctualShadowFrameBuffer,
              &m_probeCaptureAreaShadowFrameBuffer}) {
            if (frameBuffer->valid()) {
                m_resources->destroyFrameBuffer(*frameBuffer);
            }
            *frameBuffer = {};
        }
    } else {
        m_probeCaptureDirectionalShadowFrameBuffer = {};
        m_probeCapturePunctualShadowFrameBuffer = {};
        m_probeCaptureAreaShadowFrameBuffer = {};
    }
}

void ForwardRenderer::releaseProbeCaptureShadowResources() {
    destroyProbeCaptureShadowFramebuffers();
    if (m_resources != nullptr) {
        m_probeCaptureShadowManager.shutdown(*m_resources);
    }
    m_probeCaptureShadowReady = false;
}

bool ForwardRenderer::ensureProbeCaptureResources(const std::uint16_t resolution) {
    if (m_resources == nullptr || resolution == 0) {
        return false;
    }
    if (m_probeCapture.resourcesReady && m_probeCapture.resolution == resolution) {
        return true;
    }
    releaseProbeCaptureResources();

    gfx::TextureDesc depthDesc;
    depthDesc.width = resolution;
    depthDesc.height = resolution;
    depthDesc.format = gfx::TextureFormat::D24S8;
    depthDesc.depthStencil = true;
    depthDesc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    depthDesc.name = "probes.captureDepth";
    m_probeCapture.depth = m_resources->createTexture(depthDesc);
    if (!m_probeCapture.depth.valid()) {
        HBG_LOGW("probes: failed to create {}x{} realtime capture depth", resolution, resolution);
        releaseProbeCaptureResources();
        return false;
    }

    const uint8_t requestedMipCount = m_probeGpuAtlasSupported ? probeCaptureMipCount(resolution) : 1;
    bool mipChainReady = requestedMipCount > 1;
    for (uint32_t face = 0; face < kProbeCaptureFaceCount; ++face) {
        gfx::TextureDesc colorDesc;
        colorDesc.width = resolution;
        colorDesc.height = resolution;
        colorDesc.mipCount = requestedMipCount;
        colorDesc.format = gfx::TextureFormat::RGBA32F;
        colorDesc.renderTarget = true;
        colorDesc.flags = BGFX_SAMPLER_UVW_CLAMP;
        colorDesc.name = "probes.captureColor" + std::to_string(face);
        m_probeCapture.color[face] = m_resources->createTexture(colorDesc);

        if (!m_probeGpuAtlasSupported) {
            gfx::TextureDesc readbackDesc;
            readbackDesc.width = resolution;
            readbackDesc.height = resolution;
            readbackDesc.format = gfx::TextureFormat::RGBA32F;
            readbackDesc.flags = BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK | BGFX_SAMPLER_UVW_CLAMP;
            readbackDesc.name = "probes.captureReadback" + std::to_string(face);
            m_probeCapture.readback[face] = m_resources->createTexture(readbackDesc);
        }

        if (!m_probeCapture.color[face].valid() ||
            (!m_probeGpuAtlasSupported && !m_probeCapture.readback[face].valid())) {
            HBG_LOGW("probes: failed to create realtime capture target for face {}", face);
            releaseProbeCaptureResources();
            return false;
        }

        gfx::FrameBufferKey key;
        key.attachments = {m_probeCapture.color[face], m_probeCapture.depth};
        m_probeCapture.frameBuffers[face] =
            m_resources->createFrameBuffer(key, "probes.captureFramebuffer" + std::to_string(face));
        if (!m_probeCapture.frameBuffers[face].valid()) {
            HBG_LOGW("probes: failed to create realtime capture framebuffer for face {}", face);
            releaseProbeCaptureResources();
            return false;
        }

        if (!mipChainReady) {
            continue;
        }
        for (uint32_t mip = 1; mip < requestedMipCount; ++mip) {
            gfx::FrameBufferKey mipKey;
            mipKey.attachments = {m_probeCapture.color[face]};
            mipKey.mips = {static_cast<uint16_t>(mip)};
            m_probeCapture.mipFrameBuffers[face][mip] = m_resources->createFrameBuffer(
                mipKey, "probes.captureMip" + std::to_string(face) + "_" + std::to_string(mip));
            if (!m_probeCapture.mipFrameBuffers[face][mip].valid()) {
                HBG_LOGW("probes: failed to create source mip target for face {} mip {}", face, mip);
                mipChainReady = false;
                break;
            }
        }
    }

    if (!mipChainReady && requestedMipCount > 1) {
        for (std::array<gfx::FrameBufferHandle, kProbeCaptureMaxMips>& faceMips : m_probeCapture.mipFrameBuffers) {
            for (gfx::FrameBufferHandle& frameBuffer : faceMips) {
                if (frameBuffer.valid()) {
                    m_resources->destroyFrameBuffer(frameBuffer);
                }
                frameBuffer = {};
            }
        }
        HBG_LOGW("probes: GPU source mip chain unavailable; using mip 0 for probe convolution");
    }

    m_probeCapture.faceMipCount = mipChainReady ? requestedMipCount : 1;
    m_probeCapture.resolution = resolution;
    m_probeCapture.resourcesReady = true;
    HBG_LOGD("probes: capture source mips={} at {}x{}", m_probeCapture.faceMipCount, resolution, resolution);
    return true;
}

const ShadowManager& ForwardRenderer::activeForwardShadowManager() const {
    return m_forwardShadowManagerOverride != nullptr ? *m_forwardShadowManagerOverride : m_shadowManager;
}

void ForwardRenderer::applyProbeCaptureShadowUniforms() {
    const ShadowManager& shadows = m_probeCaptureShadowManager;
    const Vec4 previous = m_passUniforms.shadowParams;
    if (!shadows.requests().empty()) {
        const ShadowRequest& primary = shadows.requests().front();
        m_passUniforms.shadowMatrix = primary.worldToShadow;
        m_passUniforms.shadowViewProj = primary.viewProj;
        m_passUniforms.shadowCascadeSplits = shadows.cascadeSplits();
        m_passUniforms.shadowParams = Vec4(1.0f, previous.y, shadows.directionalRequestCount() > 0 ? 1.0f : 0.0f,
                                           static_cast<float>(shadows.directionalRequestCount()));
    } else {
        m_passUniforms.shadowMatrix = Mat4::identity();
        m_passUniforms.shadowViewProj = Mat4::identity();
        m_passUniforms.shadowCascadeSplits = Vec4(0.0f, 0.0f, 0.0f, 0.0f);
        m_passUniforms.shadowParams = Vec4(0.0f, previous.y, 0.0f, 0.0f);
    }
    m_passUniforms.lightCounts.w = static_cast<float>(m_probeCaptureLightBuilder.data().shadowedCount);
    m_passUniforms.lightListParams2.w = shadows.areaRequestCount() > 0 ? 1.0f : 0.0f;
}

void ForwardRenderer::renderProbeCaptureShadowPasses(gfx::Encoder& encoder, const RenderScene& scene, uint32_t face) {
    if (!m_probeCaptureShadowReady || !m_probeCaptureShadowManager.valid()) {
        return;
    }
    const std::vector<ShadowRequest>& requests = m_probeCaptureShadowManager.requests();
    const uint32_t faceSlotSize = static_cast<uint32_t>(kMaxShadowRequests);
    const uint32_t drawnBefore = m_shadowDrawnItems;
    for (uint32_t index = 0; index < requests.size(); ++index) {
        const ShadowRequest& request = requests[index];
        gfx::FrameBufferHandle frameBuffer;
        if (request.atlas == ShadowAtlasType::Directional) {
            frameBuffer = m_probeCaptureDirectionalShadowFrameBuffer;
        } else if (request.atlas == ShadowAtlasType::Punctual) {
            frameBuffer = m_probeCapturePunctualShadowFrameBuffer;
        } else {
            frameBuffer = m_probeCaptureAreaShadowFrameBuffer;
        }
        if (!frameBuffer.valid()) {
            continue;
        }
        const bgfx::ViewId view = static_cast<bgfx::ViewId>(kProbeCaptureShadowViewBase + face * faceSlotSize + index);
        renderShadowPass(encoder, view, frameBuffer, scene, index, &m_probeCaptureShadowManager);
    }
    HBG_LOGD("probes: capture face {} shadow requests={} drawn={}", face, requests.size(),
             m_shadowDrawnItems - drawnBefore);
}

void ForwardRenderer::requestProbeCaptureRetry(std::size_t probeIndex) {
    if (ReflectionProbeRuntimeState* state = m_probeManager.runtimeState(probeIndex); state != nullptr) {
        const ReflectionProbe* probe = m_probeManager.descriptor(probeIndex);
        if (probe != nullptr && probe->realtimeMode == ReflectionProbeRealtimeMode::OnEnable) {
            state->wasRenderedAfterOnEnable = false;
        } else if (probe != nullptr && probe->realtimeMode == ReflectionProbeRealtimeMode::OnDemand) {
            state->wasRenderedSinceLastOnDemandRequest = false;
        }
        state->hasPendingRenderRequest = true;
        state->remainingSteps = 0;
    }
    m_probeCapture.active = false;
    m_probeCapture.gpuDirect = false;
    m_probeCapture.readbackPending = {};
    m_probeCapture.awaitingBlit = {};
    m_probeCapture.faceReady = {};
}

void ForwardRenderer::fallbackProbeCaptureToCpu(std::size_t probeIndex, const char* reason) {
    if (!m_probeGpuAtlasFailureLogged) {
        HBG_LOGW("probes: {}", reason);
        m_probeGpuAtlasFailureLogged = true;
    }
    m_probeGpuAtlasSupported = false;
    m_probeManager.setGpuAtlasEnabled(false);
    releaseProbeCaptureResources();
    requestProbeCaptureRetry(probeIndex);
}

void ForwardRenderer::tryStartProbeCapture() {
    if (m_resources == nullptr || m_probeCapture.active || m_probeCapture.gpuAtlasPending ||
        m_probeCapture.warningLogged || !m_frameSettings.isEnabled(FrameSettingsField::ReflectionProbe)) {
        return;
    }

    const std::size_t probeCount = m_probeManager.loadedCount();
    for (std::size_t offset = 0; offset < probeCount; ++offset) {
        const std::size_t index = (m_probeCaptureCursor + offset) % probeCount;
        const ReflectionProbe* probe = m_probeManager.descriptor(index);
        ReflectionProbeRuntimeState* state = m_probeManager.runtimeState(index);
        if (probe == nullptr || state == nullptr || !probeRequiresRealtimeUpdate(*probe, *state) ||
            probeVisibility(*probe, m_cameraPosition) <= 0.0f) {
            continue;
        }

        const bool gpuDirect = m_probeGpuAtlasSupported;
        if (gpuDirect && m_probeManager.activeSlotForProbe(index) < 0) {
            continue;
        }

        probeSetIsRendered(*probe, *state);
        const ReflectionProbeRenderSteps steps = probeNextRenderSteps(*probe, *state, m_frameIndex);
        if ((steps & static_cast<ReflectionProbeRenderSteps>(kReflectionProbeAllCubeFaces)) == 0) {
            continue;
        }

        const uint32_t requestedResolution = probe->cubeResolution;
        const uint32_t resolution = std::min(requestedResolution, kProbeCaptureMaxResolution);
        if (resolution == 0 || !ensureProbeCaptureResources(static_cast<std::uint16_t>(resolution))) {
            m_probeCapture.warningLogged = true;
            return;
        }
        ensureProbeCaptureShadowResources();
        if (resolution != requestedResolution && !m_probeCapture.clampWarningLogged) {
            HBG_LOGW("probes: realtime capture of '{}' clamped from {} to {} for {} capture", probe->name,
                     requestedResolution, resolution, gpuDirect ? "GPU" : "CPU readback");
            m_probeCapture.clampWarningLogged = true;
        }

        if (gpuDirect) {
            std::string prepareError;
            if (!m_probeManager.prepareGpuRealtimeProbe(*m_resources, index, resolution, &prepareError)) {
                HBG_LOGW("probes: GPU direct capture prepare failed for '{}': {}; falling back to CPU", probe->name,
                         prepareError);
                fallbackProbeCaptureToCpu(index, "GPU direct capture prepare failed");
                return;
            }
            if (m_probeManager.activeSlotForProbe(index) < 0) {
                requestProbeCaptureRetry(index);
                return;
            }
            for (asset::ImageAsset& face : m_probeCapture.faces) {
                face = {};
            }
        }

        m_probeCapture.active = true;
        m_probeCapture.probeIndex = index;
        m_probeCaptureCursor = (index + 1u) % probeCount;
        m_probeCapture.remainingSteps = kReflectionProbeAllCubeFaces;
        m_probeCapture.readbackPending = {};
        m_probeCapture.awaitingBlit = {};
        m_probeCapture.faceReady = {};
        m_probeCapture.readbackFrames = {};
        m_probeCapture.shadowedLights = 0;
        m_probeCapture.cookieLights = 0;
        m_probeCapture.cookieBindings.clear();
        m_probeCapture.gpuDirect = gpuDirect;
        state->remainingSteps = kReflectionProbeAllCubeFaces;
        if (m_frameIndex == 0) {
            HBG_LOGI("probes: realtime capture started for '{}' at {}x{} ({})", probe->name, resolution, resolution,
                     gpuDirect ? "GPU direct" : "CPU readback");
        }
        return;
    }
}

void ForwardRenderer::finalizeProbeGpuAtlas() {
    if (!m_probeCapture.gpuAtlasPending || m_frameIndex <= m_probeCapture.gpuAtlasPendingFrame) {
        return;
    }
    const std::size_t probeIndex = m_probeCapture.gpuAtlasPendingProbe;
    const int slot = m_probeCapture.gpuAtlasPendingSlot;
    m_probeCapture.gpuAtlasPending = false;
    m_probeCapture.gpuAtlasPendingProbe = 0;
    m_probeCapture.gpuAtlasPendingSlot = -1;
    if (slot < 0 || m_probeManager.activeSlotForProbe(probeIndex) != slot) {
        return;
    }
    if (m_probeManager.markGpuAtlasReady(static_cast<std::size_t>(slot), probeIndex)) {
        HBG_LOGD("probes: GPU octahedral atlas ready for '{}' in slot {}",
                 m_probeManager.descriptor(probeIndex) != nullptr ? m_probeManager.descriptor(probeIndex)->name.c_str()
                                                                  : "<unknown>",
                 slot);
    }
}

bool ForwardRenderer::runProbeAtlasConvolve(gfx::Encoder& encoder, const std::size_t probeIndex) {
    if (!m_probeGpuAtlasSupported || m_resources == nullptr || !m_probeCapture.resourcesReady) {
        return false;
    }
    const int slot = m_probeManager.activeSlotForProbe(probeIndex);
    const gfx::TextureHandle atlas = m_probeManager.textureArray();
    const std::uint32_t sourceResolution = m_probeCapture.resolution;
    if (slot < 0 || !atlas.valid() || sourceResolution == 0 || m_probeManager.arrayMipCount() == 0) {
        return false;
    }
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::ProbeConvolve, 0, 0});
    if (!program.valid()) {
        return false;
    }

    std::uint8_t layer = 0;
    std::uint32_t atlasOffsetIndex = 0;
    if (!m_probeManager.atlasRegionForProbe(probeIndex, &layer, &atlasOffsetIndex)) {
        return false;
    }
    const std::uint32_t arrayHeight = m_probeManager.arrayHeight();
    const std::uint32_t arrayWidth = m_probeManager.arrayWidth();
    encoder.setViewName(kProbeAtlasConvolveView, "probes.atlasConvolve");
    encoder.setViewRect(kProbeAtlasConvolveView, 0, 0, static_cast<uint16_t>(arrayWidth),
                        static_cast<uint16_t>(arrayHeight));
    for (std::uint32_t mip = 0; mip < m_probeManager.arrayMipCount(); ++mip) {
        const std::uint32_t size = std::max(1u, arrayHeight >> mip);
        const std::uint32_t padding = m_probeManager.atlasPaddingForMip(mip);
        const std::uint32_t contentSize = std::max(1u, size - padding);
        const Vec4 params(static_cast<float>(size), static_cast<float>(contentSize), static_cast<float>(padding),
                          static_cast<float>(mip));
        const std::uint32_t atlasX = atlasOffsetIndex * size;
        const Vec4 params2(static_cast<float>(layer), static_cast<float>(sourceResolution),
                           static_cast<float>(m_probeCapture.faceMipCount), static_cast<float>(atlasX));
        encoder.setUniform(m_probeConvolveParams, &params, 1);
        encoder.setUniform(m_probeConvolveParams2, &params2, 1);
        for (std::size_t face = 0; face < m_probeCapture.color.size(); ++face) {
            encoder.setTexture(static_cast<std::uint8_t>(face), m_probeCaptureSamplers[face],
                               m_probeCapture.color[face], BGFX_SAMPLER_UVW_CLAMP);
        }
        encoder.setImage(6, atlas, static_cast<std::uint8_t>(mip), bgfx::Access::Write, gfx::TextureFormat::RGBA32F);
        const std::uint32_t groups = (size + 7u) / 8u;
        encoder.dispatch(kProbeAtlasConvolveView, program, groups, groups, 1);
    }
    return true;
}

void ForwardRenderer::pollProbeCaptureReadback() {
    finalizeProbeGpuAtlas();
    if (!m_probeCapture.active || !m_probeCapture.resourcesReady || m_resources == nullptr) {
        return;
    }

    bool allReady = true;
    if (m_probeCapture.gpuDirect) {
        for (const bool ready : m_probeCapture.faceReady) {
            allReady = allReady && ready;
        }
    } else {
        const bool originBottomLeft = bgfx::getCaps() != nullptr && bgfx::getCaps()->originBottomLeft;
        for (uint32_t face = 0; face < kProbeCaptureFaceCount; ++face) {
            if (m_probeCapture.faceReady[face]) {
                continue;
            }
            if (m_probeCapture.readbackPending[face]) {
                if (m_frameIndex < m_probeCapture.readbackFrames[face]) {
                    allReady = false;
                    continue;
                }
                m_probeCapture.readbackPending[face] = false;
                if (originBottomLeft) {
                    asset::ImageAsset& image = m_probeCapture.faces[face];
                    const std::size_t rowBytes = static_cast<std::size_t>(image.width) * 16u;
                    std::vector<uint8_t> row(rowBytes);
                    for (uint32_t y = 0; y < image.height / 2u; ++y) {
                        uint8_t* top = image.pixels.data() + static_cast<std::size_t>(y) * rowBytes;
                        uint8_t* bottom =
                            image.pixels.data() + static_cast<std::size_t>(image.height - 1u - y) * rowBytes;
                        std::memcpy(row.data(), top, rowBytes);
                        std::memcpy(top, bottom, rowBytes);
                        std::memcpy(bottom, row.data(), rowBytes);
                    }
                }
                m_probeCapture.faceReady[face] = true;
            }
            if (!m_probeCapture.faceReady[face]) {
                allReady = false;
            }
        }
    }

    if (!allReady) {
        return;
    }

    const std::size_t probeIndex = m_probeCapture.probeIndex;
    const ReflectionProbe* probe = m_probeManager.descriptor(probeIndex);
    if (m_probeCapture.gpuDirect) {
        if (probe == nullptr) {
            m_probeCapture.active = false;
            m_probeCapture.gpuDirect = false;
            m_probeCapture.readbackPending = {};
            m_probeCapture.awaitingBlit = {};
            m_probeCapture.faceReady = {};
            return;
        }
        const int slot = m_probeManager.activeSlotForProbe(probeIndex);
        if (slot < 0) {
            HBG_LOGD("probes: GPU direct capture for '{}' lost its active slot; retrying", probe->name);
            requestProbeCaptureRetry(probeIndex);
            return;
        }
        gfx::Encoder gpuEncoder(*m_resources);
        if (!runProbeAtlasConvolve(gpuEncoder, probeIndex)) {
            fallbackProbeCaptureToCpu(probeIndex, "GPU direct probe convolution failed; falling back to CPU");
            return;
        }
        std::string finishError;
        if (!m_probeManager.finishGpuRealtimeProbe(probeIndex, &finishError)) {
            HBG_LOGW("probes: GPU direct capture upload failed for '{}': {}", probe->name, finishError);
            requestProbeCaptureRetry(probeIndex);
            return;
        }

        m_probeCapture.gpuAtlasPending = true;
        m_probeCapture.gpuAtlasPendingProbe = probeIndex;
        m_probeCapture.gpuAtlasPendingSlot = slot;
        m_probeCapture.gpuAtlasPendingFrame = m_frameIndex;
        if (m_probeCapture.completionLogged) {
            HBG_LOGD("probes: realtime capture completed for '{}' at {}x{} (GPU direct)", probe->name,
                     m_probeCapture.resolution, m_probeCapture.resolution);
        } else {
            HBG_LOGI("probes: realtime capture completed for '{}' at {}x{} (GPU direct)", probe->name,
                     m_probeCapture.resolution, m_probeCapture.resolution);
            m_probeCapture.completionLogged = true;
        }
        HBG_LOGD("probes: GPU octahedral atlas queued for '{}' in slot {}", probe->name, slot);

        m_probeCapture.active = false;
        m_probeCapture.gpuDirect = false;
        m_probeCapture.readbackPending = {};
        m_probeCapture.awaitingBlit = {};
        m_probeCapture.faceReady = {};
        return;
    }

    std::string error;
    if (!m_probeManager.updateRealtimeProbe(*m_resources, probeIndex, m_probeCapture.faces, &error)) {
        HBG_LOGW("probes: realtime capture upload failed: {}", error);
        requestProbeCaptureRetry(probeIndex);
    } else if (probe != nullptr) {
        if (m_probeCapture.completionLogged) {
            HBG_LOGD("probes: realtime capture completed for '{}' at {}x{}", probe->name, m_probeCapture.resolution,
                     m_probeCapture.resolution);
        } else {
            HBG_LOGI("probes: realtime capture completed for '{}' at {}x{}", probe->name, m_probeCapture.resolution,
                     m_probeCapture.resolution);
            m_probeCapture.completionLogged = true;
        }
    }

    m_probeCapture.active = false;
    m_probeCapture.gpuDirect = false;
    m_probeCapture.readbackPending = {};
    m_probeCapture.awaitingBlit = {};
    m_probeCapture.faceReady = {};
}

void ForwardRenderer::renderProbeCaptureFaceMips(gfx::Encoder& encoder, const std::uint32_t face) {
    if (m_probeCapture.faceMipCount <= 1 || face >= kProbeCaptureFaceCount || !m_probeCapture.color[face].valid() ||
        !m_fullscreenVertexBuffer.valid() || !m_probeMipParams.valid()) {
        return;
    }
    const gfx::ProgramHandle program =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::ProbeDownsample, 0, 0});
    if (!program.valid()) {
        m_probeCapture.faceMipCount = 1;
        HBG_LOGW("probes: source mip downsample program unavailable; using mip 0 for convolution");
        return;
    }

    for (uint32_t mip = 1; mip < m_probeCapture.faceMipCount; ++mip) {
        const uint32_t sourceSizeValue = m_probeCapture.resolution >> (mip - 1);
        const uint16_t sourceSize = static_cast<uint16_t>(sourceSizeValue > 0 ? sourceSizeValue : 1);
        const uint32_t targetSizeValue = m_probeCapture.resolution >> mip;
        const uint16_t targetSize = static_cast<uint16_t>(targetSizeValue > 0 ? targetSizeValue : 1);
        const gfx::FrameBufferHandle target = m_probeCapture.mipFrameBuffers[face][mip];
        if (!target.valid()) {
            continue;
        }

        const bgfx::ViewId view =
            static_cast<bgfx::ViewId>(kProbeCaptureMipViewBase + face * kProbeCaptureMaxMips + mip);
        encoder.setViewName(view, "probes.captureMip");
        encoder.setViewRect(view, 0, 0, targetSize, targetSize);
        encoder.setViewFrameBuffer(view, target);
        encoder.setViewClear(view, BGFX_CLEAR_NONE, 0, 1.0f, 0);
        encoder.setState(gfx::state::kNoDepth);
        const Vec4 params(1.0f / static_cast<float>(sourceSize), 1.0f / static_cast<float>(sourceSize), 0.0f, 0.0f);
        encoder.setUniform(m_probeMipParams, &params, 1);
        encoder.setTextureMip(0, m_probeCaptureSamplers[0], m_probeCapture.color[face], static_cast<uint8_t>(mip - 1),
                              1, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
        encoder.submit(view, program);
    }
}

void ForwardRenderer::renderProbeCaptureFaces(gfx::Encoder& encoder, const RenderScene& scene) {
    if (!m_probeCapture.active || !m_probeCapture.resourcesReady || m_resources == nullptr) {
        return;
    }
    const ReflectionProbe* probe = m_probeManager.descriptor(m_probeCapture.probeIndex);
    if (probe == nullptr) {
        m_probeCapture.active = false;
        return;
    }
    m_probeCapture.cookieBindings.erase(std::remove_if(m_probeCapture.cookieBindings.begin(),
                                                       m_probeCapture.cookieBindings.end(),
                                                       [this](const ProbeCaptureState::CookieBinding& entry) {
                                                           return entry.frameIndex != m_frameIndex;
                                                       }),
                                        m_probeCapture.cookieBindings.end());
    const bool hasAwaitingBlit = std::any_of(m_probeCapture.awaitingBlit.begin(), m_probeCapture.awaitingBlit.end(),
                                             [](bool pending) { return pending; });
    if (m_probeCapture.remainingSteps == 0 && !hasAwaitingBlit) {
        return;
    }

    const std::uint16_t resolution = m_probeCapture.resolution;
    const bool homogeneousDepth = bgfx::getCaps() != nullptr && bgfx::getCaps()->homogeneousDepth;
    const ViewState previousViewState = m_viewState;
    const gfx::generated::GlobalUniforms previousGlobalUniforms = m_globalUniforms;
    const gfx::generated::PassUniforms previousPassUniforms = m_passUniforms;
    const gfx::generated::ClusterUniforms previousClusterUniforms = m_clusterUniforms;
    const bool previousDepthPrepass = m_depthPrepassActive;
    const gfx::TextureHandle environment = m_skyManager.valid() ? m_skyManager.texture() : m_environmentFallback;
    const uint32_t clearColor = packClearColor(m_ambientColor);

    for (uint32_t face = 0; face < kProbeCaptureFaceCount; ++face) {
        if (!m_probeCapture.awaitingBlit[face]) {
            continue;
        }
        asset::ImageAsset& image = m_probeCapture.faces[face];
        image.name = probe->name + "_face_" + std::to_string(face);
        image.width = resolution;
        image.height = resolution;
        image.format = gfx::TextureFormat::RGBA32F;
        image.pixels.resize(static_cast<std::size_t>(resolution) * resolution * 16u);

        const bgfx::ViewId blitView = static_cast<bgfx::ViewId>(kProbeCaptureBlitViewBase + face);
        bgfx::blit(
            blitView,
            {.handle = m_resources->native(m_probeCapture.readback[face]), .width = resolution, .height = resolution},
            {.handle = m_resources->native(m_probeCapture.color[face]), .width = resolution, .height = resolution});
        bgfx::touch(blitView);
        m_probeCapture.readbackFrames[face] = bgfx::read(
            {.handle = m_resources->native(m_probeCapture.readback[face]), .width = resolution, .height = resolution},
            image.pixels.data());
        m_probeCapture.awaitingBlit[face] = false;
        m_probeCapture.readbackPending[face] = m_probeCapture.readbackFrames[face] != 0;
        m_probeCapture.faceReady[face] = false;
        if (!m_probeCapture.readbackPending[face] && !m_probeCapture.warningLogged) {
            HBG_LOGW("probes: realtime capture readback failed for face {}", face);
            m_probeCapture.warningLogged = true;
            m_probeCapture.active = false;
        }
    }

    const bool timeSliced = probe->timeSlicing;
    for (uint32_t face = 0; face < kProbeCaptureFaceCount; ++face) {
        const ReflectionProbeRenderSteps step = static_cast<ReflectionProbeRenderSteps>(1u << face);
        if ((m_probeCapture.remainingSteps & step) == 0) {
            continue;
        }

        Camera captureCamera;
        captureCamera.name = "probe_capture_face_" + std::to_string(face);
        captureCamera.world = inverse(reflectionProbeFaceView(probe->position, face));
        captureCamera.yfov = 1.57079632679f;
        captureCamera.aspect = 1.0f;
        captureCamera.nearClip = std::max(m_camera.nearClip, 0.01f);
        captureCamera.farClip = std::max(m_camera.farClip, 100.0f);

        m_viewState = ViewState{};
        m_viewState.update(captureCamera, resolution, resolution, 1.0f, false, homogeneousDepth);
        m_depthPrepassActive = false;
        updateGlobalUniforms();

        DrawListDesc captureDesc;
        captureDesc.passTags = kForwardPassMask;
        captureDesc.sortingCriteria = kOpaqueSortingCriteria;
        if (m_frameSettings.isEnabled(FrameSettingsField::OpaqueObjects)) {
            captureDesc.queueRange = kRenderQueueRangeAllOpaque;
            if (m_ecsDrawSource != nullptr) {
                m_probeCaptureOpaqueDrawList.buildFromSource(*m_ecsDrawSource, m_viewState, captureDesc);
            } else {
                m_probeCaptureOpaqueDrawList.build(scene, m_viewState, captureDesc);
            }
        } else {
            m_probeCaptureOpaqueDrawList.clear();
        }

        if (m_frameSettings.isEnabled(FrameSettingsField::TransparentObjects)) {
            captureDesc.queueRange = kRenderQueueRangeAllTransparentWithLowRes;
            captureDesc.sortingCriteria = kTransparentSortingCriteria;
            if (m_ecsDrawSource != nullptr) {
                m_probeCaptureTransparentDrawList.buildFromSource(*m_ecsDrawSource, m_viewState, captureDesc);
            } else {
                m_probeCaptureTransparentDrawList.build(scene, m_viewState, captureDesc);
            }
        } else {
            m_probeCaptureTransparentDrawList.clear();
        }

        m_probeCaptureLightBuilder.build(scene, m_viewState.cameraPosition(), m_viewState.cameraForward(),
                                         captureCamera.farClip, false, false, &m_shadowSettings, m_lightListCapacity,
                                         m_pipelineSettings.supportLightLayers, &m_viewState.constants().frustumPlanes);
        const bool useCaptureShadows = m_probeCaptureShadowReady && shadowsActive();
        const bool copyMainShadows =
            !useCaptureShadows && m_shadowManager.valid() && m_shadowManager.shadowedLightCount() > 0;
        m_probeCaptureLightBuilder.copyShadowAndCookieBindingsFrom(m_lightBuilder, copyMainShadows);
        if (useCaptureShadows) {
            m_probeCaptureShadowManager.update(scene, m_viewState.constants(), captureCamera,
                                               m_probeCaptureLightBuilder);
        }

        bool cookieAtlasDirty = false;
        uint32_t cookieLightCount = 0;
        const std::vector<const Light*>& captureLights = m_probeCaptureLightBuilder.selectedLights();
        for (uint32_t lightIndex = 0; lightIndex < captureLights.size(); ++lightIndex) {
            const Light* light = captureLights[lightIndex];
            if (light == nullptr || light->cookieMode == LightCookieMode::None) {
                continue;
            }
            const uint32_t cookieTexel = lightIndex * kGpuLightTexels + 7;
            if (m_probeCaptureLightBuilder.data().texels[cookieTexel].z > 0.0f) {
                ++cookieLightCount;
                continue;
            }
            const auto binding =
                std::find_if(m_probeCapture.cookieBindings.begin(), m_probeCapture.cookieBindings.end(),
                             [light, frameIndex = m_frameIndex](const ProbeCaptureState::CookieBinding& entry) {
                                 return entry.light == light && entry.frameIndex == frameIndex;
                             });
            if (binding != m_probeCapture.cookieBindings.end()) {
                m_probeCaptureLightBuilder.setCookieAtlas(lightIndex, binding->tileIndex, binding->scaleOffset);
                ++cookieLightCount;
                continue;
            }
            uint32_t tileIndex = 0;
            Vec4 scaleOffset;
            if (m_cookieAtlas.allocate(*light, &tileIndex, &scaleOffset)) {
                m_probeCaptureLightBuilder.setCookieAtlas(lightIndex, tileIndex, scaleOffset);
                m_probeCapture.cookieBindings.push_back(
                    ProbeCaptureState::CookieBinding{light, tileIndex, m_frameIndex, scaleOffset});
                cookieAtlasDirty = true;
                ++cookieLightCount;
            }
        }
        if (cookieAtlasDirty) {
            uploadCookieAtlas();
        }
        m_probeCapture.shadowedLights = m_probeCaptureLightBuilder.data().shadowedCount;
        m_probeCapture.cookieLights = cookieLightCount;

        const GpuLightData& captureLightData = m_probeCaptureLightBuilder.data();
        uploadLightData(captureLightData);
        m_passUniforms.lightDirection = Vec4(captureLightData.primaryDirection.x, captureLightData.primaryDirection.y,
                                             captureLightData.primaryDirection.z, captureLightData.primaryIntensity);
        m_passUniforms.lightColor = Vec4(captureLightData.primaryColor.x, captureLightData.primaryColor.y,
                                         captureLightData.primaryColor.z, 0.0f);
        m_passUniforms.lightCounts = Vec4(
            static_cast<float>(captureLightData.lightCount), static_cast<float>(captureLightData.directionalCount),
            static_cast<float>(captureLightData.punctualCount), static_cast<float>(captureLightData.shadowedCount));
        m_passUniforms.lightListParams.w = 0.0f;
        m_passUniforms.lightListParams2.z = 0.0f;
        m_clusterUniforms.depthParams.w = 0.0f;
        if (useCaptureShadows) {
            renderProbeCaptureShadowPasses(encoder, scene, face);
            applyProbeCaptureShadowUniforms();
        }
        HBG_LOGD("probes: capture face {} culling opaque={} transparent={} lights={} shadowed={} cookies={} "
                 "shadowRequests={}",
                 face, m_probeCaptureOpaqueDrawList.size(), m_probeCaptureTransparentDrawList.size(),
                 captureLightData.lightCount, captureLightData.shadowedCount, cookieLightCount,
                 useCaptureShadows ? m_probeCaptureShadowManager.requests().size() : 0);

        const bgfx::ViewId view = static_cast<bgfx::ViewId>(kProbeCaptureViewBase + face);
        encoder.setViewRect(view, 0, 0, resolution, resolution);
        encoder.setViewFrameBuffer(view, m_probeCapture.frameBuffers[face]);
        encoder.setViewTransform(view, m_viewState.constants().view.data(), m_viewState.constants().proj.data());
        encoder.setViewClear(view, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, clearColor, 1.0f, 0);
        m_forwardShadowManagerOverride = useCaptureShadows ? &m_probeCaptureShadowManager : nullptr;
        if (m_skyManager.valid()) {
            renderSkyPass(encoder, view, m_probeCapture.frameBuffers[face], environment);
        }
        renderForwardPass(encoder, view, m_probeCapture.frameBuffers[face], scene, false, false, {},
                          &m_probeCaptureOpaqueDrawList);
        renderForwardPass(encoder, view, m_probeCapture.frameBuffers[face], scene, true, false, {},
                          &m_probeCaptureTransparentDrawList);
        m_forwardShadowManagerOverride = nullptr;
        encoder.touch(view);
        renderProbeCaptureFaceMips(encoder, face);
        if (m_probeCapture.gpuDirect) {
            m_probeCapture.faceReady[face] = true;
        } else {
            m_probeCapture.awaitingBlit[face] = true;
        }

        m_probeCapture.remainingSteps &= static_cast<ReflectionProbeRenderSteps>(~step);
        if (timeSliced) {
            break;
        }
    }

    m_forwardShadowManagerOverride = nullptr;
    m_viewState = previousViewState;
    m_globalUniforms = previousGlobalUniforms;
    m_passUniforms = previousPassUniforms;
    m_clusterUniforms = previousClusterUniforms;
    m_depthPrepassActive = previousDepthPrepass;
    uploadLightData();
}

void ForwardRenderer::submitHiZReadback() {
    if (!m_ecsOcclusionEnabled || m_ecsDrawSource == nullptr || !m_hiZMaxRecorded || m_hiZReadbackPending ||
        !m_hiZReadbackTexture.valid() || m_resources == nullptr || m_hiZReadbackWidth == 0 ||
        m_hiZReadbackHeight == 0) {
        return;
    }
    m_hiZMaxRecorded = false;

    const std::size_t texelCount = static_cast<std::size_t>(m_hiZReadbackWidth) * m_hiZReadbackHeight;
    m_hiZReadbackData.resize(texelCount * m_hiZReadbackComponents);
    m_hiZReadbackSnapshot = {};
    m_hiZReadbackSnapshot.viewProjection = m_viewState.constants().viewProj;
    m_hiZReadbackSnapshot.nearPlane = m_camera.nearClip;
    m_hiZReadbackSnapshot.width = m_hiZReadbackWidth;
    m_hiZReadbackSnapshot.height = m_hiZReadbackHeight;
    m_hiZReadbackSnapshot.orthographic = m_camera.projection == Camera::Projection::Orthographic;
    m_hiZReadbackSnapshot.homogeneousDepth = bgfx::getCaps() != nullptr && bgfx::getCaps()->homogeneousDepth;
    m_hiZReadbackSnapshot.originBottomLeft = bgfx::getCaps() != nullptr && bgfx::getCaps()->originBottomLeft;

    m_hiZReadbackFrame = bgfx::read({.handle = m_resources->native(m_hiZReadbackTexture),
                                     .width = m_hiZReadbackWidth,
                                     .height = m_hiZReadbackHeight},
                                    m_hiZReadbackData.data());
    m_hiZReadbackPending = m_hiZReadbackFrame != 0;
    if (!m_hiZReadbackPending) {
        m_hiZReadbackData.clear();
    }
}

void ForwardRenderer::renderDepthPyramidMax(gfx::Encoder& encoder, const bgfx::ViewId view,
                                            const gfx::FrameBufferHandle frameBuffer, const gfx::TextureHandle source,
                                            const uint16_t sourceWidth, const uint16_t sourceHeight,
                                            const uint16_t width, const uint16_t height) {
    const gfx::ProgramHandle program =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DepthPyramidMaxDownsample, 0, 0});
    if (!program.valid() || !m_fullscreenVertexBuffer.valid() || !source.valid() || sourceWidth == 0 ||
        sourceHeight == 0) {
        return;
    }

    m_prepassUniforms = {};
    m_prepassUniforms.depthPyramidParams =
        Vec4(1.0f / static_cast<float>(sourceWidth), 1.0f / static_cast<float>(sourceHeight), static_cast<float>(width),
             static_cast<float>(height));
    encoder.setViewRect(view, 0, 0, width, height);
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setState(gfx::state::kNoDepth);
    m_prepassBinder.upload(m_prepassUniforms);
    encoder.setTexture(0, m_depthSourceSampler, source, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::addHiZPasses(RenderGraph& graph, const RenderGraphTextureHandle depth, const uint16_t width,
                                   const uint16_t height) {
    const bool debugRequested = m_debugDisplayMode == DebugDisplayMode::HiZ;
    if ((!m_ecsOcclusionEnabled && !debugRequested) || (m_ecsOcclusionEnabled && m_ecsDrawSource == nullptr) ||
        !depth.valid() || width == 0 || height == 0 || m_hiZReadbackPending ||
        !m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DepthPyramidMaxDownsample, 0, 0}).valid()) {
        return;
    }

    const uint16_t hiZWidth = static_cast<uint16_t>((width + 7u) / 8u);
    const uint16_t hiZHeight = static_cast<uint16_t>((height + 7u) / 8u);
    if (!ensureHiZReadbackTexture(hiZWidth, hiZHeight)) {
        return;
    }

    gfx::TextureDesc desc;
    desc.width = hiZWidth;
    desc.height = hiZHeight;
    desc.format = m_hiZReadbackFormat;
    desc.renderTarget = true;
    desc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    desc.name = "ecs.hiZMaxDepth";
    const RenderGraphTextureHandle hiZMax = graph.createTexture(desc, "Hi-Z Max Depth");

    RenderGraphBuilder maxPass = graph.addRasterPass("Hi-Z Max Depth");
    maxPass.setColorAttachment(hiZMax);
    maxPass.readTexture(depth);
    maxPass.allowCulling(false);
    maxPass.setRenderFunc([this, depth, width, height, hiZWidth, hiZHeight](RenderGraphContext& context) {
        renderDepthPyramidMax(context.encoder(), context.viewId(), context.frameBuffer(), context.texture(depth), width,
                              height, hiZWidth, hiZHeight);
    });

    RenderGraphBuilder copyPass = graph.addRasterPass("Hi-Z Readback Copy");
    copyPass.readTexture(hiZMax);
    copyPass.allowCulling(false);
    copyPass.setRenderFunc([this, hiZMax](RenderGraphContext& context) {
        if (m_resources == nullptr || !m_hiZReadbackTexture.valid()) {
            return;
        }
        const bgfx::TextureHandle destination = m_resources->native(m_hiZReadbackTexture);
        const bgfx::TextureHandle source = m_resources->native(context.texture(hiZMax));
        if (!bgfx::isValid(destination) || !bgfx::isValid(source)) {
            return;
        }
        bgfx::blit(context.viewId(),
                   {.handle = destination, .width = m_hiZReadbackWidth, .height = m_hiZReadbackHeight},
                   {.handle = source, .width = m_hiZReadbackWidth, .height = m_hiZReadbackHeight});
        if (m_debugDisplayMode == DebugDisplayMode::HiZ && m_hiZDebugTexture.valid()) {
            const bgfx::TextureHandle debug = m_resources->native(m_hiZDebugTexture);
            if (bgfx::isValid(debug)) {
                bgfx::blit(context.viewId(),
                           {.handle = debug, .width = m_hiZReadbackWidth, .height = m_hiZReadbackHeight},
                           {.handle = source, .width = m_hiZReadbackWidth, .height = m_hiZReadbackHeight});
                m_hiZDebugValid = true;
            }
        }
        bgfx::touch(context.viewId());
    });
    m_hiZMaxRecorded = true;
}

bool ForwardRenderer::ensurePickReadbackTexture(const uint16_t width, const uint16_t height) {
    if (m_resources == nullptr || width == 0 || height == 0) {
        return false;
    }
    const gfx::Texture* current = m_resources->texture(m_pickReadbackTexture);
    if (current != nullptr && current->desc().width == width && current->desc().height == height &&
        current->desc().format == gfx::TextureFormat::RGBA8) {
        return true;
    }
    if (m_pickReadbackTexture.valid()) {
        m_resources->destroyTexture(m_pickReadbackTexture);
    }

    gfx::TextureDesc desc;
    desc.width = width;
    desc.height = height;
    desc.format = gfx::TextureFormat::RGBA8;
    desc.flags = BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK | BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    desc.name = "ecs.pickReadback";
    m_pickReadbackTexture = m_resources->createTexture(desc);
    if (!m_pickReadbackTexture.valid()) {
        HBG_LOGW("picking: failed to create {}x{} readback texture", width, height);
        return false;
    }
    return true;
}

void ForwardRenderer::releasePickReadbackTexture() {
    if (m_resources != nullptr && m_pickReadbackTexture.valid()) {
        m_resources->destroyTexture(m_pickReadbackTexture);
    }
    m_pickReadbackTexture = {};
    m_pickReadbackData.clear();
    m_pickReadbackPending = false;
    m_pickReadbackFrame = 0;
    m_pickPassRecorded = false;
    m_pickQueued = false;
    m_pickRequested = false;
    m_pickMode = PickMode::None;
    m_queuedPickMode = PickMode::None;
    m_pickReadbackBox = false;
    m_pickRegionWidth = 0;
    m_pickRegionHeight = 0;
}

void ForwardRenderer::pollPickReadback() {
    if (!m_pickReadbackPending || m_frameIndex < m_pickReadbackFrame) {
        return;
    }
    m_pickReadbackPending = false;
    m_pickReadbackFrame = 0;

    m_pickResult = {};
    m_pickResult.ready = true;
    m_pickResult.box = m_pickReadbackBox;
    const std::size_t pixelCount = m_pickReadbackData.size() / 4u;
    auto idAt = [&](const std::size_t pixel) {
        const std::size_t offset = pixel * 4u;
        return static_cast<std::uint32_t>(m_pickReadbackData[offset]) |
               (static_cast<std::uint32_t>(m_pickReadbackData[offset + 1u]) << 8u) |
               (static_cast<std::uint32_t>(m_pickReadbackData[offset + 2u]) << 16u);
    };
    if (m_pickReadbackBox) {
        m_pickResult.slots.reserve(pixelCount);
        for (std::size_t pixel = 0; pixel < pixelCount; ++pixel) {
            const std::uint32_t id = idAt(pixel);
            if (id != 0 && id <= 0x00ffffffu) {
                m_pickResult.slots.push_back(id - 1u);
            }
        }
        std::sort(m_pickResult.slots.begin(), m_pickResult.slots.end());
        m_pickResult.slots.erase(std::unique(m_pickResult.slots.begin(), m_pickResult.slots.end()),
                                 m_pickResult.slots.end());
        if (!m_pickResult.slots.empty()) {
            m_pickResult.slot = m_pickResult.slots.front();
        }
    } else if (pixelCount != 0) {
        const std::uint32_t id = idAt(0);
        m_pickResult.slot = id == 0 ? UINT32_MAX : id - 1u;
        if (m_pickResult.slot != UINT32_MAX) {
            m_pickResult.slots.push_back(m_pickResult.slot);
        }
    }
    m_pickResult.sequence = ++m_pickSequence;
    if (m_pickQueued) {
        m_pickQueued = false;
        m_pickRequested = true;
        m_pickMode = m_queuedPickMode;
        m_queuedPickMode = PickMode::None;
    }
}

void ForwardRenderer::submitPickReadback() {
    if (!m_pickPassRecorded || m_pickReadbackPending || !m_pickReadbackTexture.valid() || m_resources == nullptr) {
        return;
    }
    m_pickPassRecorded = false;
    const uint32_t bytes = static_cast<uint32_t>(m_pickRegionWidth) * m_pickRegionHeight * 4u;
    m_pickReadbackData.assign(bytes, 0);
    m_pickReadbackFrame = bgfx::read({.handle = m_resources->native(m_pickReadbackTexture),
                                      .width = m_pickRegionWidth,
                                      .height = m_pickRegionHeight},
                                     m_pickReadbackData.data());
    m_pickReadbackPending = true;
    if (m_pickReadbackFrame == 0) {
        m_pickReadbackFrame = m_frameIndex + 1;
    }
}

void ForwardRenderer::addPickingPass(RenderGraph& graph, const RenderGraphTextureHandle depth, const uint16_t width,
                                     const uint16_t height) {
    if (!m_pickRequested || (m_ecsDrawSource == nullptr && !m_pickSceneObjects) || !depth.valid() || width == 0 ||
        height == 0 || m_pickReadbackPending || m_pickPassRecorded) {
        return;
    }
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::Picking, 0, 0});
    if (!program.valid()) {
        m_pickRequested = false;
        return;
    }

    auto toPixel = [](const float normalized, const uint16_t extent) {
        return static_cast<std::uint32_t>(normalized * static_cast<float>(extent));
    };
    if (m_pickMode == PickMode::Box) {
        const std::uint32_t x0 = std::min(toPixel(m_pickBoxX0, width), width - 1u);
        const std::uint32_t y0 = std::min(toPixel(m_pickBoxY0, height), height - 1u);
        const std::uint32_t x1 = std::min(toPixel(m_pickBoxX1, width), width - 1u);
        const std::uint32_t y1 = std::min(toPixel(m_pickBoxY1, height), height - 1u);
        m_pickRegionX = static_cast<std::uint16_t>(std::min(x0, x1));
        m_pickRegionY = static_cast<std::uint16_t>(std::min(y0, y1));
        m_pickRegionWidth = static_cast<std::uint16_t>(std::max(x0, x1) - m_pickRegionX + 1u);
        m_pickRegionHeight = static_cast<std::uint16_t>(std::max(y0, y1) - m_pickRegionY + 1u);
    } else {
        m_pickPixelX = static_cast<std::uint16_t>(std::min(toPixel(m_pickX, width), width - 1u));
        m_pickPixelY = static_cast<std::uint16_t>(std::min(toPixel(m_pickY, height), height - 1u));
        m_pickRegionX = m_pickPixelX;
        m_pickRegionY = m_pickPixelY;
        m_pickRegionWidth = 1;
        m_pickRegionHeight = 1;
    }
    if (!ensurePickReadbackTexture(m_pickRegionWidth, m_pickRegionHeight)) {
        m_pickRequested = false;
        return;
    }
    m_pickReadbackBox = m_pickMode == PickMode::Box;

    gfx::TextureDesc desc;
    desc.width = width;
    desc.height = height;
    desc.format = gfx::TextureFormat::RGBA8;
    desc.renderTarget = true;
    desc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    desc.name = "ecs.pickTarget";
    const RenderGraphTextureHandle target = graph.createTexture(desc, "Picking Target");

    RenderGraphBuilder pickingPass = graph.addRasterPass("Picking");
    pickingPass.setColorAttachment(target);
    pickingPass.setDepthAttachment(depth);
    pickingPass.readTexture(depth);
    pickingPass.setViewSize(width, height);
    pickingPass.allowCulling(false);
    pickingPass.setRenderFunc([this, width, height](RenderGraphContext& context) {
        renderPickingPass(context.encoder(), context.viewId(), context.frameBuffer(), width, height);
    });

    RenderGraphBuilder copyPass = graph.addRasterPass("Picking Readback Copy");
    copyPass.readTexture(target);
    copyPass.setViewSize(m_pickRegionWidth, m_pickRegionHeight);
    copyPass.allowCulling(false);
    copyPass.setRenderFunc([this, target](RenderGraphContext& context) {
        if (m_resources == nullptr || !m_pickReadbackTexture.valid()) {
            return;
        }
        const bgfx::TextureHandle destination = m_resources->native(m_pickReadbackTexture);
        const bgfx::TextureHandle source = m_resources->native(context.texture(target));
        if (!bgfx::isValid(destination) || !bgfx::isValid(source)) {
            return;
        }
        bgfx::blit(context.viewId(), {.handle = destination, .width = m_pickRegionWidth, .height = m_pickRegionHeight},
                   {.handle = source,
                    .x = m_pickRegionX,
                    .y = m_pickRegionY,
                    .width = m_pickRegionWidth,
                    .height = m_pickRegionHeight});
        bgfx::touch(context.viewId());
    });
    m_pickRequested = false;
    m_pickPassRecorded = true;
}

void ForwardRenderer::addSelectionOutlinePass(RenderGraph& graph, const RenderGraphTextureHandle color,
                                              const RenderGraphTextureHandle depth, const uint16_t width,
                                              const uint16_t height) {
    if (!m_selectedPickValid || m_ecsDrawSource == nullptr || !color.valid() || !depth.valid() || width == 0 ||
        height == 0 || !m_selectedPick.valid()) {
        return;
    }
    if (!m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SelectionOutline, 0, 0}).valid()) {
        return;
    }

    RenderGraphBuilder pass = graph.addRasterPass("Selection Outline");
    pass.setColorAttachment(color);
    pass.setDepthAttachment(depth);
    pass.readTexture(depth);
    pass.setViewSize(width, height);
    pass.allowCulling(false);
    pass.setRenderFunc([this, width, height](RenderGraphContext& context) {
        renderSelectionOutlinePass(context.encoder(), context.viewId(), context.frameBuffer(), width, height);
    });
}

void ForwardRenderer::renderPickingPass(gfx::Encoder& encoder, const bgfx::ViewId view,
                                        const gfx::FrameBufferHandle frameBuffer, const uint16_t width,
                                        const uint16_t height) {
    m_pickInstancedDraws = 0;
    m_pickInstancedInstances = 0;
    m_pickFallbackDraws = 0;
    if (m_resources == nullptr || !m_pickViewProjUniform.valid() || !m_pickModelUniform.valid() ||
        !m_pickIdUniform.valid()) {
        return;
    }
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::Picking, 0, 0});
    if (!program.valid()) {
        return;
    }
    const gfx::ProgramHandle alphaClipProgram =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::PickingAlphaClip, 0, 0});
    const gfx::ProgramHandle instancedProgram =
        m_pickInstancingEnabled ? m_shaderLibrary.program(shader::ProgramKey{shader::PassId::PickingInstanced, 0, 0})
                                : gfx::ProgramHandle{};
    const gfx::ProgramHandle alphaClipInstancedProgram =
        m_pickInstancingEnabled
            ? m_shaderLibrary.program(shader::ProgramKey{shader::PassId::PickingAlphaClipInstanced, 0, 0})
            : gfx::ProgramHandle{};

    encoder.setViewRect(view, 0, 0, width, height);
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_COLOR, 0x00000000, 1.0f, 0);

    const std::vector<GpuMesh>& meshes = m_materialSystem.meshes();
    const std::vector<GpuMaterial>& materials = m_materialSystem.materials();
    const gfx::UniformHandle baseColorSampler = m_materialSystem.samplers().baseColorMap;
    const bool transparentVisible = m_frameSettings.isEnabled(FrameSettingsField::TransparentObjects);
    const bool opaqueVisible = m_frameSettings.isEnabled(FrameSettingsField::OpaqueObjects);

    using PickGroupKey = std::tuple<uint32_t, uint32_t, uint32_t, uint32_t, bool, uint8_t, bool>;
    const bool instancing = m_pickInstancingEnabled && instancedProgram.valid();
    std::map<PickGroupKey, std::vector<uint32_t>> groups;
    std::vector<uint32_t> fallback;
    fallback.reserve(m_pickInstances.size());
    for (uint32_t index = 0; index < m_pickInstances.size(); ++index) {
        const EcsPickInstance& instance = m_pickInstances[index];
        if ((instance.transparent && !transparentVisible) || (!instance.transparent && !opaqueVisible) ||
            instance.meshIndex >= meshes.size()) {
            continue;
        }
        const GpuMesh& mesh = meshes[instance.meshIndex];
        if (!mesh.vertexBuffer.valid() || !mesh.indexBuffer.valid() || instance.indexCount == 0) {
            continue;
        }
        const uint32_t id = instance.id();
        if (id == 0 || id > kPickIdMask) {
            continue;
        }
        if (!instancing ||
            (m_skinComputeActive && instance.deformedVertexOffset != UINT32_MAX && instance.deformedVertexCount != 0)) {
            fallback.push_back(index);
            continue;
        }
        bool alphaClip = false;
        if (instance.alphaClip) {
            if (!alphaClipInstancedProgram.valid() || !baseColorSampler.valid() ||
                instance.materialIndex >= materials.size() ||
                !materials[instance.materialIndex].baseColorTexture.valid()) {
                fallback.push_back(index);
                continue;
            }
            alphaClip = true;
        }
        const uint32_t materialIndex = alphaClip ? instance.materialIndex : UINT32_MAX;
        groups[PickGroupKey{instance.meshIndex, instance.indexOffset, instance.indexCount, materialIndex, alphaClip,
                            static_cast<uint8_t>(instance.cullMode), pickFlipWinding(instance)}]
            .push_back(index);
    }

    for (const auto& [key, groupInstances] : groups) {
        const auto [meshIndex, indexOffset, indexCount, materialIndex, alphaClip, cullMode, flipWinding] = key;
        const uint32_t count = static_cast<uint32_t>(groupInstances.size());
        if (count == 0) {
            continue;
        }
        if (gfx::InstanceData::available(count, kPickInstanceStride) < count) {
            fallback.insert(fallback.end(), groupInstances.begin(), groupInstances.end());
            continue;
        }
        gfx::InstanceData instances;
        if (!instances.allocate(count, kPickInstanceStride)) {
            fallback.insert(fallback.end(), groupInstances.begin(), groupInstances.end());
            continue;
        }
        float* data = instances.floats();
        for (uint32_t index = 0; index < count; ++index) {
            const EcsPickInstance& instance = m_pickInstances[groupInstances[index]];
            const uint32_t id = instance.id();
            float* destination = data + static_cast<std::size_t>(index) * kPickInstanceFloatCount;
            std::memcpy(destination, instance.world.data(), 16 * sizeof(float));
            destination[16] = static_cast<float>(id & 0xffu) / 255.0f;
            destination[17] = static_cast<float>((id >> 8u) & 0xffu) / 255.0f;
            destination[18] = static_cast<float>((id >> 16u) & 0xffu) / 255.0f;
            destination[19] = pickAlphaThreshold(instance);
        }
        const GpuMesh& mesh = meshes[meshIndex];
        encoder.setState(pickState(static_cast<asset::CullMode>(cullMode), flipWinding));
        encoder.setUniform(m_pickViewProjUniform, m_viewState.constants().nonJitteredViewProj.data());
        encoder.setInstanceDataBuffer(instances);
        encoder.setVertexBuffer(0, mesh.vertexBuffer);
        encoder.setIndexBuffer(mesh.indexBuffer, indexOffset, indexCount);
        if (alphaClip) {
            encoder.setTexture(0, baseColorSampler, materials[materialIndex].baseColorTexture);
        }
        encoder.submit(view, alphaClip ? alphaClipInstancedProgram : instancedProgram);
        ++m_pickInstancedDraws;
        m_pickInstancedInstances += count;
    }

    for (const uint32_t index : fallback) {
        if (index >= m_pickInstances.size()) {
            continue;
        }
        const EcsPickInstance& instance = m_pickInstances[index];
        if ((instance.transparent && !transparentVisible) || (!instance.transparent && !opaqueVisible) ||
            instance.meshIndex >= meshes.size()) {
            continue;
        }
        const GpuMesh& mesh = meshes[instance.meshIndex];
        if (!mesh.vertexBuffer.valid() || !mesh.indexBuffer.valid() || instance.indexCount == 0) {
            continue;
        }
        const uint32_t id = instance.id();
        if (id == 0 || id > kPickIdMask) {
            continue;
        }
        const GpuMaterial* alphaClipMaterial = nullptr;
        if (instance.alphaClip && alphaClipProgram.valid() && baseColorSampler.valid() &&
            instance.materialIndex < materials.size() && materials[instance.materialIndex].baseColorTexture.valid()) {
            alphaClipMaterial = &materials[instance.materialIndex];
        }
        const Vec4 color(static_cast<float>(id & 0xffu) / 255.0f, static_cast<float>((id >> 8u) & 0xffu) / 255.0f,
                         static_cast<float>((id >> 16u) & 0xffu) / 255.0f, 1.0f);
        encoder.setState(pickState(instance.cullMode, pickFlipWinding(instance)));
        encoder.setUniform(m_pickViewProjUniform, m_viewState.constants().nonJitteredViewProj.data());
        encoder.setUniform(m_pickModelUniform, instance.world.data());
        encoder.setUniform(m_pickIdUniform, &color);
        if (alphaClipMaterial != nullptr) {
            const Vec4 alphaClip(1.0f, pickAlphaThreshold(instance), 0.0f, 0.0f);
            encoder.setUniform(m_pickAlphaClipUniform, &alphaClip);
            encoder.setTexture(0, baseColorSampler, alphaClipMaterial->baseColorTexture);
        }
        bindPickVertexBuffer(encoder, instance, mesh);
        encoder.setIndexBuffer(mesh.indexBuffer, instance.indexOffset, instance.indexCount);
        encoder.submit(view, alphaClipMaterial != nullptr ? alphaClipProgram : program);
        ++m_pickFallbackDraws;
    }
}

void ForwardRenderer::bindPickVertexBuffer(gfx::Encoder& encoder, const EcsPickInstance& instance,
                                           const GpuMesh& mesh) const {
    if (m_skinComputeActive && instance.deformedVertexOffset != UINT32_MAX && instance.deformedVertexCount != 0 &&
        m_deformationBuffers.deformedBuffer().valid()) {
        encoder.setVertexBuffer(0, m_deformationBuffers.deformedBuffer(), instance.deformedVertexOffset,
                                instance.deformedVertexCount);
        return;
    }
    encoder.setVertexBuffer(0, mesh.vertexBuffer);
}

void ForwardRenderer::renderSelectionOutlinePass(gfx::Encoder& encoder, const bgfx::ViewId view,
                                                 const gfx::FrameBufferHandle frameBuffer, const uint16_t width,
                                                 const uint16_t height) {
    if (m_resources == nullptr || !m_selectedPick.valid() || !m_pickViewProjUniform.valid() ||
        !m_pickModelUniform.valid() || !m_pickAlphaClipUniform.valid()) {
        return;
    }
    const gfx::ProgramHandle program =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SelectionOutline, 0, 0});
    if (!program.valid()) {
        return;
    }
    const std::vector<GpuMesh>& meshes = m_materialSystem.meshes();
    const std::vector<GpuMaterial>& materials = m_materialSystem.materials();
    if (m_selectedPick.meshIndex >= meshes.size()) {
        return;
    }
    const GpuMesh& mesh = meshes[m_selectedPick.meshIndex];
    if (!mesh.vertexBuffer.valid() || !mesh.wireframeIndexBuffer.valid() || mesh.wireframeIndexCount == 0) {
        return;
    }
    std::uint32_t wireframeOffset = 0;
    std::uint32_t wireframeCount = mesh.wireframeIndexCount;
    if (!mesh.wireframeRanges.empty()) {
        const std::size_t rangeIndex =
            std::min<std::size_t>(m_selectedPick.subMeshIndex, mesh.wireframeRanges.size() - 1u);
        wireframeOffset = mesh.wireframeRanges[rangeIndex].indexOffset;
        wireframeCount = mesh.wireframeRanges[rangeIndex].indexCount;
    }
    if (wireframeCount == 0) {
        return;
    }

    encoder.setViewRect(view, 0, 0, width, height);
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_NONE, 0, 1.0f, 0);
    encoder.setState(gfx::state::kWireframe);
    encoder.setUniform(m_pickViewProjUniform, m_viewState.constants().nonJitteredViewProj.data());
    encoder.setUniform(m_pickModelUniform, m_selectedPick.world.data());
    const Vec4 alphaClip(1.0f, m_selectedPick.alphaClip ? pickAlphaThreshold(m_selectedPick) : 0.0f, 0.0f, 0.0f);
    encoder.setUniform(m_pickAlphaClipUniform, &alphaClip);
    if (m_selectedPick.materialIndex < materials.size()) {
        encoder.setTexture(0, m_materialSamplers.baseColorMap,
                           materials[m_selectedPick.materialIndex].baseColorTexture);
    }
    bindPickVertexBuffer(encoder, m_selectedPick, mesh);
    encoder.setIndexBuffer(mesh.wireframeIndexBuffer, wireframeOffset, wireframeCount);
    encoder.submit(view, program);
}

void ForwardRenderer::updateSelectedPick() {
    m_selectedPickValid = false;
    m_selectedPick = {};
    if (m_selectedPickSlot == UINT32_MAX || m_ecsDrawSource == nullptr) {
        return;
    }
    EcsPickInstance instance;
    if (m_ecsDrawSource->fillPickInstance(m_selectedPickSlot, instance) && instance.valid()) {
        m_selectedPick = instance;
        m_selectedPickValid = true;
    }
}

void ForwardRenderer::submitClusterStatsReadback() {
    if (!m_clusterStatsReadbackRequested || m_clusterStatsReadbackPending || !m_gpuLightListActive ||
        !m_lightClusterEnabled || m_resources == nullptr) {
        return;
    }

    if (!m_clusterStatsReferenceValid) {
        m_clusterStatsReferenceBuilder.build(
            m_lightBuilder.data(), m_viewState.constants().viewProj, m_viewState.constants().view, m_camera.nearClip,
            m_camera.farClip, m_viewState.renderWidth(), m_viewState.renderHeight(), m_lightListEffectiveCapacity);
        m_clusterStatsReferenceValid = true;
    }
    const GpuLightClusterData& reference = m_clusterStatsReferenceBuilder.clusterData();
    m_clusterStatsReadbackOffsetCount = m_clusterOffsetCount;
    m_clusterStatsReadbackFlagCount = reference.enabled ? static_cast<uint32_t>(reference.tileFeatureFlags.size()) : 0u;
    m_clusterStatsReadbackFlagOffset = m_clusterOffsetCount + m_clusterIndexCapacity;
    m_clusterStatsReadbackTotalCount = m_clusterStatsReadbackFlagOffset + m_clusterStatsReadbackFlagCount;

    if (m_gpuLightListBufferActive) {
        const gfx::Buffer* buffer = m_resources->buffer(m_lightClusterBuffer);
        if (buffer == nullptr || !buffer->valid() ||
            buffer->size() < m_clusterStatsReadbackTotalCount * sizeof(uint32_t)) {
            return;
        }
        m_clusterStatsReadbackData.resize(m_clusterStatsReadbackTotalCount);
        m_clusterStatsReadbackTexturePath = false;
        m_clusterStatsReadbackFrame = bgfx::read({.handle = m_resources->native(m_lightClusterBuffer),
                                                  .offset = 0,
                                                  .size = m_clusterStatsReadbackTotalCount * sizeof(uint32_t)},
                                                 m_clusterStatsReadbackData.data());
        m_clusterStatsReadbackPending = m_clusterStatsReadbackFrame != 0;
        return;
    }

    const gfx::Texture* clusterTexture = m_resources->texture(m_clusterTexture);
    if (clusterTexture == nullptr) {
        return;
    }
    const uint16_t width = clusterTexture->desc().width;
    const uint16_t height = clusterTexture->desc().height;
    if (!ensureClusterStatsReadbackTexture(width, height)) {
        return;
    }
    m_clusterStatsReadbackData.resize(static_cast<std::size_t>(width) * height);
    m_clusterStatsReadbackTexturePath = true;
    const bgfx::TextureHandle destination = m_resources->native(m_clusterStatsReadbackTexture);
    const bgfx::TextureHandle source = clusterTexture->native();
    bgfx::blit(kClusterStatsBlitView, {.handle = destination, .width = width, .height = height},
               {.handle = source, .width = width, .height = height});
    bgfx::touch(kClusterStatsBlitView);
    m_clusterStatsReadbackFrame =
        bgfx::read({.handle = destination, .width = width, .height = height}, m_clusterStatsReadbackData.data());
    m_clusterStatsReadbackPending = m_clusterStatsReadbackFrame != 0;
}

void ForwardRenderer::releaseLightListTexture() {
    if (m_resources != nullptr && m_lightListTexture.valid()) {
        m_resources->destroyTexture(m_lightListTexture);
    }
    m_lightListTexture = {};
}

void ForwardRenderer::releaseLightBigTileTexture() {
    if (m_resources != nullptr && m_lightBigTileTexture.valid()) {
        m_resources->destroyTexture(m_lightBigTileTexture);
    }
    m_lightBigTileTexture = {};
}

void ForwardRenderer::releaseClusterLightListTextures() {
    if (m_resources != nullptr) {
        if (m_clusterTexture.valid()) {
            m_resources->destroyTexture(m_clusterTexture);
        }
    }
    m_clusterTexture = {};
}

const DrawList& ForwardRenderer::forwardDrawList(bool transparent) const {
    return transparent ? m_transparentDrawList : m_opaqueDrawList;
}

ForwardRenderer::FrameDiagnostics ForwardRenderer::frameDiagnostics() const {
    FrameDiagnostics diagnostics;
    diagnostics.passCount = m_renderGraph.diagnostics().livePasses;
    diagnostics.lightmapSets = static_cast<uint32_t>(m_lightmapTextures.size());
    diagnostics.lightmapGroups = (diagnostics.lightmapSets + kLightmapSetsPerGroup - 1) / kLightmapSetsPerGroup;
    diagnostics.lightmapActiveGroups = lightmapActiveGroupCount();
    diagnostics.lightmapResidentSets =
        static_cast<uint32_t>(std::count_if(m_lightmapTextures.begin(), m_lightmapTextures.end(),
                                            [](const gfx::TextureHandle texture) { return texture.valid(); }));
    diagnostics.lightmapResidentPendingSets = 0;
    diagnostics.lightmapResidentBytes = m_lightmapResidentBytes;
    diagnostics.lightmapResidentPendingBytes = m_lightmapResidentPendingBytes;
    diagnostics.lightmapResidentRestoreStalled = m_lightmapResidentRestoreStalled;
    for (std::size_t index = 0; index < m_lightmapResidentSetMask.size(); ++index) {
        if (m_lightmapResidentSetMask[index] != 0 &&
            (index >= m_lightmapTextures.size() || !m_lightmapTextures[index].valid())) {
            ++diagnostics.lightmapResidentPendingSets;
        }
    }
    diagnostics.lightmapResidentSetBudget = m_lightmapResidentSetBudget;
    diagnostics.lightmapResidentUploadBudget = m_lightmapResidentUploadBudget;
    diagnostics.lightmapResidentUploadByteBudget = m_lightmapResidentUploadByteBudget;
    diagnostics.lightmapResidentByteBudget = m_lightmapResidentByteBudget;
    diagnostics.lightmapResidentRetentionFrames = m_lightmapResidentRetentionFrames;
    diagnostics.lightmapTextureCreates = m_lightmapTextureCreates;
    diagnostics.lightmapResidentIncrementalUploads = m_lightmapResidentIncrementalUploads;
    diagnostics.lightmapTextureUpdates = m_lightmapTextureUpdates;
    diagnostics.lightmapTextureReuses = m_lightmapTextureReuses;
    diagnostics.lightmapTextureAliases = m_lightmapTextureAliases;
    diagnostics.lightmapTextureReleases = m_lightmapTextureReleases;
    diagnostics.lightmapTextureCacheHits = m_lightmapTextureCacheHits;
    diagnostics.lightmapTextureCacheEvictions = m_lightmapTextureCacheEvictions;
    diagnostics.lightmapTextureCacheSets =
        static_cast<uint32_t>(m_lightmapTextureCache.size());
    diagnostics.lightmapTextureCacheBytes = m_lightmapTextureCacheBytes;
    diagnostics.lightmapHashComputes = m_lightmapHashComputes;
    diagnostics.lightmapHashReuses = m_lightmapHashReuses;
    diagnostics.lightmapPackComputes = m_lightmapPackComputes;
    diagnostics.lightmapPackReuses = m_lightmapPackReuses;
    diagnostics.lightmapUploadZeroCopy = m_lightmapUploadZeroCopy;
    diagnostics.lightmapUploadCopied = m_lightmapUploadCopied;
    diagnostics.lightmapUploadLayers = m_lightmapUploadLayers;
    diagnostics.lightmapUploadSkippedLayers = m_lightmapUploadSkippedLayers;
    diagnostics.lightmapAtlasEnabled = m_lightmapAtlasEnabled;
    diagnostics.lightmapAtlasCount = static_cast<uint32_t>(m_lightmapAtlases.size());
    diagnostics.lightmapAtlasLayers = 0;
    diagnostics.lightmapAtlasCapacity = 0;
    for (const LightmapAtlasState& atlas : m_lightmapAtlases) {
        diagnostics.lightmapAtlasLayers += atlas.layers;
        diagnostics.lightmapAtlasCapacity += atlas.capacity;
    }
    diagnostics.lightmapAtlasUpdates = m_lightmapAtlasUpdates;
    diagnostics.lightmapAtlasUpdatedLayers = m_lightmapAtlasUpdatedLayers;
    diagnostics.lightmapAtlasSkippedLayers = m_lightmapAtlasSkippedLayers;
    diagnostics.lightmapAtlasCacheSets =
        static_cast<uint32_t>(m_lightmapAtlasCache.size());
    diagnostics.lightmapAtlasCacheBytes = m_lightmapAtlasCacheBytes;
    diagnostics.lightmapAtlasCacheHits = m_lightmapAtlasCacheHits;
    diagnostics.lightmapAtlasCacheEvictions = m_lightmapAtlasCacheEvictions;
    diagnostics.lightmapAtlasPendingUploads =
        static_cast<uint32_t>(m_lightmapAtlasUploads.size());
    diagnostics.lightmapAtlasDeferredUploads = m_lightmapAtlasDeferredUploads;
    diagnostics.gbufferTargets = m_deferredActive ? static_cast<uint32_t>(m_gbufferTextures.size()) : 0u;
    diagnostics.deferred = m_deferredActive;
    diagnostics.stencil = m_deferredActive && selectDepthFormat() == gfx::TextureFormat::D24S8;
    diagnostics.postProcessPasses = m_postProcessChain.postProcessPassCount();
    diagnostics.postProcessActive = m_postProcessChain.effectsActive() || m_postProcessChain.exposureActive();
    diagnostics.postProcessComputeSupported = m_postProcessChain.computeSupported();
    diagnostics.postProcessHistoryValid = m_postProcessChain.historyValid() ||
                                          m_postProcessChain.exposureHistoryValid() ||
                                          m_postProcessChain.taaHistoryValid();
    diagnostics.postProcessTaaActive = m_postProcessChain.taaActive();
    diagnostics.postProcessTaaHistoryValid = m_postProcessChain.taaHistoryValid();
    diagnostics.postProcessTaaHistoryFrames = m_postProcessChain.taaHistoryFrameCount();
    diagnostics.postProcessWallMs =
        m_postProcessWallFrames > 0
            ? static_cast<float>(m_postProcessWallTotalMs / static_cast<double>(m_postProcessWallFrames))
            : 0.0f;
    diagnostics.postProcessExposureActive = m_postProcessChain.exposureActive();
    diagnostics.postProcessUberActive = m_postProcessChain.uberActive();
    diagnostics.postProcessBloomActive = m_postProcessChain.bloomActive();
    diagnostics.postProcessDofActive = m_postProcessChain.dofActive();
    diagnostics.postProcessMotionBlurActive = m_postProcessChain.motionBlurActive();
    diagnostics.postProcessFxaaActive = m_postProcessChain.fxaaActive();
    diagnostics.volumetricFogActive = m_volumetricFogActive;
    diagnostics.volumetricFogSteps = m_volumetricFogSteps;
    diagnostics.volumetricFogWidth = m_volumetricFogWidth;
    diagnostics.volumetricFogHeight = m_volumetricFogHeight;
    diagnostics.volumetricFogScale = m_volumetricFogSettings.resolutionScale;
    diagnostics.volumetricFogTemporal = m_volumetricFogTemporalActive;
    diagnostics.volumetricFogHistoryValid = m_fogHistoryValid;
    diagnostics.ssaoTemporal = m_ssaoTemporalActive;
    diagnostics.ssaoHistoryValid = m_ssaoHistoryValid;
    diagnostics.ssaoHistoryFrames = m_ssaoHistoryFrame;
    diagnostics.ssrTemporal = m_ssrTemporalActive;
    diagnostics.ssrHistoryValid = m_ssrHistoryValid;
    diagnostics.ssrHistoryFrames = m_ssrHistoryFrame;
    diagnostics.ssgiTemporal = m_ssgiTemporalActive;
    diagnostics.ssgiHistoryValid = m_ssgiHistoryValid;
    diagnostics.ssgiHistoryFrames = m_ssgiHistoryFrame;
    diagnostics.volumetricFogPunctualLights = m_volumetricFogPunctualLights;
    diagnostics.volumetricFogLocalVolumes = m_volumetricFogLocalVolumes;
    diagnostics.volumetricFogLocalMasks = m_volumetricFogLocalMasks;
    diagnostics.shadowDrawnItems = m_shadowDrawnItems;
    diagnostics.shadowCulledItems = m_shadowCulledItems;
    diagnostics.ecsDrawSource = m_ecsDrawSource != nullptr;
    diagnostics.ecsCommandPath = m_ecsDrawSource != nullptr && m_ecsDrawSource->commandPathActive();
    diagnostics.ecsDrawCommands =
        m_ecsDrawSource != nullptr ? static_cast<std::uint32_t>(m_ecsDrawSource->commands().size()) : 0u;
    diagnostics.ecsDrawRanges = m_ecsDrawSource != nullptr ? m_ecsDrawSource->drawRangeCount() : 0u;
    diagnostics.ecsCompactedInstances = m_ecsDrawSource != nullptr ? m_ecsDrawSource->compactedInstanceCount() : 0u;
    diagnostics.ecsGpuCompaction = m_ecsGpuCompactionActive;
    diagnostics.ecsGpuCompactionInstances = m_ecsGpuCompactionCount;
    diagnostics.ecsIndirect = m_ecsIndirectActive;
    diagnostics.ecsIndirectDraws = m_ecsIndirectDraws;
    if (m_ecsDrawSource != nullptr) {
        const EcsOcclusionStats occlusion = m_ecsDrawSource->occlusionStats();
        diagnostics.ecsOcclusionActive = occlusion.active;
        diagnostics.ecsOcclusionWidth = occlusion.width;
        diagnostics.ecsOcclusionHeight = occlusion.height;
        diagnostics.ecsOcclusionTested = occlusion.tested;
        diagnostics.ecsOcclusionOccluded = occlusion.occluded;
    }
    diagnostics.ecsOcclusionReadbackPending = m_hiZReadbackPending;
    diagnostics.ecsPickRequested = pickRequested();
    diagnostics.ecsPickReadbackPending = pickReadbackPending();
    diagnostics.ecsPickReady = m_pickResult.ready;
    diagnostics.ecsPickSlot = m_pickResult.slot;
    diagnostics.ecsPickInstancingEnabled = m_pickInstancingEnabled;
    diagnostics.ecsPickInstancedDraws = m_pickInstancedDraws;
    diagnostics.ecsPickInstancedInstances = m_pickInstancedInstances;
    diagnostics.ecsPickFallbackDraws = m_pickFallbackDraws;
    diagnostics.ecsDrawBatches = static_cast<std::uint32_t>(m_opaqueDrawList.batches().size());
    diagnostics.ecsTransparentItems = static_cast<std::uint32_t>(m_transparentDrawList.size());
    for (const DrawItem& item : m_opaqueDrawList.items()) {
        diagnostics.opaqueInstances += item.persistentInstances ? static_cast<std::uint64_t>(item.instanceCount) : 1ull;
    }
    diagnostics.shadowCacheActive = m_shadowManager.cacheActive();
    diagnostics.shadowCachedRequests = m_shadowManager.cachedRequestCount();
    diagnostics.shadowAreaCacheActive = m_shadowManager.areaCacheActive();
    diagnostics.shadowCachedAreaRequests = m_shadowManager.cachedAreaRequestCount();
    diagnostics.gpuShadowCulling = m_shadowGpuCullingActive;
    diagnostics.gpuShadowIndirect = m_shadowGpuIndirectActive;
    diagnostics.gpuShadowCullDispatches = m_shadowGpuCullDispatches;
    diagnostics.gpuShadowIndirectDraws = m_shadowIndirectDraws;
    diagnostics.contactShadowsActive = contactShadowsActive();
    diagnostics.contactShadowWidth = m_contactShadowWidth;
    diagnostics.contactShadowHeight = m_contactShadowHeight;
    diagnostics.gpuLightListRequested = m_gpuLightListEnabled;
    diagnostics.gpuLightListActive = m_gpuLightListActive;
    diagnostics.gpuLightListFallback = m_gpuLightListEnabled && !m_gpuLightListActive;
    diagnostics.gpuLightListBufferPath = m_gpuLightListBufferActive;
    diagnostics.gpuLightListIndirect = m_gpuLightListIndirectActive;
    diagnostics.gpuLightListPasses = m_gpuLightListPasses;
    diagnostics.lightListCpuMs = static_cast<float>(m_lightListCpuMs);
    diagnostics.lightListCapacityRequested = m_pipelineSettings.lightListCapacity;
    diagnostics.lightListCapacityEffective = m_lightListEffectiveCapacity;
    diagnostics.lightListStride =
        m_lightListEffectiveCapacity != 0 ? lightListStrideFor(m_lightListEffectiveCapacity) : 0;
    diagnostics.lightListTruncated = m_lightBuilder.data().truncatedLightCount;
    diagnostics.lightListCapacityClamped =
        m_lightListEffectiveCapacity != 0 && m_lightListEffectiveCapacity < m_pipelineSettings.lightListCapacity;
    diagnostics.lightListFeatureFlagsActive = m_passUniforms.lightListParams2.z > 0.5f;
    diagnostics.asyncGpuLightListRequested = m_pipelineSettings.supportAsyncGpuLightList;
    diagnostics.asyncGpuLightListActive = false;
    diagnostics.clusterStatsValid = m_clusterStats.valid;
    diagnostics.clusterStatsGpu = m_clusterStats.gpu;
    diagnostics.clusterStatsReadbackPending = m_clusterStatsReadbackPending;
    diagnostics.clusterStatsClusters = m_clusterStats.clusters;
    diagnostics.clusterStatsActiveClusters = m_clusterStats.activeClusters;
    diagnostics.clusterStatsOverflowClusters = m_clusterStats.overflowClusters;
    diagnostics.clusterStatsOverflowLights = m_clusterStats.overflowLights;
    diagnostics.clusterStatsMaxOverflow = m_clusterStats.maxOverflow;
    diagnostics.clusterStatsMaxLights = m_clusterStats.maxLights;
    diagnostics.clusterStatsFeatureFlagsChecked = m_clusterStats.featureFlagsChecked;
    diagnostics.clusterStatsFeatureFlagMismatch = m_clusterStats.featureFlagMismatch;
    diagnostics.skinComputeActive = m_skinComputeActive;
    diagnostics.skinComputeDispatches = m_skinComputeDispatches;
    diagnostics.gpuDeformedBoundsEnabled = m_gpuDeformedBoundsEnabled;
    diagnostics.gpuDeformedBoundsActive = m_gpuDeformedBoundsActive;
    diagnostics.gpuDeformedBoundsPending = m_deformBoundsReadbackPending;
    diagnostics.gpuDeformedBoundsItems = m_deformBoundsItemCount;
    diagnostics.gpuDeformedBoundsReadbacks = m_deformBoundsReadbacks;
    diagnostics.apvActive = m_apvGpuActive;
    if (m_apvGpuActive) {
        const ApvGpuStats& apv = m_apvGpu.stats();
        diagnostics.apvVolumes = apv.volumes;
        diagnostics.apvResidentCells = apv.residentCells;
        diagnostics.apvResidentBricks = apv.residentBricks;
        diagnostics.apvBricks = apv.bricks;
        diagnostics.apvProbes = apv.probes;
        diagnostics.apvSlotCapacity = apv.slotCapacity;
        diagnostics.apvPoolWidth = apv.poolWidth;
        diagnostics.apvPoolHeight = apv.poolHeight;
        diagnostics.apvPoolDepth = apv.poolDepth;
        diagnostics.apvPoolBytes = apv.poolBytes;
        diagnostics.apvPoolBudgetBytes = apv.poolBudgetBytes;
        diagnostics.apvBrickBudget = apv.brickBudget;
        diagnostics.apvProbeOcclusion = apv.probeOcclusion;
        diagnostics.apvUpdateMs = m_apvLastUpdateMs;
        diagnostics.apvSlotReuses = apv.slotReuses;
        diagnostics.apvSlotDefrags = apv.slotDefrags;
    }
    diagnostics.apvForwardDraws = m_apvForwardDraws;
    diagnostics.probes = m_probeManager.debugInfo();
    diagnostics.probes.realtimeCaptureActive = m_probeCapture.active;
    diagnostics.probes.realtimeCaptureGpuDirect = m_probeCapture.active && m_probeCapture.gpuDirect;
    diagnostics.probes.realtimeCaptureReadback =
        !diagnostics.probes.realtimeCaptureGpuDirect &&
        std::any_of(m_probeCapture.readbackPending.begin(), m_probeCapture.readbackPending.end(),
                    [](bool pending) { return pending; });
    diagnostics.probes.realtimeCapturePending = diagnostics.probes.realtimeCaptureReadback;
    diagnostics.probes.realtimeCaptureSourceMips = m_probeCapture.active ? m_probeCapture.faceMipCount : 0;
    diagnostics.probes.realtimeCaptureProbe =
        m_probeCapture.active ? static_cast<std::uint32_t>(m_probeCapture.probeIndex) : UINT32_MAX;
    diagnostics.probes.realtimeCaptureFacesReady =
        static_cast<std::uint32_t>(std::count(m_probeCapture.faceReady.begin(), m_probeCapture.faceReady.end(), true));
    diagnostics.probes.realtimeCaptureOpaqueItems =
        m_probeCapture.active ? static_cast<std::uint32_t>(m_probeCaptureOpaqueDrawList.size()) : 0;
    diagnostics.probes.realtimeCaptureTransparentItems =
        m_probeCapture.active ? static_cast<std::uint32_t>(m_probeCaptureTransparentDrawList.size()) : 0;
    diagnostics.probes.realtimeCaptureLights = m_probeCapture.active ? m_probeCaptureLightBuilder.data().lightCount : 0;
    diagnostics.probes.realtimeCaptureShadowedLights = m_probeCapture.active ? m_probeCapture.shadowedLights : 0;
    diagnostics.probes.realtimeCaptureShadowRequests =
        m_probeCapture.active && m_probeCaptureShadowReady
            ? static_cast<std::uint32_t>(m_probeCaptureShadowManager.requests().size())
            : 0;
    diagnostics.probes.realtimeCaptureCookieLights = m_probeCapture.active ? m_probeCapture.cookieLights : 0;
    diagnostics.probes.realtimeCaptureResolution = m_probeCapture.active ? m_probeCapture.resolution : 0;
    return diagnostics;
}

void ForwardRenderer::buildDrawLists(const RenderScene& scene) {
    if (m_ecsDrawSource != nullptr) {
        const bgfx::Caps* caps = bgfx::getCaps();
        const bool gpuCompaction =
            m_resources != nullptr && caps != nullptr && (caps->supported & BGFX_CAPS_COMPUTE) != 0 &&
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::EcsCompactInstances, 0, 0}).valid();
        m_ecsDrawSource->setGpuCompactionEnabled(gpuCompaction);
        if (m_ecsOcclusionEnabled && m_hiZReady) {
            m_ecsDrawSource->setOcclusionData(m_hiZReadySnapshot, m_hiZReadyDepth);
        } else {
            m_ecsDrawSource->clearOcclusionData();
        }
        m_ecsDrawSource->prepare(m_viewState);
        prepareEcsIndirectCommands();
        prepareEcsGpuCompaction();
        DrawListDesc sourceDesc;
        sourceDesc.passTags = kForwardPassMask;
        sourceDesc.queueRange = kRenderQueueRangeAllOpaque;
        sourceDesc.sortingCriteria = kOpaqueSortingCriteria;
        sourceDesc.frustumCull = true;
        const bool opaqueObjects = m_frameSettings.isEnabled(FrameSettingsField::OpaqueObjects);
        const bool commandPath = m_ecsDrawSource->commandPathActive();
        if (opaqueObjects) {
            if (commandPath) {
                m_opaqueDrawList.buildFromCommands(*m_ecsDrawSource, m_viewState, sourceDesc);
            } else {
                m_opaqueDrawList.buildFromSource(*m_ecsDrawSource, m_viewState, sourceDesc);
            }

            sourceDesc.passTags = kForwardOnlyOpaquePassMask;
            if (commandPath) {
                m_forwardOpaqueDrawList.buildFromCommands(*m_ecsDrawSource, m_viewState, sourceDesc);
            } else {
                m_forwardOpaqueDrawList.buildFromSource(*m_ecsDrawSource, m_viewState, sourceDesc);
            }

            sourceDesc.passTags = kDepthPrepassPassMask;
            if (commandPath) {
                m_prepassDrawList.buildFromCommands(*m_ecsDrawSource, m_viewState, sourceDesc);
            } else {
                m_prepassDrawList.buildFromSource(*m_ecsDrawSource, m_viewState, sourceDesc);
            }

            sourceDesc.passTags = shaderPassMask(ShaderPass::GBuffer);
            if (commandPath) {
                m_gbufferDrawList.buildFromCommands(*m_ecsDrawSource, m_viewState, sourceDesc);
            } else {
                m_gbufferDrawList.buildFromSource(*m_ecsDrawSource, m_viewState, sourceDesc);
            }
        } else {
            m_opaqueDrawList.clear();
            m_forwardOpaqueDrawList.clear();
            m_prepassDrawList.clear();
            m_gbufferDrawList.clear();
        }
        m_transparentDrawList.clear();
        if (m_frameSettings.isEnabled(FrameSettingsField::TransparentObjects)) {
            sourceDesc.passTags = kForwardPassMask;
            sourceDesc.queueRange = kRenderQueueRangeAllTransparentWithLowRes;
            sourceDesc.sortingCriteria = kTransparentSortingCriteria;
            sourceDesc.frustumCull = true;
            if (commandPath) {
                m_transparentDrawList.buildFromCommands(*m_ecsDrawSource, m_viewState, sourceDesc);
            } else {
                m_transparentDrawList.buildFromSource(*m_ecsDrawSource, m_viewState, sourceDesc);
            }
        }
        if (objectMotionVectorsActive()) {
            sourceDesc.passTags = kMotionVectorsPassMask;
            sourceDesc.queueRange = kRenderQueueRangeAllOpaque;
            sourceDesc.sortingCriteria = kOpaqueSortingCriteria;
            sourceDesc.frustumCull = true;
            if (commandPath) {
                m_motionVectorDrawList.buildFromCommands(*m_ecsDrawSource, m_viewState, sourceDesc);
            } else {
                m_motionVectorDrawList.buildFromSource(*m_ecsDrawSource, m_viewState, sourceDesc);
            }
        } else {
            m_motionVectorDrawList.clear();
        }
        if (shadowsActive() && m_shadowManager.valid()) {
            sourceDesc.passTags = shaderPassMask(ShaderPass::ShadowCaster);
            sourceDesc.queueRange = kRenderQueueRangeAllOpaque;
            sourceDesc.sortingCriteria = kOpaqueSortingCriteria;
            sourceDesc.frustumCull = false;
            m_shadowDrawList.buildFromSource(*m_ecsDrawSource, m_viewState, sourceDesc);
        } else {
            m_shadowDrawList.clear();
        }
        m_wireframeDrawList.clear();
        m_depthPrepassActive = !m_prepassDrawList.empty();
        return;
    }

    DrawListDesc desc;
    desc.passTags = kForwardPassMask;

    if (m_frameSettings.isEnabled(FrameSettingsField::OpaqueObjects)) {
        desc.queueRange = kRenderQueueRangeAllOpaque;
        desc.sortingCriteria = kOpaqueSortingCriteria;
        desc.frustumCull = true;
        m_opaqueDrawList.build(scene, m_viewState, desc);

        desc.passTags = kForwardOnlyOpaquePassMask;
        m_forwardOpaqueDrawList.build(scene, m_viewState, desc);
    } else {
        m_opaqueDrawList.clear();
        m_forwardOpaqueDrawList.clear();
    }

    if (m_frameSettings.isEnabled(FrameSettingsField::TransparentObjects)) {
        desc.passTags = kForwardPassMask;
        desc.queueRange = kRenderQueueRangeAllTransparentWithLowRes;
        desc.sortingCriteria = kTransparentSortingCriteria;
        desc.frustumCull = true;
        m_transparentDrawList.build(scene, m_viewState, desc);
    } else {
        m_transparentDrawList.clear();
    }

    if (m_frameSettings.isEnabled(FrameSettingsField::OpaqueObjects)) {
        desc.passTags = kDepthPrepassPassMask;
        desc.queueRange = kRenderQueueRangeAllOpaque;
        desc.sortingCriteria = kOpaqueSortingCriteria;
        desc.frustumCull = true;
        m_prepassDrawList.build(scene, m_viewState, desc);

        desc.passTags = shaderPassMask(ShaderPass::GBuffer);
        m_gbufferDrawList.build(scene, m_viewState, desc);
    } else {
        m_prepassDrawList.clear();
        m_gbufferDrawList.clear();
    }
    m_depthPrepassActive = !m_prepassDrawList.empty();

    if (objectMotionVectorsActive()) {
        desc.passTags = kMotionVectorsPassMask;
        desc.queueRange = kRenderQueueRangeAllOpaque;
        desc.sortingCriteria = kOpaqueSortingCriteria;
        desc.frustumCull = true;
        m_motionVectorDrawList.build(scene, m_viewState, desc);
    } else {
        m_motionVectorDrawList.clear();
    }

    if (shadowsActive() && (m_shadowManager.valid() || (m_probeCapture.active && m_probeCaptureShadowReady))) {
        desc.passTags = shaderPassMask(ShaderPass::ShadowCaster);
        desc.queueRange = kRenderQueueRangeAllOpaque;
        desc.sortingCriteria = kOpaqueSortingCriteria;
        desc.frustumCull = false;
        m_shadowDrawList.build(scene, m_viewState, desc);
    } else {
        m_shadowDrawList.clear();
    }

    if (m_wireframe && (m_frameSettings.isEnabled(FrameSettingsField::OpaqueObjects) ||
                        m_frameSettings.isEnabled(FrameSettingsField::TransparentObjects))) {
        desc.passTags = kForwardPassMask;
        desc.queueRange = kRenderQueueRangeAll;
        desc.sortingCriteria = kOpaqueSortingCriteria;
        desc.frustumCull = true;
        m_wireframeDrawList.build(scene, m_viewState, desc);
    } else {
        m_wireframeDrawList.clear();
    }
}

void ForwardRenderer::addShadowPass(RenderGraph& graph, const FramePassResources& resources,
                                    RenderGraphTextureHandle directionalShadow, RenderGraphTextureHandle punctualShadow,
                                    RenderGraphTextureHandle areaShadow, const RenderScene& scene) {
    if (!shadowsActive() || !m_shadowManager.valid()) {
        return;
    }
    const std::vector<ShadowRequest>& requests = m_shadowManager.requests();
    for (uint32_t index = 0; index < requests.size(); ++index) {
        const ShadowRequest& request = requests[index];
        const RenderGraphTextureHandle atlas =
            request.atlas == ShadowAtlasType::Directional
                ? directionalShadow
                : (request.atlas == ShadowAtlasType::Punctual ? punctualShadow : areaShadow);
        if (!atlas.valid()) {
            continue;
        }
        if (m_shadowGpuEcsMode) {
            addGpuShadowCullPass(graph, resources, index);
        }
        RenderGraphBuilder pass = graph.addRasterPass("Shadow " + std::to_string(index));
        pass.setDepthAttachment(atlas);
        pass.setRenderFunc([this, &scene, index](RenderGraphContext& context) {
            renderShadowPass(context.encoder(), context.viewId(), context.frameBuffer(), scene, index);
        });
    }
}

void ForwardRenderer::addGpuLightListPasses(RenderGraph& graph, const FramePassResources& resources) {
    if (!m_gpuLightListActive) {
        return;
    }

    const gfx::ProgramHandle aabbProgram =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::LightScreenAABB, 0, 0});
    const gfx::ProgramHandle bigTileProgram =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::LightBigTile, 0, 0});
    const gfx::ProgramHandle fptlProgram = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::LightFptl, 0, 0});
    const gfx::ProgramHandle clusterProgram =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::LightCluster, 0, 0});
    const uint16_t bigTileCountX = LightListBuilder::tileCount(m_viewState.renderWidth(), kLightBigTileSize);
    const uint16_t bigTileCountY = LightListBuilder::tileCount(m_viewState.renderHeight(), kLightBigTileSize);
    const uint16_t tileCountX = LightListBuilder::tileCount(m_viewState.renderWidth(), kLightTileSize);
    const uint16_t tileCountY = LightListBuilder::tileCount(m_viewState.renderHeight(), kLightTileSize);
    const uint16_t clusterTileCountX = LightListBuilder::tileCount(m_viewState.renderWidth(), kClusterTileSize);
    const uint16_t clusterTileCountY = LightListBuilder::tileCount(m_viewState.renderHeight(), kClusterTileSize);
    const bool clusterPass = m_lightClusterEnabled;
    if (m_gpuLightListBufferActive) {
        const gfx::ProgramHandle aabbBufferProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::LightScreenAABBBuffer, 0, 0});
        const gfx::ProgramHandle bigTileBufferProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::LightBigTileBuffer, 0, 0});
        const gfx::ProgramHandle fptlBufferProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::LightFptlBuffer, 0, 0});
        const gfx::ProgramHandle clusterBufferProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::LightClusterBuffer, 0, 0});
        const gfx::ProgramHandle indirectArgsProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::LightIndirectArgs, 0, 0});
        const bool clusterBufferPass = clusterPass;
        if (!aabbBufferProgram.valid() || !bigTileBufferProgram.valid() || !fptlBufferProgram.valid() ||
            !resources.lightData.valid() || !resources.lightScreenBoundsBuffer.valid() ||
            !resources.lightBigTileBuffer.valid() || !resources.lightFptlBuffer.valid() ||
            (clusterBufferPass && (!clusterBufferProgram.valid() || !resources.lightClusterBuffer.valid()))) {
            m_gpuLightListActive = false;
            m_gpuLightListBufferActive = false;
            m_gpuLightListPasses = 0;
            updateCpuLightList();
            if (!m_gpuLightListWarningLogged) {
                HBG_LOGW("gpu light list: buffer passes unavailable; falling back to the texture/CPU list");
                m_gpuLightListWarningLogged = true;
            }
            return;
        }

        graph.addComputePass("GPU Light Screen AABB Buffer")
            .readTexture(resources.lightData)
            .writeBuffer(resources.lightScreenBoundsBuffer)
            .allowCulling(false)
            .setRenderFunc([this, resources, aabbBufferProgram](RenderGraphContext& context) {
                gfx::Encoder& encoder = context.encoder();
                encoder.setViewRect(context.viewId(), 0, 0, context.width(), context.height());
                encoder.setViewFrameBuffer(context.viewId(), {});
                m_globalBinder.upload(m_globalUniforms);
                m_passBinder.upload(m_passUniforms);
                m_clusterBinder.upload(m_clusterUniforms);
                encoder.setTexture(5, m_lightDataSampler, context.texture(resources.lightData),
                                   BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
                encoder.setTexture(6, m_lightViewRowsSampler, m_lightViewRowsTexture,
                                   BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
                encoder.setStorageBuffer(1, context.buffer(resources.lightScreenBoundsBuffer), bgfx::Access::Write);
                encoder.dispatch(context.viewId(), aabbBufferProgram, 1, 1, 1);
            });

        graph.addComputePass("GPU Big Tile Light List Buffer")
            .readBuffer(resources.lightScreenBoundsBuffer)
            .readTexture(resources.lightData)
            .writeBuffer(resources.lightBigTileBuffer)
            .allowCulling(false)
            .setRenderFunc(
                [this, resources, bigTileBufferProgram, bigTileCountX, bigTileCountY](RenderGraphContext& context) {
                    gfx::Encoder& encoder = context.encoder();
                    encoder.setViewRect(context.viewId(), 0, 0, context.width(), context.height());
                    encoder.setViewFrameBuffer(context.viewId(), {});
                    m_globalBinder.upload(m_globalUniforms);
                    m_passBinder.upload(m_passUniforms);
                    m_clusterBinder.upload(m_clusterUniforms);
                    encoder.setStorageBuffer(1, context.buffer(resources.lightScreenBoundsBuffer), bgfx::Access::Read);
                    encoder.setStorageBuffer(2, context.buffer(resources.lightBigTileBuffer), bgfx::Access::Write);
                    encoder.setTexture(5, m_lightDataSampler, context.texture(resources.lightData),
                                       BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
                    encoder.dispatch(context.viewId(), bigTileBufferProgram, bigTileCountX, bigTileCountY, 1);
                });

        if (m_gpuLightListIndirectActive && resources.lightIndirectArgs.valid() && indirectArgsProgram.valid()) {
            graph.addComputePass("GPU Light List Indirect Args")
                .writeBuffer(resources.lightIndirectArgs)
                .allowCulling(false)
                .setRenderFunc([this, resources, indirectArgsProgram](RenderGraphContext& context) {
                    gfx::Encoder& encoder = context.encoder();
                    encoder.setViewRect(context.viewId(), 0, 0, context.width(), context.height());
                    encoder.setViewFrameBuffer(context.viewId(), {});
                    m_clusterBinder.upload(m_clusterUniforms);
                    encoder.setStorageBuffer(1, context.buffer(resources.lightIndirectArgs), bgfx::Access::Write);
                    encoder.dispatch(context.viewId(), indirectArgsProgram, 1, 1, 1);
                });
        }

        graph.addComputePass("GPU FPTL Light List Buffer")
            .readBuffer(resources.lightScreenBoundsBuffer)
            .readBuffer(resources.lightBigTileBuffer)
            .readTexture(resources.lightData)
            .writeBuffer(resources.lightFptlBuffer)
            .allowCulling(false)
            .setRenderFunc([this, resources, fptlBufferProgram, tileCountX, tileCountY,
                            indirect = m_gpuLightListIndirectActive &&
                                       resources.lightIndirectArgs.valid()](RenderGraphContext& context) {
                gfx::Encoder& encoder = context.encoder();
                encoder.setViewRect(context.viewId(), 0, 0, context.width(), context.height());
                encoder.setViewFrameBuffer(context.viewId(), {});
                m_globalBinder.upload(m_globalUniforms);
                m_passBinder.upload(m_passUniforms);
                m_clusterBinder.upload(m_clusterUniforms);
                encoder.setStorageBuffer(1, context.buffer(resources.lightScreenBoundsBuffer), bgfx::Access::Read);
                encoder.setStorageBuffer(2, context.buffer(resources.lightBigTileBuffer), bgfx::Access::Read);
                encoder.setStorageBuffer(3, context.buffer(resources.lightFptlBuffer), bgfx::Access::Write);
                encoder.setTexture(5, m_lightDataSampler, context.texture(resources.lightData),
                                   BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
                if (indirect) {
                    encoder.dispatchIndirect(context.viewId(), fptlBufferProgram,
                                             context.buffer(resources.lightIndirectArgs), 0, 1);
                } else {
                    encoder.dispatch(context.viewId(), fptlBufferProgram, tileCountX, tileCountY, 1);
                }
            });

        if (clusterBufferPass) {
            graph.addComputePass("GPU Light Cluster Buffer")
                .readBuffer(resources.lightScreenBoundsBuffer)
                .readBuffer(resources.lightBigTileBuffer)
                .readTexture(resources.lightData)
                .writeBuffer(resources.lightClusterBuffer)
                .allowCulling(false)
                .setRenderFunc([this, resources, clusterBufferProgram, clusterTileCountX,
                                clusterTileCountY](RenderGraphContext& context) {
                    gfx::Encoder& encoder = context.encoder();
                    encoder.setViewRect(context.viewId(), 0, 0, context.width(), context.height());
                    encoder.setViewFrameBuffer(context.viewId(), {});
                    m_globalBinder.upload(m_globalUniforms);
                    m_passBinder.upload(m_passUniforms);
                    m_clusterBinder.upload(m_clusterUniforms);
                    encoder.setStorageBuffer(1, context.buffer(resources.lightScreenBoundsBuffer), bgfx::Access::Read);
                    encoder.setStorageBuffer(2, context.buffer(resources.lightBigTileBuffer), bgfx::Access::Read);
                    encoder.setTexture(5, m_lightDataSampler, context.texture(resources.lightData),
                                       BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
                    encoder.setTexture(6, m_lightViewRowsSampler, m_lightViewRowsTexture,
                                       BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
                    encoder.setStorageBuffer(3, context.buffer(resources.lightClusterBuffer), bgfx::Access::Write);
                    encoder.dispatch(context.viewId(), clusterBufferProgram, clusterTileCountX, clusterTileCountY,
                                     kClusterSliceCount);
                });
        }

        m_gpuLightListPasses = (clusterBufferPass ? 4 : 3) + (m_gpuLightListIndirectActive ? 1 : 0);
        return;
    }

    if (!gpuLightListPathAvailable() || !aabbProgram.valid() || !bigTileProgram.valid() || !fptlProgram.valid() ||
        !resources.lightData.valid() || !resources.lightScreenBounds.valid() || !resources.lightBigTile.valid() ||
        !resources.lightList.valid() || bigTileCountX == 0 || bigTileCountY == 0 || tileCountX == 0 ||
        tileCountY == 0 ||
        (clusterPass && (!clusterProgram.valid() || !resources.clusterLightList.valid() || clusterTileCountX == 0 ||
                         clusterTileCountY == 0))) {
        m_gpuLightListActive = false;
        m_gpuLightListPasses = 0;
        updateCpuLightList();
        if (!m_gpuLightListWarningLogged) {
            HBG_LOGW("gpu light list: GPU passes unavailable; falling back to the CPU list");
            m_gpuLightListWarningLogged = true;
        }
        return;
    }

    graph.addComputePass("GPU Light Screen AABB")
        .readTexture(resources.lightData)
        .writeTexture(resources.lightScreenBounds)
        .allowCulling(false)
        .setRenderFunc([this, resources, aabbProgram](RenderGraphContext& context) {
            gfx::Encoder& encoder = context.encoder();
            encoder.setViewRect(context.viewId(), 0, 0, context.width(), context.height());
            encoder.setViewFrameBuffer(context.viewId(), {});

            m_globalBinder.upload(m_globalUniforms);
            m_passBinder.upload(m_passUniforms);
            m_clusterBinder.upload(m_clusterUniforms);
            encoder.setTexture(5, m_lightDataSampler, context.texture(resources.lightData),
                               BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
            encoder.setTexture(6, m_lightViewRowsSampler, m_lightViewRowsTexture,
                               BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
            encoder.setImage(1, context.texture(resources.lightScreenBounds), 0, bgfx::Access::Write,
                             gfx::TextureFormat::RGBA32F);
            encoder.dispatch(context.viewId(), aabbProgram, 1, 1, 1);
        });

    graph.addComputePass("GPU Big Tile Light List")
        .readTexture(resources.lightScreenBounds)
        .readTexture(resources.lightData)
        .writeTexture(resources.lightBigTile)
        .allowCulling(false)
        .setRenderFunc([this, resources, bigTileProgram, bigTileCountX, bigTileCountY](RenderGraphContext& context) {
            gfx::Encoder& encoder = context.encoder();
            encoder.setViewRect(context.viewId(), 0, 0, context.width(), context.height());
            encoder.setViewFrameBuffer(context.viewId(), {});

            m_globalBinder.upload(m_globalUniforms);
            m_passBinder.upload(m_passUniforms);
            m_clusterBinder.upload(m_clusterUniforms);
            encoder.setTexture(1, m_lightScreenBoundsSampler, context.texture(resources.lightScreenBounds),
                               BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
            encoder.setTexture(5, m_lightDataSampler, context.texture(resources.lightData),
                               BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
            encoder.setImage(2, context.texture(resources.lightBigTile), 0, bgfx::Access::Write,
                             gfx::TextureFormat::R32U);
            encoder.dispatch(context.viewId(), bigTileProgram, bigTileCountX, bigTileCountY, 1);
        });

    graph.addComputePass("GPU FPTL Light List")
        .readTexture(resources.lightScreenBounds)
        .readTexture(resources.lightBigTile)
        .readTexture(resources.lightData)
        .writeTexture(resources.lightList)
        .allowCulling(false)
        .setRenderFunc([this, resources, fptlProgram, tileCountX, tileCountY](RenderGraphContext& context) {
            gfx::Encoder& encoder = context.encoder();
            encoder.setViewRect(context.viewId(), 0, 0, context.width(), context.height());
            encoder.setViewFrameBuffer(context.viewId(), {});

            m_globalBinder.upload(m_globalUniforms);
            m_passBinder.upload(m_passUniforms);
            m_clusterBinder.upload(m_clusterUniforms);
            encoder.setTexture(1, m_lightScreenBoundsSampler, context.texture(resources.lightScreenBounds),
                               BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
            encoder.setTexture(2, m_lightBigTileSampler, context.texture(resources.lightBigTile),
                               BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
            encoder.setTexture(5, m_lightDataSampler, context.texture(resources.lightData),
                               BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
            encoder.setImage(3, context.texture(resources.lightList), 0, bgfx::Access::Write, gfx::TextureFormat::R32U);
            encoder.dispatch(context.viewId(), fptlProgram, tileCountX, tileCountY, 1);
        });

    if (clusterPass) {
        graph.addComputePass("GPU Light Cluster")
            .readTexture(resources.lightScreenBounds)
            .readTexture(resources.lightBigTile)
            .readTexture(resources.lightData)
            .writeTexture(resources.clusterLightList)
            .allowCulling(false)
            .setRenderFunc(
                [this, resources, clusterProgram, clusterTileCountX, clusterTileCountY](RenderGraphContext& context) {
                    gfx::Encoder& encoder = context.encoder();
                    encoder.setViewRect(context.viewId(), 0, 0, context.width(), context.height());
                    encoder.setViewFrameBuffer(context.viewId(), {});

                    m_globalBinder.upload(m_globalUniforms);
                    m_passBinder.upload(m_passUniforms);
                    m_clusterBinder.upload(m_clusterUniforms);
                    encoder.setTexture(1, m_lightScreenBoundsSampler, context.texture(resources.lightScreenBounds),
                                       BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
                    encoder.setTexture(2, m_lightBigTileSampler, context.texture(resources.lightBigTile),
                                       BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
                    encoder.setTexture(5, m_lightDataSampler, context.texture(resources.lightData),
                                       BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
                    encoder.setTexture(6, m_lightViewRowsSampler, m_lightViewRowsTexture,
                                       BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
                    encoder.setImage(3, context.texture(resources.clusterLightList), 0, bgfx::Access::Write,
                                     gfx::TextureFormat::R32U);
                    encoder.dispatch(context.viewId(), clusterProgram, clusterTileCountX, clusterTileCountY,
                                     kClusterSliceCount);
                });
    }

    m_gpuLightListPasses = clusterPass ? 4 : 3;
}

RenderGraphTextureHandle ForwardRenderer::addContactShadowPass(RenderGraph& graph, const FramePassResources& resources,
                                                               bool deferred) {
    const bool lightListAvailable = m_gpuLightListBufferActive
                                        ? resources.lightFptlBuffer.valid()
                                        : (resources.lightList.valid() && m_lightListTexture.valid());
    if (!contactShadowsActive() || !m_frameSettings.isEnabled(FrameSettingsField::OpaqueObjects) ||
        !resources.depth.valid() || !resources.lightData.valid() || !lightListAvailable) {
        return {};
    }

    const gfx::ProgramHandle program = lightListProgram(shader::PassId::ContactShadows);
    if (!program.valid()) {
        if (!m_contactShadowLogged) {
            HBG_LOGW("contact shadows: compute program is invalid; skipping");
            m_contactShadowLogged = true;
        }
        return deferred ? resources.gbuffer[1] : RenderGraphTextureHandle{};
    }

    const bool halfResolution = m_shadowSettings.contactShadows.halfResolution;
    const std::array<uint32_t, 2> resolution =
        contactShadowResolution(m_viewState.renderWidth(), m_viewState.renderHeight(), halfResolution);
    m_contactShadowWidth = static_cast<uint16_t>(resolution[0]);
    m_contactShadowHeight = static_cast<uint16_t>(resolution[1]);

    RenderGraphTextureHandle output;
    if (deferred) {
        output = resources.gbuffer[1];
        if (!output.valid()) {
            return {};
        }
    } else {
        gfx::TextureDesc desc;
        desc.width = static_cast<uint16_t>(resolution[0]);
        desc.height = static_cast<uint16_t>(resolution[1]);
        desc.format = gfx::TextureFormat::RGBA8;
        desc.computeWrite = true;
        desc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
        desc.name = "contactShadows";
        output = graph.createTexture(desc, "Contact Shadows");
        if (!output.valid()) {
            return {};
        }
    }

    RenderGraphBuilder pass = graph.addComputePass("Contact Shadows");
    pass.readTexture(resources.depth);
    pass.readTexture(resources.lightData);
    if (m_gpuLightListBufferActive && resources.lightFptlBuffer.valid()) {
        pass.readBuffer(resources.lightFptlBuffer);
    } else if (resources.lightList.valid()) {
        pass.readTexture(resources.lightList);
    }
    if (deferred) {
        pass.readTexture(output);
    }
    pass.writeTexture(output);
    pass.setViewSize(static_cast<uint16_t>(resolution[0]), static_cast<uint16_t>(resolution[1]));
    pass.setRenderFunc([this, output, resources, deferred, halfResolution, resolution](RenderGraphContext& context) {
        renderContactShadowPass(context.encoder(), context.viewId(), context.texture(output),
                                context.texture(resources.depth), context.texture(resources.lightData),
                                context.texture(resources.lightList), deferred, halfResolution,
                                static_cast<uint16_t>(resolution[0]), static_cast<uint16_t>(resolution[1]));
    });
    if (!m_contactShadowLogged && m_frameIndex == 0) {
        HBG_LOGI("contact shadows: {}x{} {}", resolution[0], resolution[1],
                 halfResolution ? "half-resolution" : "full-resolution");
        m_contactShadowLogged = true;
    }
    return output;
}

void ForwardRenderer::addShadowAtlasClearPass(RenderGraph& graph, RenderGraphTextureHandle atlas, uint16_t size) {
    if (!atlas.valid() || size == 0) {
        return;
    }
    RenderGraphBuilder pass = graph.addRasterPass("Debug Shadow Atlas Clear");
    pass.setDepthAttachment(atlas);
    pass.allowCulling(false);
    pass.setRenderFunc([size](RenderGraphContext& context) {
        gfx::Encoder& encoder = context.encoder();
        const bgfx::ViewId view = context.viewId();
        encoder.setViewRect(view, 0, 0, size, size);
        encoder.setViewFrameBuffer(view, context.frameBuffer());
        encoder.setViewClear(view, BGFX_CLEAR_DEPTH, 0x000000ff, 1.0f, 0);
        encoder.touch(view);
    });
}

void ForwardRenderer::addClearPass(RenderGraph& graph, RenderGraphTextureHandle color, RenderGraphTextureHandle depth,
                                   bool debugBlack) {
    RenderGraphBuilder pass = graph.addRasterPass("Scene Clear");
    pass.setColorAttachment(color);
    pass.setDepthAttachment(depth);
    const uint32_t clearColor = packClearColor(Vec3(m_clearColor.x, m_clearColor.y, m_clearColor.z));
    pass.setRenderFunc([debugBlack, clearColor](RenderGraphContext& context) {
        gfx::Encoder& encoder = context.encoder();
        const bgfx::ViewId view = context.viewId();
        encoder.setViewRect(view, 0, 0, context.width(), context.height());
        encoder.setViewFrameBuffer(view, context.frameBuffer());
        encoder.setViewClear(view, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, debugBlack ? 0x000000ff : clearColor, 1.0f, 0);
        encoder.touch(view);
    });
}

void ForwardRenderer::addPrepassPass(RenderGraph& graph, RenderGraphTextureHandle normal,
                                     RenderGraphTextureHandle depth, const RenderScene& scene, bool depthOnly) {
    if (!m_frameSettings.isEnabled(FrameSettingsField::OpaqueObjects) || m_prepassDrawList.empty()) {
        return;
    }
    RenderGraphBuilder pass = graph.addRasterPass("Forward Depth Prepass");
    if (!depthOnly && normal.valid()) {
        pass.setColorAttachment(normal);
    }
    pass.readTexture(depth);
    pass.setDepthAttachment(depth);
    pass.allowCulling(false);
    pass.setRenderFunc([this, &scene, depthOnly](RenderGraphContext& context) {
        renderPrepass(context.encoder(), context.viewId(), context.frameBuffer(), scene, depthOnly);
    });
}

void ForwardRenderer::addObjectsMotionVectorsPass(RenderGraph& graph, RenderGraphTextureHandle motionVector,
                                                  RenderGraphTextureHandle depth, const RenderScene& scene) {
    if (!objectMotionVectorsActive() || m_motionVectorDrawList.empty()) {
        return;
    }
    RenderGraphBuilder pass = graph.addRasterPass("Objects Motion Vectors");
    pass.setColorAttachment(motionVector);
    pass.readTexture(depth);
    pass.setDepthAttachment(depth);
    pass.allowCulling(false);
    pass.setRenderFunc([this, &scene](RenderGraphContext& context) {
        renderObjectsMotionVectors(context.encoder(), context.viewId(), context.frameBuffer(), scene);
    });
}

void ForwardRenderer::addCameraMotionVectorsPass(RenderGraph& graph, RenderGraphTextureHandle motionVector,
                                                 RenderGraphTextureHandle depth,
                                                 RenderGraphTextureHandle depthPyramid) {
    if (!motionVectorsActive()) {
        return;
    }
    const RenderGraphTextureHandle depthSource = depthPyramid.valid() ? depthPyramid : depth;
    if (!depthSource.valid()) {
        return;
    }
    RenderGraphBuilder pass = graph.addRasterPass("Camera Motion Vectors");
    pass.setColorAttachment(motionVector);
    pass.setDepthAttachment(depth);
    pass.readTexture(depthSource);
    pass.allowCulling(false);
    const bool cameraOnly = !objectMotionVectorsActive() || m_motionVectorDrawList.empty();
    pass.setRenderFunc([this, depthSource, cameraOnly](RenderGraphContext& context) {
        renderCameraMotionVectors(context.encoder(), context.viewId(), context.frameBuffer(),
                                  context.texture(depthSource), cameraOnly);
    });
}

void ForwardRenderer::addDepthPyramidPasses(RenderGraph& graph, RenderGraphTextureHandle depth,
                                            RenderGraphTextureHandle depthPyramid) {
    if (!m_frameSettings.isEnabled(FrameSettingsField::OpaqueObjects) || m_prepassDrawList.empty()) {
        return;
    }
    const uint16_t renderWidth = m_viewState.renderWidth();
    const uint16_t renderHeight = m_viewState.renderHeight();
    m_depthPyramidMipCount = depthPyramidMipCount(renderWidth, renderHeight);

    for (uint16_t mip = 0; mip < m_depthPyramidMipCount; ++mip) {
        const uint16_t targetWidth = depthPyramidMipDimension(renderWidth, static_cast<uint8_t>(mip));
        const uint16_t targetHeight = depthPyramidMipDimension(renderHeight, static_cast<uint8_t>(mip));

        if (mip == 0) {
            RenderGraphBuilder pass = graph.addRasterPass("Depth Pyramid Copy");
            pass.setColorAttachment(depthPyramid, 0, 0);
            pass.readTexture(depth);
            pass.allowCulling(false);
            pass.setRenderFunc(
                [this, depth, renderWidth, renderHeight, targetWidth, targetHeight](RenderGraphContext& context) {
                    renderDepthPyramidMip(context.encoder(), context.viewId(), context.frameBuffer(),
                                          context.texture(depth), renderWidth, renderHeight, targetWidth, targetHeight,
                                          0, true);
                });
            continue;
        }

        const uint8_t sourceMip = static_cast<uint8_t>(mip - 1);
        const uint16_t sourceWidth = depthPyramidMipDimension(renderWidth, sourceMip);
        const uint16_t sourceHeight = depthPyramidMipDimension(renderHeight, sourceMip);
        gfx::TextureDesc scratchDesc;
        scratchDesc.width = sourceWidth;
        scratchDesc.height = sourceHeight;
        scratchDesc.format = selectDepthPyramidFormat();
        scratchDesc.renderTarget = true;
        scratchDesc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
        scratchDesc.name = "prepass.depthPyramidScratch";
        const RenderGraphTextureHandle scratch =
            graph.createTexture(scratchDesc, "Depth Pyramid Scratch " + std::to_string(mip));

        RenderGraphBuilder copyPass = graph.addRasterPass("Depth Pyramid Read " + std::to_string(mip));
        copyPass.setColorAttachment(scratch);
        copyPass.readTexture(depthPyramid);
        copyPass.allowCulling(false);
        copyPass.setRenderFunc([this, depthPyramid, sourceWidth, sourceHeight, sourceMip](RenderGraphContext& context) {
            renderDepthPyramidMip(context.encoder(), context.viewId(), context.frameBuffer(),
                                  context.texture(depthPyramid), sourceWidth, sourceHeight, sourceWidth, sourceHeight,
                                  sourceMip, true);
        });

        RenderGraphBuilder downsamplePass = graph.addRasterPass("Depth Pyramid Mip " + std::to_string(mip));
        downsamplePass.setColorAttachment(depthPyramid, 0, mip);
        downsamplePass.readTexture(scratch);
        downsamplePass.allowCulling(false);
        downsamplePass.setRenderFunc([this, scratch, sourceWidth, sourceHeight, targetWidth,
                                      targetHeight](RenderGraphContext& context) {
            renderDepthPyramidMip(context.encoder(), context.viewId(), context.frameBuffer(), context.texture(scratch),
                                  sourceWidth, sourceHeight, targetWidth, targetHeight, 0, false);
        });
    }
}

void ForwardRenderer::addSkyPass(RenderGraph& graph, RenderGraphTextureHandle color,
                                 RenderGraphTextureHandle environment) {
    if (!m_skyManager.valid() || !color.valid() || !environment.valid()) {
        return;
    }

    RenderGraphBuilder pass = graph.addRasterPass("Sky");
    pass.setColorAttachment(color);
    pass.readTexture(environment);
    pass.setRenderFunc([this, environment](RenderGraphContext& context) {
        renderSkyPass(context.encoder(), context.viewId(), context.frameBuffer(), context.texture(environment));
    });
}

RenderGraphTextureHandle ForwardRenderer::addVolumetricFogPass(RenderGraph& graph, const FramePassResources& resources,
                                                               RenderGraphTextureHandle color,
                                                               const RenderScene& scene) {
    if (!m_volumetricFogActive || !color.valid() || !resources.depth.valid() || !resources.fullscreen.valid() ||
        !m_fogSourceSampler.valid() || !m_fogHistorySampler.valid() || !m_fogLowResSampler.valid()) {
        return {};
    }

    const gfx::ProgramHandle compositeProgram =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::VolumetricFogComposite, 0, 0});
    if (!compositeProgram.valid()) {
        if (!m_volumetricFogLogged) {
            HBG_LOGW("volumetric fog: shader program is unavailable");
            m_volumetricFogLogged = true;
        }
        return {};
    }

    const uint16_t renderWidth = m_viewState.renderWidth();
    const uint16_t renderHeight = m_viewState.renderHeight();
    if (renderWidth == 0 || renderHeight == 0) {
        return {};
    }

    const float resolutionScale = std::clamp(m_volumetricFogSettings.resolutionScale, 0.25f, 1.0f);
    const uint16_t fogWidth = static_cast<uint16_t>(
        std::max(1, static_cast<int>(std::lround(static_cast<float>(renderWidth) * resolutionScale))));
    const uint16_t fogHeight = static_cast<uint16_t>(
        std::max(1, static_cast<int>(std::lround(static_cast<float>(renderHeight) * resolutionScale))));
    if (!ensureVolumetricFogHistory(fogWidth, fogHeight)) {
        if (!m_volumetricFogLogged) {
            HBG_LOGW("volumetric fog: history resources are unavailable");
            m_volumetricFogLogged = true;
        }
        return {};
    }

    if (!m_viewState.historyValid()) {
        m_fogHistoryValid = false;
    }

    const GpuLightData& lightData = m_lightBuilder.data();
    const bool punctualLights =
        m_volumetricFogSettings.punctualLights && m_lightDataTexture.valid() && lightData.punctualCount > 0;
    const bool useCluster = punctualLights && m_lightClusterEnabled && m_clusterUniforms.depthParams.w > 0.5f;
    const bool fogTexturePath = !m_gpuLightListBufferActive;
    const gfx::ProgramHandle raymarchProgram = lightListProgram(shader::PassId::VolumetricFog, 0);
    if (!raymarchProgram.valid()) {
        if (!m_volumetricFogLogged) {
            HBG_LOGW("volumetric fog: light-list shader variant is unavailable");
            m_volumetricFogLogged = true;
        }
        return {};
    }
    const RenderGraphTextureHandle punctualLightList = useCluster ? resources.clusterLightList : resources.lightList;
    const RenderGraphBufferHandle punctualLightBuffer =
        useCluster ? resources.lightClusterBuffer : resources.lightFptlBuffer;
    const bool historyValid = m_fogHistoryValid && m_viewState.historyValid();
    const bool temporalActive = m_volumetricFogSettings.temporal && historyValid && resources.motionVector.valid();
    m_volumetricFogWidth = fogWidth;
    m_volumetricFogHeight = fogHeight;
    m_volumetricFogTemporalActive = temporalActive;
    m_volumetricFogPunctualLights =
        punctualLights ? std::min(lightData.punctualCount, m_volumetricFogSettings.maxPunctualLights) : 0;
    updateVolumetricFogUniforms(true, temporalActive, temporalActive, punctualLights, fogWidth, fogHeight);
    uint32_t localVolumeCount = 0;
    updateLocalFogUniforms(scene, localVolumeCount);
    m_volumetricFogLocalVolumes = localVolumeCount;
    m_volumetricFogLocalMasks = localVolumeCount > 0 ? m_localFogMaskCount : 0;
    m_fogUniforms.params3.w =
        (m_volumetricFogSettings.punctualShadows && resources.punctualShadow.valid() && resources.shadowContext.valid())
            ? 1.0f
            : 0.0f;
    m_fogUniforms.params5.z = useCluster ? 1.0f : 0.0f;

    const uint32_t previousIndex = m_fogHistoryIndex;
    const uint32_t nextIndex = previousIndex ^ 1u;
    const RenderGraphTextureHandle previous =
        graph.importTexture(m_fogHistoryTextures[previousIndex], "Volumetric Fog History Previous");
    const RenderGraphTextureHandle next =
        graph.importTexture(m_fogHistoryTextures[nextIndex], "Volumetric Fog History");
    const bool readHistory = temporalActive && m_fogHistoryTextures[previousIndex].valid();

    RenderGraphBuilder raymarch = graph.addRasterPass("Volumetric Fog Raymarch");
    raymarch.setColorAttachment(next);
    raymarch.readTexture(resources.depth);
    if (readHistory) {
        raymarch.readTexture(previous);
    }
    if (temporalActive) {
        raymarch.readTexture(resources.motionVector);
    }
    if (punctualLights) {
        raymarch.readTexture(resources.lightData);
        if (!fogTexturePath && punctualLightBuffer.valid()) {
            raymarch.readBuffer(punctualLightBuffer);
        } else if (punctualLightList.valid()) {
            raymarch.readTexture(punctualLightList);
        }
    }
    if (resources.directionalShadow.valid()) {
        raymarch.readTexture(resources.directionalShadow);
    }
    if (resources.punctualShadow.valid()) {
        raymarch.readTexture(resources.punctualShadow);
    }
    if (resources.shadowContext.valid()) {
        raymarch.readBuffer(resources.shadowContext);
    }
    raymarch.readBuffer(resources.fullscreen);
    raymarch.setViewSize(fogWidth, fogHeight);
    raymarch.allowCulling(false);
    raymarch.setRenderFunc([this, resources, previous, next, readHistory, temporalActive, punctualLights, useCluster,
                            fogTexturePath, localVolumeCount, fogWidth, fogHeight,
                            raymarchProgram](RenderGraphContext& context) {
        gfx::Encoder& encoder = context.encoder();
        const bgfx::ViewId view = context.viewId();
        encoder.setViewRect(view, 0, 0, fogWidth, fogHeight);
        encoder.setViewFrameBuffer(view, context.frameBuffer());
        encoder.setViewClear(view, BGFX_CLEAR_COLOR, 0x000000ff, 1.0f, 0);
        encoder.touch(view);
        encoder.setState(gfx::state::kFullscreen);
        m_globalBinder.upload(m_globalUniforms);
        m_passBinder.upload(m_passUniforms);
        m_clusterBinder.upload(m_clusterUniforms);
        m_environmentBinder.upload(m_environmentUniforms);
        m_fogBinder.upload(m_fogUniforms);
        encoder.setTexture(2, m_depthSourceSampler, context.texture(resources.depth),
                           BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        if (temporalActive && resources.motionVector.valid() && m_motionVectorSampler.valid()) {
            encoder.setTexture(3, m_motionVectorSampler, context.texture(resources.motionVector),
                               BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        }
        if (readHistory && m_fogHistorySampler.valid()) {
            encoder.setTexture(4, m_fogHistorySampler, context.texture(previous), BGFX_SAMPLER_UVW_CLAMP);
        }
        if (punctualLights && resources.lightData.valid() && m_lightDataSampler.valid()) {
            encoder.setTexture(5, m_lightDataSampler, context.texture(resources.lightData),
                               BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        }
        if (resources.directionalShadow.valid() && m_shadowSampler.valid()) {
            encoder.setTexture(6, m_shadowSampler, context.texture(resources.directionalShadow),
                               BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        }
        if (punctualLights) {
            if (fogTexturePath) {
                bindLightListTexture(encoder, useCluster);
            } else {
                bindLightList(encoder, useCluster);
            }
        }
        if (resources.shadowContext.valid()) {
            encoder.setStorageBuffer(8, context.buffer(resources.shadowContext), bgfx::Access::Read);
        }
        if (resources.punctualShadow.valid() && m_shadowPunctualSampler.valid()) {
            encoder.setTexture(9, m_shadowPunctualSampler, context.texture(resources.punctualShadow),
                               BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        }
        if (localVolumeCount > 0) {
            for (std::size_t index = 0; index < m_fogMaskSamplers.size(); ++index) {
                if (!m_fogMaskSamplers[index].valid()) {
                    continue;
                }
                const bool used = index < m_localFogMaskCount && m_fogMaskTextures[index].valid();
                const gfx::TextureHandle texture = used ? m_fogMaskTextures[index] : m_fogMaskFallback;
                if (texture.valid()) {
                    encoder.setTexture(static_cast<uint8_t>(10 + index), m_fogMaskSamplers[index], texture,
                                       BGFX_SAMPLER_UVW_CLAMP);
                }
            }
        }
        encoder.setVertexBuffer(0, context.buffer(resources.fullscreen));
        encoder.submit(view, raymarchProgram);
    });

    gfx::TextureDesc desc;
    desc.width = renderWidth;
    desc.height = renderHeight;
    desc.format = selectHdrFormat();
    desc.renderTarget = true;
    desc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    desc.name = "atmosphere.volumetricFog.composite";
    const RenderGraphTextureHandle output = graph.createTexture(desc, "Volumetric Fog Composite");

    RenderGraphBuilder composite = graph.addRasterPass("Volumetric Fog Composite");
    composite.setColorAttachment(output);
    composite.readTexture(color);
    composite.readTexture(next);
    composite.readTexture(resources.depth);
    composite.readBuffer(resources.fullscreen);
    composite.setViewSize(renderWidth, renderHeight);
    composite.allowCulling(false);
    composite.setRenderFunc(
        [this, color, next, resources, renderWidth, renderHeight, compositeProgram](RenderGraphContext& context) {
            gfx::Encoder& encoder = context.encoder();
            const bgfx::ViewId view = context.viewId();
            encoder.setViewRect(view, 0, 0, renderWidth, renderHeight);
            encoder.setViewFrameBuffer(view, context.frameBuffer());
            encoder.setViewClear(view, BGFX_CLEAR_COLOR, 0x000000ff, 1.0f, 0);
            encoder.touch(view);
            encoder.setState(gfx::state::kFullscreen);
            m_globalBinder.upload(m_globalUniforms);
            m_fogBinder.upload(m_fogUniforms);
            encoder.setTexture(0, m_fogSourceSampler, context.texture(color), BGFX_SAMPLER_UVW_CLAMP);
            encoder.setTexture(1, m_fogLowResSampler, context.texture(next), BGFX_SAMPLER_UVW_CLAMP);
            encoder.setTexture(2, m_depthSourceSampler, context.texture(resources.depth),
                               BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
            encoder.setVertexBuffer(0, context.buffer(resources.fullscreen));
            encoder.submit(view, compositeProgram);
        });

    m_fogHistoryIndex = nextIndex;
    m_fogHistoryValid = true;
    ++m_fogHistoryFrame;
    return output;
}

void ForwardRenderer::addGBufferClearPass(RenderGraph& graph, const std::array<RenderGraphTextureHandle, 4>& gbuffer,
                                          RenderGraphTextureHandle depth, RenderGraphBufferHandle fullscreen) {
    if (!std::all_of(gbuffer.begin(), gbuffer.end(),
                     [](RenderGraphTextureHandle texture) { return texture.valid(); }) ||
        !depth.valid() || !fullscreen.valid()) {
        return;
    }
    RenderGraphBuilder pass = graph.addRasterPass("GBuffer Clear");
    for (std::size_t index = 0; index < gbuffer.size(); ++index) {
        pass.setColorAttachment(gbuffer[index], static_cast<uint8_t>(index));
    }
    pass.readTexture(depth);
    pass.setDepthAttachment(depth);
    pass.readBuffer(fullscreen);
    pass.allowCulling(false);
    const gfx::ProgramHandle clearProgram =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::GBufferClear, 0, 0});
    const bool useShader = clearProgram.valid();
    pass.setRenderFunc([this, useShader, fullscreen, clearProgram](RenderGraphContext& context) {
        renderGBufferClear(context.encoder(), context.viewId(), context.frameBuffer(), useShader);
        if (useShader) {
            context.encoder().setVertexBuffer(0, context.buffer(fullscreen));
            context.encoder().submit(context.viewId(), clearProgram);
        }
    });
}

void ForwardRenderer::addDecalPasses(RenderGraph& graph, const FramePassResources& resources,
                                     const RenderScene& scene) {
    if (!std::all_of(resources.decal.begin(), resources.decal.end(),
                     [](RenderGraphTextureHandle texture) { return texture.valid(); }) ||
        !resources.depth.valid() || !resources.depthPyramid.valid() || !resources.fullscreen.valid() ||
        scene.decals.empty()) {
        return;
    }

    RenderGraphBuilder clear = graph.addRasterPass("DBuffer Clear");
    for (std::size_t index = 0; index < resources.decal.size(); ++index) {
        clear.setColorAttachment(resources.decal[index], static_cast<uint8_t>(index));
    }
    clear.readBuffer(resources.fullscreen);
    clear.allowCulling(false);
    clear.setRenderFunc([this](RenderGraphContext& context) {
        renderDecalClear(context.encoder(), context.viewId(), context.frameBuffer());
    });

    for (std::size_t index = 0; index < scene.decals.size(); ++index) {
        if (!scene.decals[index].enabled) {
            continue;
        }
        RenderGraphBuilder pass = graph.addRasterPass("Decal " + scene.decals[index].name);
        for (std::size_t target = 0; target < resources.decal.size(); ++target) {
            pass.setColorAttachment(resources.decal[target], static_cast<uint8_t>(target));
        }
        pass.readTexture(resources.depthPyramid);
        pass.allowCulling(false);
        pass.setRenderFunc([this, &scene, index, resources](RenderGraphContext& context) {
            renderDecalPass(context.encoder(), context.viewId(), context.frameBuffer(), scene, index,
                            context.texture(resources.depthPyramid));
        });
    }
}

void ForwardRenderer::addGBufferPass(RenderGraph& graph, const FramePassResources& resources,
                                     const RenderScene& scene) {
    if (!m_frameSettings.isEnabled(FrameSettingsField::OpaqueObjects) || m_gbufferDrawList.empty() ||
        !resources.depth.valid()) {
        return;
    }
    if (!std::all_of(resources.gbuffer.begin(), resources.gbuffer.end(),
                     [](RenderGraphTextureHandle texture) { return texture.valid(); })) {
        return;
    }

    const bool decals = std::all_of(resources.decal.begin(), resources.decal.end(),
                                    [](RenderGraphTextureHandle texture) { return texture.valid(); });
    RenderGraphBuilder pass = graph.addRasterPass(decals ? "GBuffer + Decals" : "GBuffer");
    for (std::size_t index = 0; index < resources.gbuffer.size(); ++index) {
        pass.setColorAttachment(resources.gbuffer[index], static_cast<uint8_t>(index));
    }
    pass.readTexture(resources.depth);
    pass.setDepthAttachment(resources.depth);
    if (decals) {
        for (RenderGraphTextureHandle decal : resources.decal) {
            pass.readTexture(decal);
        }
    }
    pass.allowCulling(false);
    pass.setRenderFunc([this, &scene, decals](RenderGraphContext& context) {
        renderGBufferPass(context.encoder(), context.viewId(), context.frameBuffer(), scene, decals);
    });
}

void ForwardRenderer::addGBufferLightmapPass(RenderGraph& graph, const FramePassResources& resources,
                                             const RenderScene& scene) {
    if (!resources.gbufferLightmap.valid() || !resources.gbufferShadowMask.valid() || !resources.depth.valid() ||
        m_gbufferDrawList.empty()) {
        return;
    }
    bool hasLightingBatch = false;
    for (const DrawItem& item : m_gbufferDrawList.items()) {
        if ((item.instancePropertyMask & (kInstanceLightmapPropertyMask | kInstanceSHPropertyMask)) != 0) {
            hasLightingBatch = true;
            break;
        }
    }
    if (!hasLightingBatch) {
        return;
    }
    const gfx::ProgramHandle program =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::GBufferLightmap, 0, 0});
    if (!program.valid()) {
        return;
    }

    RenderGraphBuilder pass = graph.addRasterPass("GBuffer Lightmap");
    pass.setColorAttachment(resources.gbufferLightmap, 0);
    pass.setColorAttachment(resources.gbufferShadowMask, 1);
    pass.readTexture(resources.depth);
    pass.setDepthAttachment(resources.depth);
    pass.allowCulling(false);
    pass.setRenderFunc([this, &scene, program](RenderGraphContext& context) {
        renderGBufferLightmapPass(context.encoder(), context.viewId(), context.frameBuffer(), scene);
    });
}

void ForwardRenderer::addGBufferShadowMaskPass(RenderGraph& graph, const FramePassResources& resources) {
    m_deferredStaticShadowMaskActive = false;
    if (!resources.gbufferLightmap.valid() || !resources.gbufferShadowMask.valid() || !resources.fullscreen.valid() ||
        !m_fullscreenVertexBuffer.valid() || m_gbufferDrawList.empty()) {
        return;
    }
    bool hasLightmapBatch = false;
    bool hasSHBatch = false;
    for (const DrawItem& item : m_gbufferDrawList.items()) {
        if (!item.instancePropertyTexture) {
            continue;
        }
        if ((item.instancePropertyMask & kInstanceLightmapPropertyMask) != 0) {
            hasLightmapBatch = true;
        }
        if ((item.instancePropertyMask & kInstanceSHPropertyMask) != 0) {
            hasSHBatch = true;
        }
    }
    const bool hasStaticShadowMask =
        (hasLightmapBatch && m_lightmapParams.z > 0.5f && hasLightmapTexture()) || hasSHBatch;
    if (!hasLightmapBatch && !hasSHBatch) {
        return;
    }
    const gfx::ProgramHandle program =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::GBufferShadowMask, 0, 0});
    if (!program.valid()) {
        return;
    }

    RenderGraphBuilder pass = graph.addRasterPass("GBuffer Static Lighting Clear");
    pass.setColorAttachment(resources.gbufferLightmap, 0);
    pass.setColorAttachment(resources.gbufferShadowMask, 1);
    pass.readBuffer(resources.fullscreen);
    pass.allowCulling(false);
    pass.setRenderFunc([this, program](RenderGraphContext& context) {
        renderGBufferShadowMask(context.encoder(), context.viewId(), context.frameBuffer());
    });
    m_deferredStaticShadowMaskActive = hasStaticShadowMask && m_shadowSettings.directionalFilter != ShadowFilter::Pcss;
}

void ForwardRenderer::addSSAOPasses(RenderGraph& graph, FramePassResources& resources) {
    if (!resources.ssao.valid() || !resources.ssaoRaw.valid() || !resources.ssaoBlur.valid() ||
        !resources.depthPyramid.valid() || !resources.gbuffer[2].valid() || !resources.fullscreen.valid()) {
        return;
    }
    if (!m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSAO, 0, 0}).valid() ||
        !m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSAOBlur, 0, 0}).valid() ||
        !m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSAOUpsample, 0, 0}).valid()) {
        return;
    }

    const std::array<uint16_t, 2> resolution =
        ssaoResolution(m_viewState.renderWidth(), m_viewState.renderHeight(), m_ssaoSettings.halfResolution);

    RenderGraphBuilder trace = graph.addRasterPass("SSAO");
    trace.setColorAttachment(resources.ssaoRaw);
    trace.readTexture(resources.depthPyramid);
    trace.readTexture(resources.gbuffer[2]);
    trace.readBuffer(resources.fullscreen);
    trace.setViewSize(resolution[0], resolution[1]);
    trace.allowCulling(false);
    trace.setRenderFunc([this, resources](RenderGraphContext& context) {
        renderSSAOPass(context.encoder(), context.viewId(), context.frameBuffer(), context.width(), context.height(),
                       context.texture(resources.depthPyramid), context.texture(resources.gbuffer[2]));
    });

    RenderGraphBuilder blur = graph.addRasterPass("SSAO Blur");
    blur.setColorAttachment(resources.ssaoBlur);
    blur.readTexture(resources.ssaoRaw);
    blur.readTexture(resources.depthPyramid);
    blur.readTexture(resources.gbuffer[2]);
    blur.readBuffer(resources.fullscreen);
    blur.setViewSize(resolution[0], resolution[1]);
    blur.allowCulling(false);
    blur.setRenderFunc([this, resources](RenderGraphContext& context) {
        renderSSAOBlurPass(context.encoder(), context.viewId(), context.frameBuffer(), context.width(),
                           context.height(), context.texture(resources.ssaoRaw),
                           context.texture(resources.depthPyramid), context.texture(resources.gbuffer[2]));
    });

    RenderGraphTextureHandle upsampleInput = resources.ssaoBlur;
    const bool temporal = m_ssaoTemporalActive && resources.motionVector.valid() && m_ssaoHistoryTextures[0].valid() &&
                          m_ssaoHistoryTextures[1].valid() && m_ssaoHistoryWidth == resolution[0] &&
                          m_ssaoHistoryHeight == resolution[1];
    if (temporal) {
        const uint32_t previousIndex = m_ssaoHistoryIndex;
        const uint32_t nextIndex = previousIndex ^ 1u;
        const RenderGraphTextureHandle previous =
            graph.importTexture(m_ssaoHistoryTextures[previousIndex], "SSAO History Previous");
        const RenderGraphTextureHandle next = graph.importTexture(m_ssaoHistoryTextures[nextIndex], "SSAO History");
        const bool historyValid = m_ssaoHistoryValid && m_ssaoHistoryFrame > 0 && m_viewState.historyValid();
        if (historyValid) {
            resources.ssaoHistoryPrevious = previous;
        }

        RenderGraphBuilder temporalPass = graph.addRasterPass("SSAO Temporal");
        temporalPass.setColorAttachment(next);
        temporalPass.readTexture(resources.ssaoBlur);
        temporalPass.readTexture(resources.depthPyramid);
        temporalPass.readTexture(resources.motionVector);
        temporalPass.readTexture(previous);
        temporalPass.readBuffer(resources.fullscreen);
        temporalPass.setViewSize(resolution[0], resolution[1]);
        temporalPass.allowCulling(false);
        temporalPass.setRenderFunc([this, resources, previous, historyValid](RenderGraphContext& context) {
            renderSSAOTemporalPass(context.encoder(), context.viewId(), context.frameBuffer(), context.width(),
                                   context.height(), context.texture(resources.ssaoBlur),
                                   context.texture(resources.depthPyramid), context.texture(resources.motionVector),
                                   context.texture(previous), historyValid);
        });

        m_ssaoHistoryIndex = nextIndex;
        m_ssaoHistoryValid = true;
        ++m_ssaoHistoryFrame;
        resources.ssaoHistory = next;
        upsampleInput = next;
    } else {
        m_ssaoHistoryValid = false;
    }

    RenderGraphBuilder upsample = graph.addRasterPass("SSAO Upsample");
    upsample.setColorAttachment(resources.ssao);
    upsample.readTexture(upsampleInput);
    upsample.readTexture(resources.depthPyramid);
    upsample.readTexture(resources.gbuffer[2]);
    upsample.readBuffer(resources.fullscreen);
    upsample.allowCulling(false);
    upsample.setRenderFunc([this, resources, upsampleInput](RenderGraphContext& context) {
        renderSSAOUpsamplePass(context.encoder(), context.viewId(), context.frameBuffer(), context.width(),
                               context.height(), context.texture(upsampleInput),
                               context.texture(resources.depthPyramid), context.texture(resources.gbuffer[2]));
    });
}

void ForwardRenderer::addSSGIPasses(RenderGraph& graph, FramePassResources& resources) {
    if (!resources.ssgiRaw.valid() || !resources.ssgi.valid() || !resources.color.valid() || !resources.depth.valid() ||
        !resources.depthPyramid.valid() || !resources.gbuffer[0].valid() || !resources.gbuffer[1].valid() ||
        !resources.gbuffer[2].valid() || !resources.fullscreen.valid()) {
        return;
    }
    if (!m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSGI, 0, 0}).valid() ||
        !m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSGIDenoise, 0, 0}).valid() ||
        !m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSGIComposite, 0, 0}).valid()) {
        return;
    }

    const std::array<uint16_t, 2> resolution =
        ssgiResolution(m_viewState.renderWidth(), m_viewState.renderHeight(), m_ssgiSettings.halfResolution);

    RenderGraphBuilder trace = graph.addRasterPass("SSGI Trace");
    trace.setColorAttachment(resources.ssgiRaw);
    trace.readTexture(resources.color);
    trace.readTexture(resources.depthPyramid);
    trace.readTexture(resources.gbuffer[2]);
    if (resources.environment.valid()) {
        trace.readTexture(resources.environment);
    }
    trace.readBuffer(resources.fullscreen);
    trace.setViewSize(resolution[0], resolution[1]);
    trace.allowCulling(false);
    trace.setRenderFunc([this, resources](RenderGraphContext& context) {
        renderSSGITracePass(context.encoder(), context.viewId(), context.frameBuffer(), context.width(),
                            context.height(), context.texture(resources.color), context.texture(resources.depthPyramid),
                            context.texture(resources.gbuffer[2]), context.texture(resources.environment));
    });

    RenderGraphTextureHandle denoiseInput = resources.ssgiRaw;
    const bool temporal = m_ssgiTemporalActive && resources.motionVector.valid() && m_ssgiHistoryTextures[0].valid() &&
                          m_ssgiHistoryTextures[1].valid() && m_ssgiHistoryDepthTextures[0].valid() &&
                          m_ssgiHistoryDepthTextures[1].valid() && m_ssgiHistoryNormalTextures[0].valid() &&
                          m_ssgiHistoryNormalTextures[1].valid() && m_ssgiHistoryWidth == resolution[0] &&
                          m_ssgiHistoryHeight == resolution[1] &&
                          m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSGITemporal, 0, 0}).valid();
    if (temporal) {
        const uint32_t previousIndex = m_ssgiHistoryIndex;
        const uint32_t nextIndex = previousIndex ^ 1u;
        const RenderGraphTextureHandle previous =
            graph.importTexture(m_ssgiHistoryTextures[previousIndex], "SSGI History Previous");
        const RenderGraphTextureHandle next = graph.importTexture(m_ssgiHistoryTextures[nextIndex], "SSGI History");
        const RenderGraphTextureHandle previousDepth =
            graph.importTexture(m_ssgiHistoryDepthTextures[previousIndex], "SSGI History Depth Previous");
        const RenderGraphTextureHandle nextDepth =
            graph.importTexture(m_ssgiHistoryDepthTextures[nextIndex], "SSGI History Depth");
        const RenderGraphTextureHandle previousNormal =
            graph.importTexture(m_ssgiHistoryNormalTextures[previousIndex], "SSGI History Normal Previous");
        const RenderGraphTextureHandle nextNormal =
            graph.importTexture(m_ssgiHistoryNormalTextures[nextIndex], "SSGI History Normal");
        const bool historyValid = m_ssgiHistoryValid && m_ssgiHistoryFrame > 0 && m_viewState.historyValid();
        if (historyValid) {
            resources.ssgiHistoryPrevious = previous;
        }

        RenderGraphBuilder temporalPass = graph.addRasterPass("SSGI Temporal");
        temporalPass.setColorAttachment(next, 0);
        temporalPass.setColorAttachment(nextDepth, 1);
        temporalPass.setColorAttachment(nextNormal, 2);
        temporalPass.readTexture(resources.ssgiRaw);
        temporalPass.readTexture(resources.depthPyramid);
        temporalPass.readTexture(resources.motionVector);
        temporalPass.readTexture(resources.gbuffer[2]);
        temporalPass.readTexture(previous);
        temporalPass.readTexture(previousDepth);
        temporalPass.readTexture(previousNormal);
        temporalPass.readBuffer(resources.fullscreen);
        temporalPass.setViewSize(resolution[0], resolution[1]);
        temporalPass.allowCulling(false);
        temporalPass.setRenderFunc(
            [this, resources, previous, previousDepth, previousNormal, historyValid](RenderGraphContext& context) {
                renderSSGITemporalPass(
                    context.encoder(), context.viewId(), context.frameBuffer(), context.width(), context.height(),
                    context.texture(resources.ssgiRaw), context.texture(resources.depthPyramid),
                    context.texture(resources.motionVector), context.texture(previous), context.texture(previousDepth),
                    context.texture(previousNormal), context.texture(resources.gbuffer[2]), historyValid);
            });

        m_ssgiHistoryIndex = nextIndex;
        m_ssgiHistoryValid = true;
        ++m_ssgiHistoryFrame;
        denoiseInput = next;
    } else {
        m_ssgiHistoryValid = false;
    }

    RenderGraphBuilder denoise = graph.addRasterPass("SSGI Denoise");
    denoise.setColorAttachment(resources.ssgi);
    denoise.readTexture(denoiseInput);
    denoise.readTexture(resources.depthPyramid);
    denoise.readBuffer(resources.fullscreen);
    denoise.setViewSize(resolution[0], resolution[1]);
    denoise.allowCulling(false);
    denoise.setRenderFunc([this, resources, denoiseInput](RenderGraphContext& context) {
        renderSSGIDenoisePass(context.encoder(), context.viewId(), context.frameBuffer(), context.width(),
                              context.height(), context.texture(denoiseInput), context.texture(resources.depthPyramid));
    });

    RenderGraphBuilder composite = graph.addRasterPass("SSGI Composite");
    composite.setColorAttachment(resources.color);
    composite.setDepthAttachment(resources.depth);
    composite.readTexture(resources.ssgi);
    composite.readTexture(resources.depth);
    composite.readTexture(resources.depthPyramid);
    composite.readTexture(resources.gbuffer[0]);
    composite.readTexture(resources.gbuffer[1]);
    if (resources.ssao.valid()) {
        composite.readTexture(resources.ssao);
    }
    composite.readBuffer(resources.fullscreen);
    composite.allowCulling(false);
    composite.setRenderFunc([this, resources](RenderGraphContext& context) {
        renderSSGICompositePass(context.encoder(), context.viewId(), context.frameBuffer(), context.width(),
                                context.height(), context.texture(resources.ssgi),
                                context.texture(resources.depthPyramid), context.texture(resources.gbuffer[0]),
                                context.texture(resources.gbuffer[1]), context.texture(resources.ssao));
    });
}

void ForwardRenderer::addSSRPasses(RenderGraph& graph, FramePassResources& resources) {
    if (!resources.ssr.valid() || !resources.color.valid() || !resources.depth.valid() ||
        !resources.depthPyramid.valid() || !resources.gbuffer[0].valid() || !resources.gbuffer[1].valid() ||
        !resources.gbuffer[2].valid() || !resources.fullscreen.valid()) {
        return;
    }
    if (!m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSR, 0, 0}).valid() ||
        !m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSRComposite, 0, 0}).valid()) {
        return;
    }

    resources.ssrRaw = resources.ssr;
    RenderGraphBuilder trace = graph.addRasterPass("SSR");
    trace.setColorAttachment(resources.ssr);
    trace.setDepthAttachment(resources.depth);
    trace.readTexture(resources.color);
    trace.readTexture(resources.depth);
    trace.readTexture(resources.depthPyramid);
    trace.readTexture(resources.gbuffer[0]);
    trace.readTexture(resources.gbuffer[1]);
    trace.readTexture(resources.gbuffer[2]);
    if (resources.environment.valid()) {
        trace.readTexture(resources.environment);
    }
    if (resources.ssao.valid()) {
        trace.readTexture(resources.ssao);
    }
    trace.readBuffer(resources.fullscreen);
    trace.allowCulling(false);
    trace.setRenderFunc([this, resources](RenderGraphContext& context) {
        renderSSRTracePass(context.encoder(), context.viewId(), context.frameBuffer(), context.width(),
                           context.height(), context.texture(resources.color), context.texture(resources.depthPyramid),
                           context.texture(resources.gbuffer[0]), context.texture(resources.gbuffer[1]),
                           context.texture(resources.gbuffer[2]), context.texture(resources.environment),
                           context.texture(resources.ssao));
    });

    const bool temporal = m_ssrTemporalActive && resources.motionVector.valid() && m_ssrHistoryTextures[0].valid() &&
                          m_ssrHistoryTextures[1].valid() && m_ssrHistoryWidth == m_viewState.renderWidth() &&
                          m_ssrHistoryHeight == m_viewState.renderHeight() &&
                          m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSRTemporal, 0, 0}).valid();
    if (temporal) {
        const uint32_t previousIndex = m_ssrHistoryIndex;
        const uint32_t nextIndex = previousIndex ^ 1u;
        const RenderGraphTextureHandle previous =
            graph.importTexture(m_ssrHistoryTextures[previousIndex], "SSR History Previous");
        const RenderGraphTextureHandle next = graph.importTexture(m_ssrHistoryTextures[nextIndex], "SSR History");
        const bool historyValid = m_ssrHistoryValid && m_ssrHistoryFrame > 0 && m_viewState.historyValid();
        if (historyValid) {
            resources.ssrHistoryPrevious = previous;
        }

        RenderGraphBuilder temporalPass = graph.addRasterPass("SSR Temporal");
        temporalPass.setColorAttachment(next);
        temporalPass.readTexture(resources.ssr);
        temporalPass.readTexture(resources.depthPyramid);
        temporalPass.readTexture(resources.motionVector);
        temporalPass.readTexture(previous);
        temporalPass.readBuffer(resources.fullscreen);
        temporalPass.allowCulling(false);
        temporalPass.setRenderFunc([this, resources, previous, historyValid](RenderGraphContext& context) {
            renderSSRTemporalPass(context.encoder(), context.viewId(), context.frameBuffer(), context.width(),
                                  context.height(), context.texture(resources.ssr),
                                  context.texture(resources.depthPyramid), context.texture(resources.motionVector),
                                  context.texture(previous), historyValid);
        });

        m_ssrHistoryIndex = nextIndex;
        m_ssrHistoryValid = true;
        ++m_ssrHistoryFrame;
        resources.ssr = next;
    } else {
        m_ssrHistoryValid = false;
    }

    RenderGraphBuilder composite = graph.addRasterPass("SSR Composite");
    composite.setColorAttachment(resources.color);
    composite.setDepthAttachment(resources.depth);
    composite.readTexture(resources.ssr);
    composite.readTexture(resources.depth);
    composite.readBuffer(resources.fullscreen);
    composite.allowCulling(false);
    composite.setRenderFunc([this, resources](RenderGraphContext& context) {
        renderSSRCompositePass(context.encoder(), context.viewId(), context.frameBuffer(), context.width(),
                               context.height(), context.texture(resources.ssr));
    });
}

void ForwardRenderer::addDeferredLightingPass(RenderGraph& graph, const FramePassResources& resources) {
    if (!m_frameSettings.isEnabled(FrameSettingsField::OpaqueObjects) || m_gbufferDrawList.empty() ||
        !resources.color.valid() || !resources.depth.valid() || !resources.depthPyramid.valid() ||
        !resources.lightData.valid() || !resources.fullscreen.valid()) {
        return;
    }
    if (!std::all_of(resources.gbuffer.begin(), resources.gbuffer.end(),
                     [](RenderGraphTextureHandle texture) { return texture.valid(); })) {
        return;
    }

    const bool staticShadowMask = m_deferredStaticShadowMaskActive && resources.gbufferShadowMask.valid();
    const gfx::ProgramHandle program = lightListProgram(shader::PassId::DeferredLighting);
    if (!program.valid()) {
        if (m_frameIndex == 0) {
            HBG_LOGW("deferred lighting program is invalid; deferred opaque will not be lit");
        }
        return;
    }

    RenderGraphBuilder pass = graph.addRasterPass("Deferred Lighting");
    pass.setColorAttachment(resources.color);
    pass.setDepthAttachment(resources.depth);
    pass.readTexture(resources.depthPyramid);
    for (RenderGraphTextureHandle gbuffer : resources.gbuffer) {
        pass.readTexture(gbuffer);
    }
    pass.readTexture(resources.lightData);
    if (m_gpuLightListBufferActive && resources.lightFptlBuffer.valid()) {
        pass.readBuffer(resources.lightFptlBuffer);
    } else if (resources.lightList.valid()) {
        pass.readTexture(resources.lightList);
    }
    if (resources.directionalShadow.valid()) {
        pass.readTexture(resources.directionalShadow);
    }
    if (staticShadowMask) {
        pass.readTexture(resources.gbufferShadowMask);
    }
    if (resources.punctualShadow.valid()) {
        pass.readTexture(resources.punctualShadow);
    }
    if (resources.areaShadow.valid() && m_shadowManager.areaRequestCount() > 0) {
        pass.readTexture(resources.areaShadow);
    }
    if (resources.shadowContext.valid()) {
        pass.readBuffer(resources.shadowContext);
    }
    if (resources.environment.valid()) {
        pass.readTexture(resources.environment);
    }
    if (resources.ssao.valid()) {
        pass.readTexture(resources.ssao);
    }
    pass.readBuffer(resources.fullscreen);
    pass.setRenderFunc([this, resources, program, staticShadowMask](RenderGraphContext& context) {
        const std::array<gfx::TextureHandle, 4> gbuffer = {
            context.texture(resources.gbuffer[0]),
            context.texture(resources.gbuffer[1]),
            context.texture(resources.gbuffer[2]),
            context.texture(resources.gbuffer[3]),
        };
        renderDeferredLighting(context.encoder(), context.viewId(), context.frameBuffer(),
                               context.texture(resources.depthPyramid), gbuffer, context.texture(resources.lightData),
                               context.texture(resources.lightList), context.texture(resources.directionalShadow),
                               context.texture(resources.punctualShadow), context.buffer(resources.shadowContext),
                               context.texture(resources.environment), context.texture(resources.ssao),
                               context.texture(resources.gbufferShadowMask), staticShadowMask);
    });
}

void ForwardRenderer::addDeferredLightmapPass(RenderGraph& graph, const FramePassResources& resources) {
    if (!resources.color.valid() || !resources.gbufferLightmap.valid() || !resources.fullscreen.valid() ||
        !hasLightmapTexture() || !m_lightmapSampler.valid() || !m_gbufferLightmapSampler.valid() ||
        !std::all_of(resources.gbuffer.begin(), resources.gbuffer.end(),
                     [](RenderGraphTextureHandle texture) { return texture.valid(); })) {
        return;
    }
    const gfx::ProgramHandle program =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DeferredLightmap, 0, 0});
    if (!program.valid()) {
        return;
    }

    const std::size_t totalSets = m_lightmapTextures.size();
    const std::size_t groupCount = (totalSets + kLightmapSetsPerGroup - 1) / kLightmapSetsPerGroup;
    for (std::size_t group = 0; group < groupCount; ++group) {
        if (!isLightmapGroupActive(static_cast<uint32_t>(group))) {
            continue;
        }
        const uint32_t baseSet = static_cast<uint32_t>(group * kLightmapSetsPerGroup);
        const uint32_t setCount =
            static_cast<uint32_t>(std::min<std::size_t>(kLightmapSetsPerGroup, totalSets - baseSet));
        const std::string passName =
            groupCount == 1 ? "Deferred Lightmap" : "Deferred Lightmap " + std::to_string(group);
        RenderGraphBuilder pass = graph.addRasterPass(passName);
        pass.setColorAttachment(resources.color);
        for (RenderGraphTextureHandle gbuffer : resources.gbuffer) {
            pass.readTexture(gbuffer);
        }
        pass.readTexture(resources.gbufferLightmap);
        if (resources.ssao.valid()) {
            pass.readTexture(resources.ssao);
        }
        pass.readBuffer(resources.fullscreen);
        pass.allowCulling(false);
        pass.setRenderFunc([this, resources, program, baseSet, setCount](RenderGraphContext& context) {
            const std::array<gfx::TextureHandle, 4> gbuffer = {
                context.texture(resources.gbuffer[0]),
                context.texture(resources.gbuffer[1]),
                context.texture(resources.gbuffer[2]),
                context.texture(resources.gbuffer[3]),
            };
            renderDeferredLightmap(context.encoder(), context.viewId(), context.frameBuffer(), context.width(),
                                   context.height(), gbuffer, context.texture(resources.gbufferLightmap),
                                   context.texture(resources.ssao), baseSet, setCount);
        });
    }
}

void ForwardRenderer::addDeferredSHAmbientPass(RenderGraph& graph, const FramePassResources& resources) {
    if (!resources.color.valid() || !resources.gbufferLightmap.valid() || !resources.depthPyramid.valid() ||
        !resources.fullscreen.valid() || !m_fullscreenVertexBuffer.valid() || !m_gbufferLightmapSampler.valid() ||
        !std::all_of(resources.gbuffer.begin(), resources.gbuffer.end(),
                     [](RenderGraphTextureHandle texture) { return texture.valid(); })) {
        return;
    }
    bool hasSHBatch = false;
    for (const DrawItem& item : m_gbufferDrawList.items()) {
        if ((item.instancePropertyMask & kInstanceSHPropertyMask) != 0) {
            hasSHBatch = true;
            break;
        }
    }
    if (!hasSHBatch) {
        return;
    }
    const gfx::ProgramHandle program =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DeferredSHAmbient, 0, 0});
    if (!program.valid()) {
        return;
    }

    RenderGraphBuilder pass = graph.addRasterPass("Deferred SH Ambient");
    pass.setColorAttachment(resources.color);
    for (RenderGraphTextureHandle gbuffer : resources.gbuffer) {
        pass.readTexture(gbuffer);
    }
    pass.readTexture(resources.depthPyramid);
    pass.readTexture(resources.gbufferLightmap);
    if (resources.environment.valid()) {
        pass.readTexture(resources.environment);
    }
    if (resources.ssao.valid()) {
        pass.readTexture(resources.ssao);
    }
    pass.readBuffer(resources.fullscreen);
    pass.allowCulling(false);
    pass.setRenderFunc([this, resources, program](RenderGraphContext& context) {
        const std::array<gfx::TextureHandle, 4> gbuffer = {
            context.texture(resources.gbuffer[0]),
            context.texture(resources.gbuffer[1]),
            context.texture(resources.gbuffer[2]),
            context.texture(resources.gbuffer[3]),
        };
        renderDeferredSHAmbient(context.encoder(), context.viewId(), context.frameBuffer(), context.width(),
                                context.height(), gbuffer, context.texture(resources.depthPyramid),
                                context.texture(resources.gbufferLightmap), context.texture(resources.environment),
                                context.texture(resources.ssao));
    });
}

void ForwardRenderer::recordForwardFrame(RenderGraph& graph, FramePassResources& resources, const RenderScene& scene,
                                         DebugDisplayMode debugMode, bool materialDebug) {
    if (materialDebug) {
        addDebugMaterialPass(graph, resources.color, resources.depth, scene, debugMode);
        return;
    }
    addSkyPass(graph, resources.color, resources.skyEnvironment);
    resources.contactShadow = addContactShadowPass(graph, resources, false);
    addForwardPass(graph, resources.color, resources.depth, resources.lightData, resources.lightList,
                   resources.clusterLightList, resources.lightFptlBuffer, resources.lightClusterBuffer,
                   resources.directionalShadow, resources.punctualShadow, resources.areaShadow, resources.shadowContext,
                   resources.contactShadow, scene, false);
    addPlanarLightPasses(graph, resources, scene);
    addSpritePass(graph, resources, scene);
    addPlanarVolumePasses(graph, resources, scene);
    addForwardPass(graph, resources.color, resources.depth, resources.lightData, resources.lightList,
                   resources.clusterLightList, resources.lightFptlBuffer, resources.lightClusterBuffer,
                   resources.directionalShadow, resources.punctualShadow, resources.areaShadow, resources.shadowContext,
                   resources.contactShadow, scene, true);
    addWireframePass(graph, resources.color, resources.depth, scene);
}

void ForwardRenderer::recordDeferredFrame(RenderGraph& graph, FramePassResources& resources, const RenderScene& scene,
                                          DebugDisplayMode debugMode, bool materialDebug) {
    m_deferredStaticShadowMaskActive = false;
    if (isGbufferDebug(debugMode)) {
        addDecalPasses(graph, resources, scene);
        addGBufferClearPass(graph, resources.gbuffer, resources.depth, resources.fullscreen);
        addGBufferPass(graph, resources, scene);
        addGBufferShadowMaskPass(graph, resources);
        addGBufferLightmapPass(graph, resources, scene);
        addDebugGBufferPass(graph, resources, debugMode);
        return;
    }
    if (materialDebug) {
        addDebugMaterialPass(graph, resources.color, resources.depth, scene, debugMode);
        return;
    }
    addSkyPass(graph, resources.color, resources.skyEnvironment);
    addDecalPasses(graph, resources, scene);
    addGBufferClearPass(graph, resources.gbuffer, resources.depth, resources.fullscreen);
    addGBufferPass(graph, resources, scene);
    addGBufferShadowMaskPass(graph, resources);
    addGBufferLightmapPass(graph, resources, scene);
    addContactShadowPass(graph, resources, true);
    resources.contactShadow = resources.gbuffer[1];
    addSSAOPasses(graph, resources);
    addDeferredLightingPass(graph, resources);
    addDeferredLightmapPass(graph, resources);
    addDeferredSHAmbientPass(graph, resources);
    addSSGIPasses(graph, resources);
    addSSRPasses(graph, resources);
    addForwardPass(graph, resources.color, resources.depth, resources.lightData, resources.lightList,
                   resources.clusterLightList, resources.lightFptlBuffer, resources.lightClusterBuffer,
                   resources.directionalShadow, resources.punctualShadow, resources.areaShadow, resources.shadowContext,
                   resources.contactShadow, scene, false, true);
    addPlanarLightPasses(graph, resources, scene);
    addSpritePass(graph, resources, scene);
    addPlanarVolumePasses(graph, resources, scene);
    addForwardPass(graph, resources.color, resources.depth, resources.lightData, resources.lightList,
                   resources.clusterLightList, resources.lightFptlBuffer, resources.lightClusterBuffer,
                   resources.directionalShadow, resources.punctualShadow, resources.areaShadow, resources.shadowContext,
                   resources.contactShadow, scene, true);
    addWireframePass(graph, resources.color, resources.depth, scene);
}

void ForwardRenderer::addForwardPass(RenderGraph& graph, RenderGraphTextureHandle color, RenderGraphTextureHandle depth,
                                     RenderGraphTextureHandle lightData, RenderGraphTextureHandle lightList,
                                     RenderGraphTextureHandle clusterLightList, RenderGraphBufferHandle lightFptlBuffer,
                                     RenderGraphBufferHandle clusterLightListBuffer,
                                     RenderGraphTextureHandle directionalShadow,
                                     RenderGraphTextureHandle punctualShadow, RenderGraphTextureHandle areaShadow,
                                     RenderGraphBufferHandle shadowContext, RenderGraphTextureHandle contactShadow,
                                     const RenderScene& scene, bool transparent, bool forwardOnly) {
    const FrameSettingsField visibility =
        transparent ? FrameSettingsField::TransparentObjects : FrameSettingsField::OpaqueObjects;
    const DrawList& list = forwardOnly ? m_forwardOpaqueDrawList : forwardDrawList(transparent);
    if (!m_frameSettings.isEnabled(visibility) || list.empty()) {
        return;
    }
    RenderGraphBuilder pass = graph.addRasterPass(
        transparent ? "Forward Transparent" : (forwardOnly ? "Forward Only Opaque" : "Forward Opaque"));
    pass.setColorAttachment(color);
    pass.readTexture(depth);
    pass.setDepthAttachment(depth);
    pass.readTexture(lightData);
    if (m_gpuLightListBufferActive && lightFptlBuffer.valid()) {
        pass.readBuffer(lightFptlBuffer);
        if (clusterLightListBuffer.valid()) {
            pass.readBuffer(clusterLightListBuffer);
        }
    } else {
        if (lightList.valid()) {
            pass.readTexture(lightList);
        }
        if (clusterLightList.valid()) {
            pass.readTexture(clusterLightList);
        }
    }
    if (directionalShadow.valid()) {
        pass.readTexture(directionalShadow);
    }
    if (punctualShadow.valid()) {
        pass.readTexture(punctualShadow);
    }
    if (areaShadow.valid() && m_shadowManager.areaRequestCount() > 0) {
        pass.readTexture(areaShadow);
    }
    if (shadowContext.valid()) {
        pass.readBuffer(shadowContext);
    }
    if (contactShadow.valid()) {
        pass.readTexture(contactShadow);
    }
    pass.setRenderFunc([this, &scene, transparent, forwardOnly, contactShadow](RenderGraphContext& context) {
        renderForwardPass(context.encoder(), context.viewId(), context.frameBuffer(), scene, transparent, forwardOnly,
                          context.texture(contactShadow));
    });
}

void ForwardRenderer::addWireframePass(RenderGraph& graph, RenderGraphTextureHandle color,
                                       RenderGraphTextureHandle depth, const RenderScene& scene) {
    if (!m_wireframe || m_wireframeDrawList.empty()) {
        return;
    }
    RenderGraphBuilder pass = graph.addRasterPass("Wireframe");
    pass.setColorAttachment(color);
    pass.readTexture(depth);
    pass.setDepthAttachment(depth);
    pass.setRenderFunc([this, &scene](RenderGraphContext& context) {
        renderWireframePass(context.encoder(), context.viewId(), context.frameBuffer(), scene);
    });
}

void ForwardRenderer::addExternalVfxPass(RenderGraph& graph, const FramePassResources& resources) {
    if (!m_externalVfxPassCallback || !resources.color.valid() || !resources.depth.valid()) {
        return;
    }
    RenderGraphBuilder pass = graph.addRasterPass("External VFX");
    pass.setColorAttachment(resources.color);
    pass.readTexture(resources.depth);
    pass.setDepthAttachment(resources.depth, 0, true);
    pass.allowCulling(false);
    pass.setRenderFunc([this, resources](RenderGraphContext& context) {
        context.encoder().setViewRect(context.viewId(), 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
        context.encoder().setViewFrameBuffer(context.viewId(), context.frameBuffer());
        const ViewConstants& constants = m_viewState.constants();
        ExternalVfxPassContext vfx{
            context.encoder(),
            context.viewId(),
            context.frameBuffer(),
            context.texture(resources.color),
            context.texture(resources.depth),
            constants.view,
            constants.proj,
            constants.viewProj,
            constants.prevViewProj,
            constants.worldSpaceCameraPos,
            m_viewState.cameraForward(),
            normalize(transformDirection(m_camera.world, Vec3(1.0f, 0.0f, 0.0f))),
            normalize(transformDirection(m_camera.world, Vec3(0.0f, 1.0f, 0.0f))),
            Vec2{static_cast<float>(m_viewState.renderWidth()), static_cast<float>(m_viewState.renderHeight())},
            m_globalUniforms.time.x,
            m_globalUniforms.time.y,
            m_viewState.frameIndex()};
        m_externalVfxPassCallback(vfx);
    });
}
void ForwardRenderer::addExternalVideoPass(RenderGraph& graph,
                                           const FramePassResources& resources) {
    if (!m_externalVideoPassCallback || !resources.color.valid() || !resources.depth.valid()) {
        return;
    }
    RenderGraphBuilder pass = graph.addRasterPass("External Video Surface");
    pass.setColorAttachment(resources.color);
    pass.readTexture(resources.depth);
    pass.setDepthAttachment(resources.depth, 0, true);
    pass.allowCulling(false);
    pass.setRenderFunc([this, resources](RenderGraphContext& context) {
        context.encoder().setViewRect(context.viewId(), 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
        context.encoder().setViewFrameBuffer(context.viewId(), context.frameBuffer());
        const ViewConstants& constants = m_viewState.constants();
        ExternalVideoPassContext video{
            context.encoder(),
            context.viewId(),
            context.frameBuffer(),
            context.texture(resources.color),
            context.texture(resources.depth),
            constants.viewProj,
            constants.worldSpaceCameraPos,
            Vec2{static_cast<float>(m_viewState.renderWidth()), static_cast<float>(m_viewState.renderHeight())},
        };
        m_externalVideoPassCallback(video);
    });
}

void ForwardRenderer::addExternalDynamicMeshPass(RenderGraph& graph,
                                                 const FramePassResources& resources) {
    if (!m_externalDynamicMeshPassCallback || !resources.color.valid() || !resources.depth.valid()) {
        return;
    }
    RenderGraphBuilder pass = graph.addRasterPass("External Dynamic Mesh");
    pass.setColorAttachment(resources.color);
    pass.readTexture(resources.depth);
    pass.setDepthAttachment(resources.depth, 0, true);
    pass.allowCulling(false);
    pass.setRenderFunc([this, resources](RenderGraphContext& context) {
        context.encoder().setViewRect(context.viewId(), 0, 0, m_viewState.renderWidth(),
                                      m_viewState.renderHeight());
        context.encoder().setViewFrameBuffer(context.viewId(), context.frameBuffer());
        const ViewConstants& constants = m_viewState.constants();
        ExternalDynamicMeshPassContext dynamicMesh{
            context.encoder(),
            context.viewId(),
            context.frameBuffer(),
            context.texture(resources.color),
            context.texture(resources.depth),
            constants.viewProj,
            Vec2{static_cast<float>(m_viewState.renderWidth()),
                 static_cast<float>(m_viewState.renderHeight())},
        };
        m_externalDynamicMeshPassCallback(dynamicMesh);
    });
}

void ForwardRenderer::addExternalTerrainSplatPass(RenderGraph& graph,
                                                  const FramePassResources& resources) {
    if (!m_externalTerrainSplatPassCallback || !resources.color.valid() ||
        !resources.depth.valid()) {
        return;
    }
    RenderGraphBuilder pass = graph.addRasterPass("External Terrain Splat");
    pass.setColorAttachment(resources.color);
    pass.readTexture(resources.depth);
    pass.setDepthAttachment(resources.depth, 0, true);
    pass.allowCulling(false);
    pass.setRenderFunc([this, resources](RenderGraphContext& context) {
        context.encoder().setViewRect(context.viewId(), 0, 0, m_viewState.renderWidth(),
                                      m_viewState.renderHeight());
        context.encoder().setViewFrameBuffer(context.viewId(), context.frameBuffer());
        const ViewConstants& constants = m_viewState.constants();
        ExternalTerrainSplatPassContext splat{
            context.encoder(),
            context.viewId(),
            context.frameBuffer(),
            context.texture(resources.color),
            context.texture(resources.depth),
            constants.viewProj,
            Vec2{static_cast<float>(m_viewState.renderWidth()),
                 static_cast<float>(m_viewState.renderHeight())},
        };
        m_externalTerrainSplatPassCallback(splat);
    });
}

void ForwardRenderer::addExternalDebugPass(RenderGraph& graph, const FramePassResources& resources,
                                           RenderGraphTextureHandle presentationColor) {
    if (!m_externalDebugPassCallback || !presentationColor.valid() || !resources.depth.valid()) {
        return;
    }
    RenderGraphBuilder pass = graph.addRasterPass("External Debug");
    pass.setColorAttachment(presentationColor);
    pass.readTexture(resources.depth);
    pass.setDepthAttachment(resources.depth, 0, true);
    pass.allowCulling(false);
    pass.setRenderFunc([this, resources, presentationColor](RenderGraphContext& context) {
        context.encoder().setViewRect(context.viewId(), 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
        context.encoder().setViewFrameBuffer(context.viewId(), context.frameBuffer());
        const ViewConstants& constants = m_viewState.constants();
        ExternalDebugPassContext debug{
            context.encoder(),
            context.viewId(),
            context.frameBuffer(),
            context.texture(presentationColor),
            context.texture(resources.depth),
            constants.viewProj,
            Vec2{static_cast<float>(m_viewState.renderWidth()), static_cast<float>(m_viewState.renderHeight())},
        };
        m_externalDebugPassCallback(debug);
    });
}

void ForwardRenderer::addPlanarLightPasses(RenderGraph& graph, const FramePassResources& resources,
                                           const RenderScene& scene) {
    m_planarFrame = {};
    if (m_resources == nullptr || scene.sprites.empty() || scene.planarLights.empty() || !resources.color.valid()) {
        return;
    }
    const gfx::ProgramHandle program =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::PlanarLight, 0, 0});
    if (!program.valid()) {
        return;
    }

    const SortedSprites sortedSprites = sortSpritesForRender(scene.sprites, m_viewState.cameraPosition());
    if (sortedSprites.drawable.empty()) {
        return;
    }
    const PlanarLightRuns runs = buildPlanarLightRuns(scene, sortedSprites.drawable);
    if (runs.runs.empty()) {
        return;
    }

    m_planarFrame.sortedSprites = sortedSprites;
    m_planarFrame.runs = runs;
    m_planarFrame.normalTextures.assign(runs.runs.size(), RenderGraphTextureHandle{});
    m_planarFrame.shadowTextures.resize(runs.runs.size());
    m_planarFrame.shadowDepthTextures.resize(runs.runs.size());
    m_planarFrame.shadowLightIndices.resize(runs.runs.size());
    m_planarFrame.styleTextures.assign(
        runs.runs.size(), std::array<RenderGraphTextureHandle, kMaxPlanarLightStyles>{});
    const bool hasMaskSources =
        std::any_of(scene.sprites.begin(), scene.sprites.end(),
                    [](const Sprite& sprite) { return sprite.maskSource; });
    const bool normalProgramReady =
        m_planarNormalSampler.valid() &&
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SpritePlanarNormal, 0, 0}).valid() &&
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::Sprite, 0, 0}).valid() &&
        m_materialSystem.samplers().baseColorMap.valid();
    const bool shadowProgramReady =
        m_planarShadowSampler.valid() && m_planarShadowParamsUniform.valid() &&
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::PlanarShadow, 0, 0}).valid();
    const gfx::TextureHandle whiteCookie = m_materialSystem.imageTexture(scene, -1, true, false);
    for (const PlanarLight& light : scene.planarLights) {
        if ((light.shape != PlanarLightShape::Sprite && light.shape != PlanarLightShape::Point) ||
            light.cookieImageIndex < 0) {
            continue;
        }
        const gfx::TextureHandle cookie =
            m_materialSystem.imageTexture(scene, light.cookieImageIndex, true, false);
        if (!cookie.valid() || cookie == whiteCookie) {
            ++m_planarFrame.missingCookieAssets;
        }
    }
    if (m_planarFrame.missingCookieAssets > 0) {
        static bool warnedMissingCookie = false;
        if (!warnedMissingCookie) {
            HBG_LOGW("planar light: {} cookie asset(s) missing; using untextured light",
                     m_planarFrame.missingCookieAssets);
            warnedMissingCookie = true;
        }
    }
    bool anyStyleTexture = false;
    static bool warnedShadowLimit = false;
    const uint16_t width = m_viewState.renderWidth();
    const uint16_t height = m_viewState.renderHeight();
    for (std::size_t runIndex = 0; runIndex < runs.runs.size(); ++runIndex) {
        const PlanarLightRun& run = m_planarFrame.runs.runs[runIndex];
        const std::vector<PlanarLightStylePass> stylePasses = buildPlanarLightStylePasses(scene, run);
        RenderGraphTextureHandle normalTexture;
        if (run.needsNormals && normalProgramReady && resources.depth.valid() && !stylePasses.empty()) {
            gfx::TextureDesc desc;
            desc.width = width;
            desc.height = height;
            desc.format = gfx::TextureFormat::RGBA8;
            desc.renderTarget = true;
            desc.flags = BGFX_SAMPLER_UVW_CLAMP;
            desc.name = "planarLight.normal.run" + std::to_string(runIndex);
            normalTexture = graph.createTexture(desc, "Planar Normal " + desc.name);
            if (normalTexture.valid()) {
                m_planarFrame.normalTextures[runIndex] = normalTexture;
                const PlanarLightRun* runPtr = &run;
                const SortedSprites* sortedPtr = &m_planarFrame.sortedSprites;
                RenderGraphBuilder normalPass =
                    graph.addRasterPass("Planar Normal Run " + std::to_string(runIndex));
                normalPass.setColorAttachment(normalTexture);
                normalPass.readTexture(resources.depth);
                normalPass.setDepthAttachment(resources.depth, 0, !hasMaskSources);
                normalPass.setViewSize(width, height);
                normalPass.allowCulling(false);
                normalPass.setRenderFunc([this, &scene, sortedPtr, runPtr](RenderGraphContext& context) {
                    renderPlanarNormalPass(context.encoder(), context.viewId(), context.frameBuffer(), scene,
                                           *sortedPtr, *runPtr);
                });
            }
        }
        if (shadowProgramReady && !run.shadowIndices.empty() &&
            (!stylePasses.empty() || run.hasVolumetricShadows)) {
            for (const std::uint32_t lightIndex : run.lightIndices) {
                if (lightIndex >= scene.planarLights.size()) {
                    continue;
                }
                const PlanarLight& light = scene.planarLights[lightIndex];
                if (light.shape == PlanarLightShape::Global || !light.shadowsEnabled ||
                    light.shadowIntensity <= 0.0f) {
                    continue;
                }
                std::vector<std::uint32_t> casterIndices;
                for (const std::uint32_t casterIndex : run.shadowIndices) {
                    if (casterIndex >= scene.planarShadowCasters.size()) {
                        continue;
                    }
                    if (planarCasterAffectsLight(scene.planarShadowCasters[casterIndex], light)) {
                        casterIndices.push_back(casterIndex);
                    }
                }
                if (casterIndices.empty()) {
                    continue;
                }
                if (m_planarFrame.shadowLightIndices[runIndex].size() >= kMaxPlanarShadowLightsPerRun) {
                    if (!warnedShadowLimit) {
                        HBG_LOGW("planar light: run {} exceeds {} shadow lights; additional shadows skipped",
                                 runIndex, kMaxPlanarShadowLightsPerRun);
                        warnedShadowLimit = true;
                    }
                    break;
                }

                gfx::TextureDesc shadowDesc;
                shadowDesc.width = width;
                shadowDesc.height = height;
                shadowDesc.format = gfx::TextureFormat::RGBA8;
                shadowDesc.renderTarget = true;
                shadowDesc.flags = BGFX_SAMPLER_UVW_CLAMP;
                shadowDesc.name = "planarLight.shadow.light" + std::to_string(lightIndex) + ".run" +
                                  std::to_string(runIndex);
                const RenderGraphTextureHandle shadowTexture =
                    graph.createTexture(shadowDesc, "Planar Shadow " + shadowDesc.name);
                if (!shadowTexture.valid()) {
                    continue;
                }

                gfx::TextureDesc depthDesc;
                depthDesc.width = width;
                depthDesc.height = height;
                depthDesc.format = gfx::TextureFormat::D24S8;
                depthDesc.renderTarget = true;
                depthDesc.depthStencil = true;
                depthDesc.flags = BGFX_SAMPLER_UVW_CLAMP;
                depthDesc.name = "planarLight.shadowDepth.light" + std::to_string(lightIndex) + ".run" +
                                 std::to_string(runIndex);
                const RenderGraphTextureHandle shadowDepth =
                    graph.createTexture(depthDesc, "Planar Shadow Depth " + depthDesc.name);
                if (!shadowDepth.valid()) {
                    continue;
                }

                m_planarFrame.shadowLightIndices[runIndex].push_back(lightIndex);
                m_planarFrame.shadowTextures[runIndex].push_back(shadowTexture);
                m_planarFrame.shadowDepthTextures[runIndex].push_back(shadowDepth);
                RenderGraphBuilder shadowPass = graph.addRasterPass(
                    "Planar Shadow Light " + std::to_string(lightIndex) + " Run " + std::to_string(runIndex));
                shadowPass.setColorAttachment(shadowTexture);
                shadowPass.setDepthAttachment(shadowDepth);
                shadowPass.setViewSize(width, height);
                shadowPass.allowCulling(false);
                shadowPass.setRenderFunc([this, &scene, lightIndex,
                                          casterIndices = std::move(casterIndices)](RenderGraphContext& context) {
                    renderPlanarShadowPass(context.encoder(), context.viewId(), context.frameBuffer(), scene,
                                           scene.planarLights[lightIndex], casterIndices);
                });
            }
        }
        for (const PlanarLightStylePass& stylePass : stylePasses) {
            gfx::TextureDesc desc;
            desc.width = width;
            desc.height = height;
            desc.format = gfx::TextureFormat::RGBA8;
            desc.renderTarget = true;
            desc.flags = BGFX_SAMPLER_UVW_CLAMP;
            desc.name = "planarLight.style" + std::to_string(stylePass.styleIndex) + ".run" +
                        std::to_string(runIndex);
            const RenderGraphTextureHandle styleTexture =
                graph.createTexture(desc, "Planar Light " + desc.name);
            if (!styleTexture.valid()) {
                continue;
            }

            m_planarFrame.styleTextures[runIndex][stylePass.styleIndex] = styleTexture;
            anyStyleTexture = true;
            RenderGraphBuilder pass = graph.addRasterPass("Planar Light " + std::to_string(stylePass.styleIndex) +
                                                          " Run " + std::to_string(runIndex));
            pass.setColorAttachment(styleTexture);
            if (normalTexture.valid()) {
                pass.readTexture(normalTexture);
            }
            for (const RenderGraphTextureHandle shadowTexture : m_planarFrame.shadowTextures[runIndex]) {
                if (shadowTexture.valid()) {
                    pass.readTexture(shadowTexture);
                }
            }
            pass.setViewSize(width, height);
            pass.allowCulling(false);
            pass.setRenderFunc([this, &scene, stylePass, normalTexture,
                                shadowLightIndices = m_planarFrame.shadowLightIndices[runIndex],
                                shadowTextures = m_planarFrame.shadowTextures[runIndex]](
                                   RenderGraphContext& context) {
                const gfx::TextureHandle normal =
                    normalTexture.valid() ? context.texture(normalTexture) : gfx::TextureHandle{};
                std::vector<gfx::TextureHandle> resolvedShadowTextures;
                resolvedShadowTextures.reserve(shadowTextures.size());
                for (const RenderGraphTextureHandle shadowTexture : shadowTextures) {
                    resolvedShadowTextures.push_back(
                        shadowTexture.valid() ? context.texture(shadowTexture) : gfx::TextureHandle{});
                }
                renderPlanarLightPass(context.encoder(), context.viewId(), context.frameBuffer(), scene,
                                      stylePass, normal, shadowLightIndices, resolvedShadowTextures);
            });
        }
    }
    m_planarFrame.active = anyStyleTexture;
}

void ForwardRenderer::addPlanarVolumePasses(RenderGraph& graph, const FramePassResources& resources,
                                            const RenderScene& scene) {
    if (m_resources == nullptr || !resources.color.valid() || scene.sprites.empty() ||
        scene.planarLights.empty() || m_planarFrame.runs.runs.empty()) {
        return;
    }
    const gfx::ProgramHandle volumeProgram = m_shaderLibrary.program(
        shader::ProgramKey{shader::PassId::PlanarLightVolume, 0, 0});
    if (!volumeProgram.valid()) {
        return;
    }
    const gfx::ProgramHandle shadowProgram = m_shaderLibrary.program(
        shader::ProgramKey{shader::PassId::PlanarShadowVolume, 0, 0});
    const uint16_t width = m_viewState.renderWidth();
    const uint16_t height = m_viewState.renderHeight();
    const std::size_t runCount = m_planarFrame.runs.runs.size();

    std::vector<bool> selected(scene.planarLights.size(), false);
    std::vector<std::uint32_t> volumeLightIndices;
    std::vector<RenderGraphTextureHandle> volumeShadowTextures;
    struct ShadowRequest {
        std::size_t drawIndex = 0;
        std::uint32_t lightIndex = 0;
        std::uint32_t runIndex = 0;
        RenderGraphTextureHandle shadowTexture;
        RenderGraphTextureHandle shadowDepthTexture;
    };
    std::vector<ShadowRequest> shadowRequests;

    for (std::size_t offset = 0; offset < runCount; ++offset) {
        const std::size_t runIndex = runCount - 1 - offset;
        const PlanarLightRun& run = m_planarFrame.runs.runs[runIndex];
        for (const std::uint32_t lightIndex : run.lightIndices) {
            if (lightIndex >= scene.planarLights.size() || selected[lightIndex]) {
                continue;
            }
            const PlanarLight& light = scene.planarLights[lightIndex];
            if (!light.volumetricEnabled || light.volumeIntensity <= 0.0f ||
                light.shape == PlanarLightShape::Global || light.vertexCount == 0 || light.indexCount == 0) {
                continue;
            }
            selected[lightIndex] = true;

            RenderGraphTextureHandle shadowTexture;
            RenderGraphTextureHandle shadowDepthTexture;
            if (shadowProgram.valid() && light.volumetricShadowsEnabled && light.shadowsEnabled &&
                light.shadowIntensity > 0.0f && light.shadowVolumeIntensity > 0.0f &&
                runIndex < m_planarFrame.shadowLightIndices.size() &&
                runIndex < m_planarFrame.shadowTextures.size() &&
                runIndex < m_planarFrame.shadowDepthTextures.size()) {
                const std::vector<std::uint32_t>& shadowLightIndices = m_planarFrame.shadowLightIndices[runIndex];
                const std::vector<RenderGraphTextureHandle>& shadowTextures = m_planarFrame.shadowTextures[runIndex];
                const std::vector<RenderGraphTextureHandle>& shadowDepthTextures =
                    m_planarFrame.shadowDepthTextures[runIndex];
                for (std::size_t slot = 0; slot < shadowLightIndices.size() &&
                                             slot < shadowTextures.size() && slot < shadowDepthTextures.size();
                     ++slot) {
                    if (shadowLightIndices[slot] != lightIndex) {
                        continue;
                    }
                    shadowTexture = shadowTextures[slot];
                    shadowDepthTexture = shadowDepthTextures[slot];
                    break;
                }
            }

            const std::size_t drawIndex = volumeLightIndices.size();
            volumeLightIndices.push_back(lightIndex);
            volumeShadowTextures.push_back(shadowTexture);
            if (shadowTexture.valid() && shadowDepthTexture.valid()) {
                shadowRequests.push_back(ShadowRequest{drawIndex, lightIndex, static_cast<std::uint32_t>(runIndex),
                                                       shadowTexture, shadowDepthTexture});
            }
        }
    }
    if (volumeLightIndices.empty()) {
        return;
    }

    for (const ShadowRequest& request : shadowRequests) {
        const PlanarLightRun& run = m_planarFrame.runs.runs[request.runIndex];
        std::vector<std::uint32_t> casterIndices;
        for (const std::uint32_t casterIndex : run.shadowIndices) {
            if (casterIndex >= scene.planarShadowCasters.size()) {
                continue;
            }
            if (planarCasterAffectsLight(scene.planarShadowCasters[casterIndex],
                                         scene.planarLights[request.lightIndex])) {
                casterIndices.push_back(casterIndex);
            }
        }
        if (casterIndices.empty()) {
            volumeShadowTextures[request.drawIndex] = {};
            continue;
        }
        const float coverageScale =
            std::clamp(scene.planarLights[request.lightIndex].shadowVolumeIntensity, 0.0f, 1.0f);
        RenderGraphBuilder shadowPass = graph.addRasterPass(
            "Planar Shadow Volume Light " + std::to_string(request.lightIndex) + " Run " +
            std::to_string(request.runIndex));
        shadowPass.setColorAttachment(request.shadowTexture);
        shadowPass.setDepthAttachment(request.shadowDepthTexture);
        shadowPass.setViewSize(width, height);
        shadowPass.allowCulling(false);
        shadowPass.setRenderFunc([this, &scene, lightIndex = request.lightIndex,
                                  casterIndices = std::move(casterIndices), coverageScale](RenderGraphContext& context) {
            renderPlanarShadowPass(context.encoder(), context.viewId(), context.frameBuffer(), scene,
                                   scene.planarLights[lightIndex], casterIndices, coverageScale, true);
        });
    }

    RenderGraphBuilder pass = graph.addRasterPass("Planar Light Volume");
    pass.setColorAttachment(resources.color);
    for (const RenderGraphTextureHandle shadowTexture : volumeShadowTextures) {
        if (shadowTexture.valid()) {
            pass.readTexture(shadowTexture);
        }
    }
    pass.setViewSize(width, height);
    pass.allowCulling(false);
    pass.setRenderFunc([this, &scene, volumeLightIndices, volumeShadowTextures](RenderGraphContext& context) {
        std::vector<gfx::TextureHandle> resolvedShadowTextures;
        resolvedShadowTextures.reserve(volumeShadowTextures.size());
        for (const RenderGraphTextureHandle shadowTexture : volumeShadowTextures) {
            resolvedShadowTextures.push_back(shadowTexture.valid() ? context.texture(shadowTexture)
                                                                   : gfx::TextureHandle{});
        }
        renderPlanarLightVolumePass(context.encoder(), context.viewId(), context.frameBuffer(), scene,
                                    volumeLightIndices, resolvedShadowTextures);
    });
}

void ForwardRenderer::renderPlanarNormalPass(gfx::Encoder& encoder, bgfx::ViewId view,
                                             gfx::FrameBufferHandle frameBuffer, const RenderScene& scene,
                                             const SortedSprites& sortedSprites, const PlanarLightRun& run) {
    if (m_resources == nullptr || !m_planarNormalSampler.valid()) {
        return;
    }
    const gfx::ProgramHandle program =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SpritePlanarNormal, 0, 0});
    const gfx::ProgramHandle maskProgram =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::Sprite, 0, 0});
    const gfx::UniformHandle baseSampler = m_materialSystem.samplers().baseColorMap;
    if (!program.valid() || !maskProgram.valid() || !baseSampler.valid()) {
        return;
    }

    const std::vector<const Sprite*>& sorted = sortedSprites.drawable;
    const std::size_t begin = std::min<std::size_t>(run.spriteBegin, sorted.size());
    const std::size_t end = std::min<std::size_t>(run.spriteEnd, sorted.size());
    if (begin >= end) {
        return;
    }

    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewTransform(view, m_viewState.constants().view.data(), m_viewState.constants().proj.data());
    m_globalBinder.upload(m_globalUniforms);

    const bool hasMaskSources = !sortedSprites.maskSources.empty();
    const uint16_t clearFlags = BGFX_CLEAR_COLOR | (hasMaskSources ? BGFX_CLEAR_STENCIL : 0);
    encoder.setViewClear(view, clearFlags, packPlanarColor(Vec4(0.5f, 0.5f, 1.0f, 1.0f)), 1.0f, 0);

    if (hasMaskSources) {
        encoder.setState(BGFX_STATE_DEPTH_TEST_ALWAYS | BGFX_STATE_MSAA);
        encoder.setStencil(gfx::state::kSpriteMaskWrite, gfx::state::kSpriteMaskWrite);
        for (const Sprite* sprite : sortedSprites.maskSources) {
            const gfx::TextureHandle texture =
                m_materialSystem.imageTexture(scene, sprite->imageIndex, true, false);
            if (!texture.valid()) {
                continue;
            }
            bgfx::TransientVertexBuffer vertexBuffer{};
            bgfx::TransientIndexBuffer indexBuffer{};
            if (bgfx::getAvailTransientVertexBuffer(4, kSpritePassLayout) < 4 ||
                bgfx::getAvailTransientIndexBuffer(6, true) < 6) {
                continue;
            }
            bgfx::allocTransientVertexBuffer(&vertexBuffer, 4, kSpritePassLayout);
            bgfx::allocTransientIndexBuffer(&indexBuffer, 6, true);
            if (vertexBuffer.data == nullptr || indexBuffer.data == nullptr) {
                continue;
            }
            auto* vertices = reinterpret_cast<SpritePassVertex*>(vertexBuffer.data);
            auto* indices = reinterpret_cast<std::uint32_t*>(indexBuffer.data);
            writeSpriteQuad(vertices, indices, *sprite, 0, true, 0);
            encoder.setTexture(0, baseSampler, texture, BGFX_SAMPLER_UVW_CLAMP);
            bgfx::setVertexBuffer(0, &vertexBuffer);
            bgfx::setIndexBuffer(&indexBuffer);
            encoder.submit(view, maskProgram);
        }
        encoder.setStencil(BGFX_STENCIL_NONE);
    }

    encoder.setStencil(BGFX_STENCIL_NONE);
    encoder.setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_MSAA |
                     BGFX_STATE_DEPTH_TEST_LEQUAL);
    const auto sameBindings = [](const Sprite& lhs, const Sprite& rhs) {
        return lhs.secondaryMask == rhs.secondaryMask &&
               lhs.secondaryImageIndices == rhs.secondaryImageIndices &&
               lhs.maskMode == rhs.maskMode && lhs.maskDepth == rhs.maskDepth;
    };

    for (std::size_t batchBegin = begin; batchBegin < end;) {
        const int imageIndex = sorted[batchBegin]->imageIndex;
        const int normalIndex = sorted[batchBegin]->normalImageIndex;
        std::size_t batchEnd = batchBegin;
        while (batchEnd < end && sorted[batchEnd]->imageIndex == imageIndex &&
               sorted[batchEnd]->normalImageIndex == normalIndex &&
               sameBindings(*sorted[batchBegin], *sorted[batchEnd])) {
            ++batchEnd;
        }
        const std::uint32_t count = static_cast<std::uint32_t>(batchEnd - batchBegin);
        const gfx::TextureHandle texture = m_materialSystem.imageTexture(scene, imageIndex, true, false);
        const gfx::TextureHandle normalTexture =
            m_materialSystem.imageTexture(scene, normalIndex, false, true);
        if (!texture.valid() || !normalTexture.valid()) {
            batchBegin = batchEnd;
            continue;
        }

        std::uint32_t boundSecondaryMask = 0;
        for (std::size_t slot = 0; slot < kMaxSpriteSecondaryTextures; ++slot) {
            if ((sorted[batchBegin]->secondaryMask & (std::uint32_t{1} << slot)) == 0U) {
                continue;
            }
            const std::int32_t secondaryIndex = sorted[batchBegin]->secondaryImageIndices[slot];
            if (secondaryIndex < 0) {
                continue;
            }
            const gfx::TextureHandle secondaryTexture =
                m_materialSystem.imageTexture(scene, secondaryIndex, false, false);
            if (!secondaryTexture.valid() || !m_spriteSecondarySamplers[slot].valid()) {
                continue;
            }
            encoder.setTexture(static_cast<std::uint8_t>(2U + slot), m_spriteSecondarySamplers[slot],
                               secondaryTexture, BGFX_SAMPLER_UVW_CLAMP);
            boundSecondaryMask |= std::uint32_t{1} << slot;
        }

        const std::uint32_t vertexCount = count * 4u;
        const std::uint32_t indexCount = count * 6u;
        if (bgfx::getAvailTransientVertexBuffer(vertexCount, kSpritePassLayout) < vertexCount ||
            bgfx::getAvailTransientIndexBuffer(indexCount, true) < indexCount) {
            batchBegin = batchEnd;
            continue;
        }
        bgfx::TransientVertexBuffer vertexBuffer{};
        bgfx::TransientIndexBuffer indexBuffer{};
        bgfx::allocTransientVertexBuffer(&vertexBuffer, vertexCount, kSpritePassLayout);
        bgfx::allocTransientIndexBuffer(&indexBuffer, indexCount, true);
        if (vertexBuffer.data == nullptr || indexBuffer.data == nullptr) {
            batchBegin = batchEnd;
            continue;
        }
        auto* vertices = reinterpret_cast<SpritePassVertex*>(vertexBuffer.data);
        auto* indices = reinterpret_cast<std::uint32_t*>(indexBuffer.data);
        for (std::uint32_t index = 0; index < count; ++index) {
            const Sprite& sprite = *sorted[batchBegin + index];
            writeSpriteQuad(vertices + index * 4u, indices + index * 6u, sprite, boundSecondaryMask,
                            false, index * 4u);
        }

        if (sorted[batchBegin]->maskMode != SpriteMaskMode::None && sorted[batchBegin]->maskDepth > 0) {
            const std::uint32_t stencil = gfx::state::spriteMaskTestState(
                sorted[batchBegin]->maskDepth, sorted[batchBegin]->maskMode == SpriteMaskMode::VisibleInside);
            encoder.setStencil(stencil, stencil);
        } else {
            encoder.setStencil(BGFX_STENCIL_NONE);
        }

        encoder.setTexture(0, baseSampler, texture, BGFX_SAMPLER_UVW_CLAMP);
        encoder.setTexture(14, m_planarNormalSampler, normalTexture, BGFX_SAMPLER_UVW_CLAMP);
        bgfx::setVertexBuffer(0, &vertexBuffer);
        bgfx::setIndexBuffer(&indexBuffer);
        encoder.submit(view, program);
        batchBegin = batchEnd;
    }
    encoder.touch(view);
}

void ForwardRenderer::renderPlanarShadowPass(gfx::Encoder& encoder, bgfx::ViewId view,
                                             gfx::FrameBufferHandle frameBuffer, const RenderScene& scene,
                                             const PlanarLight& light,
                                             const std::vector<std::uint32_t>& casterIndices, float coverageScale,
                                             bool volumeShadow) {
    if (m_resources == nullptr || !m_planarShadowParamsUniform.valid()) {
        return;
    }
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{
        volumeShadow ? shader::PassId::PlanarShadowVolume : shader::PassId::PlanarShadow, 0, 0});
    if (!program.valid()) {
        return;
    }

    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewTransform(view, m_viewState.constants().view.data(), m_viewState.constants().proj.data());
    encoder.setViewClear(view, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH | BGFX_CLEAR_STENCIL,
                         packPlanarColor(Vec4(0.0f, 0.0f, 0.0f, 0.0f)), 1.0f, 0);
    encoder.setStencil(BGFX_STENCIL_NONE);
    m_globalBinder.upload(m_globalUniforms);
    const Vec4 shadowCoverage(std::clamp(coverageScale, 0.0f, 1.0f), 0.0f, 0.0f, 0.0f);
    encoder.setUniform(m_planarShadowParamsUniform, &shadowCoverage);

    const Vec2 lightPosition(light.world.values[12], light.world.values[13]);
    const float shadowRadius = planarLightShadowRadius(scene, light);
    std::vector<PlanarShadowPassVertex> selfFillVertices;
    std::vector<std::uint32_t> selfFillIndices;
    std::vector<PlanarShadowPassVertex> casterFillVertices;
    std::vector<std::uint32_t> casterFillIndices;
    std::vector<PlanarShadowPassVertex> volumeVertices;
    std::vector<std::uint32_t> volumeIndices;
    std::vector<PlanarShadowPassVertex> unshadowVolumeVertices;
    std::vector<std::uint32_t> unshadowVolumeIndices;

    const auto appendMesh = [](std::vector<PlanarShadowPassVertex>& destinationVertices,
                               std::vector<std::uint32_t>& destinationIndices,
                               const std::vector<Vec3>& sourceVertices,
                               const std::vector<std::uint32_t>& sourceIndices) {
        const std::uint32_t base = static_cast<std::uint32_t>(destinationVertices.size());
        for (const Vec3& source : sourceVertices) {
            destinationVertices.push_back(PlanarShadowPassVertex{source.x, source.y, source.z});
        }
        for (const std::uint32_t sourceIndex : sourceIndices) {
            destinationIndices.push_back(base + sourceIndex);
        }
    };

    for (const std::uint32_t casterIndex : casterIndices) {
        if (casterIndex >= scene.planarShadowCasters.size()) {
            continue;
        }
        const PlanarShadowCaster& caster = scene.planarShadowCasters[casterIndex];
        if ((!caster.castsShadows && !caster.selfShadows) ||
            (caster.lightLayerMask & light.lightLayerMask) == 0) {
            continue;
        }
        const std::uint64_t pointEnd = static_cast<std::uint64_t>(caster.pointOffset) + caster.pointCount;
        if (caster.pointCount < 3 || pointEnd > scene.planarShadowPoints.size()) {
            continue;
        }
        std::vector<Vec2> outline;
        outline.reserve(caster.pointCount);
        for (std::uint32_t pointIndex = 0; pointIndex < caster.pointCount; ++pointIndex) {
            outline.push_back(scene.planarShadowPoints[caster.pointOffset + pointIndex]);
        }
        const PlanarShadowMesh mesh = buildPlanarShadowMesh(outline, lightPosition, shadowRadius);
        if (!mesh.fillVertices.empty() && !mesh.fillIndices.empty()) {
            if (caster.selfShadows) {
                appendMesh(selfFillVertices, selfFillIndices, mesh.fillVertices, mesh.fillIndices);
            } else {
                appendMesh(casterFillVertices, casterFillIndices, mesh.fillVertices, mesh.fillIndices);
            }
        }
        if (caster.castsShadows && !mesh.volumeVertices.empty() && !mesh.volumeIndices.empty()) {
            appendMesh(volumeVertices, volumeIndices, mesh.volumeVertices, mesh.volumeIndices);
            if (!caster.selfShadows) {
                appendMesh(unshadowVolumeVertices, unshadowVolumeIndices, mesh.volumeVertices,
                           mesh.volumeIndices);
            }
        }
    }

    const auto drawMesh = [&](const std::vector<PlanarShadowPassVertex>& vertices,
                              const std::vector<std::uint32_t>& indices, std::uint64_t state,
                              std::uint32_t stencil) {
        if (vertices.empty() || indices.empty()) {
            return;
        }
        if (bgfx::getAvailTransientVertexBuffer(static_cast<std::uint32_t>(vertices.size()),
                                                kPlanarShadowPassLayout) < vertices.size() ||
            bgfx::getAvailTransientIndexBuffer(static_cast<std::uint32_t>(indices.size()), true) <
                indices.size()) {
            return;
        }
        bgfx::TransientVertexBuffer vertexBuffer{};
        bgfx::TransientIndexBuffer indexBuffer{};
        bgfx::allocTransientVertexBuffer(&vertexBuffer, static_cast<std::uint32_t>(vertices.size()),
                                         kPlanarShadowPassLayout);
        bgfx::allocTransientIndexBuffer(&indexBuffer, static_cast<std::uint32_t>(indices.size()), true);
        if (vertexBuffer.data == nullptr || indexBuffer.data == nullptr) {
            return;
        }
        auto* destinationVertices = reinterpret_cast<PlanarShadowPassVertex*>(vertexBuffer.data);
        auto* destinationIndices = reinterpret_cast<std::uint32_t*>(indexBuffer.data);
        for (std::size_t index = 0; index < vertices.size(); ++index) {
            destinationVertices[index] = vertices[index];
        }
        for (std::size_t index = 0; index < indices.size(); ++index) {
            destinationIndices[index] = indices[index];
        }
        encoder.setState(state);
        encoder.setStencil(stencil, stencil);
        bgfx::setVertexBuffer(0, &vertexBuffer);
        bgfx::setIndexBuffer(&indexBuffer);
        encoder.submit(view, program);
    };

    drawMesh(selfFillVertices, selfFillIndices,
             BGFX_STATE_WRITE_R | BGFX_STATE_DEPTH_TEST_ALWAYS | BGFX_STATE_BLEND_EQUATION_MAX,
             BGFX_STENCIL_NONE);
    drawMesh(casterFillVertices, casterFillIndices, BGFX_STATE_WRITE_A | BGFX_STATE_DEPTH_TEST_ALWAYS,
             kPlanarShadowMarkStencil);
    drawMesh(volumeVertices, volumeIndices,
             BGFX_STATE_WRITE_R | BGFX_STATE_DEPTH_TEST_ALWAYS | BGFX_STATE_BLEND_EQUATION_MAX,
             kPlanarShadowProjectedStencil);
    drawMesh(unshadowVolumeVertices, unshadowVolumeIndices,
             BGFX_STATE_WRITE_G | BGFX_STATE_DEPTH_TEST_ALWAYS | BGFX_STATE_BLEND_EQUATION_MAX,
             kPlanarShadowUnshadowStencil);
    drawMesh(casterFillVertices, casterFillIndices,
             BGFX_STATE_WRITE_B | BGFX_STATE_DEPTH_TEST_ALWAYS | BGFX_STATE_BLEND_ADD,
             kPlanarShadowClearStencil);
    encoder.setStencil(BGFX_STENCIL_NONE);
    encoder.touch(view);
}

void ForwardRenderer::renderPlanarLightVolumePass(gfx::Encoder& encoder, bgfx::ViewId view,
                                                  gfx::FrameBufferHandle frameBuffer, const RenderScene& scene,
                                                  const std::vector<std::uint32_t>& lightIndices,
                                                  const std::vector<gfx::TextureHandle>& shadowTextures) {
    if (m_resources == nullptr) {
        return;
    }
    const gfx::ProgramHandle program =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::PlanarLightVolume, 0, 0});
    if (!program.valid()) {
        return;
    }

    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewTransform(view, m_viewState.constants().view.data(), m_viewState.constants().proj.data());
    encoder.setViewClear(view, BGFX_CLEAR_NONE, 0, 1.0f, 0);
    encoder.setStencil(BGFX_STENCIL_NONE);
    encoder.setState(gfx::state::kAdditiveNoDepth);
    m_globalBinder.upload(m_globalUniforms);

    const gfx::TextureHandle whiteCookie = m_materialSystem.imageTexture(scene, -1, true, false);
    for (std::size_t drawIndex = 0; drawIndex < lightIndices.size(); ++drawIndex) {
        const std::uint32_t lightIndex = lightIndices[drawIndex];
        if (lightIndex >= scene.planarLights.size()) {
            continue;
        }
        const PlanarLight& light = scene.planarLights[lightIndex];
        if (!light.volumetricEnabled || light.volumeIntensity <= 0.0f ||
            light.shape == PlanarLightShape::Global || light.vertexCount == 0 || light.indexCount == 0) {
            continue;
        }
        const std::uint64_t vertexEnd = static_cast<std::uint64_t>(light.vertexOffset) + light.vertexCount;
        const std::uint64_t indexEnd = static_cast<std::uint64_t>(light.indexOffset) + light.indexCount;
        if (vertexEnd > scene.planarLightVertices.size() || indexEnd > scene.planarLightIndices.size()) {
            continue;
        }
        if (bgfx::getAvailTransientVertexBuffer(light.vertexCount, kPlanarLightPassLayout) < light.vertexCount ||
            bgfx::getAvailTransientIndexBuffer(light.indexCount, true) < light.indexCount) {
            continue;
        }

        bgfx::TransientVertexBuffer vertexBuffer{};
        bgfx::TransientIndexBuffer indexBuffer{};
        bgfx::allocTransientVertexBuffer(&vertexBuffer, light.vertexCount, kPlanarLightPassLayout);
        bgfx::allocTransientIndexBuffer(&indexBuffer, light.indexCount, true);
        if (vertexBuffer.data == nullptr || indexBuffer.data == nullptr) {
            continue;
        }

        auto* vertices = reinterpret_cast<PlanarLightPassVertex*>(vertexBuffer.data);
        auto* indices = reinterpret_cast<std::uint32_t*>(indexBuffer.data);
        for (std::uint32_t index = 0; index < light.vertexCount; ++index) {
            const PlanarLightVertex& source = scene.planarLightVertices[light.vertexOffset + index];
            PlanarLightPassVertex& destination = vertices[index];
            destination.x = source.position.x;
            destination.y = source.position.y;
            destination.z = source.position.z;
            destination.r = source.color.x;
            destination.g = source.color.y;
            destination.b = source.color.z;
            destination.a = source.color.w;
            destination.u = source.uv.x;
            destination.v = source.uv.y;
        }

        bool validIndices = true;
        for (std::uint32_t index = 0; index < light.indexCount; ++index) {
            const std::uint32_t globalIndex = scene.planarLightIndices[light.indexOffset + index];
            if (globalIndex < light.vertexOffset || globalIndex >= vertexEnd) {
                validIndices = false;
                break;
            }
            indices[index] = globalIndex - light.vertexOffset;
        }
        if (!validIndices) {
            continue;
        }

        const float intensity = std::max(light.intensity * light.color.w, 0.0f);
        const Vec4 color(light.color.x * intensity, light.color.y * intensity, light.color.z * intensity,
                         std::max(light.volumeIntensity, 0.0f));
        const float innerRadius =
            light.pointOuterRadius > 1.0e-4f
                ? std::clamp(light.pointInnerRadius / light.pointOuterRadius, 0.0f, 0.9999f)
                : 0.0f;
        float innerAngle = std::clamp(light.pointInnerAngleRadians / 3.14159265358979323846f, 0.0f, 2.0f);
        float outerAngle = std::clamp(light.pointOuterAngleRadians / 3.14159265358979323846f, 0.0f, 2.0f);
        outerAngle = std::max(innerAngle, outerAngle);
        const Vec4 params(light.falloffIntensity, light.falloffDistance, static_cast<float>(light.shape),
                          light.overlapOperation == PlanarLightOverlapOperation::Additive ? 0.0f : 1.0f);
        const Vec4 point(innerRadius, light.pointOuterRadius, innerAngle, outerAngle);

        bool hasCookie = false;
        gfx::TextureHandle cookieSource = m_cookieAtlasFallback;
        if ((light.shape == PlanarLightShape::Sprite || light.shape == PlanarLightShape::Point) &&
            light.cookieImageIndex >= 0) {
            const gfx::TextureHandle cookie =
                m_materialSystem.imageTexture(scene, light.cookieImageIndex, true, false);
            hasCookie = cookie.valid() && cookie != whiteCookie;
            if (hasCookie) {
                cookieSource = cookie;
            }
        }
        if (!cookieSource.valid()) {
            cookieSource = whiteCookie;
        }
        const Vec4 cookieParams(hasCookie ? 1.0f : 0.0f,
                                light.shape == PlanarLightShape::Point ? 1.0f : 0.0f, 0.0f, 0.0f);

        const bool hasShadow = drawIndex < shadowTextures.size() && shadowTextures[drawIndex].valid();
        const Vec4 shadowParams(hasShadow ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);

        encoder.setUniform(m_planarColorUniform, &color);
        encoder.setUniform(m_planarParamsUniform, &params);
        encoder.setUniform(m_planarPointUniform, &point);
        encoder.setUniform(m_planarCookieUniform, &light.cookieUvRect);
        encoder.setUniform(m_planarCookieParamsUniform, &cookieParams);
        encoder.setUniform(m_planarShadowParamsUniform, &shadowParams);
        encoder.setUniform(m_planarModelUniform, light.world.data());
        if (m_planarCookieSampler.valid() && cookieSource.valid()) {
            encoder.setTexture(15, m_planarCookieSampler, cookieSource, BGFX_SAMPLER_UVW_CLAMP);
        }
        if (hasShadow && m_planarShadowSampler.valid()) {
            encoder.setTexture(6, m_planarShadowSampler, shadowTextures[drawIndex], BGFX_SAMPLER_UVW_CLAMP);
        }
        const Mat4 worldToLight = inverse(light.world);
        encoder.setUniform(m_planarWorldToLightUniform, worldToLight.data());

        bgfx::setVertexBuffer(0, &vertexBuffer);
        bgfx::setIndexBuffer(&indexBuffer);
        encoder.submit(view, program);
    }
    encoder.touch(view);
}

void ForwardRenderer::renderPlanarLightPass(gfx::Encoder& encoder, bgfx::ViewId view,
                                            gfx::FrameBufferHandle frameBuffer, const RenderScene& scene,
                                            const PlanarLightStylePass& stylePass, gfx::TextureHandle normalTexture,
                                            const std::vector<std::uint32_t>& shadowLightIndices,
                                            const std::vector<gfx::TextureHandle>& shadowTextures) {
    if (m_resources == nullptr) {
        return;
    }
    const gfx::ProgramHandle program =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::PlanarLight, 0, 0});
    if (!program.valid()) {
        return;
    }

    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewTransform(view, m_viewState.constants().view.data(), m_viewState.constants().proj.data());
    encoder.setViewClear(view, BGFX_CLEAR_COLOR, packPlanarColor(stylePass.clearColor), 1.0f, 0);
    encoder.setStencil(BGFX_STENCIL_NONE);
    m_globalBinder.upload(m_globalUniforms);

    const gfx::TextureHandle whiteCookie = m_materialSystem.imageTexture(scene, -1, true, false);
    for (const std::uint32_t lightIndex : stylePass.lightIndices) {
        if (lightIndex >= scene.planarLights.size()) {
            continue;
        }
        const PlanarLight& light = scene.planarLights[lightIndex];
        if (light.vertexCount == 0 || light.indexCount == 0) {
            continue;
        }
        const std::uint64_t vertexEnd = static_cast<std::uint64_t>(light.vertexOffset) + light.vertexCount;
        const std::uint64_t indexEnd = static_cast<std::uint64_t>(light.indexOffset) + light.indexCount;
        if (vertexEnd > scene.planarLightVertices.size() || indexEnd > scene.planarLightIndices.size()) {
            continue;
        }
        if (bgfx::getAvailTransientVertexBuffer(light.vertexCount, kPlanarLightPassLayout) < light.vertexCount ||
            bgfx::getAvailTransientIndexBuffer(light.indexCount, true) < light.indexCount) {
            continue;
        }

        bgfx::TransientVertexBuffer vertexBuffer{};
        bgfx::TransientIndexBuffer indexBuffer{};
        bgfx::allocTransientVertexBuffer(&vertexBuffer, light.vertexCount, kPlanarLightPassLayout);
        bgfx::allocTransientIndexBuffer(&indexBuffer, light.indexCount, true);
        if (vertexBuffer.data == nullptr || indexBuffer.data == nullptr) {
            continue;
        }

        auto* vertices = reinterpret_cast<PlanarLightPassVertex*>(vertexBuffer.data);
        auto* indices = reinterpret_cast<std::uint32_t*>(indexBuffer.data);
        for (std::uint32_t index = 0; index < light.vertexCount; ++index) {
            const PlanarLightVertex& source = scene.planarLightVertices[light.vertexOffset + index];
            PlanarLightPassVertex& destination = vertices[index];
            destination.x = source.position.x;
            destination.y = source.position.y;
            destination.z = source.position.z;
            destination.r = source.color.x;
            destination.g = source.color.y;
            destination.b = source.color.z;
            destination.a = source.color.w;
            destination.u = source.uv.x;
            destination.v = source.uv.y;
        }

        bool validIndices = true;
        for (std::uint32_t index = 0; index < light.indexCount; ++index) {
            const std::uint32_t globalIndex = scene.planarLightIndices[light.indexOffset + index];
            if (globalIndex < light.vertexOffset || globalIndex >= vertexEnd) {
                validIndices = false;
                break;
            }
            indices[index] = globalIndex - light.vertexOffset;
        }
        if (!validIndices) {
            continue;
        }

        const float intensity = std::max(light.intensity * light.color.w, 0.0f);
        const Vec4 color(light.color.x * intensity, light.color.y * intensity, light.color.z * intensity, 1.0f);
        const float innerRadius =
            light.pointOuterRadius > 1.0e-4f
                ? std::clamp(light.pointInnerRadius / light.pointOuterRadius, 0.0f, 0.9999f)
                : 0.0f;
        float innerAngle = std::clamp(light.pointInnerAngleRadians / 3.14159265358979323846f, 0.0f, 2.0f);
        float outerAngle = std::clamp(light.pointOuterAngleRadians / 3.14159265358979323846f, 0.0f, 2.0f);
        outerAngle = std::max(innerAngle, outerAngle);
        const Vec4 params(light.falloffIntensity, light.falloffDistance, static_cast<float>(light.shape),
                          light.overlapOperation == PlanarLightOverlapOperation::Additive ? 0.0f : 1.0f);
        const Vec4 point(innerRadius, light.pointOuterRadius, innerAngle, outerAngle);
        const bool useNormal =
            light.useNormalMap && light.shape != PlanarLightShape::Global && normalTexture.valid();
        const Vec4 normalParams(light.normalMapDistance, useNormal ? 1.0f : 0.0f, 0.0f, 0.0f);
        const Vec4 lightPosition(light.world.values[12], light.world.values[13], light.world.values[14],
                                 light.normalMapDistance);
        const gfx::TextureHandle normalSource =
            normalTexture.valid() ? normalTexture
                                  : m_materialSystem.imageTexture(scene, -1, false, true);
        bool hasCookie = false;
        gfx::TextureHandle cookieSource = m_cookieAtlasFallback;
        if ((light.shape == PlanarLightShape::Sprite || light.shape == PlanarLightShape::Point) &&
            light.cookieImageIndex >= 0) {
            const gfx::TextureHandle cookie =
                m_materialSystem.imageTexture(scene, light.cookieImageIndex, true, false);
            hasCookie = cookie.valid() && cookie != whiteCookie;
            if (hasCookie) {
                cookieSource = cookie;
            }
        }
        if (!cookieSource.valid()) {
            cookieSource = whiteCookie;
        }
        const Vec4 cookieParams(hasCookie ? 1.0f : 0.0f,
                                light.shape == PlanarLightShape::Point ? 1.0f : 0.0f, 0.0f, 0.0f);
        bool hasShadow = false;
        gfx::TextureHandle shadowSource = whiteCookie;
        for (std::size_t slot = 0; slot < shadowLightIndices.size() && slot < shadowTextures.size(); ++slot) {
            if (shadowLightIndices[slot] == lightIndex && shadowTextures[slot].valid()) {
                shadowSource = shadowTextures[slot];
                hasShadow = light.shadowsEnabled && light.shadowIntensity > 0.0f;
                break;
            }
        }
        const Vec4 shadowParams(hasShadow ? 1.0f : 0.0f, light.shadowIntensity, light.shadowSoftness,
                                light.shadowSoftnessFalloff);

        encoder.setUniform(m_planarColorUniform, &color);
        encoder.setUniform(m_planarParamsUniform, &params);
        encoder.setUniform(m_planarPointUniform, &point);
        encoder.setUniform(m_planarPositionUniform, &lightPosition);
        encoder.setUniform(m_planarNormalParamsUniform, &normalParams);
        encoder.setUniform(m_planarCookieUniform, &light.cookieUvRect);
        encoder.setUniform(m_planarCookieParamsUniform, &cookieParams);
        encoder.setUniform(m_planarShadowParamsUniform, &shadowParams);
        encoder.setUniform(m_planarModelUniform, light.world.data());
        if (m_planarNormalSampler.valid() && normalSource.valid()) {
            encoder.setTexture(14, m_planarNormalSampler, normalSource, BGFX_SAMPLER_UVW_CLAMP);
        }
        if (m_planarCookieSampler.valid() && cookieSource.valid()) {
            encoder.setTexture(15, m_planarCookieSampler, cookieSource, BGFX_SAMPLER_UVW_CLAMP);
        }
        if (m_planarShadowSampler.valid() && shadowSource.valid()) {
            encoder.setTexture(6, m_planarShadowSampler, shadowSource, BGFX_SAMPLER_UVW_CLAMP);
        }
        const Mat4 worldToLight = inverse(light.world);
        encoder.setUniform(m_planarWorldToLightUniform, worldToLight.data());

        const uint64_t blendState =
            light.overlapOperation == PlanarLightOverlapOperation::Additive
                ? BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_ONE)
                : BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA,
                                                BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA);
        encoder.setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_MSAA | blendState);
        bgfx::setVertexBuffer(0, &vertexBuffer);
        bgfx::setIndexBuffer(&indexBuffer);
        encoder.submit(view, program);
    }
    encoder.touch(view);
}

void ForwardRenderer::addSpritePass(RenderGraph& graph, const FramePassResources& resources, const RenderScene& scene) {
    if (scene.sprites.empty() || !resources.color.valid() || !resources.depth.valid()) {
        return;
    }
    if (!m_shaderLibrary.program(shader::ProgramKey{shader::PassId::Sprite, 0, 0}).valid()) {
        return;
    }
    const PlanarLightFrame* planarFrame = m_planarFrame.active ? &m_planarFrame : nullptr;
    const bool hasMaskSources =
        std::any_of(scene.sprites.begin(), scene.sprites.end(),
                    [](const Sprite& sprite) { return sprite.maskSource; });
    RenderGraphBuilder pass = graph.addRasterPass("Sprites");
    pass.setColorAttachment(resources.color);
    pass.readTexture(resources.depth);
    if (planarFrame != nullptr) {
        for (const std::array<RenderGraphTextureHandle, kMaxPlanarLightStyles>& styleTextures :
             planarFrame->styleTextures) {
            for (const RenderGraphTextureHandle styleTexture : styleTextures) {
                if (styleTexture.valid()) {
                    pass.readTexture(styleTexture);
                }
            }
        }
    }
    pass.setDepthAttachment(resources.depth, 0, !hasMaskSources);
    pass.allowCulling(false);
    pass.setRenderFunc([this, &scene, resources, planarFrame](RenderGraphContext& context) {
        std::vector<std::array<gfx::TextureHandle, kMaxPlanarLightStyles>> resolvedStyleTextures;
        if (planarFrame != nullptr) {
            resolvedStyleTextures.resize(planarFrame->styleTextures.size());
            for (std::size_t runIndex = 0; runIndex < planarFrame->styleTextures.size(); ++runIndex) {
                for (std::size_t styleIndex = 0; styleIndex < kMaxPlanarLightStyles; ++styleIndex) {
                    const RenderGraphTextureHandle styleTexture = planarFrame->styleTextures[runIndex][styleIndex];
                    if (styleTexture.valid()) {
                        resolvedStyleTextures[runIndex][styleIndex] = context.texture(styleTexture);
                    }
                }
            }
        }
        renderSpritePass(context.encoder(), context.viewId(), context.frameBuffer(), scene,
                         context.texture(resources.depth), planarFrame,
                         planarFrame != nullptr ? &resolvedStyleTextures : nullptr);
    });
}

void ForwardRenderer::addDebugMaterialPass(RenderGraph& graph, RenderGraphTextureHandle color,
                                           RenderGraphTextureHandle depth, const RenderScene& scene,
                                           DebugDisplayMode debugMode) {
    if (!isMaterialDebug(debugMode) || !m_depthPrepassActive || m_opaqueDrawList.empty()) {
        return;
    }
    RenderGraphBuilder pass =
        graph.addRasterPass(debugMode == DebugDisplayMode::Albedo ? "Debug Albedo" : "Debug Roughness");
    pass.setColorAttachment(color);
    pass.readTexture(depth);
    pass.setDepthAttachment(depth);
    pass.allowCulling(false);
    pass.setRenderFunc([this, &scene, debugMode](RenderGraphContext& context) {
        renderDebugMaterialPass(context.encoder(), context.viewId(), context.frameBuffer(), scene, debugMode);
    });
}

void ForwardRenderer::addDebugGBufferPass(RenderGraph& graph, const FramePassResources& resources,
                                          DebugDisplayMode debugMode) {
    if (!isGbufferDebug(debugMode) || !resources.color.valid() || !resources.depth.valid() ||
        !resources.fullscreen.valid() ||
        !std::all_of(resources.gbuffer.begin(), resources.gbuffer.end(),
                     [](RenderGraphTextureHandle texture) { return texture.valid(); })) {
        return;
    }
    RenderGraphBuilder pass = graph.addRasterPass("Debug GBuffer");
    pass.setColorAttachment(resources.color);
    pass.readTexture(resources.depth);
    for (RenderGraphTextureHandle gbuffer : resources.gbuffer) {
        pass.readTexture(gbuffer);
    }
    pass.readBuffer(resources.fullscreen);
    pass.allowCulling(false);
    pass.setRenderFunc([this, resources, debugMode](RenderGraphContext& context) {
        const std::array<gfx::TextureHandle, 4> gbuffer = {
            context.texture(resources.gbuffer[0]),
            context.texture(resources.gbuffer[1]),
            context.texture(resources.gbuffer[2]),
            context.texture(resources.gbuffer[3]),
        };
        renderDebugGBufferPass(context.encoder(), context.viewId(), context.frameBuffer(), gbuffer,
                               context.texture(resources.depth), debugMode);
    });
}

void ForwardRenderer::addPresentationPass(RenderGraph& graph, const FramePassResources& resources,
                                          RenderGraphTextureHandle presentationColor, DebugDisplayMode debugMode,
                                          RenderGraphTextureHandle bloomColor, RenderGraphTextureHandle taaHistory,
                                          RenderGraphTextureHandle dofCoc) {
    const bool lightDataDebug = debugMode == DebugDisplayMode::LightData;
    const bool normalDebug = debugMode == DebugDisplayMode::Normal;
    const bool motionDebug = debugMode == DebugDisplayMode::MotionVectors;
    const bool depthDebug = debugMode == DebugDisplayMode::Depth;
    const bool pyramidDebug = debugMode == DebugDisplayMode::DepthPyramid;
    const bool hiZDebug = debugMode == DebugDisplayMode::HiZ;
    const bool clusterDebug = debugMode == DebugDisplayMode::LightCluster;
    const bool directionalAtlasDebug = debugMode == DebugDisplayMode::ShadowAtlasDirectional;
    const bool punctualAtlasDebug = debugMode == DebugDisplayMode::ShadowAtlasPunctual;
    const bool shadowCascadeDebug = debugMode == DebugDisplayMode::ShadowCascade;
    const bool shadowFilterDebug = debugMode == DebugDisplayMode::ShadowFilter;
    const bool ssaoDebug = debugMode == DebugDisplayMode::SSAO;
    const bool ssaoRawDebug = debugMode == DebugDisplayMode::SSAORaw;
    const bool ssaoHistoryDebug = debugMode == DebugDisplayMode::SSAOHistory;
    const bool ssrDebug = debugMode == DebugDisplayMode::SSR;
    const bool ssrRawDebug = debugMode == DebugDisplayMode::SSRRaw;
    const bool ssrHistoryDebug = debugMode == DebugDisplayMode::SSRHistory;
    const bool ssgiDebug = debugMode == DebugDisplayMode::SSGI;
    const bool ssgiRawDebug = debugMode == DebugDisplayMode::SSGIRaw;
    const bool ssgiHistoryDebug = debugMode == DebugDisplayMode::SSGIHistory;
    const bool ssaoAnyDebug = ssaoDebug || ssaoRawDebug || ssaoHistoryDebug;
    const bool ssrAnyDebug = ssrDebug || ssrRawDebug || ssrHistoryDebug;
    const bool ssgiAnyDebug = ssgiDebug || ssgiRawDebug || ssgiHistoryDebug;
    const RenderGraphTextureHandle ssaoSource = ssaoRawDebug       ? resources.ssaoRaw
                                                : ssaoHistoryDebug ? resources.ssaoHistoryPrevious
                                                                   : resources.ssao;
    const RenderGraphTextureHandle ssrSource = ssrRawDebug       ? resources.ssrRaw
                                               : ssrHistoryDebug ? resources.ssrHistoryPrevious
                                                                 : resources.ssr;
    const RenderGraphTextureHandle ssgiSource = ssgiRawDebug       ? resources.ssgiRaw
                                                : ssgiHistoryDebug ? resources.ssgiHistoryPrevious
                                                                   : resources.ssgi;
    const bool contactDebug = debugMode == DebugDisplayMode::ContactShadows;
    const bool decalDebug = debugMode == DebugDisplayMode::Decals;
    const bool exposureDebug = debugMode == DebugDisplayMode::Exposure;
    const bool colorGradingDebug = debugMode == DebugDisplayMode::ColorGrading;
    const bool bloomDebug = debugMode == DebugDisplayMode::Bloom;
    const bool taaHistoryDebug = debugMode == DebugDisplayMode::TaaHistory;
    const bool dofDebug = debugMode == DebugDisplayMode::Dof;
    const bool fxaaDebug = debugMode == DebugDisplayMode::Fxaa;
    const RenderGraphTextureHandle hiZDepth = hiZDebug && m_hiZDebugTexture.valid()
                                                  ? graph.importTexture(m_hiZDebugTexture, "Debug Hi-Z Depth")
                                                  : RenderGraphTextureHandle{};
    const RenderGraphTextureHandle colorGradingLut =
        colorGradingDebug && m_postProcessChain.colorGradingLutTexture().valid()
            ? graph.importTexture(m_postProcessChain.colorGradingLutTexture(), "Debug Color Grading LUT")
            : RenderGraphTextureHandle{};
    const RenderGraphTextureHandle exposureValue =
        exposureDebug && m_postProcessChain.exposureTexture().valid()
            ? graph.importTexture(m_postProcessChain.exposureTexture(), "Debug Exposure Value")
            : RenderGraphTextureHandle{};
    const RenderGraphTextureHandle exposureHistogram =
        exposureDebug && m_postProcessChain.histogramTexture().valid()
            ? graph.importTexture(m_postProcessChain.histogramTexture(), "Debug Exposure Histogram")
            : RenderGraphTextureHandle{};
    const bool apvDebug = isApvDebug(debugMode);
    const bool gbufferDebug = isGbufferDebug(debugMode) && resources.gbuffer[0].valid();
    const bool materialDebug = isMaterialDebug(debugMode) && !gbufferDebug;
    const bool needsNormalSource = normalDebug || shadowCascadeDebug || shadowFilterDebug;
    const RenderGraphTextureHandle normalSource =
        needsNormalSource && !resources.normal.valid() && resources.gbuffer[2].valid() ? resources.gbuffer[2]
                                                                                       : resources.normal;
    const char* passName = lightDataDebug          ? "Debug Light Data"
                           : normalDebug           ? "Debug Normal Buffer"
                           : motionDebug           ? "Debug Motion Vectors"
                           : depthDebug            ? "Debug Depth"
                           : pyramidDebug          ? "Debug Depth Pyramid"
                           : hiZDebug              ? "Debug Hi-Z Max Depth"
                           : clusterDebug          ? "Debug Light Cluster"
                           : directionalAtlasDebug ? "Debug Directional Shadow Atlas"
                           : punctualAtlasDebug    ? "Debug Punctual Shadow Atlas"
                           : shadowCascadeDebug    ? "Debug Shadow Cascade"
                           : shadowFilterDebug     ? "Debug Shadow Filter"
                           : ssaoDebug             ? "Debug SSAO"
                           : ssaoRawDebug          ? "Debug SSAO Raw"
                           : ssaoHistoryDebug      ? "Debug SSAO History"
                           : ssrDebug              ? "Debug SSR"
                           : ssrRawDebug           ? "Debug SSR Raw"
                           : ssrHistoryDebug       ? "Debug SSR History"
                           : ssgiDebug             ? "Debug SSGI"
                           : ssgiRawDebug          ? "Debug SSGI Raw"
                           : ssgiHistoryDebug      ? "Debug SSGI History"
                           : contactDebug          ? "Debug Contact Shadows"
                           : decalDebug            ? "Debug Decals"
                           : exposureDebug         ? "Debug Exposure"
                           : colorGradingDebug     ? "Debug Color Grading"
                           : bloomDebug            ? "Debug Bloom"
                           : taaHistoryDebug       ? "Debug TAA History"
                           : dofDebug              ? "Debug Depth of Field CoC"
                           : fxaaDebug             ? "Debug FXAA"
                           : apvDebug              ? "Debug APV"
                           : gbufferDebug          ? "Present Debug GBuffer"
                           : materialDebug         ? "Debug Material"
                                                   : "Tonemap";
    RenderGraphBuilder pass = graph.addRasterPass(passName);
    if (lightDataDebug) {
        pass.readTexture(resources.lightData);
    } else if (normalDebug) {
        pass.readTexture(normalSource);
    } else if (motionDebug) {
        pass.readTexture(resources.motionVector);
    } else if (depthDebug || apvDebug) {
        pass.readTexture(resources.depth);
    } else if (pyramidDebug) {
        pass.readTexture(resources.depthPyramid);
    } else if (hiZDebug) {
        pass.readTexture(hiZDepth);
    } else if (clusterDebug) {
        pass.readTexture(resources.lightData);
        if (m_gpuLightListBufferActive) {
            if (resources.lightFptlBuffer.valid()) {
                pass.readBuffer(resources.lightFptlBuffer);
            }
            if (resources.lightClusterBuffer.valid()) {
                pass.readBuffer(resources.lightClusterBuffer);
            }
        } else {
            pass.readTexture(resources.lightList);
            if (resources.clusterLightList.valid()) {
                pass.readTexture(resources.clusterLightList);
            }
        }
    } else if (directionalAtlasDebug) {
        pass.readTexture(resources.directionalShadow);
    } else if (punctualAtlasDebug) {
        pass.readTexture(resources.punctualShadow);
    } else if (shadowCascadeDebug || shadowFilterDebug) {
        pass.readTexture(normalSource);
        pass.readTexture(resources.depth);
        pass.readTexture(resources.directionalShadow);
        pass.readBuffer(resources.shadowContext);
    } else if (ssaoAnyDebug) {
        pass.readTexture(ssaoSource);
    } else if (ssrAnyDebug) {
        pass.readTexture(ssrSource);
    } else if (ssgiAnyDebug) {
        pass.readTexture(ssgiSource);
        if (ssgiDebug) {
            pass.readTexture(resources.depthPyramid);
        }
    } else if (contactDebug) {
        if (resources.contactShadow.valid()) {
            pass.readTexture(resources.contactShadow);
        }
    } else if (decalDebug) {
        pass.readTexture(resources.decal[0]);
    } else if (exposureDebug) {
        if (exposureValue.valid()) {
            pass.readTexture(exposureValue);
        }
        if (exposureHistogram.valid()) {
            pass.readTexture(exposureHistogram);
        }
    } else if (colorGradingDebug) {
        if (colorGradingLut.valid()) {
            pass.readTexture(colorGradingLut);
        }
    } else if (bloomDebug) {
        if (bloomColor.valid()) {
            pass.readTexture(bloomColor);
        }
    } else if (taaHistoryDebug) {
        if (taaHistory.valid()) {
            pass.readTexture(taaHistory);
        }
    } else if (dofDebug) {
        if (dofCoc.valid()) {
            pass.readTexture(dofCoc);
        }
    } else if (fxaaDebug) {
        pass.readTexture(presentationColor);
    } else {
        pass.readTexture(presentationColor);
    }
    pass.readBuffer(resources.fullscreen);
    RenderGraphTextureHandle target;
    if (m_backbufferTarget.valid()) {
        target = graph.importTexture(m_backbufferTarget, "Forward Target");
        pass.setColorAttachment(target);
    } else {
        pass.writeBackbuffer();
    }
    pass.allowCulling(false);
    pass.setRenderFunc([this, resources, normalSource, presentationColor, colorGradingLut, exposureValue,
                        exposureHistogram, bloomColor, taaHistory, dofCoc, hiZDepth, ssaoSource, ssrSource, ssgiSource,
                        debugMode](RenderGraphContext& context) {
        renderPresentation(context.encoder(), context.viewId(), context.frameBuffer(),
                           context.texture(presentationColor), context.texture(resources.depth),
                           context.texture(resources.lightData), context.texture(resources.lightList),
                           context.texture(normalSource), context.texture(resources.motionVector),
                           context.texture(resources.depthPyramid), context.texture(resources.directionalShadow),
                           context.texture(resources.punctualShadow), context.buffer(resources.shadowContext),
                           context.texture(resources.contactShadow), context.texture(ssaoSource),
                           context.texture(ssrSource), context.texture(ssgiSource), context.texture(resources.decal[0]),
                           context.buffer(resources.fullscreen), debugMode, context.texture(exposureValue),
                           context.texture(exposureHistogram), context.texture(colorGradingLut),
                           context.texture(bloomColor), context.texture(taaHistory), context.texture(dofCoc),
                           context.texture(hiZDepth));
    });
}

gfx::BufferHandle ForwardRenderer::instanceBufferFor(const DrawItem& item) const {
    if (m_ecsDrawSource == nullptr) {
        return {};
    }
    return item.compactedInstances ? m_ecsDrawSource->commandInstanceBuffer() : m_ecsDrawSource->instanceBuffer();
}

bool ForwardRenderer::submitEcsIndirect(gfx::Encoder& encoder, bgfx::ViewId view, const DrawItem& item,
                                        const GpuMesh& mesh, gfx::ProgramHandle program,
                                        gfx::BufferHandle instanceBuffer, uint32_t depth) {
    if (!m_ecsNonForwardIndirectActive || m_resources == nullptr || !m_ecsIndirectBuffer.valid() ||
        item.commandIndex == UINT32_MAX || item.commandIndex >= m_ecsIndirectRecordCount || !instanceBuffer.valid()) {
        return false;
    }
    const gfx::Buffer* buffer = m_resources->buffer(instanceBuffer);
    if (buffer == nullptr || buffer->count() == 0) {
        return false;
    }
    encoder.setIndexBuffer(mesh.indexBuffer);
    encoder.setInstanceDataBuffer(instanceBuffer, 0, buffer->count());
    encoder.submitIndirect(view, program, m_ecsIndirectBuffer, item.commandIndex, 1, depth);
    ++m_ecsIndirectDraws;
    return true;
}

void ForwardRenderer::setSkinComputeEnabled(const bool enabled) {
    if (enabled == m_skinComputeEnabled) {
        return;
    }
    m_skinComputeEnabled = enabled;
    if (m_ecsDrawSource != nullptr) {
        m_ecsDrawSource->resetDeformationHistory();
    }
}

void ForwardRenderer::updateDeformation() {
    m_skinComputeActive = false;
    m_skinComputeDispatches = 0;
    if (m_resources == nullptr || m_ecsDrawSource == nullptr) {
        return;
    }
    if (!m_skinComputeEnabled && !m_ecsDrawSource->hasWideSkin()) {
        return;
    }
    m_ecsDrawSource->updateDeformation();
    DeformationFrameView deformation;
    if (!m_ecsDrawSource->deformationFrame(deformation)) {
        m_ecsDrawSource->resetDeformationHistory();
        return;
    }
    if (!m_deformationBuffers.upload(deformation)) {
        HBG_LOGW("ECS deformation: CPU buffer upload failed; falling back to vertex skinning");
        m_ecsDrawSource->resetDeformationHistory();
        return;
    }
    if (!deformation.cpuSkinning) {
        const gfx::ProgramHandle dense4 =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::EcsDeformSkin, 0, 0});
        const gfx::ProgramHandle dense2 =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::EcsDeformSkin2, 0, 0});
        const gfx::ProgramHandle dense1 =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::EcsDeformSkin1, 0, 0});
        const gfx::ProgramHandle sparse =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::EcsDeformSkinSparse, 0, 0});
        if (!dense4.valid() || !dense2.valid() || !dense1.valid() || !sparse.valid() || !m_deformParams.valid() ||
            !m_deformOffsets.valid() || !m_morphParams.valid() || !m_deformationBuffers.morphRangeBuffer().valid() ||
            !m_deformationBuffers.morphDeltaBuffer().valid() || !m_deformationBuffers.morphWeightBuffer().valid() ||
            !m_deformationBuffers.sparseSkinBuffer().valid()) {
            m_ecsDrawSource->resetDeformationHistory();
            return;
        }
    }

    m_skinComputeActive = true;
}

void ForwardRenderer::addDeformationPass(RenderGraph& graph) {
    if (!m_skinComputeActive || m_resources == nullptr || m_ecsDrawSource == nullptr) {
        return;
    }
    bool hasGpuItems = false;
    for (const DrawItem& item : m_ecsDrawSource->items()) {
        if (!item.cpuSkinned && item.deformedVertexOffset != UINT32_MAX) {
            hasGpuItems = true;
            break;
        }
    }
    if (!hasGpuItems) {
        return;
    }
    const gfx::ProgramHandle dense4 = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::EcsDeformSkin, 0, 0});
    const gfx::ProgramHandle dense2 = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::EcsDeformSkin2, 0, 0});
    const gfx::ProgramHandle dense1 = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::EcsDeformSkin1, 0, 0});
    const gfx::ProgramHandle sparseProgram =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::EcsDeformSkinSparse, 0, 0});
    if (!dense4.valid() || !dense2.valid() || !dense1.valid() || !sparseProgram.valid() || !m_deformParams.valid() ||
        !m_deformOffsets.valid() || !m_morphParams.valid()) {
        m_skinComputeActive = false;
        m_ecsDrawSource->resetDeformationHistory();
        return;
    }
    const RenderGraphBufferHandle source =
        graph.importBuffer(m_deformationBuffers.sourceBuffer(), "Deformation Source");
    const RenderGraphBufferHandle matrices =
        graph.importBuffer(m_deformationBuffers.skinMatrixBuffer(), "Deformation Skin Matrices");
    const RenderGraphBufferHandle deformed =
        graph.importBuffer(m_deformationBuffers.deformedBuffer(), "Deformation Vertices");
    const RenderGraphBufferHandle positions =
        graph.importBuffer(m_deformationBuffers.positionBuffer(), "Deformation Positions");
    const RenderGraphBufferHandle morphRanges =
        graph.importBuffer(m_deformationBuffers.morphRangeBuffer(), "Deformation Morph Ranges");
    const RenderGraphBufferHandle morphDeltas =
        graph.importBuffer(m_deformationBuffers.morphDeltaBuffer(), "Deformation Morph Deltas");
    const RenderGraphBufferHandle morphWeights =
        graph.importBuffer(m_deformationBuffers.morphWeightBuffer(), "Deformation Morph Weights");
    const RenderGraphBufferHandle sparseSkin =
        graph.importBuffer(m_deformationBuffers.sparseSkinBuffer(), "Deformation Sparse Skin");
    if (!source.valid() || !matrices.valid() || !deformed.valid() || !positions.valid() || !morphRanges.valid() ||
        !morphDeltas.valid() || !morphWeights.valid() || !sparseSkin.valid()) {
        m_skinComputeActive = false;
        m_ecsDrawSource->resetDeformationHistory();
        return;
    }
    graph.addComputePass("ECS Deformation")
        .readBuffer(source)
        .readBuffer(matrices)
        .readBuffer(morphRanges)
        .readBuffer(morphDeltas)
        .readBuffer(morphWeights)
        .readBuffer(sparseSkin)
        .writeBuffer(deformed)
        .writeBuffer(positions)
        .allowCulling(false)
        .setRenderFunc([this, dense1, dense2, dense4, sparseProgram, source, matrices, deformed, positions, morphRanges,
                        morphDeltas, morphWeights, sparseSkin](RenderGraphContext& context) {
            gfx::Encoder& encoder = context.encoder();
            encoder.setViewRect(context.viewId(), 0, 0, context.width(), context.height());
            encoder.setViewFrameBuffer(context.viewId(), {});
            const auto items = m_ecsDrawSource->items();
            for (std::size_t index = 0; index < items.size();) {
                const DrawItem& first = items[index];
                if (first.cpuSkinned || first.deformedVertexOffset == UINT32_MAX ||
                    first.sourceVertexOffset == UINT32_MAX || first.deformedVertexCount == 0 ||
                    first.skinMatrixOffset == UINT32_MAX || first.skinBoneCount == 0) {
                    ++index;
                    continue;
                }

                std::uint32_t instanceCount = 1;
                for (std::size_t next = index + 1; next < items.size(); ++next) {
                    const DrawItem& item = items[next];
                    if (item.cpuSkinned || item.deformedVertexOffset == UINT32_MAX ||
                        item.sourceVertexOffset == UINT32_MAX || item.deformedVertexCount == 0 ||
                        item.skinMatrixOffset == UINT32_MAX || item.skinBoneCount == 0 ||
                        item.meshIndex != first.meshIndex || item.sourceVertexOffset != first.sourceVertexOffset ||
                        item.deformedVertexCount != first.deformedVertexCount ||
                        item.skinBoneCount != first.skinBoneCount ||
                        item.skinInfluenceCount != first.skinInfluenceCount ||
                        item.deformedVertexOffset !=
                            first.deformedVertexOffset + first.deformedVertexCount * instanceCount ||
                        item.skinMatrixOffset != first.skinMatrixOffset + first.skinBoneCount * instanceCount) {
                        break;
                    }
                    const bool morphMatches =
                        first.morphTargetCount == 0
                            ? item.morphTargetCount == 0
                            : item.morphTargetCount == first.morphTargetCount &&
                                  item.morphRangeOffset == first.morphRangeOffset &&
                                  item.morphWeightOffset ==
                                      first.morphWeightOffset +
                                          asset::kMaxMorphTargets * instanceCount;
                    if (!morphMatches) {
                        break;
                    }
                    ++instanceCount;
                }

                const SkinningDispatch dispatch = makeSkinningDispatch(first.deformedVertexCount, instanceCount);
                if (!dispatch.valid()) {
                    ++index;
                    continue;
                }
                const bool useSparse = first.skinInfluenceCount > 4;
                const gfx::ProgramHandle program = useSparse                       ? sparseProgram
                                                   : first.skinInfluenceCount <= 1 ? dense1
                                                   : first.skinInfluenceCount == 2 ? dense2
                                                                                   : dense4;
                const std::array<float, 4> params = {
                    static_cast<float>(dispatch.vertexCount), static_cast<float>(first.skinBoneCount),
                    static_cast<float>(dispatch.instanceCount), static_cast<float>(first.deformedVertexOffset)};
                const std::uint32_t sparseRangeOffset = useSparse ? first.sparseRangeOffset : 0u;
                const std::array<float, 4> offsets = {static_cast<float>(first.skinMatrixOffset),
                                                      static_cast<float>(first.sourceVertexOffset),
                                                      static_cast<float>(sparseRangeOffset), 0.0f};
                const std::array<float, 4> morphParams = {
                    static_cast<float>(first.hasMorph() ? first.morphRangeOffset : 0u),
                    static_cast<float>(first.hasMorph() ? first.morphWeightOffset : 0u),
                    static_cast<float>(first.hasMorph() ? 1u : 0u), 0.0f};
                encoder.setUniform(m_deformParams, params.data(), 1);
                encoder.setUniform(m_deformOffsets, offsets.data(), 1);
                encoder.setUniform(m_morphParams, morphParams.data(), 1);
                encoder.setStorageBuffer(0, context.buffer(source), bgfx::Access::Read);
                encoder.setStorageBuffer(1, context.buffer(deformed), bgfx::Access::Write);
                encoder.setStorageBuffer(2, context.buffer(matrices), bgfx::Access::Read);
                encoder.setStorageBuffer(3, context.buffer(positions), bgfx::Access::Write);
                encoder.setStorageBuffer(4, context.buffer(morphRanges), bgfx::Access::Read);
                encoder.setStorageBuffer(5, context.buffer(morphDeltas), bgfx::Access::Read);
                encoder.setStorageBuffer(6, context.buffer(morphWeights), bgfx::Access::Read);
                if (useSparse) {
                    encoder.setStorageBuffer(7, context.buffer(sparseSkin), bgfx::Access::Read);
                }
                encoder.dispatch(context.viewId(), program, dispatch.groups, 1, 1);
                ++m_skinComputeDispatches;
                index += instanceCount;
            }
        });
}

bool ForwardRenderer::ensureDeformedBoundsBuffers(const std::uint32_t itemCount) {
    if (m_resources == nullptr || itemCount == 0) {
        return false;
    }
    if (m_deformBoundsRangeBuffer.valid() && m_deformBoundsBuffer.valid() &&
        m_deformBoundsCapacity >= itemCount) {
        return true;
    }

    releaseDeformedBoundsBuffers();
    const std::uint32_t capacity = std::max(itemCount, 1u);
    if (capacity > UINT32_MAX / 8u) {
        return false;
    }

    gfx::BufferDesc rangeDesc;
    rangeDesc.type = gfx::BufferType::Storage;
    rangeDesc.count = capacity * 4u;
    rangeDesc.flags = BGFX_BUFFER_COMPUTE_READ;
    rangeDesc.name = "deformation.boundsRanges";
    m_deformBoundsRangeBuffer = m_resources->createBuffer(rangeDesc);
    if (!m_deformBoundsRangeBuffer.valid()) {
        HBG_LOGW("deformation bounds: range buffer creation failed");
        return false;
    }

    gfx::BufferDesc boundsDesc;
    boundsDesc.type = gfx::BufferType::Storage;
    boundsDesc.count = capacity * 8u;
    boundsDesc.flags = BGFX_BUFFER_COMPUTE_READ_WRITE;
    boundsDesc.name = "deformation.bounds";
    m_deformBoundsBuffer = m_resources->createBuffer(boundsDesc);
    if (!m_deformBoundsBuffer.valid()) {
        HBG_LOGW("deformation bounds: output buffer creation failed");
        releaseDeformedBoundsBuffers();
        return false;
    }
    m_deformBoundsCapacity = capacity;
    return true;
}

void ForwardRenderer::addDeformationBoundsPass(RenderGraph& graph) {
    m_gpuDeformedBoundsActive = false;
    if (!m_gpuDeformedBoundsEnabled || !m_skinComputeActive || m_resources == nullptr ||
        m_ecsDrawSource == nullptr || m_deformationBuffers.positionBuffer().valid() == false) {
        return;
    }
    const std::span<const DrawItem> items = m_ecsDrawSource->items();
    if (items.empty() || items.size() > UINT32_MAX) {
        return;
    }
    const std::uint32_t itemCount = static_cast<std::uint32_t>(items.size());
    if (!ensureDeformedBoundsBuffers(itemCount)) {
        return;
    }
    const gfx::ProgramHandle program =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::EcsDeformBounds, 0, 0});
    if (!program.valid() || !m_deformBoundsParams.valid()) {
        return;
    }

    m_deformBoundsRangeData.assign(static_cast<std::size_t>(itemCount) * 4u, 0u);
    for (std::uint32_t index = 0; index < itemCount; ++index) {
        const DrawItem& item = items[index];
        const std::size_t base = static_cast<std::size_t>(index) * 4u;
        const bool gpu = !item.cpuSkinned && item.deformedVertexOffset != UINT32_MAX &&
                         item.deformedVertexCount != 0;
        m_deformBoundsRangeData[base + 0u] = gpu ? item.deformedVertexOffset : 0u;
        m_deformBoundsRangeData[base + 1u] = gpu ? item.deformedVertexCount : 0u;
        m_deformBoundsRangeData[base + 2u] = gpu ? 1u : 0u;
    }
    if (!m_resources->updateBuffer(
            m_deformBoundsRangeBuffer, m_deformBoundsRangeData.data(),
            static_cast<std::uint32_t>(m_deformBoundsRangeData.size() * sizeof(std::uint32_t)))) {
        HBG_LOGW("deformation bounds: range upload failed");
        return;
    }

    const RenderGraphBufferHandle ranges =
        graph.importBuffer(m_deformBoundsRangeBuffer, "Deformation Bounds Ranges");
    const RenderGraphBufferHandle positions =
        graph.importBuffer(m_deformationBuffers.positionBuffer(), "Deformation Bounds Positions");
    const RenderGraphBufferHandle bounds =
        graph.importBuffer(m_deformBoundsBuffer, "Deformation Bounds");
    if (!ranges.valid() || !positions.valid() || !bounds.valid()) {
        return;
    }

    graph.addComputePass("ECS Deformation Bounds")
        .readBuffer(ranges)
        .readBuffer(positions)
        .writeBuffer(bounds)
        .allowCulling(false)
        .setRenderFunc([this, ranges, positions, bounds, itemCount, program](
                           RenderGraphContext& context) {
            gfx::Encoder& encoder = context.encoder();
            encoder.setViewRect(context.viewId(), 0, 0, context.width(), context.height());
            encoder.setViewFrameBuffer(context.viewId(), {});
            const std::uint32_t groupsX = std::min<std::uint32_t>(itemCount, 65535u);
            const std::uint32_t groupsY = (itemCount + groupsX - 1u) / groupsX;
            const std::array<float, 4> params = {
                static_cast<float>(itemCount), static_cast<float>(groupsX), 0.0f, 0.0f};
            encoder.setUniform(m_deformBoundsParams, params.data(), 1);
            encoder.setStorageBuffer(0, context.buffer(ranges), bgfx::Access::Read);
            encoder.setStorageBuffer(1, context.buffer(positions), bgfx::Access::Read);
            encoder.setStorageBuffer(2, context.buffer(bounds), bgfx::Access::Write);
            encoder.dispatch(context.viewId(), program, groupsX, groupsY, 1);
        });
    m_deformBoundsItemCount = itemCount;
    m_gpuDeformedBoundsActive = true;
}

void ForwardRenderer::submitDeformedBoundsReadback() {
    if (!m_gpuDeformedBoundsEnabled || !m_gpuDeformedBoundsActive ||
        m_deformBoundsReadbackPending || m_resources == nullptr || m_ecsDrawSource == nullptr ||
        !m_deformBoundsBuffer.valid() || m_deformBoundsItemCount == 0) {
        return;
    }
    const std::span<const DrawItem> items = m_ecsDrawSource->items();
    if (items.empty() || items.size() != m_deformBoundsItemCount) {
        return;
    }
    m_deformBoundsKeys.clear();
    m_deformBoundsKeys.reserve(items.size());
    for (const DrawItem& item : items) {
        m_deformBoundsKeys.push_back(
            GpuDeformedBoundsKey{item.objectIndex, item.meshIndex});
    }
    const std::uint32_t wordCount = m_deformBoundsItemCount * 8u;
    m_deformBoundsReadbackData.assign(wordCount, 0u);
    m_deformBoundsReadbackFrame = bgfx::read(
        {.handle = m_resources->native(m_deformBoundsBuffer), .offset = 0,
         .size = wordCount * static_cast<std::uint32_t>(sizeof(std::uint32_t))},
        m_deformBoundsReadbackData.data());
    m_deformBoundsReadbackPending = m_deformBoundsReadbackFrame != 0;
}

void ForwardRenderer::pollDeformedBoundsReadback() {
    if (!m_gpuDeformedBoundsEnabled || m_ecsDrawSource == nullptr) {
        return;
    }
    if (m_deformBoundsReadbackPending && m_frameIndex >= m_deformBoundsReadbackFrame) {
        m_deformBoundsReadbackPending = false;
        m_deformBoundsReadbackFrame = 0;
        if (!m_deformBoundsKeys.empty() &&
            m_deformBoundsReadbackData.size() >= m_deformBoundsKeys.size() * 8u) {
            const auto decode = [](const std::uint32_t ordered) {
                const std::uint32_t bits =
                    (ordered & 0x80000000u) != 0u ? (ordered & 0x7fffffffu) : ~ordered;
                return std::bit_cast<float>(bits);
            };
            std::vector<Bounds> bounds(m_deformBoundsKeys.size());
            for (std::size_t index = 0; index < bounds.size(); ++index) {
                const std::size_t base = index * 8u;
                const Vec3 min(decode(m_deformBoundsReadbackData[base + 0u]),
                               decode(m_deformBoundsReadbackData[base + 1u]),
                               decode(m_deformBoundsReadbackData[base + 2u]));
                const Vec3 max(decode(m_deformBoundsReadbackData[base + 4u]),
                               decode(m_deformBoundsReadbackData[base + 5u]),
                               decode(m_deformBoundsReadbackData[base + 6u]));
                if (std::isfinite(min.x) && std::isfinite(min.y) && std::isfinite(min.z) &&
                    std::isfinite(max.x) && std::isfinite(max.y) && std::isfinite(max.z) &&
                    min.x <= max.x && min.y <= max.y && min.z <= max.z) {
                    bounds[index].min = min;
                    bounds[index].max = max;
                }
            }
            m_deformBoundsCachedKeys = m_deformBoundsKeys;
            m_deformBoundsCachedValues = std::move(bounds);
            ++m_deformBoundsReadbacks;
        }
        m_deformBoundsKeys.clear();
    }
    if (!m_deformBoundsCachedKeys.empty()) {
        m_ecsDrawSource->applyGpuDeformedBounds(m_deformBoundsCachedKeys,
                                                m_deformBoundsCachedValues);
    }
}

void ForwardRenderer::releaseDeformedBoundsBuffers() {
    if (m_resources != nullptr) {
        if (m_deformBoundsRangeBuffer.valid()) {
            m_resources->destroyBuffer(m_deformBoundsRangeBuffer);
        }
        if (m_deformBoundsBuffer.valid()) {
            m_resources->destroyBuffer(m_deformBoundsBuffer);
        }
    }
    m_deformBoundsRangeBuffer = {};
    m_deformBoundsBuffer = {};
    m_deformBoundsCapacity = 0;
    m_deformBoundsItemCount = 0;
    m_deformBoundsReadbackPending = false;
    m_deformBoundsReadbackFrame = 0;
    m_deformBoundsKeys.clear();
    m_deformBoundsCachedKeys.clear();
    m_deformBoundsCachedValues.clear();
}

bool ForwardRenderer::bindDeformedInstanceBatch(gfx::Encoder& encoder, const DrawItem& first) {
    if (!m_deformDrawParams.valid() || first.deformedVertexOffset == UINT32_MAX ||
        !m_deformationBuffers.deformedBuffer().valid()) {
        return false;
    }
    const float params[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    encoder.setUniform(m_deformDrawParams, params, 1);
    encoder.setStorageBuffer(7, m_deformationBuffers.deformedBuffer(), bgfx::Access::Read);
    return true;
}

void ForwardRenderer::resetDeformDrawParams(gfx::Encoder& encoder) const {
    if (!m_deformDrawParams.valid()) {
        return;
    }
    const float params[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    encoder.setUniform(m_deformDrawParams, params, 1);
}

void ForwardRenderer::bindVertexBuffer(gfx::Encoder& encoder, const DrawItem& item, const GpuMesh& mesh) const {
    if (m_skinComputeActive && item.deformedVertexOffset != UINT32_MAX && item.deformedVertexCount != 0 &&
        m_deformationBuffers.deformedBuffer().valid()) {
        encoder.setVertexBuffer(0, m_deformationBuffers.deformedBuffer(), item.deformedVertexOffset,
                                item.deformedVertexCount);
        return;
    }
    encoder.setVertexBuffer(0, mesh.vertexBuffer);
}

void ForwardRenderer::bindSkinMatrices(gfx::Encoder& encoder, const DrawItem& item, bool includePrevious) const {
    if (m_skinComputeActive || item.skin == nullptr || !item.skin->valid() || !m_skinMatrices.valid()) {
        return;
    }
    constexpr std::uint32_t kMaxSkinMatrices = 64;
    const std::uint32_t count = std::min<std::uint32_t>(item.skin->boneCount, kMaxSkinMatrices);
    static bool warned = false;
    if (item.skin->boneCount > kMaxSkinMatrices && !warned) {
        HBG_LOGW("skin matrix count {} exceeds shader limit {}; extra bones are ignored", item.skin->boneCount,
                 kMaxSkinMatrices);
        warned = true;
    }
    encoder.setUniform(m_skinMatrices, item.skin->matrices.data(), static_cast<uint16_t>(count));
    if (includePrevious && m_skinPrevMatrices.valid()) {
        const std::vector<Mat4>& previous = item.skin->previousMatrices.size() == item.skin->boneCount
                                                ? item.skin->previousMatrices
                                                : item.skin->matrices;
        encoder.setUniform(m_skinPrevMatrices, previous.data(), static_cast<uint16_t>(count));
    }
}

bool ForwardRenderer::drawShadowBatch(gfx::Encoder& encoder, bgfx::ViewId view, const DrawList& list,
                                      const DrawBatch& batch, const RenderScene& scene) {
    if (batch.itemCount == 0 || batch.firstItem + batch.itemCount > list.items().size()) {
        return false;
    }
    const DrawItem& first = list.items()[batch.firstItem];
    const bool skinnedBatch = false;
    if ((skinnedBatch && !m_skinComputeActive) || first.shadowCastingMode == ShadowCastingMode::Off ||
        first.meshIndex >= m_materialSystem.meshes().size() ||
        first.materialIndex >= m_materialSystem.materials().size() || first.materialIndex >= scene.materials.size() ||
        first.indexCount == 0) {
        return false;
    }
    if (!skinnedBatch && !first.persistentInstances && batch.itemCount < 2) {
        return false;
    }
    const GpuMesh& mesh = m_materialSystem.meshes()[first.meshIndex];
    if (!mesh.vertexBuffer.valid() || !mesh.indexBuffer.valid()) {
        return false;
    }
    const GpuMaterial& gpuMaterial = m_materialSystem.materials()[first.materialIndex];
    const asset::Material& sourceMaterial = scene.materials[first.materialIndex];
    const shader::PassId pass =
        shadowProgramPass(sourceMaterial, first.instancePropertyMask, first.instancePropertyTexture);
    if (skinnedBatch && pass != shader::PassId::ShadowInstanced) {
        return false;
    }
    if (skinnedBatch) {
        const DrawItem& last = list.items()[batch.firstItem + batch.itemCount - 1];
        if (first.firstInstance == UINT32_MAX || first.deformedVertexOffset == UINT32_MAX ||
            last.firstInstance != first.firstInstance + batch.itemCount - 1) {
            return false;
        }
    }
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{pass, gpuMaterial.variantKey, 0});
    if (!program.valid()) {
        return false;
    }

    gfx::BufferHandle persistentBuffer;
    gfx::InstanceData instances;
    if (skinnedBatch) {
        if (!bindDeformedInstanceBatch(encoder, first) ||
            gfx::InstanceData::available(batch.itemCount, kInstanceStride) < batch.itemCount ||
            !instances.allocate(batch.itemCount, kInstanceStride)) {
            return false;
        }
        float* data = instances.floats();
        const std::uint32_t floatsPerInstance = kInstanceStride / sizeof(float);
        for (uint32_t index = 0; index < batch.itemCount; ++index) {
            const DrawItem& item = list.items()[batch.firstItem + index];
            float* destination = data + static_cast<std::size_t>(index) * floatsPerInstance;
            std::memcpy(destination, item.world.data(), 16 * sizeof(float));
            destination[16] = static_cast<float>(item.deformedVertexOffset);
        }
    } else if (first.persistentInstances) {
        if (m_ecsDrawSource == nullptr || first.instanceCount == 0) {
            return false;
        }
        persistentBuffer = instanceBufferFor(first);
        if (!persistentBuffer.valid()) {
            return false;
        }
    } else {
        if (gfx::InstanceData::available(batch.itemCount, kInstanceStride) < batch.itemCount) {
            return false;
        }
        if (!instances.allocate(batch.itemCount, kInstanceStride)) {
            return false;
        }
        float* data = instances.floats();
        for (uint32_t index = 0; index < batch.itemCount; ++index) {
            const DrawItem& item = list.items()[batch.firstItem + index];
            std::memcpy(data + static_cast<std::size_t>(index) * (kInstanceStride / sizeof(float)), item.world.data(),
                        16 * sizeof(float));
        }
    }

    resetDeformDrawParams(encoder);
    encoder.setState(shadowState(sourceMaterial, first.shadowCastingMode == ShadowCastingMode::TwoSided,
                                 first.flipWinding, first.forceNoCull));
    m_passBinder.upload(m_passUniforms);
    m_materialBinder.upload(gpuMaterial.uniforms);
    encoder.setTexture(0, m_materialSamplers.baseColorMap, gpuMaterial.baseColorTexture);
    bindInstancePropertyTexture(encoder, first);
    if (skinnedBatch) {
        encoder.setVertexBuffer(0, mesh.vertexBuffer);
    } else {
        bindVertexBuffer(encoder, first, mesh);
    }
    encoder.setIndexBuffer(mesh.indexBuffer, first.indexOffset, first.indexCount);
    if (skinnedBatch) {
        encoder.setInstanceDataBuffer(instances);
    } else if (first.persistentInstances) {
        encoder.setInstanceDataBuffer(persistentBuffer, first.firstInstance, first.instanceCount);
    } else {
        encoder.setInstanceDataBuffer(instances);
    }
    encoder.submit(view, program);
    if (skinnedBatch) {
        resetDeformDrawParams(encoder);
    }
    return true;
}

bool ForwardRenderer::renderGpuShadowPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                          const RenderScene& scene, const ShadowRequest& request,
                                          uint32_t requestIndex) {
    if (!m_shadowGpuIndirectActive || requestIndex >= m_shadowGpuRequestCount || m_shadowGpuCasterCount == 0 ||
        m_shadowGpuBatchCount == 0) {
        return false;
    }
    const auto items = m_shadowDrawList.items();
    const std::vector<DrawBatch>& batches = m_shadowDrawList.batches();
    if (items.empty() || m_shadowGpuBatchFirstCaster.size() != m_shadowGpuBatchCount ||
        m_shadowGpuBatchCasterCounts.size() != m_shadowGpuBatchCount || (!m_shadowGpuEcsMode && batches.empty())) {
        return false;
    }

    for (uint32_t drawIndex = 0; drawIndex < m_shadowGpuBatchCount; ++drawIndex) {
        const DrawItem& first = m_shadowGpuEcsMode ? items[drawIndex] : items[batches[drawIndex].firstItem];
        const uint32_t firstCaster = m_shadowGpuBatchFirstCaster[drawIndex];
        const uint32_t casterCount = m_shadowGpuBatchCasterCounts[drawIndex];
        if (firstCaster + casterCount > m_shadowGpuCasterCount || first.meshIndex >= m_materialSystem.meshes().size() ||
            first.materialIndex >= m_materialSystem.materials().size() ||
            first.materialIndex >= scene.materials.size() || first.indexCount == 0) {
            return false;
        }
        const GpuMesh& mesh = m_materialSystem.meshes()[first.meshIndex];
        const GpuMaterial& gpuMaterial = m_materialSystem.materials()[first.materialIndex];
        const asset::Material& sourceMaterial = scene.materials[first.materialIndex];
        if (!mesh.vertexBuffer.valid() || !mesh.indexBuffer.valid() ||
            !m_shaderLibrary
                 .program(shader::ProgramKey{
                     shadowProgramPass(sourceMaterial, first.instancePropertyMask, first.instancePropertyTexture),
                     gpuMaterial.variantKey, 0})
                 .valid()) {
            return false;
        }
    }

    m_passUniforms.shadowMatrix = request.worldToShadow;
    m_passUniforms.shadowViewProj = request.viewProj;
    m_shadowManager.beginPass(encoder, view, frameBuffer, request);
    for (uint32_t drawIndex = 0; drawIndex < m_shadowGpuBatchCount; ++drawIndex) {
        const DrawItem& first = m_shadowGpuEcsMode ? items[drawIndex] : items[batches[drawIndex].firstItem];
        const uint32_t firstCaster = m_shadowGpuBatchFirstCaster[drawIndex];
        const uint32_t casterCount = m_shadowGpuBatchCasterCounts[drawIndex];
        if (casterCount == 0) {
            continue;
        }
        const GpuMesh& mesh = m_materialSystem.meshes()[first.meshIndex];
        const GpuMaterial& gpuMaterial = m_materialSystem.materials()[first.materialIndex];
        const asset::Material& sourceMaterial = scene.materials[first.materialIndex];
        const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{
            shadowProgramPass(sourceMaterial, first.instancePropertyMask, first.instancePropertyTexture),
            gpuMaterial.variantKey, 0});
        encoder.setState(shadowState(sourceMaterial, first.shadowCastingMode == ShadowCastingMode::TwoSided,
                                     first.flipWinding, first.forceNoCull));
        m_passBinder.upload(m_passUniforms);
        m_materialBinder.upload(gpuMaterial.uniforms);
        encoder.setTexture(0, m_materialSamplers.baseColorMap, gpuMaterial.baseColorTexture);
        bindInstancePropertyTexture(encoder, first);
        bindVertexBuffer(encoder, first, mesh);
        encoder.setIndexBuffer(mesh.indexBuffer);
        const uint32_t instanceStart = m_shadowGpuEcsMode ? firstCaster * m_shadowGpuInstanceStrideVec4
                                                          : requestIndex * m_shadowGpuCasterCount + firstCaster;
        encoder.setInstanceDataBuffer(m_shadowInstanceBuffer, instanceStart, casterCount);
        const uint32_t record = m_shadowGpuEcsMode ? drawIndex : requestIndex * m_shadowGpuBatchCount + drawIndex;
        encoder.submitIndirect(view, program, m_shadowIndirectBuffer, record, 1);
        ++m_shadowIndirectDraws;
    }
    return true;
}

bool ForwardRenderer::drawForwardBatch(gfx::Encoder& encoder, bgfx::ViewId view, const DrawList& list,
                                       const DrawBatch& batch, const RenderScene& scene,
                                       gfx::TextureHandle contactShadow, bool clusterList) {
    if (m_pipelineSettings.supportLightLayers || batch.firstItem + batch.itemCount > list.items().size()) {
        return false;
    }
    const DrawItem& first = list.items()[batch.firstItem];
    const bool skinnedBatch = false;
    if (first.skin != nullptr || first.transparent || first.meshIndex >= m_materialSystem.meshes().size() ||
        first.materialIndex >= m_materialSystem.materials().size() || first.materialIndex >= scene.materials.size() ||
        first.indexCount == 0) {
        return false;
    }
    if (!skinnedBatch && !first.persistentInstances && batch.itemCount < 2) {
        return false;
    }
    if (!skinnedBatch && first.persistentInstances && (m_ecsDrawSource == nullptr || first.instanceCount == 0)) {
        return false;
    }
    const GpuMesh& mesh = m_materialSystem.meshes()[first.meshIndex];
    const GpuMaterial& material = m_materialSystem.materials()[first.materialIndex];
    const asset::Material& sourceMaterial = scene.materials[first.materialIndex];
    if (!mesh.vertexBuffer.valid() || !mesh.indexBuffer.valid()) {
        return false;
    }
    const bool propertyInstanced = (first.instancePropertyMask & kInstancePropertyMask) != 0;
    const bool propertyTexture = first.instancePropertyTexture;
    const bool lightmapped = (first.instancePropertyMask & kInstanceLightmapPropertyMask) != 0;
    bool apv = m_apvGpuActive && !lightmapped &&
               sourceMaterial.type != asset::MaterialType::Unlit &&
               sourceMaterial.alphaMode != asset::AlphaMode::Blend &&
               (!propertyInstanced || propertyTexture);
    const shader::PassId pass =
        forwardProgramPass(sourceMaterial, true, propertyInstanced, propertyTexture, lightmapped);
    if (skinnedBatch && (propertyInstanced || pass != shader::PassId::ForwardInstanced)) {
        return false;
    }
    if (skinnedBatch) {
        const DrawItem& last = list.items()[batch.firstItem + batch.itemCount - 1];
        if (first.firstInstance == UINT32_MAX || first.deformedVertexOffset == UINT32_MAX ||
            last.firstInstance != first.firstInstance + batch.itemCount - 1) {
            return false;
        }
        HBG_LOGI("skin batch forward: count={} first={} deformed={} uniform={}", batch.itemCount, first.firstInstance,
                 first.deformedVertexOffset, m_deformDrawParams.valid());
    }
    gfx::ProgramHandle program = lightListProgram(pass, material.variantKey, apv);
    if (!program.valid() && apv) {
        apv = false;
        program = lightListProgram(pass, material.variantKey);
    }
    if (!program.valid()) {
        return false;
    }

    gfx::BufferHandle persistentBuffer;
    gfx::InstanceData instances;
    if (skinnedBatch) {
        if (!bindDeformedInstanceBatch(encoder, first) ||
            gfx::InstanceData::available(batch.itemCount, kInstanceStride) < batch.itemCount ||
            !instances.allocate(batch.itemCount, kInstanceStride)) {
            return false;
        }
        float* data = instances.floats();
        const std::uint32_t floatsPerInstance = kInstanceStride / sizeof(float);
        for (uint32_t index = 0; index < batch.itemCount; ++index) {
            const DrawItem& item = list.items()[batch.firstItem + index];
            float* destination = data + static_cast<std::size_t>(index) * floatsPerInstance;
            std::memcpy(destination, item.world.data(), 16 * sizeof(float));
            destination[16] = static_cast<float>(item.deformedVertexOffset);
        }
    } else if (first.persistentInstances) {
        persistentBuffer = instanceBufferFor(first);
        if (!persistentBuffer.valid()) {
            return false;
        }
    } else {
        if (gfx::InstanceData::available(batch.itemCount, kInstanceStride) < batch.itemCount) {
            return false;
        }
        if (!instances.allocate(batch.itemCount, kInstanceStride)) {
            return false;
        }
        float* data = instances.floats();
        for (uint32_t index = 0; index < batch.itemCount; ++index) {
            const DrawItem& item = list.items()[batch.firstItem + index];
            std::memcpy(data + static_cast<std::size_t>(index) * (kInstanceStride / sizeof(float)), item.world.data(),
                        16 * sizeof(float));
        }
    }

    resetDeformDrawParams(encoder);
    encoder.setState(forwardState(sourceMaterial, false, m_depthPrepassActive, first.flipWinding, first.forceNoCull));
    m_globalBinder.upload(m_globalUniforms);
    gfx::generated::PassUniforms passUniforms = m_passUniforms;
    passUniforms.lightColor.w = contactShadowsActive() ? 1.0f : 0.0f;
    if (lightmapped && first.lightmapSet < m_lightmapSetLayouts.size()) {
        passUniforms.lightmapParams = m_lightmapSetLayouts[first.lightmapSet];
    }
    m_passBinder.upload(passUniforms);
    gfx::generated::ClusterUniforms clusterUniforms = m_clusterUniforms;
    clusterUniforms.depthParams.w = clusterList ? 1.0f : 0.0f;
    m_clusterBinder.upload(clusterUniforms);
    m_environmentBinder.upload(m_environmentUniforms);
    m_probeBinder.upload(m_probeUniforms);
    const uint32_t objectLayerMask =
        m_pipelineSettings.supportLightLayers ? first.lightLayerMask : kRenderingLayersMask;
    m_objectUniforms.lightLayerMask =
        Vec4(static_cast<float>(objectLayerMask), sourceMaterial.alphaMode == asset::AlphaMode::Mask ? 1.0f : 0.0f,
             forwardMaterialFlags(material.variantKey), 0.0f);
    m_objectBinder.upload(m_objectUniforms);
    m_materialBinder.upload(material.uniforms);
    encoder.setTexture(0, m_materialSamplers.baseColorMap, material.baseColorTexture);
    encoder.setTexture(1, m_materialSamplers.metallicRoughnessMap, material.metallicRoughnessTexture);
    encoder.setTexture(2, m_materialSamplers.normalMap, material.normalTexture);
    encoder.setTexture(3, m_materialSamplers.occlusionMap, material.occlusionTexture);
    encoder.setTexture(4, m_materialSamplers.emissiveMap, material.emissiveTexture);
    const gfx::TextureHandle environment = m_skyManager.valid() ? m_skyManager.texture() : m_environmentFallback;
    encoder.setTexture(10, m_environmentSampler, environment,
                       m_skyManager.valid() ? BGFX_SAMPLER_V_CLAMP : BGFX_SAMPLER_UVW_CLAMP);
    bindProbeTextures(encoder);
    bindInstancePropertyTexture(encoder, first);
    encoder.setTexture(5, m_lightDataSampler, m_lightDataTexture, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    const ShadowManager& shadows = activeForwardShadowManager();
    if (shadows.directionalTexture().valid()) {
        encoder.setTexture(6, m_shadowSampler, shadows.directionalTexture(),
                           BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT | BGFX_SAMPLER_COMPARE_LEQUAL);
    }
    if (shadows.contextBuffer().valid()) {
        encoder.setStorageBuffer(8, shadows.contextBuffer(), bgfx::Access::Read);
    }
    if (shadows.activePunctualTexture().valid()) {
        encoder.setTexture(9, m_shadowPunctualSampler, shadows.activePunctualTexture(),
                           BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT | BGFX_SAMPLER_COMPARE_LEQUAL);
    }
    if (shadows.directionalTexture().valid()) {
        encoder.setTexture(12, m_shadowPointSampler, shadows.directionalTexture(),
                           BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    }
    const gfx::TextureHandle areaDepth =
        shadows.areaRequestCount() > 0 ? shadows.activeAreaTexture() : shadows.activePunctualTexture();
    if (!apv && areaDepth.valid()) {
        encoder.setTexture(13, m_shadowPointPunctualSampler, areaDepth, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    }
    bindLightList(encoder, clusterList);
    if (lightmapped) {
        bindLightmapTexture(encoder, 12, first.lightmapSet);
    }
    encoder.setTexture(11, m_contactShadowSampler, contactShadow.valid() ? contactShadow : m_contactShadowFallback,
                       BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    if (apv) {
        m_apvBinder.upload(m_apvUniforms);
        m_apvGpu.bindForward(encoder);
        ++m_apvForwardDraws;
    }
    if (skinnedBatch) {
        encoder.setVertexBuffer(0, mesh.vertexBuffer);
    } else {
        bindVertexBuffer(encoder, first, mesh);
    }

    const bool indirect = first.persistentInstances && batch.itemCount == 1 && m_ecsIndirectActive &&
                          m_ecsIndirectBuffer.valid() && first.commandIndex != UINT32_MAX &&
                          first.commandIndex < m_ecsIndirectRecordCount;
    if (indirect) {
        const gfx::Buffer* instanceBuffer = m_resources->buffer(persistentBuffer);
        if (instanceBuffer == nullptr || instanceBuffer->count() == 0) {
            return false;
        }
        encoder.setIndexBuffer(mesh.indexBuffer);
        encoder.setInstanceDataBuffer(persistentBuffer, 0, instanceBuffer->count());
        encoder.submitIndirect(view, program, m_ecsIndirectBuffer, first.commandIndex, 1);
        ++m_ecsIndirectDraws;
        return true;
    }

    encoder.setIndexBuffer(mesh.indexBuffer, first.indexOffset, first.indexCount);
    if (skinnedBatch) {
        encoder.setInstanceDataBuffer(instances);
    } else if (first.persistentInstances) {
        encoder.setInstanceDataBuffer(persistentBuffer, first.firstInstance, first.instanceCount);
    } else {
        encoder.setInstanceDataBuffer(instances);
    }
    encoder.submit(view, program);
    if (skinnedBatch) {
        resetDeformDrawParams(encoder);
    }
    return true;
}

void ForwardRenderer::renderShadowPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                       const RenderScene& scene, uint32_t requestIndex,
                                       ShadowManager* shadowManagerOverride) {
    ShadowManager& shadowManager = shadowManagerOverride != nullptr ? *shadowManagerOverride : m_shadowManager;
    if (!shadowsActive() || !shadowManager.valid() || requestIndex >= shadowManager.requests().size()) {
        return;
    }
    const gfx::ProgramHandle shadowProgram = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::Shadow, 0, 0});
    if (!shadowProgram.valid()) {
        return;
    }

    const ShadowRequest& request = shadowManager.requests()[requestIndex];
    if (request.isCached) {
        shadowManager.beginCachedPass(encoder, view, frameBuffer, request.atlasSize);
        return;
    }
    if (shadowManagerOverride == nullptr && m_shadowGpuCullingActive && m_shadowGpuIndirectActive &&
        renderGpuShadowPass(encoder, view, frameBuffer, scene, request, requestIndex)) {
        return;
    }
    m_passUniforms.shadowMatrix = request.worldToShadow;
    m_passUniforms.shadowViewProj = request.viewProj;
    shadowManager.beginPass(encoder, view, frameBuffer, request);

    DrawList shadowList;
    shadowList.buildCulled(m_shadowDrawList, request.frustumPlanes);
    m_shadowDrawnItems += static_cast<uint32_t>(shadowList.size());
    m_shadowCulledItems += shadowList.culledCount();
    const std::vector<GpuMesh>& meshes = m_materialSystem.meshes();
    for (const DrawBatch& batch : shadowList.batches()) {
        if (drawShadowBatch(encoder, view, shadowList, batch, scene)) {
            continue;
        }
        if (batch.firstItem < shadowList.items().size() && shadowList.items()[batch.firstItem].persistentInstances) {
            continue;
        }
        for (uint32_t index = 0; index < batch.itemCount; ++index) {
            const DrawItem& item = shadowList.items()[batch.firstItem + index];
            if (item.shadowCastingMode == ShadowCastingMode::Off || item.meshIndex >= meshes.size() ||
                item.materialIndex >= m_materialSystem.materials().size()) {
                continue;
            }
            const GpuMesh& mesh = meshes[item.meshIndex];
            const GpuMaterial& gpuMaterial = m_materialSystem.materials()[item.materialIndex];
            const asset::Material& material = scene.materials[item.materialIndex];
            const gfx::ProgramHandle itemProgram =
                m_shaderLibrary.program(shader::ProgramKey{shader::PassId::Shadow, gpuMaterial.variantKey, 0});
            if (!itemProgram.valid()) {
                continue;
            }
            encoder.setState(shadowState(material, item.shadowCastingMode == ShadowCastingMode::TwoSided,
                                         item.flipWinding, item.forceNoCull));
            m_passBinder.upload(m_passUniforms);
            m_materialBinder.upload(gpuMaterial.uniforms);
            encoder.setTexture(0, m_materialSamplers.baseColorMap, gpuMaterial.baseColorTexture);
            encoder.setTransform(item.world.data());
            bindSkinMatrices(encoder, item);
            bindVertexBuffer(encoder, item, mesh);
            encoder.setIndexBuffer(mesh.indexBuffer, item.indexOffset, item.indexCount);
            encoder.submit(view, itemProgram);
        }
    }
}

void ForwardRenderer::renderGBufferClear(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                         bool useShader) {
    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    const uint16_t clearFlags =
        useShader ? static_cast<uint16_t>(BGFX_CLEAR_STENCIL | (m_deferredLightLayersActive ? BGFX_CLEAR_COLOR : 0))
                  : (BGFX_CLEAR_COLOR | BGFX_CLEAR_STENCIL);
    encoder.setViewClear(view, clearFlags, 0x000000ff, 1.0f, 0);
    encoder.touch(view);
    if (useShader) {
        encoder.setState(gfx::state::kNoDepth);
    }
}

void ForwardRenderer::renderDecalClear(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer) {
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DecalClear, 0, 0});
    if (!program.valid() || !m_fullscreenVertexBuffer.valid()) {
        return;
    }
    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_NONE, 0, 1.0f, 0);
    encoder.touch(view);
    encoder.setState(gfx::state::kNoDepth);
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::updateDecalUniforms(const Decal& decal) {
    m_decalUniforms.worldToDecal = decalWorldToDecal(decal);
    m_decalUniforms.decalToWorld = decalToWorld(decal);
    uint32_t flags = 0;
    if (decal.albedoImage >= 0) {
        flags |= 1u;
    }
    if (decal.normalImage >= 0) {
        flags |= 2u;
    }
    if (decal.maskImage >= 0) {
        flags |= 4u;
    }
    m_decalUniforms.params = Vec4(decal.opacity, decal.angleFade, decal.normalBlend, static_cast<float>(flags));
    m_decalUniforms.params2 = Vec4(decal.metallic, decal.ambientOcclusion, decal.roughness, 0.0f);
    m_decalUniforms.baseColor = decal.baseColor;
}

void ForwardRenderer::renderDecalPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                      const RenderScene& scene, std::size_t decalIndex,
                                      gfx::TextureHandle depthPyramid) {
    if (decalIndex >= scene.decals.size()) {
        return;
    }
    const Decal& decal = scene.decals[decalIndex];
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::Decal, 0, 0});
    if (!decal.enabled || !program.valid() || !m_fullscreenVertexBuffer.valid() || !m_resources) {
        return;
    }

    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_NONE, 0, 1.0f, 0);
    encoder.touch(view);
    encoder.setState(gfx::state::kNoDepth);
    m_globalBinder.upload(m_globalUniforms);
    updateDecalUniforms(decal);
    m_decalBinder.upload(m_decalUniforms);

    const std::vector<GpuDecalTextures>& textures = m_materialSystem.decals();
    GpuDecalTextures gpuTextures;
    if (decalIndex < textures.size()) {
        gpuTextures = textures[decalIndex];
    }
    const auto bind = [&](uint8_t stage, gfx::UniformHandle sampler, gfx::TextureHandle texture,
                          gfx::TextureHandle fallback) {
        const gfx::TextureHandle source = texture.valid() ? texture : fallback;
        if (source.valid()) {
            encoder.setTexture(stage, sampler, source, BGFX_SAMPLER_UVW_CLAMP);
        }
    };
    bind(0, m_decalAlbedoSampler, gpuTextures.albedo, m_decalFallbackTextures[0]);
    bind(1, m_decalNormalSampler, gpuTextures.normal, m_decalFallbackTextures[1]);
    bind(2, m_decalMaskSampler, gpuTextures.mask, m_decalFallbackTextures[2]);
    if (depthPyramid.valid()) {
        encoder.setTexture(3, m_depthSourceSampler, depthPyramid, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    }
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderSSAOPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                     uint16_t width, uint16_t height, gfx::TextureHandle depthPyramid,
                                     gfx::TextureHandle normalBuffer) {
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSAO, 0, 0});
    if (!program.valid() || !m_fullscreenVertexBuffer.valid() || !depthPyramid.valid() || !normalBuffer.valid() ||
        width == 0 || height == 0) {
        return;
    }

    encoder.setViewRect(view, 0, 0, width, height);
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_COLOR, 0xffffffff, 1.0f, 0);
    encoder.touch(view);
    encoder.setState(gfx::state::kNoDepth);
    m_globalBinder.upload(m_globalUniforms);
    m_ssaoBinder.upload(m_ssaoUniforms);
    encoder.setTexture(2, m_gbufferSamplers[2], normalBuffer, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(4, m_depthPyramidSampler, depthPyramid, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderSSAOBlurPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                         uint16_t width, uint16_t height, gfx::TextureHandle ssaoInput,
                                         gfx::TextureHandle depthPyramid, gfx::TextureHandle normalBuffer) {
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSAOBlur, 0, 0});
    if (!program.valid() || !m_fullscreenVertexBuffer.valid() || !ssaoInput.valid() || !depthPyramid.valid() ||
        !normalBuffer.valid() || width == 0 || height == 0) {
        return;
    }

    encoder.setViewRect(view, 0, 0, width, height);
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_COLOR, 0xffffffff, 1.0f, 0);
    encoder.touch(view);
    encoder.setState(gfx::state::kNoDepth);
    m_globalBinder.upload(m_globalUniforms);
    m_ssaoBinder.upload(m_ssaoUniforms);
    encoder.setTexture(0, m_ssaoInputSampler, ssaoInput, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(2, m_gbufferSamplers[2], normalBuffer, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(4, m_depthPyramidSampler, depthPyramid, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderSSAOTemporalPass(gfx::Encoder& encoder, bgfx::ViewId view,
                                             gfx::FrameBufferHandle frameBuffer, uint16_t width, uint16_t height,
                                             gfx::TextureHandle ssaoInput, gfx::TextureHandle depthPyramid,
                                             gfx::TextureHandle motionVectors, gfx::TextureHandle history,
                                             bool historyValid) {
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSAOTemporal, 0, 0});
    if (!program.valid() || !m_fullscreenVertexBuffer.valid() || !ssaoInput.valid() || !depthPyramid.valid() ||
        !motionVectors.valid() || !history.valid() || width == 0 || height == 0) {
        return;
    }

    encoder.setViewRect(view, 0, 0, width, height);
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_COLOR, 0xffffffff, 1.0f, 0);
    encoder.touch(view);
    encoder.setState(gfx::state::kNoDepth);
    m_globalBinder.upload(m_globalUniforms);
    m_ssaoUniforms.params3 = Vec4(historyValid ? 1.0f : 0.0f, 0.90f, 32.0f, 0.0f);
    m_ssaoBinder.upload(m_ssaoUniforms);
    encoder.setTexture(0, m_ssaoInputSampler, ssaoInput, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(1, m_motionVectorSampler, motionVectors, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(2, m_ssaoHistorySampler, history, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(4, m_depthPyramidSampler, depthPyramid, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderSSAOUpsamplePass(gfx::Encoder& encoder, bgfx::ViewId view,
                                             gfx::FrameBufferHandle frameBuffer, uint16_t width, uint16_t height,
                                             gfx::TextureHandle ssaoInput, gfx::TextureHandle depthPyramid,
                                             gfx::TextureHandle normalBuffer) {
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSAOUpsample, 0, 0});
    if (!program.valid() || !m_fullscreenVertexBuffer.valid() || !ssaoInput.valid() || !depthPyramid.valid() ||
        !normalBuffer.valid() || width == 0 || height == 0) {
        return;
    }

    encoder.setViewRect(view, 0, 0, width, height);
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_COLOR, 0xffffffff, 1.0f, 0);
    encoder.touch(view);
    encoder.setState(gfx::state::kNoDepth);
    m_globalBinder.upload(m_globalUniforms);
    m_ssaoBinder.upload(m_ssaoUniforms);
    encoder.setTexture(0, m_ssaoInputSampler, ssaoInput, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(2, m_gbufferSamplers[2], normalBuffer, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(4, m_depthPyramidSampler, depthPyramid, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderSSRTracePass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                         uint16_t width, uint16_t height, gfx::TextureHandle sceneColor,
                                         gfx::TextureHandle depthPyramid, gfx::TextureHandle gbuffer0,
                                         gfx::TextureHandle gbuffer1, gfx::TextureHandle gbuffer2,
                                         gfx::TextureHandle environment, gfx::TextureHandle ssao) {
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSR, 0, 0});
    if (!program.valid() || !m_fullscreenVertexBuffer.valid() || !sceneColor.valid() || !depthPyramid.valid() ||
        !gbuffer0.valid() || !gbuffer1.valid() || width == 0 || height == 0) {
        return;
    }

    encoder.setViewRect(view, 0, 0, width, height);
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_COLOR, 0x00000000, 1.0f, 0);
    encoder.touch(view);
    encoder.setState(gfx::state::kNoDepth);
    encoder.setStencil(gfx::state::kDeferredLightingStencil, gfx::state::kDeferredLightingStencil);
    m_globalBinder.upload(m_globalUniforms);
    m_ssrBinder.upload(m_ssrUniforms);
    m_environmentBinder.upload(m_environmentUniforms);
    m_ssaoBinder.upload(m_ssaoUniforms);
    encoder.setTexture(0, m_gbufferSamplers[0], gbuffer0, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(1, m_gbufferSamplers[1], gbuffer1, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(2, m_gbufferSamplers[2], gbuffer2, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(4, m_depthPyramidSampler, depthPyramid, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(10, m_environmentSampler, environment.valid() ? environment : m_environmentFallback,
                       environment.valid() ? BGFX_SAMPLER_V_CLAMP : BGFX_SAMPLER_UVW_CLAMP);
    encoder.setTexture(11, m_ssaoSampler, ssao.valid() ? ssao : m_ssaoFallback,
                       BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(12, m_hdrSampler, sceneColor, BGFX_SAMPLER_UVW_CLAMP);
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderSSRTemporalPass(gfx::Encoder& encoder, bgfx::ViewId view,
                                            gfx::FrameBufferHandle frameBuffer, uint16_t width, uint16_t height,
                                            gfx::TextureHandle ssrInput, gfx::TextureHandle depthPyramid,
                                            gfx::TextureHandle motionVectors, gfx::TextureHandle history,
                                            bool historyValid) {
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSRTemporal, 0, 0});
    if (!program.valid() || !m_fullscreenVertexBuffer.valid() || !ssrInput.valid() || !depthPyramid.valid() ||
        !motionVectors.valid() || !history.valid() || width == 0 || height == 0) {
        return;
    }

    encoder.setViewRect(view, 0, 0, width, height);
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_COLOR, 0x00000000, 1.0f, 0);
    encoder.touch(view);
    encoder.setState(gfx::state::kNoDepth);
    m_globalBinder.upload(m_globalUniforms);
    m_ssrUniforms.params3.x = historyValid ? 1.0f : 0.0f;
    m_ssrBinder.upload(m_ssrUniforms);
    encoder.setTexture(0, m_ssrSampler, ssrInput, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(1, m_motionVectorSampler, motionVectors, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(2, m_ssrHistorySampler, history, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(4, m_depthPyramidSampler, depthPyramid, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderSSRCompositePass(gfx::Encoder& encoder, bgfx::ViewId view,
                                             gfx::FrameBufferHandle frameBuffer, uint16_t width, uint16_t height,
                                             gfx::TextureHandle ssr) {
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSRComposite, 0, 0});
    if (!program.valid() || !m_fullscreenVertexBuffer.valid() || !ssr.valid() || width == 0 || height == 0) {
        return;
    }

    encoder.setViewRect(view, 0, 0, width, height);
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_NONE, 0x00000000, 1.0f, 0);
    encoder.touch(view);
    encoder.setStencil(gfx::state::kDeferredLightingStencil, gfx::state::kDeferredLightingStencil);
    encoder.setState(gfx::state::kAdditiveNoDepth);
    encoder.setTexture(0, m_ssrSampler, ssr, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderSSGITracePass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                          uint16_t width, uint16_t height, gfx::TextureHandle sceneColor,
                                          gfx::TextureHandle depthPyramid, gfx::TextureHandle gbuffer2,
                                          gfx::TextureHandle environment) {
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSGI, 0, 0});
    if (!program.valid() || !m_fullscreenVertexBuffer.valid() || !sceneColor.valid() || !depthPyramid.valid() ||
        !gbuffer2.valid() || width == 0 || height == 0) {
        return;
    }

    encoder.setViewRect(view, 0, 0, width, height);
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_COLOR, 0x00000000, 1.0f, 0);
    encoder.touch(view);
    encoder.setState(gfx::state::kNoDepth);
    m_globalBinder.upload(m_globalUniforms);
    m_passBinder.upload(m_passUniforms);
    m_ssgiBinder.upload(m_ssgiUniforms);
    m_environmentBinder.upload(m_environmentUniforms);
    encoder.setTexture(2, m_gbufferSamplers[2], gbuffer2, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(4, m_depthPyramidSampler, depthPyramid, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(10, m_environmentSampler, environment.valid() ? environment : m_environmentFallback,
                       environment.valid() ? BGFX_SAMPLER_V_CLAMP : BGFX_SAMPLER_UVW_CLAMP);
    encoder.setTexture(12, m_hdrSampler, sceneColor, BGFX_SAMPLER_UVW_CLAMP);
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderSSGIDenoisePass(gfx::Encoder& encoder, bgfx::ViewId view,
                                            gfx::FrameBufferHandle frameBuffer, uint16_t width, uint16_t height,
                                            gfx::TextureHandle ssgiRaw, gfx::TextureHandle depthPyramid) {
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSGIDenoise, 0, 0});
    if (!program.valid() || !m_fullscreenVertexBuffer.valid() || !ssgiRaw.valid() || !depthPyramid.valid() ||
        width == 0 || height == 0) {
        return;
    }

    encoder.setViewRect(view, 0, 0, width, height);
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_COLOR, 0x00000000, 1.0f, 0);
    encoder.touch(view);
    encoder.setState(gfx::state::kNoDepth);
    m_globalBinder.upload(m_globalUniforms);
    m_ssgiBinder.upload(m_ssgiUniforms);
    encoder.setTexture(0, m_ssgiRawSampler, ssgiRaw, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(4, m_depthPyramidSampler, depthPyramid, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderSSGITemporalPass(gfx::Encoder& encoder, bgfx::ViewId view,
                                             gfx::FrameBufferHandle frameBuffer, uint16_t width, uint16_t height,
                                             gfx::TextureHandle ssgiRaw, gfx::TextureHandle depthPyramid,
                                             gfx::TextureHandle motionVectors, gfx::TextureHandle history,
                                             gfx::TextureHandle historyDepth, gfx::TextureHandle historyNormal,
                                             gfx::TextureHandle currentNormal, bool historyValid) {
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSGITemporal, 0, 0});
    if (!program.valid() || !m_fullscreenVertexBuffer.valid() || !ssgiRaw.valid() || !depthPyramid.valid() ||
        !motionVectors.valid() || !history.valid() || !historyDepth.valid() || !historyNormal.valid() ||
        !currentNormal.valid() || width == 0 || height == 0) {
        return;
    }

    encoder.setViewRect(view, 0, 0, width, height);
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_COLOR, 0x00000000, 1.0f, 0);
    encoder.touch(view);
    encoder.setState(gfx::state::kNoDepth);
    m_globalBinder.upload(m_globalUniforms);
    m_ssgiUniforms.params4.x = historyValid ? 1.0f : 0.0f;
    m_ssgiBinder.upload(m_ssgiUniforms);
    encoder.setTexture(0, m_ssgiRawSampler, ssgiRaw, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(1, m_motionVectorSampler, motionVectors, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(2, m_gbufferSamplers[2], currentNormal, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(3, m_ssgiHistorySampler, history, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(4, m_depthPyramidSampler, depthPyramid, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(5, m_ssgiHistoryDepthSampler, historyDepth, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(6, m_ssgiHistoryNormalSampler, historyNormal, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderSSGICompositePass(gfx::Encoder& encoder, bgfx::ViewId view,
                                              gfx::FrameBufferHandle frameBuffer, uint16_t width, uint16_t height,
                                              gfx::TextureHandle ssgi, gfx::TextureHandle depthPyramid,
                                              gfx::TextureHandle gbuffer0, gfx::TextureHandle gbuffer1,
                                              gfx::TextureHandle ssao) {
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSGIComposite, 0, 0});
    if (!program.valid() || !m_fullscreenVertexBuffer.valid() || !ssgi.valid() || !depthPyramid.valid() ||
        !gbuffer0.valid() || !gbuffer1.valid() || width == 0 || height == 0) {
        return;
    }

    encoder.setViewRect(view, 0, 0, width, height);
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_NONE, 0x00000000, 1.0f, 0);
    encoder.touch(view);
    encoder.setStencil(gfx::state::kDeferredLightingStencil, gfx::state::kDeferredLightingStencil);
    encoder.setState(gfx::state::kAdditiveNoDepth);
    m_globalBinder.upload(m_globalUniforms);
    m_ssgiBinder.upload(m_ssgiUniforms);
    encoder.setTexture(0, m_ssgiSampler, ssgi, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(1, m_gbufferSamplers[0], gbuffer0, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(2, m_gbufferSamplers[1], gbuffer1, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(4, m_depthPyramidSampler, depthPyramid, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(11, m_ssaoSampler, ssao.valid() ? ssao : m_ssaoFallback,
                       BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderContactShadowPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::TextureHandle output,
                                              gfx::TextureHandle depth, gfx::TextureHandle lightData,
                                              gfx::TextureHandle lightList, bool gbufferTarget, bool halfResolution,
                                              uint16_t width, uint16_t height) {
    const gfx::ProgramHandle program = lightListProgram(shader::PassId::ContactShadows);
    const bool listValid = m_gpuLightListBufferActive ? m_activeLightListBuffer.valid() : lightList.valid();
    if (!program.valid() || !output.valid() || !depth.valid() || !lightData.valid() || !listValid || width == 0 ||
        height == 0) {
        return;
    }

    gfx::generated::ContactUniforms contactUniforms = m_contactUniforms;
    contactUniforms.params3.w = halfResolution ? 1.0f : 0.0f;
    contactUniforms.params4.x = gbufferTarget ? 1.0f : 0.0f;
    contactUniforms.params4.y = 0.0f;

    encoder.setViewRect(view, 0, 0, width, height);
    encoder.setViewFrameBuffer(view, {});
    m_globalBinder.upload(m_globalUniforms);
    m_passBinder.upload(m_passUniforms);
    m_contactBinder.upload(contactUniforms);
    encoder.setImage(0, output, 0, gbufferTarget ? bgfx::Access::ReadWrite : bgfx::Access::Write,
                     gfx::TextureFormat::RGBA8);
    encoder.setTexture(1, m_depthSourceSampler, depth, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(5, m_lightDataSampler, lightData, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    bindLightList(encoder, false);
    const uint32_t groupsX = (static_cast<uint32_t>(width) + 7u) / 8u;
    const uint32_t groupsY = (static_cast<uint32_t>(height) + 7u) / 8u;
    encoder.dispatch(view, program, groupsX, groupsY, 1);
}

void ForwardRenderer::renderDeferredLighting(gfx::Encoder& encoder, bgfx::ViewId view,
                                             gfx::FrameBufferHandle frameBuffer, gfx::TextureHandle depthPyramid,
                                             const std::array<gfx::TextureHandle, 4>& gbuffer,
                                             gfx::TextureHandle lightData, gfx::TextureHandle lightList,
                                             gfx::TextureHandle directionalShadow, gfx::TextureHandle punctualShadow,
                                             gfx::BufferHandle shadowContext, gfx::TextureHandle environment,
                                             gfx::TextureHandle ssao, gfx::TextureHandle gbufferShadowMask,
                                             bool staticShadowMask) {
    const gfx::ProgramHandle program = lightListProgram(shader::PassId::DeferredLighting);
    if (!program.valid() || !m_fullscreenVertexBuffer.valid() || !depthPyramid.valid() || !lightData.valid() ||
        (staticShadowMask && !gbufferShadowMask.valid()) ||
        !std::all_of(gbuffer.begin(), gbuffer.end(), [](gfx::TextureHandle texture) { return texture.valid(); })) {
        return;
    }

    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_NONE, 0x000000ff, 1.0f, 0);
    encoder.setState(gfx::state::kNoDepth);
    encoder.setStencil(gfx::state::kDeferredLightingStencil, gfx::state::kDeferredLightingStencil);

    m_globalBinder.upload(m_globalUniforms);
    m_contactBinder.upload(m_contactUniforms);
    gfx::generated::PassUniforms passUniforms = m_passUniforms;
    passUniforms.lightColor.w = contactShadowsActive() ? 1.0f : 0.0f;
    if (staticShadowMask) {
        passUniforms.lightmapParams.z = 2.0f;
    }
    m_passBinder.upload(passUniforms);
    gfx::generated::ClusterUniforms clusterUniforms = m_clusterUniforms;
    clusterUniforms.depthParams.w = 0.0f;
    m_clusterBinder.upload(clusterUniforms);
    m_environmentBinder.upload(m_environmentUniforms);
    m_probeBinder.upload(m_probeUniforms);
    m_ssaoBinder.upload(m_ssaoUniforms);
    m_objectUniforms.lightLayerMask =
        Vec4(static_cast<float>(kRenderingLayersMask), 0.0f, 0.0f, m_deferredLightLayersActive ? 1.0f : 0.0f);
    m_objectBinder.upload(m_objectUniforms);
    for (std::size_t index = 0; index < gbuffer.size(); ++index) {
        encoder.setTexture(static_cast<uint8_t>(index), m_gbufferSamplers[index], gbuffer[index],
                           BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    }
    encoder.setTexture(4, m_depthPyramidSampler, depthPyramid, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(5, m_lightDataSampler, lightData, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    if (directionalShadow.valid()) {
        encoder.setTexture(6, m_shadowSampler, directionalShadow,
                           BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT | BGFX_SAMPLER_COMPARE_LEQUAL);
    }
    bindLightList(encoder, false);
    if (shadowContext.valid()) {
        encoder.setStorageBuffer(8, shadowContext, bgfx::Access::Read);
    }
    if (punctualShadow.valid()) {
        encoder.setTexture(9, m_shadowPunctualSampler, punctualShadow,
                           BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT | BGFX_SAMPLER_COMPARE_LEQUAL);
    }
    if (staticShadowMask) {
        encoder.setTexture(12, m_shadowPointSampler, gbufferShadowMask, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    } else if (directionalShadow.valid()) {
        encoder.setTexture(12, m_shadowPointSampler, directionalShadow, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    }
    const gfx::TextureHandle areaDepth =
        m_shadowManager.areaRequestCount() > 0 ? m_shadowManager.activeAreaTexture() : punctualShadow;
    if (areaDepth.valid()) {
        encoder.setTexture(13, m_shadowPointPunctualSampler, areaDepth, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    }
    const gfx::TextureHandle environmentTexture = environment.valid() ? environment : m_environmentFallback;
    encoder.setTexture(10, m_environmentSampler, environmentTexture,
                       environment.valid() ? BGFX_SAMPLER_V_CLAMP : BGFX_SAMPLER_UVW_CLAMP);
    encoder.setTexture(11, m_ssaoSampler, ssao.valid() ? ssao : m_ssaoFallback,
                       BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    bindProbeTextures(encoder);

    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderDeferredLightmap(gfx::Encoder& encoder, bgfx::ViewId view,
                                             gfx::FrameBufferHandle frameBuffer, uint16_t width, uint16_t height,
                                             const std::array<gfx::TextureHandle, 4>& gbuffer,
                                             gfx::TextureHandle gbufferLightmap, gfx::TextureHandle ssao,
                                             uint32_t baseSet, uint32_t setCount) {
    const gfx::ProgramHandle program =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DeferredLightmap, 0, 0});
    if (!program.valid() || !m_fullscreenVertexBuffer.valid() || !gbufferLightmap.valid() ||
        !m_gbufferLightmapSampler.valid() || !hasLightmapTexture() || !m_lightmapSampler.valid() ||
        !std::all_of(gbuffer.begin(), gbuffer.end(), [](gfx::TextureHandle texture) { return texture.valid(); }) ||
        width == 0 || height == 0 || setCount == 0) {
        return;
    }

    encoder.setViewRect(view, 0, 0, width, height);
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_NONE, 0x00000000, 1.0f, 0);
    encoder.touch(view);
    encoder.setState(gfx::state::kAdditiveNoDepth);
    m_globalBinder.upload(m_globalUniforms);
    gfx::generated::PassUniforms passUniforms = m_passUniforms;
    passUniforms.lightmapSetParams.fill(Vec4{});
    for (uint32_t localSet = 0; localSet < setCount && localSet < kLightmapSetsPerGroup; ++localSet) {
        const std::size_t absoluteSet = static_cast<std::size_t>(baseSet) + localSet;
        if (absoluteSet < m_lightmapSetLayouts.size()) {
            passUniforms.lightmapSetParams[localSet] = m_lightmapSetLayouts[absoluteSet];
        }
    }
    passUniforms.lightmapGroupParams = Vec4(static_cast<float>(baseSet), static_cast<float>(setCount),
                                            static_cast<float>(m_lightmapSetLayouts.size()), 0.0f);
    m_passBinder.upload(passUniforms);
    m_environmentBinder.upload(m_environmentUniforms);
    m_ssaoBinder.upload(m_ssaoUniforms);
    for (std::size_t index = 0; index < gbuffer.size(); ++index) {
        encoder.setTexture(static_cast<uint8_t>(index), m_gbufferSamplers[index], gbuffer[index],
                           BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    }
    encoder.setTexture(4, m_gbufferLightmapSampler, gbufferLightmap, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    bindLightmapSetTextures(encoder, baseSet, setCount);
    encoder.setTexture(6, m_ssaoSampler, ssao.valid() ? ssao : m_ssaoFallback,
                       BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderDeferredSHAmbient(gfx::Encoder& encoder, bgfx::ViewId view,
                                              gfx::FrameBufferHandle frameBuffer, uint16_t width, uint16_t height,
                                              const std::array<gfx::TextureHandle, 4>& gbuffer,
                                              gfx::TextureHandle depthPyramid, gfx::TextureHandle gbufferLightmap,
                                              gfx::TextureHandle environment, gfx::TextureHandle ssao) {
    const gfx::ProgramHandle program =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DeferredSHAmbient, 0, 0});
    if (!program.valid() || !m_fullscreenVertexBuffer.valid() || !depthPyramid.valid() || !gbufferLightmap.valid() ||
        !m_gbufferLightmapSampler.valid() ||
        !std::all_of(gbuffer.begin(), gbuffer.end(), [](gfx::TextureHandle texture) { return texture.valid(); }) ||
        width == 0 || height == 0) {
        return;
    }

    encoder.setViewRect(view, 0, 0, width, height);
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_NONE, 0x00000000, 1.0f, 0);
    encoder.touch(view);
    encoder.setState(gfx::state::kAdditiveNoDepth);
    m_globalBinder.upload(m_globalUniforms);
    m_passBinder.upload(m_passUniforms);
    m_environmentBinder.upload(m_environmentUniforms);
    m_probeBinder.upload(m_probeUniforms);
    m_apvBinder.upload(m_apvUniforms);
    m_ssaoBinder.upload(m_ssaoUniforms);
    m_objectUniforms.lightLayerMask = Vec4(static_cast<float>(kRenderingLayersMask), 0.0f, 0.0f, 0.0f);
    m_objectBinder.upload(m_objectUniforms);
    for (std::size_t index = 0; index < gbuffer.size(); ++index) {
        encoder.setTexture(static_cast<uint8_t>(index), m_gbufferSamplers[index], gbuffer[index],
                           BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    }
    encoder.setTexture(4, m_depthPyramidSampler, depthPyramid, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(10, m_environmentSampler, environment.valid() ? environment : m_environmentFallback,
                       environment.valid() ? BGFX_SAMPLER_V_CLAMP : BGFX_SAMPLER_UVW_CLAMP);
    encoder.setTexture(11, m_ssaoSampler, ssao.valid() ? ssao : m_ssaoFallback,
                       BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setTexture(12, m_gbufferLightmapSampler, gbufferLightmap, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    const gfx::TextureHandle probeArray = m_probeManager.textureArray();
    encoder.setTexture(14, m_probeArraySampler, probeArray.valid() ? probeArray : m_probeArrayFallback,
                       BGFX_SAMPLER_V_CLAMP);
    m_apvGpu.bind(encoder);
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderGBufferShadowMask(gfx::Encoder& encoder, bgfx::ViewId view,
                                              gfx::FrameBufferHandle frameBuffer) {
    const gfx::ProgramHandle program =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::GBufferShadowMask, 0, 0});
    if (!program.valid() || !m_fullscreenVertexBuffer.valid()) {
        return;
    }

    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_NONE, 0x00000000, 1.0f, 0);
    encoder.touch(view);
    encoder.setState(gfx::state::kNoDepth);
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderPrepass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                    const RenderScene& scene, bool depthOnly) {
    if (!m_frameSettings.isEnabled(FrameSettingsField::OpaqueObjects) || m_prepassDrawList.empty()) {
        return;
    }

    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewTransform(view, m_viewState.constants().view.data(), m_viewState.constants().proj.data());
    encoder.setViewClear(view, depthOnly ? BGFX_CLEAR_NONE : BGFX_CLEAR_COLOR, 0x000000ff, 1.0f, 0);
    encoder.touch(view);

    m_globalBinder.upload(m_globalUniforms);
    const std::vector<GpuMesh>& meshes = m_materialSystem.meshes();
    for (const DrawItem& item : m_prepassDrawList.items()) {
        const gfx::BufferHandle persistentBuffer = instanceBufferFor(item);
        if (item.meshIndex >= meshes.size() || item.materialIndex >= m_materialSystem.materials().size() ||
            item.materialIndex >= scene.materials.size()) {
            continue;
        }
        const GpuMesh& mesh = meshes[item.meshIndex];
        const GpuMaterial& material = m_materialSystem.materials()[item.materialIndex];
        const asset::Material& sourceMaterial = scene.materials[item.materialIndex];
        if (!mesh.vertexBuffer.valid() || !mesh.indexBuffer.valid()) {
            continue;
        }
        if (item.persistentInstances && (!persistentBuffer.valid() || item.instanceCount == 0)) {
            continue;
        }

        const bool propertyAlphaClip = item.persistentInstances &&
                                       (item.instancePropertyMask & kInstancePropertyMask) != 0 &&
                                       sourceMaterial.alphaMode == asset::AlphaMode::Mask;
        const shader::PassId pass =
            propertyAlphaClip          ? (item.instancePropertyTexture ? shader::PassId::PrepassPropertyTextureInstanced
                                                                       : shader::PassId::PrepassPropertyInstanced)
            : item.persistentInstances ? shader::PassId::PrepassInstanced
                                       : shader::PassId::Prepass;
        const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{pass, material.variantKey, 0});
        if (!program.valid()) {
            if (m_frameIndex == 0) {
                HBG_LOGW("prepass program invalid for material variant {}", material.variantKey);
            }
            continue;
        }

        encoder.setState(depthOnly ? prepassDepthState(sourceMaterial, item.flipWinding, item.forceNoCull)
                                   : prepassState(sourceMaterial, item.flipWinding, item.forceNoCull));
        if (!item.persistentInstances) {
            encoder.setTransform(item.world.data());
        }
        m_materialBinder.upload(material.uniforms);
        encoder.setTexture(0, m_materialSamplers.baseColorMap, material.baseColorTexture);
        encoder.setTexture(1, m_materialSamplers.metallicRoughnessMap, material.metallicRoughnessTexture);
        encoder.setTexture(2, m_materialSamplers.normalMap, material.normalTexture);
        encoder.setTexture(3, m_materialSamplers.occlusionMap, material.occlusionTexture);
        encoder.setTexture(4, m_materialSamplers.emissiveMap, material.emissiveTexture);
        bindInstancePropertyTexture(encoder, item);
        bindSkinMatrices(encoder, item);
        bindVertexBuffer(encoder, item, mesh);
        if (submitEcsIndirect(encoder, view, item, mesh, program, persistentBuffer)) {
            continue;
        }
        if (item.persistentInstances) {
            encoder.setInstanceDataBuffer(persistentBuffer, item.firstInstance, item.instanceCount);
        }
        encoder.setIndexBuffer(mesh.indexBuffer, item.indexOffset, item.indexCount);
        encoder.submit(view, program);
    }
}

void ForwardRenderer::renderObjectsMotionVectors(gfx::Encoder& encoder, bgfx::ViewId view,
                                                 gfx::FrameBufferHandle frameBuffer, const RenderScene& scene) {
    if (!objectMotionVectorsActive() || m_motionVectorDrawList.empty()) {
        return;
    }

    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewTransform(view, m_viewState.constants().view.data(), m_viewState.constants().proj.data());
    encoder.setViewClear(view, BGFX_CLEAR_COLOR, 0x00000000, 1.0f, 0);
    encoder.touch(view);

    m_globalBinder.upload(m_globalUniforms);
    const std::vector<GpuMesh>& meshes = m_materialSystem.meshes();
    for (const DrawItem& item : m_motionVectorDrawList.items()) {
        const gfx::BufferHandle persistentBuffer = instanceBufferFor(item);
        if (item.meshIndex >= meshes.size() || item.materialIndex >= scene.materials.size()) {
            continue;
        }
        const GpuMesh& mesh = meshes[item.meshIndex];
        const asset::Material& material = scene.materials[item.materialIndex];
        if (!mesh.vertexBuffer.valid() || !mesh.indexBuffer.valid()) {
            continue;
        }
        if (item.persistentInstances && (!persistentBuffer.valid() || item.instanceCount == 0)) {
            continue;
        }

        const bool computeDeformed = m_skinComputeActive && item.deformedVertexOffset != UINT32_MAX;
        const shader::PassId pass = item.persistentInstances ? shader::PassId::MotionVectorsInstanced
                                                             : (computeDeformed ? shader::PassId::MotionVectorsCompute
                                                                                : shader::PassId::MotionVectors);
        const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{pass, 0, 0});
        if (!program.valid()) {
            continue;
        }

        encoder.setState(motionVectorState(material, item.flipWinding, item.forceNoCull));
        if (!item.persistentInstances) {
            encoder.setTransform(item.world.data());
            m_objectUniforms.prevModel = item.prevWorld;
            m_objectBinder.upload(m_objectUniforms);
        }
        if (computeDeformed) {
            const bool previousValid = item.previousDeformedVertexOffset != UINT32_MAX &&
                                       item.previousDeformedVertexCount == item.deformedVertexCount;
            gfx::BufferHandle previousPositions =
                previousValid ? m_deformationBuffers.previousPositionBuffer() : m_deformationBuffers.positionBuffer();
            std::uint32_t previousOffset =
                previousValid ? item.previousDeformedVertexOffset : item.deformedVertexOffset;
            if (!previousPositions.valid()) {
                previousPositions = m_deformationBuffers.positionBuffer();
                previousOffset = item.deformedVertexOffset;
            }
            if (previousPositions.valid()) {
                encoder.setVertexBuffer(1, previousPositions, previousOffset, item.deformedVertexCount);
            }
        } else {
            bindSkinMatrices(encoder, item, true);
        }
        bindVertexBuffer(encoder, item, mesh);
        if (submitEcsIndirect(encoder, view, item, mesh, program, persistentBuffer)) {
            continue;
        }
        if (item.persistentInstances) {
            encoder.setInstanceDataBuffer(persistentBuffer, item.firstInstance, item.instanceCount);
        }
        encoder.setIndexBuffer(mesh.indexBuffer, item.indexOffset, item.indexCount);
        encoder.submit(view, program);
    }
}

void ForwardRenderer::renderCameraMotionVectors(gfx::Encoder& encoder, bgfx::ViewId view,
                                                gfx::FrameBufferHandle frameBuffer, gfx::TextureHandle depth,
                                                bool cameraOnly) {
    if (!motionVectorsActive()) {
        return;
    }
    const gfx::ProgramHandle program =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::CameraMotionVectors, 0, 0});
    if (!program.valid() || !m_fullscreenVertexBuffer.valid() || !depth.valid()) {
        return;
    }

    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    if (cameraOnly) {
        encoder.setViewClear(view, BGFX_CLEAR_COLOR, 0x00000000, 1.0f, 0);
        encoder.touch(view);
    }
    encoder.setState(cameraOnly ? gfx::state::kCameraMotionVectorsFull : gfx::state::kCameraMotionVectors);
    m_globalBinder.upload(m_globalUniforms);
    encoder.setTexture(0, m_depthSourceSampler, depth, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderDepthPyramidMip(gfx::Encoder& encoder, bgfx::ViewId view,
                                            gfx::FrameBufferHandle frameBuffer, gfx::TextureHandle source,
                                            uint16_t sourceWidth, uint16_t sourceHeight, uint16_t width,
                                            uint16_t height, uint8_t sourceMip, bool copyDepth) {
    const shader::PassId pass = copyDepth ? shader::PassId::DepthPyramidCopy : shader::PassId::DepthPyramidDownsample;
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{pass, 0, 0});
    if (!program.valid() || !m_fullscreenVertexBuffer.valid() || !source.valid() || sourceWidth == 0 ||
        sourceHeight == 0) {
        return;
    }
    m_prepassUniforms = {};
    m_prepassUniforms.depthPyramidParams =
        Vec4(1.0f / static_cast<float>(sourceWidth), 1.0f / static_cast<float>(sourceHeight), 0.0f, 0.0f);
    encoder.setViewRect(view, 0, 0, width, height);
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setState(gfx::state::kNoDepth);
    m_prepassBinder.upload(m_prepassUniforms);
    if (sourceMip == 0) {
        encoder.setTexture(0, m_depthSourceSampler, source, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    } else {
        encoder.setTextureMip(0, m_depthSourceSampler, source, sourceMip, 1,
                              BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    }
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderSkyPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                    gfx::TextureHandle environment) {
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::Sky, 0, 0});
    if (!program.valid() || !m_fullscreenVertexBuffer.valid() || !environment.valid()) {
        return;
    }

    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setState(gfx::state::kNoDepth);
    m_globalBinder.upload(m_globalUniforms);
    m_environmentBinder.upload(m_environmentUniforms);
    encoder.setTexture(10, m_environmentSampler, environment, BGFX_SAMPLER_V_CLAMP);
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderGBufferPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                        const RenderScene& scene, bool decals) {
    if (!m_frameSettings.isEnabled(FrameSettingsField::OpaqueObjects) || m_gbufferDrawList.empty()) {
        return;
    }

    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewTransform(view, m_viewState.constants().view.data(), m_viewState.constants().proj.data());
    m_globalBinder.upload(m_globalUniforms);

    const std::vector<GpuMesh>& meshes = m_materialSystem.meshes();
    const std::vector<GpuMaterial>& materials = m_materialSystem.materials();
    for (const DrawItem& item : m_gbufferDrawList.items()) {
        const gfx::BufferHandle persistentBuffer = instanceBufferFor(item);
        if (item.meshIndex >= meshes.size() || item.materialIndex >= materials.size() ||
            item.materialIndex >= scene.materials.size()) {
            continue;
        }
        const GpuMesh& mesh = meshes[item.meshIndex];
        const GpuMaterial& gpuMaterial = materials[item.materialIndex];
        const asset::Material& sourceMaterial = scene.materials[item.materialIndex];
        if (!mesh.vertexBuffer.valid() || !mesh.indexBuffer.valid()) {
            continue;
        }
        if (item.persistentInstances && (!persistentBuffer.valid() || item.instanceCount == 0 || decals)) {
            continue;
        }

        const bool propertyInstanced = (item.instancePropertyMask & kInstancePropertyMask) != 0;
        const bool propertyTexture = propertyInstanced && item.instancePropertyTexture;
        const bool propertyAlphaClip = propertyInstanced && sourceMaterial.alphaMode == asset::AlphaMode::Mask;
        const uint64_t pipelineKey = m_deferredLightLayersActive ? shader::kLightLayersProgramKey : 0;
        const shader::PassId pass =
            decals              ? shader::PassId::GBufferDecals
            : propertyAlphaClip ? (propertyTexture ? shader::PassId::GBufferPropertyAlphaClipTextureInstanced
                                                   : shader::PassId::GBufferPropertyAlphaClipInstanced)
            : propertyInstanced
                ? (propertyTexture ? shader::PassId::GBufferPropertyTextureInstanced
                                   : shader::PassId::GBufferPropertyInstanced)
                : (item.persistentInstances ? shader::PassId::GBufferInstanced : shader::PassId::GBuffer);
        const shader::ProgramKey programKey{pass, gpuMaterial.variantKey, pipelineKey};
        const gfx::ProgramHandle program = m_shaderLibrary.program(programKey);
        if (!program.valid()) {
            if (m_frameIndex == 0) {
                HBG_LOGW("gbuffer program invalid for material variant {}", gpuMaterial.variantKey);
            }
            continue;
        }

        encoder.setState(gbufferState(sourceMaterial, item.flipWinding, item.forceNoCull));
        encoder.setStencil(gfx::state::kGBufferStencil, gfx::state::kGBufferStencil);
        if (!item.persistentInstances) {
            encoder.setTransform(item.world.data());
        }
        uint32_t objectLayerMask = item.lightLayerMask;
        if (item.objectIndex < scene.objects.size()) {
            objectLayerMask = scene.objects[item.objectIndex].lightLayerMask;
        }
        if (!m_deferredLightLayersActive) {
            objectLayerMask = kRenderingLayersMask;
        }
        m_objectUniforms.lightLayerMask =
            Vec4(static_cast<float>(objectLayerMask), 0.0f, 0.0f, m_deferredLightLayersActive ? 1.0f : 0.0f);
        m_objectBinder.upload(m_objectUniforms);
        m_materialBinder.upload(gpuMaterial.uniforms);
        encoder.setTexture(0, m_materialSamplers.baseColorMap, gpuMaterial.baseColorTexture);
        encoder.setTexture(1, m_materialSamplers.metallicRoughnessMap, gpuMaterial.metallicRoughnessTexture);
        encoder.setTexture(2, m_materialSamplers.normalMap, gpuMaterial.normalTexture);
        encoder.setTexture(3, m_materialSamplers.occlusionMap, gpuMaterial.occlusionTexture);
        encoder.setTexture(4, m_materialSamplers.emissiveMap, gpuMaterial.emissiveTexture);
        if (decals) {
            for (std::size_t index = 0; index < m_decalTextures.size(); ++index) {
                encoder.setTexture(static_cast<uint8_t>(11 + index), m_decalSamplers[index], m_decalTextures[index],
                                   BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
            }
        }
        bindInstancePropertyTexture(encoder, item);
        bindVertexBuffer(encoder, item, mesh);
        if (!decals && submitEcsIndirect(encoder, view, item, mesh, program, persistentBuffer)) {
            continue;
        }
        if (item.persistentInstances) {
            encoder.setInstanceDataBuffer(persistentBuffer, item.firstInstance, item.instanceCount);
        }
        encoder.setIndexBuffer(mesh.indexBuffer, item.indexOffset, item.indexCount);
        encoder.submit(view, program);
    }
}

void ForwardRenderer::renderGBufferLightmapPass(gfx::Encoder& encoder, bgfx::ViewId view,
                                                gfx::FrameBufferHandle frameBuffer, const RenderScene& scene) {
    if (!m_frameSettings.isEnabled(FrameSettingsField::OpaqueObjects) || m_gbufferDrawList.empty()) {
        return;
    }
    const gfx::ProgramHandle program =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::GBufferLightmap, 0, 0});
    if (!program.valid()) {
        return;
    }

    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_NONE, 0x00000000, 1.0f, 0);
    encoder.setViewTransform(view, m_viewState.constants().view.data(), m_viewState.constants().proj.data());
    encoder.touch(view);
    m_globalBinder.upload(m_globalUniforms);
    m_apvBinder.upload(m_apvUniforms);
    m_apvGpu.bindForward(encoder);

    const std::vector<GpuMesh>& meshes = m_materialSystem.meshes();
    const std::vector<GpuMaterial>& materials = m_materialSystem.materials();
    for (const DrawItem& item : m_gbufferDrawList.items()) {
        if ((item.instancePropertyMask & (kInstanceLightmapPropertyMask | kInstanceSHPropertyMask)) == 0 ||
            !item.instancePropertyTexture) {
            continue;
        }
        const gfx::BufferHandle persistentBuffer = instanceBufferFor(item);
        if (item.meshIndex >= meshes.size() || item.materialIndex >= materials.size() ||
            item.materialIndex >= scene.materials.size()) {
            continue;
        }
        const GpuMesh& mesh = meshes[item.meshIndex];
        const GpuMaterial& gpuMaterial = materials[item.materialIndex];
        const asset::Material& sourceMaterial = scene.materials[item.materialIndex];
        if (!mesh.vertexBuffer.valid() || !mesh.indexBuffer.valid()) {
            continue;
        }
        if (item.persistentInstances && (!persistentBuffer.valid() || item.instanceCount == 0)) {
            continue;
        }

        encoder.setState(gbufferState(sourceMaterial, item.flipWinding, item.forceNoCull));
        encoder.setStencil(BGFX_STENCIL_NONE);
        if (!item.persistentInstances) {
            encoder.setTransform(item.world.data());
        }
        uint32_t objectLayerMask = item.lightLayerMask;
        if (item.objectIndex < scene.objects.size()) {
            objectLayerMask = scene.objects[item.objectIndex].lightLayerMask;
        }
        m_objectUniforms.lightLayerMask =
            Vec4(static_cast<float>(objectLayerMask), sourceMaterial.alphaMode == asset::AlphaMode::Mask ? 1.0f : 0.0f,
                 static_cast<float>(item.lightmapSet), 0.0f);
        m_objectBinder.upload(m_objectUniforms);
        gfx::generated::PassUniforms passUniforms = m_passUniforms;
        if (item.lightmapSet < m_lightmapSetLayouts.size()) {
            passUniforms.lightmapParams = m_lightmapSetLayouts[item.lightmapSet];
        }
        m_passBinder.upload(passUniforms);
        m_materialBinder.upload(gpuMaterial.uniforms);
        encoder.setTexture(0, m_materialSamplers.baseColorMap, gpuMaterial.baseColorTexture);
        encoder.setTexture(1, m_materialSamplers.metallicRoughnessMap, gpuMaterial.metallicRoughnessTexture);
        encoder.setTexture(2, m_materialSamplers.normalMap, gpuMaterial.normalTexture);
        encoder.setTexture(3, m_materialSamplers.occlusionMap, gpuMaterial.occlusionTexture);
        encoder.setTexture(4, m_materialSamplers.emissiveMap, gpuMaterial.emissiveTexture);
        bindLightmapTexture(encoder, 5, item.lightmapSet);
        bindInstancePropertyTexture(encoder, item);
        bindSkinMatrices(encoder, item);
        bindVertexBuffer(encoder, item, mesh);
        if (item.persistentInstances) {
            encoder.setInstanceDataBuffer(persistentBuffer, item.firstInstance, item.instanceCount);
        }
        encoder.setIndexBuffer(mesh.indexBuffer, item.indexOffset, item.indexCount);
        encoder.submit(view, program);
    }
}

void ForwardRenderer::renderForwardPass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                        const RenderScene& scene, bool transparent, bool forwardOnly,
                                        gfx::TextureHandle contactShadow, const DrawList* listOverride) {
    const FrameSettingsField visibility =
        transparent ? FrameSettingsField::TransparentObjects : FrameSettingsField::OpaqueObjects;
    if (!m_frameSettings.isEnabled(visibility)) {
        return;
    }
    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewTransform(view, m_viewState.constants().view.data(), m_viewState.constants().proj.data());
    m_contactBinder.upload(m_contactUniforms);

    const bool clusterListAvailable =
        m_gpuLightListBufferActive ? m_lightClusterBuffer.valid() : m_clusterTexture.valid();
    const bool useCluster = m_lightClusterEnabled && (transparent || forwardOnly) && clusterListAvailable &&
                            m_clusterUniforms.depthParams.w > 0.5f;

    const auto drawItem = [&](const DrawItem& item) {
        const GpuMesh& gpuMesh = m_materialSystem.meshes()[item.meshIndex];
        const GpuMaterial& gpuMaterial = m_materialSystem.materials()[item.materialIndex];
        const asset::Material& material = scene.materials[item.materialIndex];

        const bool propertyInstanced = (item.instancePropertyMask & kInstancePropertyMask) != 0;
        const bool lightmapped = (item.instancePropertyMask & kInstanceLightmapPropertyMask) != 0;
        bool apv = m_apvGpuActive && !lightmapped && !item.transparent &&
                   material.type != asset::MaterialType::Unlit &&
                   material.alphaMode != asset::AlphaMode::Blend &&
                   (!propertyInstanced || item.instancePropertyTexture);
        const shader::PassId forwardPass = forwardProgramPass(material, item.persistentInstances, propertyInstanced,
                                                              item.instancePropertyTexture, lightmapped);
        gfx::ProgramHandle program = lightListProgram(forwardPass, gpuMaterial.variantKey, apv);
        if (!program.valid() && apv) {
            apv = false;
            program = lightListProgram(forwardPass, gpuMaterial.variantKey);
        }
        if (!program.valid()) {
            return;
        }

        gfx::BufferHandle persistentBuffer;
        if (item.persistentInstances) {
            if (m_ecsDrawSource == nullptr) {
                return;
            }
            persistentBuffer = instanceBufferFor(item);
            if (!persistentBuffer.valid()) {
                return;
            }
        }

        encoder.setState(
            forwardState(material, item.transparent, m_depthPrepassActive, item.flipWinding, item.forceNoCull));
        if (!item.persistentInstances) {
            encoder.setTransform(item.world.data());
        }
        uint32_t objectLayerMask = item.lightLayerMask;
        if (item.objectIndex < scene.objects.size()) {
            objectLayerMask = scene.objects[item.objectIndex].lightLayerMask;
        }
        if (!m_pipelineSettings.supportLightLayers) {
            objectLayerMask = kRenderingLayersMask;
        }
        m_objectUniforms.lightLayerMask =
            Vec4(static_cast<float>(objectLayerMask), material.alphaMode == asset::AlphaMode::Mask ? 1.0f : 0.0f,
                 forwardMaterialFlags(gpuMaterial.variantKey),
                 m_pipelineSettings.supportLightLayers ? 1.0f : 0.0f);
        m_objectBinder.upload(m_objectUniforms);
        m_globalBinder.upload(m_globalUniforms);
        gfx::generated::PassUniforms passUniforms = m_passUniforms;
        passUniforms.lightColor.w = contactShadowsActive() && !transparent ? 1.0f : 0.0f;
        if (lightmapped && item.lightmapSet < m_lightmapSetLayouts.size()) {
            passUniforms.lightmapParams = m_lightmapSetLayouts[item.lightmapSet];
        }
        m_passBinder.upload(passUniforms);
        gfx::generated::ClusterUniforms clusterUniforms = m_clusterUniforms;
        clusterUniforms.depthParams.w = useCluster ? 1.0f : 0.0f;
        m_clusterBinder.upload(clusterUniforms);
        m_environmentBinder.upload(m_environmentUniforms);
        m_materialBinder.upload(gpuMaterial.uniforms);
        encoder.setTexture(0, m_materialSamplers.baseColorMap, gpuMaterial.baseColorTexture);
        encoder.setTexture(1, m_materialSamplers.metallicRoughnessMap, gpuMaterial.metallicRoughnessTexture);
        encoder.setTexture(2, m_materialSamplers.normalMap, gpuMaterial.normalTexture);
        encoder.setTexture(3, m_materialSamplers.occlusionMap, gpuMaterial.occlusionTexture);
        encoder.setTexture(4, m_materialSamplers.emissiveMap, gpuMaterial.emissiveTexture);
        const gfx::TextureHandle environment = m_skyManager.valid() ? m_skyManager.texture() : m_environmentFallback;
        encoder.setTexture(10, m_environmentSampler, environment,
                           m_skyManager.valid() ? BGFX_SAMPLER_V_CLAMP : BGFX_SAMPLER_UVW_CLAMP);
        m_probeBinder.upload(m_probeUniforms);
        bindProbeTextures(encoder);
        bindInstancePropertyTexture(encoder, item);
        encoder.setTexture(5, m_lightDataSampler, m_lightDataTexture, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        const ShadowManager& shadows = activeForwardShadowManager();
        if (shadows.directionalTexture().valid()) {
            encoder.setTexture(6, m_shadowSampler, shadows.directionalTexture(),
                               BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT | BGFX_SAMPLER_COMPARE_LEQUAL);
        }
        if (shadows.contextBuffer().valid()) {
            encoder.setStorageBuffer(8, shadows.contextBuffer(), bgfx::Access::Read);
        }
        if (shadows.activePunctualTexture().valid()) {
            encoder.setTexture(9, m_shadowPunctualSampler, shadows.activePunctualTexture(),
                               BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT | BGFX_SAMPLER_COMPARE_LEQUAL);
        }
        if (shadows.directionalTexture().valid()) {
            encoder.setTexture(12, m_shadowPointSampler, shadows.directionalTexture(),
                               BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        }
        const gfx::TextureHandle areaDepth =
            shadows.areaRequestCount() > 0 ? shadows.activeAreaTexture() : shadows.activePunctualTexture();
        if (!apv && areaDepth.valid()) {
            encoder.setTexture(13, m_shadowPointPunctualSampler, areaDepth,
                               BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        }
        bindLightList(encoder, useCluster);
        if (lightmapped) {
            bindLightmapTexture(encoder, 12, item.lightmapSet);
        }
        encoder.setTexture(11, m_contactShadowSampler, contactShadow.valid() ? contactShadow : m_contactShadowFallback,
                           BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        if (apv) {
            m_apvBinder.upload(m_apvUniforms);
            m_apvGpu.bindForward(encoder);
        }

        bindSkinMatrices(encoder, item);
        bindVertexBuffer(encoder, item, gpuMesh);
        const uint32_t depth =
            item.transparent ? static_cast<uint32_t>(transparentDepth(item.distance) & 0xffffffffu) : 0;
        const bool indirect = item.persistentInstances && m_ecsIndirectActive && m_ecsIndirectBuffer.valid() &&
                              item.commandIndex != UINT32_MAX && item.commandIndex < m_ecsIndirectRecordCount;
        if (indirect) {
            const gfx::Buffer* instanceBuffer = m_resources->buffer(persistentBuffer);
            if (instanceBuffer == nullptr || instanceBuffer->count() == 0) {
                return;
            }
            encoder.setIndexBuffer(gpuMesh.indexBuffer);
            encoder.setInstanceDataBuffer(persistentBuffer, 0, instanceBuffer->count());
            encoder.submitIndirect(view, program, m_ecsIndirectBuffer, item.commandIndex, 1, depth);
            ++m_ecsIndirectDraws;
            return;
        }

        encoder.setIndexBuffer(gpuMesh.indexBuffer, item.indexOffset, item.indexCount);
        if (item.persistentInstances) {
            encoder.setInstanceDataBuffer(persistentBuffer, item.firstInstance, item.instanceCount);
        }
        encoder.submit(view, program, depth);
    };

    const DrawList& list = listOverride != nullptr
                               ? *listOverride
                               : (forwardOnly ? m_forwardOpaqueDrawList : forwardDrawList(transparent));
    if (transparent) {
        for (const DrawItem& item : list.items()) {
            drawItem(item);
        }
        return;
    }

    for (const DrawBatch& batch : list.batches()) {
        if (drawForwardBatch(encoder, view, list, batch, scene, contactShadow, useCluster)) {
            continue;
        }
        for (uint32_t index = 0; index < batch.itemCount; ++index) {
            drawItem(list.items()[batch.firstItem + index]);
        }
    }
}

void ForwardRenderer::renderWireframePass(gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer,
                                          const RenderScene& scene) {
    if (!m_wireframe) {
        return;
    }
    if (m_resources == nullptr || !m_materialSystem.ensureWireframeBuffers(*m_resources, scene)) {
        return;
    }
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::Wireframe, 0, 0});
    if (!program.valid()) {
        return;
    }

    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewTransform(view, m_viewState.constants().view.data(), m_viewState.constants().proj.data());

    const std::vector<GpuMesh>& meshes = m_materialSystem.meshes();
    for (const DrawItem& item : m_wireframeDrawList.items()) {
        if (item.meshIndex >= meshes.size() || item.materialIndex >= scene.materials.size()) {
            continue;
        }
        const FrameSettingsField visibility =
            item.transparent ? FrameSettingsField::TransparentObjects : FrameSettingsField::OpaqueObjects;
        if (!m_frameSettings.isEnabled(visibility)) {
            continue;
        }
        const GpuMesh& mesh = meshes[item.meshIndex];
        if (!mesh.wireframeIndexBuffer.valid() || mesh.wireframeIndexCount == 0) {
            continue;
        }

        encoder.setState(gfx::state::kWireframe);
        encoder.setTransform(item.world.data());
        m_globalBinder.upload(m_globalUniforms);
        bindVertexBuffer(encoder, item, mesh);
        encoder.setIndexBuffer(mesh.wireframeIndexBuffer, 0, mesh.wireframeIndexCount);
        encoder.submit(view, program);
    }
}

void ForwardRenderer::renderSpritePass(
    gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer, const RenderScene& scene,
    gfx::TextureHandle sceneDepth, const PlanarLightFrame* planarFrame,
    const std::vector<std::array<gfx::TextureHandle, kMaxPlanarLightStyles>>* styleTextures) {
    if (m_resources == nullptr || scene.sprites.empty()) {
        return;
    }
    const gfx::ProgramHandle unlitProgram =
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::Sprite, 0, 0});
    if (!unlitProgram.valid()) {
        return;
    }
    const gfx::ProgramHandle litProgram =
        planarFrame != nullptr
            ? m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SpritePlanarLit, 0, 0})
            : gfx::ProgramHandle{};
    const bool planarActive = planarFrame != nullptr && planarFrame->active && styleTextures != nullptr &&
                              litProgram.valid();

    const SortedSprites sortedSprites =
        planarActive ? planarFrame->sortedSprites
                     : sortSpritesForRender(scene.sprites, m_viewState.cameraPosition());
    if (sortedSprites.drawable.empty() && sortedSprites.maskSources.empty()) {
        return;
    }
    const std::vector<const Sprite*>& sorted = sortedSprites.drawable;
    const std::vector<const Sprite*>& maskSources = sortedSprites.maskSources;
    const auto sameSpriteBindings = [](const Sprite& lhs, const Sprite& rhs) {
        return lhs.secondaryMask == rhs.secondaryMask &&
               lhs.secondaryImageIndices == rhs.secondaryImageIndices &&
               lhs.maskMode == rhs.maskMode && lhs.maskDepth == rhs.maskDepth;
    };

    std::vector<int> runForSprite;
    std::vector<std::uint8_t> runHasStyle;
    if (planarActive) {
        runForSprite.assign(sorted.size(), -1);
        runHasStyle.assign(planarFrame->runs.runs.size(), 0);
        for (std::size_t runIndex = 0; runIndex < planarFrame->runs.runs.size(); ++runIndex) {
            if (runIndex >= styleTextures->size()) {
                continue;
            }
            bool hasStyle = false;
            for (const gfx::TextureHandle styleTexture : (*styleTextures)[runIndex]) {
                hasStyle = hasStyle || styleTexture.valid();
            }
            if (!hasStyle) {
                continue;
            }
            runHasStyle[runIndex] = 1;
            const PlanarLightRun& run = planarFrame->runs.runs[runIndex];
            const std::size_t begin = std::min<std::size_t>(run.spriteBegin, sorted.size());
            const std::size_t end = std::min<std::size_t>(run.spriteEnd, sorted.size());
            for (std::size_t index = begin; index < end; ++index) {
                runForSprite[index] = static_cast<int>(runIndex);
            }
        }
    }

    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewTransform(view, m_viewState.constants().view.data(), m_viewState.constants().proj.data());
    m_globalBinder.upload(m_globalUniforms);
    encoder.setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_MSAA | BGFX_STATE_DEPTH_TEST_LEQUAL |
                     BGFX_STATE_BLEND_FUNC_SEPARATE(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA,
                                                    BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA));
    encoder.setStencil(BGFX_STENCIL_NONE);

    const gfx::UniformHandle sampler = m_materialSystem.samplers().baseColorMap;
    if (!sampler.valid()) {
        return;
    }
    if (maskSources.empty() && sceneDepth.valid() && m_depthSourceSampler.valid()) {
        encoder.setTexture(1, m_depthSourceSampler, sceneDepth, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    }

    if (!maskSources.empty()) {
        encoder.setViewClear(view, BGFX_CLEAR_STENCIL, 0, 1.0f, 0);
        encoder.setState(BGFX_STATE_DEPTH_TEST_ALWAYS | BGFX_STATE_MSAA);
        encoder.setStencil(gfx::state::kSpriteMaskWrite, gfx::state::kSpriteMaskWrite);
        for (const Sprite* sprite : maskSources) {
            const gfx::TextureHandle texture =
                m_materialSystem.imageTexture(scene, sprite->imageIndex, true, false);
            if (!texture.valid()) {
                continue;
            }
            bgfx::TransientVertexBuffer vertexBuffer{};
            bgfx::TransientIndexBuffer indexBuffer{};
            if (bgfx::getAvailTransientVertexBuffer(4, kSpritePassLayout) < 4 ||
                bgfx::getAvailTransientIndexBuffer(6, true) < 6) {
                continue;
            }
            bgfx::allocTransientVertexBuffer(&vertexBuffer, 4, kSpritePassLayout);
            bgfx::allocTransientIndexBuffer(&indexBuffer, 6, true);
            if (vertexBuffer.data == nullptr || indexBuffer.data == nullptr) {
                continue;
            }
            auto* vertices = reinterpret_cast<SpritePassVertex*>(vertexBuffer.data);
            auto* indices = reinterpret_cast<std::uint32_t*>(indexBuffer.data);
            writeSpriteQuad(vertices, indices, *sprite, 0, true, 0);
            encoder.setTexture(0, sampler, texture, BGFX_SAMPLER_UVW_CLAMP);
            bgfx::setVertexBuffer(0, &vertexBuffer);
            bgfx::setIndexBuffer(&indexBuffer);
            encoder.submit(view, unlitProgram);
        }
        encoder.setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A | BGFX_STATE_MSAA |
                         BGFX_STATE_DEPTH_TEST_LEQUAL |
                         BGFX_STATE_BLEND_FUNC_SEPARATE(
                             BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA,
                             BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA));
        encoder.setStencil(BGFX_STENCIL_NONE);
    }

    for (std::size_t begin = 0; begin < sorted.size();) {
        const int runIndex = planarActive ? runForSprite[begin] : -1;
        const bool usePlanar = planarActive && runIndex >= 0 &&
                               static_cast<std::size_t>(runIndex) < runHasStyle.size() &&
                               runHasStyle[static_cast<std::size_t>(runIndex)] != 0;
        const int imageIndex = sorted[begin]->imageIndex;
        std::size_t end = begin;
        while (end < sorted.size() && sorted[end]->imageIndex == imageIndex &&
               sameSpriteBindings(*sorted[begin], *sorted[end]) &&
               (!planarActive || runForSprite[end] == runIndex)) {
            ++end;
        }
        const std::uint32_t count = static_cast<std::uint32_t>(end - begin);
        const gfx::TextureHandle texture = m_materialSystem.imageTexture(scene, imageIndex, true, false);
        if (!texture.valid()) {
            begin = end;
            continue;
        }
        std::uint32_t boundSecondaryMask = 0;
        for (std::size_t slot = 0; slot < kMaxSpriteSecondaryTextures; ++slot) {
            if ((sorted[begin]->secondaryMask & (std::uint32_t{1} << slot)) == 0U) {
                continue;
            }
            const std::int32_t secondaryIndex = sorted[begin]->secondaryImageIndices[slot];
            if (secondaryIndex < 0) {
                continue;
            }
            const gfx::TextureHandle secondaryTexture =
                m_materialSystem.imageTexture(scene, secondaryIndex, false, false);
            if (!secondaryTexture.valid() || !m_spriteSecondarySamplers[slot].valid()) {
                continue;
            }
            encoder.setTexture(static_cast<std::uint8_t>(2U + slot), m_spriteSecondarySamplers[slot], secondaryTexture,
                               BGFX_SAMPLER_UVW_CLAMP);
            boundSecondaryMask |= std::uint32_t{1} << slot;
        }
        const std::uint32_t vertexCount = count * 4u;
        const std::uint32_t indexCount = count * 6u;
        if (bgfx::getAvailTransientVertexBuffer(vertexCount, kSpritePassLayout) < vertexCount ||
            bgfx::getAvailTransientIndexBuffer(indexCount, true) < indexCount) {
            begin = end;
            continue;
        }
        bgfx::TransientVertexBuffer vertexBuffer{};
        bgfx::TransientIndexBuffer indexBuffer{};
        bgfx::allocTransientVertexBuffer(&vertexBuffer, vertexCount, kSpritePassLayout);
        bgfx::allocTransientIndexBuffer(&indexBuffer, indexCount, true);
        if (vertexBuffer.data == nullptr || indexBuffer.data == nullptr) {
            begin = end;
            continue;
        }
        auto* vertices = reinterpret_cast<SpritePassVertex*>(vertexBuffer.data);
        auto* indices = reinterpret_cast<std::uint32_t*>(indexBuffer.data);
        for (std::uint32_t index = 0; index < count; ++index) {
            const Sprite& sprite = *sorted[begin + index];
            writeSpriteQuad(vertices + index * 4u, indices + index * 6u, sprite,
                            boundSecondaryMask, false, index * 4u);
        }
        if (sorted[begin]->maskMode != SpriteMaskMode::None && sorted[begin]->maskDepth > 0) {
            const std::uint32_t stencil = gfx::state::spriteMaskTestState(
                sorted[begin]->maskDepth, sorted[begin]->maskMode == SpriteMaskMode::VisibleInside);
            encoder.setStencil(stencil, stencil);
        } else {
            encoder.setStencil(BGFX_STENCIL_NONE);
        }

        if (usePlanar) {
            const auto& runStyleTextures = (*styleTextures)[static_cast<std::size_t>(runIndex)];
            gfx::TextureHandle fallback;
            for (const gfx::TextureHandle styleTexture : runStyleTextures) {
                if (styleTexture.valid()) {
                    fallback = styleTexture;
                    break;
                }
            }
            for (std::size_t styleIndex = 0; styleIndex < kMaxPlanarLightStyles; ++styleIndex) {
                const bool styleActive = runStyleTextures[styleIndex].valid();
                const gfx::TextureHandle styleTexture =
                    styleActive ? runStyleTextures[styleIndex] : fallback;
                if (styleTexture.valid() && m_planarStyleSamplers[styleIndex].valid()) {
                    encoder.setTexture(static_cast<std::uint8_t>(10U + styleIndex),
                                       m_planarStyleSamplers[styleIndex], styleTexture, BGFX_SAMPLER_UVW_CLAMP);
                }
                Vec4 styleParams(0.0f, 0.0f, 0.0f, 0.0f);
                if (styleActive) {
                    const PlanarLightStyle& style = scene.planarLightStyles[styleIndex];
                    const Vec2 factors = planarBlendFactors(style.blendMode);
                    styleParams = Vec4(factors.x, factors.y, static_cast<float>(style.maskChannel), 0.0f);
                }
                if (m_planarStyleUniforms[styleIndex].valid()) {
                    encoder.setUniform(m_planarStyleUniforms[styleIndex], &styleParams);
                }
            }
        }

        encoder.setTexture(0, sampler, texture, BGFX_SAMPLER_UVW_CLAMP);
        bgfx::setVertexBuffer(0, &vertexBuffer);
        bgfx::setIndexBuffer(&indexBuffer);
        encoder.submit(view, usePlanar ? litProgram : unlitProgram);
        begin = end;
    }
}

void ForwardRenderer::renderDebugMaterialPass(gfx::Encoder& encoder, bgfx::ViewId view,
                                              gfx::FrameBufferHandle frameBuffer, const RenderScene& scene,
                                              DebugDisplayMode debugMode) {
    if (!isMaterialDebug(debugMode) || !m_depthPrepassActive) {
        return;
    }
    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewTransform(view, m_viewState.constants().view.data(), m_viewState.constants().proj.data());

    const shader::PassId debugPass =
        debugMode == DebugDisplayMode::Albedo ? shader::PassId::DebugAlbedo : shader::PassId::DebugRoughness;
    const std::vector<GpuMesh>& meshes = m_materialSystem.meshes();
    const std::vector<GpuMaterial>& gpuMaterials = m_materialSystem.materials();
    for (const DrawItem& item : m_opaqueDrawList.items()) {
        if (item.meshIndex >= meshes.size() || item.materialIndex >= gpuMaterials.size() ||
            item.materialIndex >= scene.materials.size()) {
            continue;
        }
        const GpuMesh& mesh = meshes[item.meshIndex];
        const GpuMaterial& gpuMaterial = gpuMaterials[item.materialIndex];
        const asset::Material& material = scene.materials[item.materialIndex];
        if (!mesh.vertexBuffer.valid() || !mesh.indexBuffer.valid() || item.indexCount == 0) {
            continue;
        }

        const gfx::ProgramHandle program =
            m_shaderLibrary.program(shader::ProgramKey{debugPass, gpuMaterial.variantKey, 0});
        if (!program.valid()) {
            continue;
        }

        encoder.setState(debugMaterialState(material, item.flipWinding, item.forceNoCull));
        encoder.setTransform(item.world.data());
        m_globalBinder.upload(m_globalUniforms);
        m_materialBinder.upload(gpuMaterial.uniforms);
        encoder.setTexture(0, m_materialSamplers.baseColorMap, gpuMaterial.baseColorTexture);
        encoder.setTexture(1, m_materialSamplers.metallicRoughnessMap, gpuMaterial.metallicRoughnessTexture);
        encoder.setTexture(2, m_materialSamplers.normalMap, gpuMaterial.normalTexture);
        encoder.setTexture(3, m_materialSamplers.occlusionMap, gpuMaterial.occlusionTexture);
        encoder.setTexture(4, m_materialSamplers.emissiveMap, gpuMaterial.emissiveTexture);
        bindVertexBuffer(encoder, item, mesh);
        encoder.setIndexBuffer(mesh.indexBuffer, item.indexOffset, item.indexCount);
        encoder.submit(view, program);
    }
}

void ForwardRenderer::renderDebugGBufferPass(gfx::Encoder& encoder, bgfx::ViewId view,
                                             gfx::FrameBufferHandle frameBuffer,
                                             const std::array<gfx::TextureHandle, 4>& gbuffer, gfx::TextureHandle depth,
                                             DebugDisplayMode debugMode) {
    if (!isGbufferDebug(debugMode) || !depth.valid() || !m_fullscreenVertexBuffer.valid() ||
        !std::all_of(gbuffer.begin(), gbuffer.end(), [](gfx::TextureHandle texture) { return texture.valid(); })) {
        return;
    }
    const gfx::ProgramHandle program = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugGBuffer, 0, 0});
    if (!program.valid()) {
        return;
    }

    encoder.setViewRect(view, 0, 0, m_viewState.renderWidth(), m_viewState.renderHeight());
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_NONE, 0x000000ff, 1.0f, 0);
    encoder.setState(gfx::state::kNoDepth);

    m_debugUniforms.clusterParams.y = gbufferDebugMode(debugMode);
    m_debugBinder.upload(m_debugUniforms);
    m_objectUniforms.lightLayerMask = Vec4(static_cast<float>(kRenderingLayersMask), 0.0f, 0.0f, 0.0f);
    m_objectBinder.upload(m_objectUniforms);
    for (std::size_t index = 0; index < gbuffer.size(); ++index) {
        encoder.setTexture(static_cast<uint8_t>(index), m_gbufferSamplers[index], gbuffer[index],
                           BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    }
    encoder.setTexture(4, m_depthDebugSampler, depth, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
    encoder.setVertexBuffer(0, m_fullscreenVertexBuffer);
    encoder.submit(view, program);
}

void ForwardRenderer::renderPresentation(
    gfx::Encoder& encoder, bgfx::ViewId view, gfx::FrameBufferHandle frameBuffer, gfx::TextureHandle color,
    gfx::TextureHandle depth, gfx::TextureHandle lightData, gfx::TextureHandle lightList, gfx::TextureHandle normal,
    gfx::TextureHandle motionVector, gfx::TextureHandle depthPyramid, gfx::TextureHandle directionalShadow,
    gfx::TextureHandle punctualShadow, gfx::BufferHandle shadowContext, gfx::TextureHandle contactShadow,
    gfx::TextureHandle ssao, gfx::TextureHandle ssr, gfx::TextureHandle ssgi, gfx::TextureHandle decal0,
    gfx::BufferHandle fullscreen, DebugDisplayMode debugMode, gfx::TextureHandle exposureValue,
    gfx::TextureHandle exposureHistogram, gfx::TextureHandle colorGradingLut, gfx::TextureHandle bloom,
    gfx::TextureHandle taaHistory, gfx::TextureHandle dofCoc, gfx::TextureHandle hiZDepth) {
    gfx::ProgramHandle presentation = m_shaderLibrary.program(shader::ProgramKey{shader::PassId::Tonemap, 0, 0});
    const bool apvDebug = isApvDebug(debugMode);
    switch (debugMode) {
    case DebugDisplayMode::LightData: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugLightData, 0, 0});
        if (debugProgram.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::Normal: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugNormal, 0, 0});
        if (debugProgram.valid() && normal.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::MotionVectors: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugMotionVectors, 0, 0});
        if (debugProgram.valid() && motionVector.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::Depth: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugDepth, 0, 0});
        if (debugProgram.valid() && depth.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::DepthPyramid: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugDepthPyramid, 0, 0});
        if (debugProgram.valid() && depthPyramid.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::HiZ: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugDepth, 0, 0});
        if (debugProgram.valid() && hiZDepth.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::LightCluster: {
        const gfx::ProgramHandle debugProgram = lightListProgram(shader::PassId::DebugLightCluster, 0);
        if (debugProgram.valid() && lightData.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::ShadowAtlasDirectional: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugShadowAtlas, 0, 0});
        if (debugProgram.valid() && directionalShadow.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::ShadowAtlasPunctual: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugShadowAtlas, 0, 0});
        if (debugProgram.valid() && punctualShadow.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::ShadowCascade: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugShadowCascade, 0, 0});
        if (debugProgram.valid() && directionalShadow.valid() && shadowContext.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::ShadowFilter: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugShadowFilter, 0, 0});
        if (debugProgram.valid() && directionalShadow.valid() && shadowContext.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::Albedo:
    case DebugDisplayMode::Roughness:
    case DebugDisplayMode::Metallic:
    case DebugDisplayMode::AmbientOcclusion:
    case DebugDisplayMode::Emissive: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugColor, 0, 0});
        if (debugProgram.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::SSAO:
    case DebugDisplayMode::SSAORaw:
    case DebugDisplayMode::SSAOHistory: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugSSAO, 0, 0});
        if (debugProgram.valid() && ssao.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::SSR:
    case DebugDisplayMode::SSRRaw:
    case DebugDisplayMode::SSRHistory: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugSSR, 0, 0});
        if (debugProgram.valid() && ssr.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::SSGI: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugSSGI, 0, 0});
        if (debugProgram.valid() && ssgi.valid() && depthPyramid.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::SSGIRaw:
    case DebugDisplayMode::SSGIHistory: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugSSGIRaw, 0, 0});
        if (debugProgram.valid() && ssgi.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::ContactShadows: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugContactShadows, 0, 0});
        if (debugProgram.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::Decals: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugDecals, 0, 0});
        if (debugProgram.valid() && decal0.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::Exposure: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugExposure, 0, 0});
        if (debugProgram.valid() && exposureValue.valid() && exposureHistogram.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::ColorGrading: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugColorGrading, 0, 0});
        if (debugProgram.valid() && colorGradingLut.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::Bloom: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugBloom, 0, 0});
        if (debugProgram.valid() && bloom.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::TaaHistory: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugTaaHistory, 0, 0});
        if (debugProgram.valid() && taaHistory.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::Dof: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugDofCoc, 0, 0});
        if (debugProgram.valid() && dofCoc.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::Fxaa: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugFxaa, 0, 0});
        if (debugProgram.valid() && color.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::ApvBrickLevel:
    case DebugDisplayMode::ApvProbeValidity:
    case DebugDisplayMode::ApvSkyOcclusion: {
        const gfx::ProgramHandle debugProgram =
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DebugAPV, 0, 0});
        if (debugProgram.valid() && depth.valid()) {
            presentation = debugProgram;
        }
        break;
    }
    case DebugDisplayMode::None:
        break;
    }
    if (!presentation.valid()) {
        return;
    }

    encoder.setViewRect(view, 0, 0, m_width, m_height);
    encoder.setViewFrameBuffer(view, frameBuffer);
    encoder.setViewClear(view, BGFX_CLEAR_COLOR, 0x000000ff, 1.0f, 0);
    encoder.touch(view);
    encoder.setState(gfx::state::kFullscreen);
    m_globalBinder.upload(m_globalUniforms);
    m_passBinder.upload(m_passUniforms);
    if (debugMode == DebugDisplayMode::None || debugMode == DebugDisplayMode::Fxaa) {
        updatePostProcessUniforms();
        m_postProcessChain.uploadUniforms(m_postProcessUniforms);
    } else if (debugMode == DebugDisplayMode::Depth || debugMode == DebugDisplayMode::DepthPyramid ||
               debugMode == DebugDisplayMode::HiZ || debugMode == DebugDisplayMode::LightCluster) {
        m_debugBinder.upload(m_debugUniforms);
    } else if (debugMode == DebugDisplayMode::SSGI) {
        m_ssgiBinder.upload(m_ssgiUniforms);
    } else if (debugMode == DebugDisplayMode::ContactShadows) {
        gfx::generated::ContactUniforms contactUniforms = m_contactUniforms;
        contactUniforms.params4.y = m_deferredActive ? 1.0f : 0.0f;
        m_contactBinder.upload(contactUniforms);
    } else if (debugMode == DebugDisplayMode::ShadowCascade || debugMode == DebugDisplayMode::ShadowFilter) {
        gfx::generated::DebugUniforms debugUniforms = m_debugUniforms;
        debugUniforms.depthParams.z = m_deferredActive ? 1.0f : 0.0f;
        m_debugBinder.upload(debugUniforms);
    } else if (apvDebug) {
        m_apvBinder.upload(m_apvUniforms);
        gfx::generated::DebugUniforms debugUniforms = m_debugUniforms;
        debugUniforms.clusterParams.y = apvDebugChannel(debugMode);
        m_debugBinder.upload(debugUniforms);
    }
    switch (debugMode) {
    case DebugDisplayMode::LightData:
        encoder.setTexture(5, m_lightDataSampler, lightData, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        break;
    case DebugDisplayMode::Normal:
        encoder.setTexture(0, m_normalSampler, normal, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        break;
    case DebugDisplayMode::MotionVectors:
        encoder.setTexture(0, m_motionVectorSampler, motionVector, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        break;
    case DebugDisplayMode::Depth:
        encoder.setTexture(0, m_depthDebugSampler, depth, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        break;
    case DebugDisplayMode::DepthPyramid:
        encoder.setTextureMip(0, m_depthPyramidSampler, depthPyramid, 0, 1,
                              BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        break;
    case DebugDisplayMode::HiZ:
        encoder.setTexture(0, m_depthDebugSampler, hiZDepth, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        break;
    case DebugDisplayMode::LightCluster: {
        const bool legacyFptl = m_debugLightClusterSlice == -2;
        gfx::generated::ClusterUniforms clusterUniforms = m_clusterUniforms;
        if (legacyFptl) {
            clusterUniforms.depthParams.w = 0.0f;
        }
        m_clusterBinder.upload(clusterUniforms);
        encoder.setTexture(1, m_depthSourceSampler, depth, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);

        encoder.setTexture(5, m_lightDataSampler, lightData, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        bindLightList(encoder, !legacyFptl);
        break;
    }
    case DebugDisplayMode::ShadowAtlasDirectional:
        encoder.setTexture(1, m_shadowAtlasSampler, directionalShadow, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        break;
    case DebugDisplayMode::ShadowAtlasPunctual:
        encoder.setTexture(1, m_shadowAtlasSampler, punctualShadow, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        break;
    case DebugDisplayMode::ShadowCascade:
    case DebugDisplayMode::ShadowFilter:
        encoder.setTexture(0, m_normalSampler, normal, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        encoder.setTexture(1, m_depthSourceSampler, depth, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        encoder.setTexture(6, m_shadowSampler, directionalShadow,
                           BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT | BGFX_SAMPLER_COMPARE_LEQUAL);
        encoder.setStorageBuffer(8, shadowContext, bgfx::Access::Read);
        break;
    case DebugDisplayMode::Albedo:
    case DebugDisplayMode::Roughness:
    case DebugDisplayMode::Metallic:
    case DebugDisplayMode::AmbientOcclusion:
    case DebugDisplayMode::Emissive:
        encoder.setTexture(0, m_hdrSampler, color, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        break;
    case DebugDisplayMode::SSAO:
    case DebugDisplayMode::SSAORaw:
    case DebugDisplayMode::SSAOHistory:
        encoder.setTexture(0, m_ssaoInputSampler, ssao, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        break;
    case DebugDisplayMode::SSR:
    case DebugDisplayMode::SSRRaw:
    case DebugDisplayMode::SSRHistory:
        encoder.setTexture(0, m_ssrSampler, ssr, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        break;
    case DebugDisplayMode::SSGI:
        encoder.setTexture(0, m_ssgiSampler, ssgi, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        encoder.setTexture(4, m_depthPyramidSampler, depthPyramid, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        break;
    case DebugDisplayMode::SSGIRaw:
    case DebugDisplayMode::SSGIHistory:
        encoder.setTexture(0, m_ssgiSampler, ssgi, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        break;
    case DebugDisplayMode::ContactShadows:
        encoder.setTexture(0, m_contactShadowSampler, contactShadow.valid() ? contactShadow : m_contactShadowFallback,
                           BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        break;
    case DebugDisplayMode::Decals:
        encoder.setTexture(0, m_decalSamplers[0], decal0, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        break;
    case DebugDisplayMode::Exposure:
        encoder.setTexture(0, m_postProcessChain.exposureSampler(), exposureValue,
                           BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        encoder.setTexture(1, m_postProcessChain.histogramSampler(), exposureHistogram,
                           BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        break;
    case DebugDisplayMode::ColorGrading:
        encoder.setTexture(1, m_postProcessChain.colorGradingLutSampler(), colorGradingLut, BGFX_SAMPLER_UVW_CLAMP);
        break;
    case DebugDisplayMode::Bloom:
        encoder.setTexture(0, m_postProcessChain.bloomSampler(), bloom, BGFX_SAMPLER_UVW_CLAMP);
        break;
    case DebugDisplayMode::TaaHistory:
        encoder.setTexture(0, m_postProcessChain.taaHistorySampler(), taaHistory, BGFX_SAMPLER_UVW_CLAMP);
        break;
    case DebugDisplayMode::Dof:
        encoder.setTexture(0, m_postProcessChain.dofCocSampler(), dofCoc, BGFX_SAMPLER_UVW_CLAMP);
        break;
    case DebugDisplayMode::Fxaa:
        encoder.setTexture(0, m_postProcessChain.ldrSampler(), color, BGFX_SAMPLER_UVW_CLAMP);
        break;
    case DebugDisplayMode::ApvBrickLevel:
    case DebugDisplayMode::ApvProbeValidity:
    case DebugDisplayMode::ApvSkyOcclusion:
        encoder.setTexture(0, m_depthDebugSampler, depth, BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT);
        m_apvGpu.bind(encoder);
        break;
    case DebugDisplayMode::None:
        encoder.setTexture(0, m_hdrSampler, color);
        break;
    }
    encoder.setVertexBuffer(0, fullscreen);
    encoder.submit(view, presentation);
}

void ForwardRenderer::render(const RenderScene& scene, uint16_t width, uint16_t height, float time) {
    if (!m_valid || width == 0 || height == 0) {
        return;
    }
    m_apvForwardDraws = 0;
    if (m_resources != nullptr && !m_materialSystem.sync(*m_resources, scene)) {
        if (!m_sceneAssetSyncFailed) {
            HBG_LOGE("forward renderer: scene asset sync failed");
            m_sceneAssetSyncFailed = true;
        }
        return;
    }
    m_sceneAssetSyncFailed = false;
    if (m_resources != nullptr && scene.lightmapRevision != m_lightmapRevision) {
        m_lightmapRevision = scene.lightmapRevision;
        remapLightmapResidencyState(scene);
        const bool deferredLightmapUpload = !scene.lightmapSets.empty() && m_lightmapResidentSetBudget != 0;
        if (!deferredLightmapUpload && !ensureLightmapTexture(*m_resources, scene)) {
            HBG_LOGW("lightmap: texture array upload failed; lightmapped entities will be dark");
        }
        m_lightmapResidencyDirty = deferredLightmapUpload;
    }
    if (width != m_width || height != m_height) {
        resize(width, height);
    }
    pollClusterStatsReadback();
    pollHiZReadback();
    pollPickReadback();
    if (m_resources != nullptr) {
        flushLightmapAtlasUploads(*m_resources);
    }
    m_hiZMaxRecorded = false;

    syncTaaJitter();
    m_shadowDrawnItems = 0;
    m_shadowCulledItems = 0;
    m_contactShadowWidth = 0;
    m_contactShadowHeight = 0;
    m_gpuLightListActive = false;
    m_gpuLightListPasses = 0;
    updateCamera(scene, width, height);
    if (m_resources != nullptr) {
        pollProbeCaptureReadback();
    }
    ensureLightListTexture(m_viewState.renderWidth(), m_viewState.renderHeight());
    if (m_gpuLightListEnabled) {
        ensureLightBigTileTexture(m_viewState.renderWidth(), m_viewState.renderHeight());
    }
    ensureClusterLightListTextures(m_viewState.renderWidth(), m_viewState.renderHeight());
    if (m_gpuLightListEnabled && m_gpuLightListBufferEnabled) {
        ensureLightListBuffers(m_viewState.renderWidth(), m_viewState.renderHeight());
    }
    updateLights(scene);
    updateApv(scene);
    tryStartProbeCapture();
    const float deltaTime = m_hasLastRenderTime ? std::max(time - m_lastRenderTime, 0.0f) : 1.0f / 60.0f;
    m_lastRenderTime = time;
    m_hasLastRenderTime = true;
    m_globalUniforms.time = Vec4(time, deltaTime, static_cast<float>(m_frameIndex), 0.0f);
    updateDeformation();
    pollDeformedBoundsReadback();
    buildDrawLists(scene);
    if (m_resources != nullptr) {
        updateLightmapResidency(*m_resources, scene);
    }
    updateSelectedPick();
    if (m_pickRequested && m_pickSceneObjects) {
        m_pickInstances.clear();
        const std::size_t objectCount =
            std::min<std::size_t>(scene.objects.size(), static_cast<std::size_t>(m_scenePickObjectLimit));
        for (std::size_t objectIndex = 0; objectIndex < objectCount; ++objectIndex) {
            const RenderObject& object = scene.objects[objectIndex];
            if (object.meshIndex >= scene.meshes.size()) {
                continue;
            }
            const asset::Mesh& mesh = scene.meshes[object.meshIndex];
            for (std::size_t submeshIndex = 0; submeshIndex < mesh.submeshes.size(); ++submeshIndex) {
                const asset::SubMesh& submesh = mesh.submeshes[submeshIndex];
                if (submesh.indexCount == 0 || submesh.materialIndex >= scene.materials.size()) {
                    continue;
                }
                EcsPickInstance instance;
                instance.slot = static_cast<uint32_t>(objectIndex);
                instance.meshIndex = object.meshIndex;
                instance.materialIndex = submesh.materialIndex;
                instance.indexOffset = submesh.indexOffset;
                instance.indexCount = submesh.indexCount;
                instance.subMeshIndex = static_cast<uint32_t>(submeshIndex);
                instance.world = object.world;
                instance.baseColorFactor = scene.materials[submesh.materialIndex].baseColorFactor;
                m_pickInstances.push_back(instance);
            }
        }
    } else if (m_ecsDrawSource != nullptr && m_pickRequested) {
        m_ecsDrawSource->collectPickInstances(m_pickInstances);
    } else {
        m_pickInstances.clear();
    }
    if (m_selectedPickValid && m_resources != nullptr) {
        m_materialSystem.ensureWireframeBuffers(*m_resources, scene);
    }
    if (m_pickRequested && m_ecsDrawSource == nullptr && !m_pickSceneObjects) {
        m_pickRequested = false;
    }
    updateShadowGpuData(scene);
    m_depthPrepassActive =
        m_depthPrepassActive && m_shaderLibrary.program(shader::ProgramKey{shader::PassId::Prepass, 0, 0}).valid();
    if (m_frameIndex == 0) {
        HBG_LOGI("draw lists: opaque={} ({} batches, {} filtered, {} culled), forwardOnly={}, transparent={} "
                 "({} batches, {} filtered, {} culled), prepass={}, gbuffer={}, motion={}, shadow={}, "
                 "wireframe={}",
                 m_opaqueDrawList.size(), m_opaqueDrawList.batches().size(), m_opaqueDrawList.filteredCount(),
                 m_opaqueDrawList.culledCount(), m_forwardOpaqueDrawList.size(), m_transparentDrawList.size(),
                 m_transparentDrawList.batches().size(), m_transparentDrawList.filteredCount(),
                 m_transparentDrawList.culledCount(), m_prepassDrawList.size(), m_gbufferDrawList.size(),
                 m_motionVectorDrawList.size(), m_shadowDrawList.size(), m_wireframeDrawList.size());
    }

    const uint16_t renderWidth = m_viewState.renderWidth();
    const uint16_t renderHeight = m_viewState.renderHeight();
    const bool opaqueObjects = m_frameSettings.isEnabled(FrameSettingsField::OpaqueObjects);
    const bool depthPrepass = opaqueObjects && !m_prepassDrawList.empty();
    const bool motionVectors = motionVectorsActive();

    bool deferred = m_frameSettings.litShaderMode() == LitShaderMode::Deferred && !m_gbufferDrawList.empty();
    if (deferred) {
        const char* reason = deferredUnavailableReason();
        if (reason != nullptr) {
            if (!m_deferredFallbackLogged) {
                HBG_LOGW("deferred unavailable: {}; falling back to forward", reason);
                m_deferredFallbackLogged = true;
            }
            deferred = false;
        } else if (!ensureGBufferTextures(renderWidth, renderHeight)) {
            if (!m_deferredFallbackLogged) {
                HBG_LOGW("deferred unavailable: GBuffer target creation failed; falling back to forward");
                m_deferredFallbackLogged = true;
            }
            deferred = false;
        }
    }
    if (deferred && m_frameIndex == 0) {
        HBG_LOGI("deferred foundation active: {}x{} GBuffer with {} color targets + lightmap", renderWidth,
                 renderHeight, m_gbufferTextures.size());
    }

    m_renderGraph.beginFrame(renderWidth, renderHeight, m_frameIndex);
    addDeformationPass(m_renderGraph);
    addDeformationBoundsPass(m_renderGraph);

    gfx::TextureDesc colorDesc;
    colorDesc.width = renderWidth;
    colorDesc.height = renderHeight;
    colorDesc.format = selectHdrFormat();
    colorDesc.renderTarget = true;
    colorDesc.flags = BGFX_SAMPLER_UVW_CLAMP;
    colorDesc.name = "forward.hdrColor";
    const RenderGraphTextureHandle color = m_renderGraph.createTexture(colorDesc, "Forward HDR Color");

    gfx::TextureDesc depthDesc;
    depthDesc.width = renderWidth;
    depthDesc.height = renderHeight;
    depthDesc.format = selectDepthFormat();
    depthDesc.depthStencil = true;
    depthDesc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
    depthDesc.name = "forward.depth";
    const RenderGraphTextureHandle depth = m_renderGraph.createTexture(depthDesc, "Forward Depth");

    RenderGraphTextureHandle normal;
    if (depthPrepass && !deferred) {
        gfx::TextureDesc normalDesc;
        normalDesc.width = renderWidth;
        normalDesc.height = renderHeight;
        normalDesc.format = selectNormalFormat();
        normalDesc.renderTarget = true;
        normalDesc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
        normalDesc.name = "prepass.normal";
        normal = m_renderGraph.createTexture(normalDesc, "Normal Buffer");
    }

    RenderGraphTextureHandle motionVector;
    if (motionVectors) {
        gfx::TextureDesc motionDesc;
        motionDesc.width = renderWidth;
        motionDesc.height = renderHeight;
        motionDesc.format = selectMotionVectorFormat();
        motionDesc.renderTarget = true;
        motionDesc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
        motionDesc.name = "prepass.motionVectors";
        motionVector = m_renderGraph.createTexture(motionDesc, "Motion Vectors");
    }

    RenderGraphTextureHandle depthPyramid;
    if (depthPrepass) {
        gfx::TextureDesc pyramidDesc;
        pyramidDesc.width = renderWidth;
        pyramidDesc.height = renderHeight;
        pyramidDesc.mipCount = depthPyramidMipCount(renderWidth, renderHeight);
        pyramidDesc.format = selectDepthPyramidFormat();
        pyramidDesc.renderTarget = true;
        pyramidDesc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
        pyramidDesc.name = "prepass.depthPyramid";
        depthPyramid = m_renderGraph.createTexture(pyramidDesc, "Depth Pyramid");
    }

    const RenderGraphTextureHandle lightData = m_renderGraph.importTexture(m_lightDataTexture, "Light Data");
    RenderGraphTextureHandle lightList;
    if (m_lightListTexture.valid()) {
        lightList = m_renderGraph.importTexture(m_lightListTexture, "Light List");
    }
    RenderGraphTextureHandle clusterLightList;
    if (m_clusterTexture.valid()) {
        clusterLightList = m_renderGraph.importTexture(m_clusterTexture, "Cluster Light List");
    }
    RenderGraphTextureHandle lightScreenBounds;
    if (m_lightScreenBoundsTexture.valid()) {
        lightScreenBounds = m_renderGraph.importTexture(m_lightScreenBoundsTexture, "Light Screen Bounds");
    }
    RenderGraphTextureHandle lightBigTile;
    if (m_lightBigTileTexture.valid()) {
        lightBigTile = m_renderGraph.importTexture(m_lightBigTileTexture, "Light Big Tile List");
    }
    RenderGraphBufferHandle lightScreenBoundsBuffer;
    RenderGraphBufferHandle lightBigTileBuffer;
    RenderGraphBufferHandle lightFptlBuffer;
    RenderGraphBufferHandle lightClusterBuffer;
    RenderGraphBufferHandle lightIndirectArgs;
    if (m_lightScreenBoundsBuffer.valid()) {
        lightScreenBoundsBuffer = m_renderGraph.importBuffer(m_lightScreenBoundsBuffer, "Light Bounds Buffer");
    }
    if (m_lightBigTileBuffer.valid()) {
        lightBigTileBuffer = m_renderGraph.importBuffer(m_lightBigTileBuffer, "Light Big Tile Buffer");
    }
    if (m_lightFptlBuffer.valid()) {
        lightFptlBuffer = m_renderGraph.importBuffer(m_lightFptlBuffer, "Light FPTL Buffer");
    }
    if (m_lightClusterBuffer.valid()) {
        lightClusterBuffer = m_renderGraph.importBuffer(m_lightClusterBuffer, "Light Cluster Buffer");
    }
    if (m_lightIndirectArgsBuffer.valid()) {
        lightIndirectArgs = m_renderGraph.importBuffer(m_lightIndirectArgsBuffer, "Light Indirect Args");
    }
    const RenderGraphTextureHandle directionalShadow =
        m_renderGraph.importTexture(m_shadowManager.directionalTexture(), "Directional Shadow Atlas");
    const gfx::TextureHandle activePunctualShadow = m_shadowManager.activePunctualTexture();
    const RenderGraphTextureHandle punctualShadow =
        m_renderGraph.importTexture(activePunctualShadow, "Punctual Shadow Atlas");
    const RenderGraphTextureHandle areaShadow =
        m_renderGraph.importTexture(m_shadowManager.activeAreaTexture(), "Area Shadow Atlas");

    const RenderGraphBufferHandle shadowContext =
        m_renderGraph.importBuffer(m_shadowManager.contextBuffer(), "Shadow Context");
    RenderGraphTextureHandle environment;
    RenderGraphTextureHandle skyEnvironment;
    if (m_skyManager.valid()) {
        environment = m_renderGraph.importTexture(m_skyManager.texture(), "Environment IBL");
        skyEnvironment = m_renderGraph.importTexture(m_skyManager.skyTexture(), "Sky Environment");
    }
    const RenderGraphBufferHandle fullscreen =
        m_renderGraph.importBuffer(m_fullscreenVertexBuffer, "Fullscreen Triangle");
    RenderGraphBufferHandle shadowRequestBuffer;
    RenderGraphBufferHandle shadowCasterBuffer;
    RenderGraphBufferHandle shadowBatchBuffer;
    RenderGraphBufferHandle shadowBatchBoundsBuffer;
    RenderGraphBufferHandle shadowInstanceBuffer;
    RenderGraphBufferHandle shadowIndirectBuffer;
    RenderGraphBufferHandle shadowStatsBuffer;
    RenderGraphBufferHandle ecsSourceInstanceBuffer;
    RenderGraphBufferHandle ecsCompactionIndexBuffer;
    RenderGraphBufferHandle ecsCompactInstanceBuffer;
    RenderGraphBufferHandle ecsCommandBuffer;
    RenderGraphBufferHandle ecsIndirectBuffer;
    RenderGraphBufferHandle ecsIndirectCpuBuffer;
    if ((m_ecsGpuCompactionActive || m_shadowGpuEcsMode) && m_ecsDrawSource != nullptr) {
        ecsSourceInstanceBuffer = m_renderGraph.importBuffer(m_ecsDrawSource->instanceBuffer(), "ECS Source Instances");
        if (m_ecsGpuCompactionActive) {
            ecsCompactionIndexBuffer =
                m_renderGraph.importBuffer(m_ecsDrawSource->compactionIndexBuffer(), "ECS Compaction Indices");
            ecsCompactInstanceBuffer =
                m_renderGraph.importBuffer(m_ecsDrawSource->commandInstanceBuffer(), "ECS Compact Instances");
        }
    }
    if (m_ecsIndirectActive) {
        ecsCommandBuffer = m_renderGraph.importBuffer(m_ecsCommandBuffer, "ECS Command Data");
        ecsIndirectBuffer = m_renderGraph.importBuffer(m_ecsIndirectBuffer, "ECS Indirect Args");
        if (m_ecsIndirectCpuUpload) {
            ecsIndirectCpuBuffer = m_renderGraph.importBuffer(m_ecsIndirectCpuBuffer, "ECS Indirect Args CPU");
        }
    }
    if (m_shadowGpuCullingActive) {
        shadowRequestBuffer = m_renderGraph.importBuffer(m_shadowRequestBuffer, "Shadow Requests");
        shadowCasterBuffer = m_renderGraph.importBuffer(m_shadowCasterBuffer, "Shadow Casters");
        shadowBatchBuffer = m_renderGraph.importBuffer(m_shadowBatchBuffer, "Shadow Batches");
        if (m_shadowGpuEcsMode) {
            shadowBatchBoundsBuffer = m_renderGraph.importBuffer(m_shadowBatchBoundsBuffer, "Shadow Batch Bounds");
        }
        shadowInstanceBuffer = m_renderGraph.importBuffer(m_shadowInstanceBuffer, "Shadow Instances");
        shadowIndirectBuffer = m_renderGraph.importBuffer(m_shadowIndirectBuffer, "Shadow Indirect Args");
        shadowStatsBuffer = m_renderGraph.importBuffer(m_shadowStatsBuffer, "Shadow Cull Stats");
    }

    FramePassResources resources;
    resources.color = color;
    resources.depth = depth;
    resources.normal = normal;
    resources.motionVector = motionVector;
    resources.depthPyramid = depthPyramid;
    resources.lightData = lightData;
    resources.lightList = lightList;
    resources.clusterLightList = clusterLightList;
    resources.lightScreenBounds = lightScreenBounds;
    resources.lightBigTile = lightBigTile;
    resources.lightScreenBoundsBuffer = lightScreenBoundsBuffer;
    resources.lightBigTileBuffer = lightBigTileBuffer;
    resources.lightFptlBuffer = lightFptlBuffer;
    resources.lightClusterBuffer = lightClusterBuffer;
    resources.lightIndirectArgs = lightIndirectArgs;
    resources.shadowRequestBuffer = shadowRequestBuffer;
    resources.shadowCasterBuffer = shadowCasterBuffer;
    resources.shadowBatchBuffer = shadowBatchBuffer;
    resources.shadowBatchBoundsBuffer = shadowBatchBoundsBuffer;
    resources.shadowInstanceBuffer = shadowInstanceBuffer;
    resources.shadowIndirectBuffer = shadowIndirectBuffer;
    resources.shadowStatsBuffer = shadowStatsBuffer;
    resources.ecsSourceInstanceBuffer = ecsSourceInstanceBuffer;
    resources.ecsCompactionIndexBuffer = ecsCompactionIndexBuffer;
    resources.ecsCompactInstanceBuffer = ecsCompactInstanceBuffer;
    resources.ecsCommandBuffer = ecsCommandBuffer;
    resources.ecsIndirectBuffer = ecsIndirectBuffer;
    resources.ecsIndirectCpuBuffer = ecsIndirectCpuBuffer;
    resources.directionalShadow = directionalShadow;
    resources.punctualShadow = punctualShadow;
    resources.areaShadow = areaShadow;
    resources.shadowContext = shadowContext;
    resources.environment = environment;
    resources.skyEnvironment = skyEnvironment;
    resources.fullscreen = fullscreen;
    if (deferred) {
        constexpr std::array<const char*, 4> kGBufferNames = {
            "GBuffer Base Color",
            "GBuffer Material",
            "GBuffer Normal",
            "GBuffer Emissive",
        };
        for (std::size_t index = 0; index < resources.gbuffer.size(); ++index) {
            resources.gbuffer[index] = m_renderGraph.importTexture(m_gbufferTextures[index], kGBufferNames[index]);
        }
        resources.gbufferLightmap = m_renderGraph.importTexture(m_gbufferLightmapTexture, "GBuffer Lightmap");
        resources.gbufferShadowMask = m_renderGraph.importTexture(m_gbufferShadowMaskTexture, "GBuffer Shadow Mask");
    }

    const bool decalsRequested = deferred && !scene.decals.empty() &&
                                 m_frameSettings.isEnabled(FrameSettingsField::Decals) &&
                                 m_pipelineSettings.supportDecals;
    const bool decalsAvailable =
        decalsRequested && depth.valid() && depthPyramid.valid() && fullscreen.valid() &&
        ensureDecalTextures(renderWidth, renderHeight) &&
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::GBufferDecals, 0, 0}).valid() &&
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::Decal, 0, 0}).valid() &&
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::DecalClear, 0, 0}).valid();
    if (decalsAvailable) {
        constexpr std::array<const char*, 3> kDBufferNames = {
            "DBuffer Albedo",
            "DBuffer Normal",
            "DBuffer Material",
        };
        for (std::size_t index = 0; index < resources.decal.size(); ++index) {
            resources.decal[index] = m_renderGraph.importTexture(m_decalTextures[index], kDBufferNames[index]);
        }
        if (m_frameIndex == 0) {
            HBG_LOGI("decals: {} static box decals, DBuffer {}x{} (3RT)", scene.decals.size(), renderWidth,
                     renderHeight);
        }
    } else if (decalsRequested) {
        if (!m_decalFallbackLogged) {
            HBG_LOGW("decals requested but unavailable (programs or depth resources missing)");
            m_decalFallbackLogged = true;
        }
        releaseDecalTextures();
    }

    const bool ssaoRequested =
        deferred && m_frameSettings.isEnabled(FrameSettingsField::SSAO) && m_pipelineSettings.supportSSAO;
    const bool ssaoAvailable = ssaoRequested && depthPyramid.valid() && resources.gbuffer[2].valid() &&
                               resources.fullscreen.valid() &&
                               m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSAO, 0, 0}).valid() &&
                               m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSAOBlur, 0, 0}).valid() &&
                               m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSAOUpsample, 0, 0}).valid();
    updateSsaoUniforms(ssaoAvailable);
    const bool ssrRequested = deferred && m_frameSettings.isEnabled(FrameSettingsField::SSR) &&
                              m_pipelineSettings.supportSSR && m_ssrSettings.enabled && m_ssrSettings.intensity > 0.0f;
    const bool ssrAvailable = ssrRequested && color.valid() && depth.valid() && depthPyramid.valid() &&
                              resources.gbuffer[2].valid() && resources.gbuffer[0].valid() &&
                              resources.gbuffer[1].valid() && fullscreen.valid() &&
                              lightListProgram(shader::PassId::DeferredLighting).valid() &&
                              m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSR, 0, 0}).valid() &&
                              m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSRComposite, 0, 0}).valid();
    updateSsrUniforms(ssrAvailable);
    const bool ssgiRequested = deferred && m_frameSettings.isEnabled(FrameSettingsField::SSGI) &&
                               m_pipelineSettings.supportSSGI && m_ssgiSettings.enabled &&
                               m_ssgiSettings.intensity > 0.0f;
    const bool ssgiAvailable = ssgiRequested && color.valid() && depth.valid() && depthPyramid.valid() &&
                               resources.gbuffer[0].valid() && resources.gbuffer[1].valid() &&
                               resources.gbuffer[2].valid() && fullscreen.valid() &&
                               lightListProgram(shader::PassId::DeferredLighting).valid() &&
                               m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSGI, 0, 0}).valid() &&
                               m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSGIDenoise, 0, 0}).valid() &&
                               m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSGIComposite, 0, 0}).valid();
    updateSsgiUniforms(ssgiAvailable);
    m_ssgiTemporalActive = false;
    if (ssgiAvailable) {
        const std::array<uint16_t, 2> resolution =
            ssgiResolution(renderWidth, renderHeight, m_ssgiSettings.halfResolution);
        gfx::TextureDesc ssgiDesc;
        ssgiDesc.width = resolution[0];
        ssgiDesc.height = resolution[1];
        ssgiDesc.format = selectHdrFormat();
        ssgiDesc.renderTarget = true;
        ssgiDesc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
        ssgiDesc.name = "ssgi.raw";
        resources.ssgiRaw = m_renderGraph.createTexture(ssgiDesc, "SSGI Trace");
        gfx::TextureDesc denoiseDesc = ssgiDesc;
        denoiseDesc.name = "ssgi.denoise";
        resources.ssgi = m_renderGraph.createTexture(denoiseDesc, "SSGI Denoise");

        if (m_ssgiSettings.temporalAccumulation && resources.motionVector.valid() &&
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSGITemporal, 0, 0}).valid()) {
            m_ssgiTemporalActive = ensureSsgiHistory(resolution[0], resolution[1]);
        }
        if (!m_ssgiTemporalActive) {
            m_ssgiHistoryValid = false;
        } else if (m_frameIndex == 0) {
            HBG_LOGI("ssgi: temporal enabled, history={}x{}", resolution[0], resolution[1]);
        }
        if (m_frameIndex == 0) {
            HBG_LOGI("ssgi: trace {}x{}, rays={}, steps={}, maxDistance={}, falloff={}, thickness={}", resolution[0],
                     resolution[1], m_ssgiSettings.rayCount, m_ssgiSettings.maxSteps, m_ssgiSettings.maxDistance,
                     m_ssgiSettings.falloff, m_ssgiSettings.thickness);
        }
    } else {
        m_ssgiHistoryValid = false;
    }
    m_ssrTemporalActive = false;
    if (ssrAvailable && m_ssrSettings.temporalAccumulation && resources.motionVector.valid() &&
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSRTemporal, 0, 0}).valid()) {
        m_ssrTemporalActive = ensureSsrHistory(renderWidth, renderHeight);
    }
    if (!m_ssrTemporalActive) {
        m_ssrHistoryValid = false;
    } else if (m_frameIndex == 0) {
        HBG_LOGI("ssr: temporal enabled, weight={}, history={}x{}", m_ssrSettings.temporalWeight, m_ssrHistoryWidth,
                 m_ssrHistoryHeight);
    }
    if (ssrAvailable) {
        gfx::TextureDesc ssrDesc;
        ssrDesc.width = renderWidth;
        ssrDesc.height = renderHeight;
        ssrDesc.format = m_ssrTemporalActive ? gfx::TextureFormat::RGBA16F : selectHdrFormat();
        ssrDesc.renderTarget = true;
        ssrDesc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
        ssrDesc.name = "ssr.trace";
        resources.ssr = m_renderGraph.createTexture(ssrDesc, "SSR Trace");
        if (m_frameIndex == 0) {
            HBG_LOGI("ssr: {}x{}, steps={}, maxDistance={}, thickness={}, roughnessFade={}, edgeFade={}, "
                     "format={}",
                     renderWidth, renderHeight, m_ssrSettings.maxSteps, m_ssrSettings.maxDistance,
                     m_ssrSettings.thickness, m_ssrSettings.roughnessFade, m_ssrSettings.edgeFade,
                     gfx::textureFormatName(ssrDesc.format));
        }
    }
    m_ssaoTemporalActive = false;
    if (ssaoAvailable) {
        const std::array<uint16_t, 2> resolution =
            ssaoResolution(renderWidth, renderHeight, m_ssaoSettings.halfResolution);
        const gfx::TextureFormat format = selectSsaoFormat();

        const bool ssaoTemporalRequested =
            m_ssaoSettings.temporalAccumulation && resources.motionVector.valid() &&
            m_shaderLibrary.program(shader::ProgramKey{shader::PassId::SSAOTemporal, 0, 0}).valid();
        if (ssaoTemporalRequested) {
            if (ensureSsaoHistory(resolution[0], resolution[1])) {
                m_ssaoTemporalActive = true;
            } else if (!m_ssaoTemporalFallbackLogged) {
                HBG_LOGW("ssao: temporal history is unavailable; falling back to spatial SSAO");
                m_ssaoTemporalFallbackLogged = true;
            }
        }

        gfx::TextureDesc rawDesc;
        rawDesc.width = resolution[0];
        rawDesc.height = resolution[1];
        rawDesc.format = format;
        rawDesc.renderTarget = true;
        rawDesc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
        rawDesc.name = "ssao.raw";
        resources.ssaoRaw = m_renderGraph.createTexture(rawDesc, "SSAO Raw");

        gfx::TextureDesc blurDesc = rawDesc;
        blurDesc.name = "ssao.blur";
        resources.ssaoBlur = m_renderGraph.createTexture(blurDesc, "SSAO Blur");

        gfx::TextureDesc fullDesc;
        fullDesc.width = renderWidth;
        fullDesc.height = renderHeight;
        fullDesc.format = format;
        fullDesc.renderTarget = true;
        fullDesc.flags = BGFX_SAMPLER_UVW_CLAMP | BGFX_SAMPLER_POINT;
        fullDesc.name = "ssao.full";
        resources.ssao = m_renderGraph.createTexture(fullDesc, "SSAO");
        if (m_frameIndex == 0) {
            HBG_LOGI("ssao: trace {}x{}, upsample {}x{}, steps={}, radius={}, intensity={}, temporal={}", resolution[0],
                     resolution[1], renderWidth, renderHeight, m_ssaoSettings.stepCount, m_ssaoSettings.radius,
                     m_ssaoSettings.intensity, m_ssaoTemporalActive ? "true" : "false");
        }
    }
    if (!m_ssaoTemporalActive) {
        m_ssaoHistoryValid = false;
    }

    DebugDisplayMode debugMode = m_debugDisplayMode;
    const auto hasProgram = [this](shader::PassId pass) {
        return m_shaderLibrary.program(shader::ProgramKey{pass, 0, 0}).valid();
    };
    switch (debugMode) {
    case DebugDisplayMode::LightData:
        if (!hasProgram(shader::PassId::DebugLightData)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::Normal:
        if ((!normal.valid() && !(deferred && resources.gbuffer[2].valid())) ||
            !hasProgram(shader::PassId::DebugNormal)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::MotionVectors:
        if (!motionVector.valid() || !hasProgram(shader::PassId::DebugMotionVectors)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::Depth:
        if (!depth.valid() || !hasProgram(shader::PassId::DebugDepth)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::DepthPyramid:
        if (!depthPyramid.valid() || !hasProgram(shader::PassId::DebugDepthPyramid)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::HiZ:
        if (!m_hiZDebugValid || !m_hiZDebugTexture.valid() || !hasProgram(shader::PassId::DebugDepth)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::LightCluster: {
        const bool listAvailable = m_gpuLightListBufferActive ? resources.lightFptlBuffer.valid() : lightList.valid();
        const bool clusterAvailable =
            m_gpuLightListBufferActive ? resources.lightClusterBuffer.valid() : m_clusterTexture.valid();
        if (!depth.valid() || !lightListProgram(shader::PassId::DebugLightCluster).valid() ||
            (m_debugLightClusterSlice == -2
                 ? !listAvailable
                 : (!m_lightClusterEnabled || !clusterAvailable || m_clusterUniforms.depthParams.w <= 0.5f))) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    }
    case DebugDisplayMode::ShadowAtlasDirectional:
        if (!shadowsActive() || !directionalShadow.valid() || m_shadowManager.directionalRequestCount() == 0 ||
            !hasProgram(shader::PassId::DebugShadowAtlas)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::ShadowAtlasPunctual:
        if (!shadowsActive() || !punctualShadow.valid() || m_shadowManager.punctualRequestCount() == 0 ||
            !hasProgram(shader::PassId::DebugShadowAtlas)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::ShadowCascade:
        if (!shadowsActive() || !directionalShadow.valid() || !resources.shadowContext.valid() ||
            m_shadowManager.directionalRequestCount() == 0 ||
            (!normal.valid() && !(deferred && resources.gbuffer[2].valid())) ||
            !hasProgram(shader::PassId::DebugShadowCascade)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::ShadowFilter:
        if (!shadowsActive() || !directionalShadow.valid() || !resources.shadowContext.valid() ||
            m_shadowManager.directionalRequestCount() == 0 ||
            (!normal.valid() && !(deferred && resources.gbuffer[2].valid())) ||
            !hasProgram(shader::PassId::DebugShadowFilter)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::Albedo:
    case DebugDisplayMode::Roughness:
        if (deferred) {
            if (!std::all_of(resources.gbuffer.begin(), resources.gbuffer.end(),
                             [](RenderGraphTextureHandle texture) { return texture.valid(); }) ||
                !resources.depth.valid() || !resources.fullscreen.valid() ||
                !hasProgram(shader::PassId::DebugGBuffer) || !hasProgram(shader::PassId::DebugColor)) {
                debugMode = DebugDisplayMode::None;
            }
        } else if (!m_depthPrepassActive || m_opaqueDrawList.empty() ||
                   !hasProgram(debugMode == DebugDisplayMode::Albedo ? shader::PassId::DebugAlbedo
                                                                     : shader::PassId::DebugRoughness) ||
                   !hasProgram(shader::PassId::DebugColor)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::Metallic:
    case DebugDisplayMode::AmbientOcclusion:
    case DebugDisplayMode::Emissive:
        if (!deferred ||
            !std::all_of(resources.gbuffer.begin(), resources.gbuffer.end(),
                         [](RenderGraphTextureHandle texture) { return texture.valid(); }) ||
            !resources.depth.valid() || !resources.fullscreen.valid() || !hasProgram(shader::PassId::DebugGBuffer) ||
            !hasProgram(shader::PassId::DebugColor)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::SSAO:
        if (!resources.ssao.valid() || !hasProgram(shader::PassId::DebugSSAO)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::SSAORaw:
        if (!resources.ssaoRaw.valid() || !hasProgram(shader::PassId::DebugSSAO)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::SSAOHistory:
        if (!m_ssaoTemporalActive || m_ssaoHistoryFrame == 0 || !hasProgram(shader::PassId::DebugSSAO)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::SSR:
        if (!resources.ssr.valid() || !hasProgram(shader::PassId::DebugSSR)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::SSRRaw:
        if (!resources.ssr.valid() || !hasProgram(shader::PassId::DebugSSR)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::SSRHistory:
        if (!m_ssrTemporalActive || m_ssrHistoryFrame == 0 || !hasProgram(shader::PassId::DebugSSR)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::SSGI:
        if (!resources.ssgi.valid() || !resources.depthPyramid.valid() || !resources.gbuffer[2].valid() ||
            !hasProgram(shader::PassId::DebugSSGI)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::SSGIRaw:
        if (!resources.ssgiRaw.valid() || !hasProgram(shader::PassId::DebugSSGIRaw)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::SSGIHistory:
        if (!m_ssgiTemporalActive || m_ssgiHistoryFrame == 0 || !hasProgram(shader::PassId::DebugSSGIRaw)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::Decals:
        if (!resources.decal[0].valid() || !hasProgram(shader::PassId::DebugDecals)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::Exposure:
        if (!m_postProcessChain.exposureTexture().valid() || !m_postProcessChain.histogramTexture().valid() ||
            !hasProgram(shader::PassId::DebugExposure)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::Bloom:
        if (!hasProgram(shader::PassId::DebugBloom)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::TaaHistory:
        if (!hasProgram(shader::PassId::DebugTaaHistory)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::Dof:
        if (!hasProgram(shader::PassId::DebugDofCoc)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::Fxaa:
        if (!hasProgram(shader::PassId::DebugFxaa)) {
            debugMode = DebugDisplayMode::None;
        }
        break;
    case DebugDisplayMode::None:
        break;
    }

    m_deferredActive = deferred;
    const bool materialDebug = !deferred && isMaterialDebug(debugMode);
    if (debugMode == DebugDisplayMode::ShadowAtlasDirectional) {
        addShadowAtlasClearPass(m_renderGraph, directionalShadow, m_shadowManager.directionalAtlasSize());
    } else if (debugMode == DebugDisplayMode::ShadowAtlasPunctual) {
        addShadowAtlasClearPass(m_renderGraph, punctualShadow, m_shadowManager.punctualAtlasSize());
    }
    if (!m_shadowGpuEcsMode) {
        addGpuShadowCullPass(m_renderGraph, resources);
    }
    addEcsGpuCompactionPass(m_renderGraph, resources);
    addEcsIndirectArgsPass(m_renderGraph, resources);
    addShadowPass(m_renderGraph, resources, directionalShadow, punctualShadow, areaShadow, scene);
    addClearPass(m_renderGraph, color, depth, materialDebug || (deferred && isGbufferDebug(debugMode)));
    addPrepassPass(m_renderGraph, normal, depth, scene, deferred);
    addDepthPyramidPasses(m_renderGraph, depth, depthPyramid);
    addObjectsMotionVectorsPass(m_renderGraph, motionVector, depth, scene);
    addCameraMotionVectorsPass(m_renderGraph, motionVector, depth, depthPyramid);
    addGpuLightListPasses(m_renderGraph, resources);
    if (deferred) {
        recordDeferredFrame(m_renderGraph, resources, scene, debugMode, materialDebug);
    } else {
        recordForwardFrame(m_renderGraph, resources, scene, debugMode, materialDebug);
    }
    addExternalVfxPass(m_renderGraph, resources);
    addExternalVideoPass(m_renderGraph, resources);
    addExternalDynamicMeshPass(m_renderGraph, resources);
    addExternalTerrainSplatPass(m_renderGraph, resources);
    addHiZPasses(m_renderGraph, depth, renderWidth, renderHeight);
    addPickingPass(m_renderGraph, depth, renderWidth, renderHeight);
    addSelectionOutlinePass(m_renderGraph, color, depth, renderWidth, renderHeight);
    if ((debugMode == DebugDisplayMode::SSAOHistory && !resources.ssaoHistoryPrevious.valid()) ||
        (debugMode == DebugDisplayMode::SSRHistory && !resources.ssrHistoryPrevious.valid()) ||
        (debugMode == DebugDisplayMode::SSGIHistory && !resources.ssgiHistoryPrevious.valid()) ||
        (debugMode == DebugDisplayMode::SSRRaw && !resources.ssrRaw.valid()) ||
        (debugMode == DebugDisplayMode::SSGIRaw && !resources.ssgiRaw.valid())) {
        debugMode = DebugDisplayMode::None;
    }

    RenderGraphTextureHandle fogColor;
    const bool fogRequested =
        m_volumetricFogSettings.active() && m_frameSettings.isEnabled(FrameSettingsField::AtmosphericScattering) &&
        m_frameSettings.isEnabled(FrameSettingsField::Volumetrics) && m_pipelineSettings.supportVolumetrics;
    const bool fogAvailable =
        fogRequested && debugMode == DebugDisplayMode::None && color.valid() && depth.valid() &&
        resources.fullscreen.valid() && lightListProgram(shader::PassId::VolumetricFog).valid() &&
        m_shaderLibrary.program(shader::ProgramKey{shader::PassId::VolumetricFogComposite, 0, 0}).valid();
    m_volumetricFogActive = fogAvailable;
    m_volumetricFogSteps = fogAvailable ? m_volumetricFogSettings.stepCount : 0;
    if (fogAvailable) {
        fogColor = addVolumetricFogPass(m_renderGraph, resources, color, scene);
        m_volumetricFogActive = fogColor.valid();
        m_volumetricFogSteps = fogColor.valid() ? m_volumetricFogSettings.stepCount : 0;
        if (!fogColor.valid() && !m_volumetricFogLogged) {
            HBG_LOGW("volumetric fog: pass was not recorded");
            m_volumetricFogLogged = true;
        }
    } else if (fogRequested && debugMode == DebugDisplayMode::None && !m_volumetricFogLogged) {
        HBG_LOGW("volumetric fog: shader unavailable; skipping fog");
        m_volumetricFogLogged = true;
    }
    if (!fogColor.valid()) {
        m_volumetricFogWidth = 0;
        m_volumetricFogHeight = 0;
        m_volumetricFogTemporalActive = false;
        m_volumetricFogPunctualLights = 0;
        m_volumetricFogLocalVolumes = 0;
        m_volumetricFogLocalMasks = 0;
        m_fogHistoryValid = false;
    }
    const RenderGraphTextureHandle postProcessSource = fogColor.valid() ? fogColor : color;

    const auto postProcessStart = std::chrono::steady_clock::now();
    bool postProcessRecorded = false;
    RenderGraphTextureHandle presentationColor = postProcessSource;
    PostProcessOutput postProcessOutput{};
    if (debugMode == DebugDisplayMode::None || debugMode == DebugDisplayMode::Exposure ||
        debugMode == DebugDisplayMode::ColorGrading || debugMode == DebugDisplayMode::Bloom ||
        debugMode == DebugDisplayMode::TaaHistory || debugMode == DebugDisplayMode::Dof ||
        debugMode == DebugDisplayMode::Fxaa) {
        PostProcessInputs postProcessInputs;
        postProcessInputs.color = postProcessSource;
        postProcessInputs.fullscreen = resources.fullscreen;
        postProcessInputs.depth = depth;
        postProcessInputs.depthPyramid = depthPyramid;
        postProcessInputs.motionVectors = motionVector;
        postProcessInputs.normal = normal;
        postProcessInputs.stencil = depth;
        postProcessInputs.renderWidth = renderWidth;
        postProcessInputs.renderHeight = renderHeight;
        postProcessInputs.targetWidth = width;
        postProcessInputs.targetHeight = height;
        postProcessInputs.renderScale = m_renderScale;
        postProcessInputs.deltaSeconds = deltaTime;
        postProcessInputs.frameIndex = m_frameIndex;
        postProcessInputs.historyValid = m_viewState.historyValid();
        postProcessInputs.forceColorGradingLut = debugMode == DebugDisplayMode::ColorGrading;
        postProcessInputs.forceBloom = debugMode == DebugDisplayMode::Bloom;
        postProcessInputs.forceDof = debugMode == DebugDisplayMode::Dof;
        postProcessInputs.dofCocOnly = debugMode == DebugDisplayMode::Dof;
        postProcessOutput = m_postProcessChain.record(m_renderGraph, postProcessInputs);
        presentationColor = postProcessOutput.color;
        postProcessRecorded = true;
    }
    if (debugMode == DebugDisplayMode::Exposure && !m_postProcessChain.exposureActive()) {
        HBG_LOGW("exposure debug view requires Automatic or Histogram exposure");
        debugMode = DebugDisplayMode::None;
    }
    if (debugMode == DebugDisplayMode::ColorGrading && !m_postProcessChain.colorGradingLutTexture().valid()) {
        HBG_LOGW("color grading debug view requires an active color grading path");
        debugMode = DebugDisplayMode::None;
    }
    if (debugMode == DebugDisplayMode::Bloom && !postProcessOutput.bloomActive) {
        HBG_LOGW("bloom debug view requires bloom support and a renderable frame");
        debugMode = DebugDisplayMode::None;
    }
    if (debugMode == DebugDisplayMode::TaaHistory && !postProcessOutput.taaActive) {
        HBG_LOGW("TAA history debug view requires --aa=taa/--taa and a renderable frame");
        debugMode = DebugDisplayMode::None;
    }
    if (debugMode == DebugDisplayMode::Dof && !postProcessOutput.dofActive) {
        HBG_LOGW("DOF debug view requires a renderable frame with depth");
        debugMode = DebugDisplayMode::None;
    }
    if (debugMode == DebugDisplayMode::Fxaa && !postProcessOutput.fxaaActive) {
        HBG_LOGW("FXAA debug view requires --aa=fxaa/--fxaa and a renderable frame");
        debugMode = DebugDisplayMode::None;
    }

    addExternalDebugPass(m_renderGraph, resources, presentationColor);
    if (debugMode == DebugDisplayMode::None && postProcessOutput.usedUber) {
        if (!m_postProcessChain.addFinalPass(m_renderGraph, presentationColor, resources.fullscreen, width, height,
                                             m_backbufferTarget)) {
            HBG_LOGE("forward renderer: failed to add the Uber final pass");
        }
    } else {
        addPresentationPass(m_renderGraph, resources, presentationColor, debugMode, postProcessOutput.bloom,
                            postProcessOutput.taaHistory, postProcessOutput.dofCoc);
    }

    const bool postProcessWork = postProcessOutput.effectsActive || m_postProcessChain.exposureActive() ||
                                 postProcessOutput.usedUber || postProcessOutput.bloomActive ||
                                 postProcessOutput.taaActive || postProcessOutput.dofActive ||
                                 postProcessOutput.motionBlurActive || postProcessOutput.fxaaActive;
    if (postProcessRecorded && postProcessWork) {
        const auto postProcessEnd = std::chrono::steady_clock::now();
        m_postProcessWallTotalMs +=
            std::chrono::duration<double, std::milli>(postProcessEnd - postProcessStart).count();
        ++m_postProcessWallFrames;
    }

    gfx::Encoder encoder(*m_resources);
    bool graphExecuted = false;
    if (!m_renderGraph.execute(encoder, *m_resources)) {
        HBG_LOGE("forward renderer: render graph execution failed: {}", m_renderGraph.lastError());
    } else {
        graphExecuted = true;
        if (m_frameIndex == 0 || (m_postProcessChain.taaActive() && m_frameIndex == 1)) {
            const RenderGraphDiagnostics& diagnostics = m_renderGraph.diagnostics();
            HBG_LOGI("render graph: {} recorded, {} live, {} culled; transient textures={}, pooled={}, framebuffers={}",
                     diagnostics.recordedPasses, diagnostics.livePasses, diagnostics.culledPasses,
                     diagnostics.transientTextures, diagnostics.pooledTextures, diagnostics.framebuffers);
            HBG_LOGI("gpu light list: requested={} active={} fallback={} passes={} cpu_ms={:.3f} bounds={}x{} "
                     "bigTile={}x{} fptl={}x{}",
                     m_gpuLightListEnabled ? "true" : "false", m_gpuLightListActive ? "true" : "false",
                     m_gpuLightListEnabled && !m_gpuLightListActive ? "true" : "false", m_gpuLightListPasses,
                     m_lightListCpuMs, kMaxGpuLights * 2u, 1,
                     LightListBuilder::bigTileTextureWidthFor(renderWidth, m_lightListTextureCapacity),
                     LightListBuilder::bigTileTextureHeightFor(renderHeight),
                     LightListBuilder::textureWidthFor(renderWidth, m_lightListTextureCapacity),
                     LightListBuilder::textureHeightFor(renderHeight));
            HBG_LOGI("postprocess diagnostics: active={} compute={} history={} passes={} profile='{}' exposure={} "
                     "exposure_active={} exposure_applied={} exposure_history={} taa_active={} taa_history={} "
                     "taa_frames={} dof_active={} dof_coc={}x{} dof_taps={} fxaa_active={} "
                     "ssao_temporal={} ssao_history={} ssao_frames={} ssr_temporal={} ssr_history={} "
                     "ssr_frames={} ssgi_temporal={} ssgi_history={} ssgi_frames={}",
                     (m_postProcessChain.effectsActive() || m_postProcessChain.exposureActive()) ? "true" : "false",
                     m_postProcessChain.computeSupported() ? "true" : "false",
                     m_postProcessChain.historyValid() ? "true" : "false", m_postProcessChain.postProcessPassCount(),
                     m_postProcessChain.profile().name.c_str(), exposureModeName(m_postProcessSettings.exposureMode),
                     m_postProcessChain.exposureActive() ? "true" : "false",
                     m_postProcessChain.exposureApplied() ? "true" : "false",
                     m_postProcessChain.exposureHistoryValid() ? "true" : "false",
                     m_postProcessChain.taaActive() ? "true" : "false",
                     m_postProcessChain.taaHistoryValid() ? "true" : "false", m_postProcessChain.taaHistoryFrameCount(),
                     m_postProcessChain.dofActive() ? "true" : "false", m_postProcessChain.dofCocWidth(),
                     m_postProcessChain.dofCocHeight(), m_postProcessChain.dofTapCount(),
                     m_postProcessChain.fxaaActive() ? "true" : "false", m_ssaoTemporalActive ? "true" : "false",
                     m_ssaoHistoryValid ? "true" : "false", m_ssaoHistoryFrame, m_ssrTemporalActive ? "true" : "false",
                     m_ssrHistoryValid ? "true" : "false", m_ssrHistoryFrame, m_ssgiTemporalActive ? "true" : "false",
                     m_ssgiHistoryValid ? "true" : "false", m_ssgiHistoryFrame);
            if (deferred) {
                const char* separator = "";
                std::string order;
                for (const std::string& name : m_renderGraph.passNames()) {
                    order += separator;
                    order += name;
                    separator = " -> ";
                }
                HBG_LOGI("deferred pass order: {}", order);
                HBG_LOGI(
                    "deferred diagnostics: GBuffer MRT=4 + lightmap, depth={}, stencil={}, color={}; SSAO={} SSR={} "
                    "SSGI={} Decals={} Probes={} ({} selected/{} loaded); live passes={}, culled={}",
                    gfx::textureFormatName(selectDepthFormat()),
                    selectDepthFormat() == gfx::TextureFormat::D24S8 ? "true" : "false",
                    gfx::textureFormatName(selectHdrFormat()),
                    m_frameSettings.isEnabled(FrameSettingsField::SSAO) && m_pipelineSettings.supportSSAO,
                    m_frameSettings.isEnabled(FrameSettingsField::SSR) && m_pipelineSettings.supportSSR,
                    m_frameSettings.isEnabled(FrameSettingsField::SSGI) && m_pipelineSettings.supportSSGI,
                    m_frameSettings.isEnabled(FrameSettingsField::Decals) && m_pipelineSettings.supportDecals,
                    m_frameSettings.isEnabled(FrameSettingsField::ReflectionProbe), m_probeManager.selectedCount(),
                    m_probeManager.loadedCount(), diagnostics.livePasses, diagnostics.culledPasses);
            }
        }
    }

    if (graphExecuted) {
        renderProbeCaptureFaces(encoder, scene);
        submitClusterStatsReadback();
        submitDeformedBoundsReadback();
        submitHiZReadback();
        submitPickReadback();
    }
    m_postProcessChain.endFrame();
    ++m_frameIndex;
}

void ForwardRenderer::shutdown(gfx::ResourceManager& resources) {
    m_valid = false;
    m_volumetricFogActive = false;
    m_volumetricFogSteps = 0;
    m_volumetricFogWidth = 0;
    m_volumetricFogHeight = 0;
    m_volumetricFogTemporalActive = false;
    m_volumetricFogPunctualLights = 0;
    m_volumetricFogLocalVolumes = 0;
    m_volumetricFogLocalMasks = 0;
    releaseVolumetricFogHistory();
    releaseLocalFogMaskTextures(resources);
    m_renderGraph.shutdown(resources);
    m_postProcessChain.shutdown(resources);
    releaseGBufferTextures();
    releaseDecalTextures();
    releaseHiZReadbackTexture();
    releasePickReadbackTexture();
    if (m_ecsDrawSource != nullptr) {
        m_ecsDrawSource->clearOcclusionData();
    }
    releaseEcsIndirectBuffers();
    releaseShadowGpuBuffers();
    releaseProbeCaptureShadowResources();
    m_forwardShadowManagerOverride = nullptr;
    m_shaderLibrary.shutdown(resources);
    m_materialSystem.shutdown(resources);
    m_shadowManager.shutdown(resources);
    m_skyManager.shutdown(resources);
    releaseProbeCaptureResources();
    m_probeCapture = {};
    m_probeManager.shutdown(resources);
    m_apvGpu.shutdown(resources);
    m_apvUniforms = {};
    m_apvGpuBuilt = false;
    m_apvGpuActive = false;
    m_apvLastUpdateMs = 0.0;
    m_apvRevision = std::numeric_limits<std::uint64_t>::max();
    m_probeGpuAtlasSupported = false;

    if (m_environmentFallback.valid()) {
        resources.destroyTexture(m_environmentFallback);
        m_environmentFallback = {};
    }
    if (m_environmentSampler.valid()) {
        resources.destroyUniform(m_environmentSampler);
        m_environmentSampler = {};
    }
    std::unordered_set<gfx::TextureHandle, HandleHash> releasedTextures;
    for (const gfx::TextureHandle texture : m_lightmapTextures) {
        if (texture.valid() && releasedTextures.insert(texture).second) {
            resources.destroyTexture(texture);
        }
    }
    clearLightmapTextureCache(resources);
    clearLightmapAtlasCache(resources);
    m_lightmapAtlasUploads.clear();
    m_lightmapAtlasDeferredUploads = 0;
    m_lightmapTextures.clear();
    m_lightmapSetLayouts.clear();
    m_lightmapSetHashes.clear();
    m_lightmapSetLayerHashes.clear();
    m_lightmapAtlases.clear();
    m_lightmapAtlasEnabled = false;
    m_lightmapAtlasUpdates = 0;
    m_lightmapAtlasUpdatedLayers = 0;
    m_lightmapAtlasSkippedLayers = 0;
    m_lightmapAtlasCacheBytes = 0;
    m_lightmapAtlasCacheHits = 0;
    m_lightmapAtlasCacheEvictions = 0;
    m_lightmapAtlasCacheTrimPending = false;
    m_lightmapActiveSetMask.clear();
    m_lightmapResidentSetMask.clear();
    m_lightmapLastActiveFrame.clear();
    m_lightmapTextureCreates = 0;
    m_lightmapResidentIncrementalUploads = 0;
    m_lightmapResidentRestoreStalled = false;
    m_lightmapResidentBytes = 0;
    m_lightmapResidentPendingBytes = 0;
    m_lightmapTextureUpdates = 0;
    m_lightmapTextureReuses = 0;
    m_lightmapTextureAliases = 0;
    m_lightmapTextureReleases = 0;
    m_lightmapTextureCacheHits = 0;
    m_lightmapTextureCacheEvictions = 0;
    m_lightmapTextureCacheBytes = 0;
    m_lightmapTextureCacheTrimPending = false;
    m_lightmapHashComputes = 0;
    m_lightmapHashReuses = 0;
    m_lightmapPackComputes = 0;
    m_lightmapPackReuses = 0;
    m_lightmapUploadZeroCopy = 0;
    m_lightmapUploadCopied = 0;
    m_lightmapUploadLayers = 0;
    m_lightmapUploadSkippedLayers = 0;
    if (m_lightmapFallback.valid()) {
        resources.destroyTexture(m_lightmapFallback);
        m_lightmapFallback = {};
    }
    if (m_lightmapSampler.valid()) {
        resources.destroyUniform(m_lightmapSampler);
        m_lightmapSampler = {};
    }
    for (gfx::UniformHandle& sampler : m_lightmapSetSamplers) {
        if (sampler.valid()) {
            resources.destroyUniform(sampler);
            sampler = {};
        }
    }
    if (m_gbufferLightmapSampler.valid()) {
        resources.destroyUniform(m_gbufferLightmapSampler);
        m_gbufferLightmapSampler = {};
    }
    m_lightmapRevision = 0;
    m_lightmapActiveSetMask.clear();
    m_lightmapResidentSetMask.clear();
    m_lightmapLastActiveFrame.clear();
    m_lightmapResidencyDirty = true;
    if (m_probeArraySampler.valid()) {
        resources.destroyUniform(m_probeArraySampler);
        m_probeArraySampler = {};
    }
    for (gfx::UniformHandle& sampler : m_probeCaptureSamplers) {
        if (sampler.valid()) {
            resources.destroyUniform(sampler);
            sampler = {};
        }
    }
    if (m_probeMipParams.valid()) {
        resources.destroyUniform(m_probeMipParams);
        m_probeMipParams = {};
    }
    if (m_probeConvolveParams.valid()) {
        resources.destroyUniform(m_probeConvolveParams);
        m_probeConvolveParams = {};
    }
    if (m_probeConvolveParams2.valid()) {
        resources.destroyUniform(m_probeConvolveParams2);
        m_probeConvolveParams2 = {};
    }
    if (m_cookieAtlasSampler.valid()) {
        resources.destroyUniform(m_cookieAtlasSampler);
        m_cookieAtlasSampler = {};
    }
    if (m_instancePropertyTextureSampler.valid()) {
        resources.destroyUniform(m_instancePropertyTextureSampler);
        m_instancePropertyTextureSampler = {};
    }
    if (m_instancePropertyTextureParams.valid()) {
        resources.destroyUniform(m_instancePropertyTextureParams);
        m_instancePropertyTextureParams = {};
    }
    if (m_probeArrayFallback.valid()) {
        resources.destroyTexture(m_probeArrayFallback);
        m_probeArrayFallback = {};
    }
    if (m_cookieAtlasTexture.valid()) {
        resources.destroyTexture(m_cookieAtlasTexture);
        m_cookieAtlasTexture = {};
    }
    m_cookieAtlasUploaded = false;
    if (m_cookieAtlasFallback.valid()) {
        resources.destroyTexture(m_cookieAtlasFallback);
        m_cookieAtlasFallback = {};
    }
    releaseSsaoHistory();
    releaseSsrHistory();
    releaseSsgiHistory();
    if (m_ssaoFallback.valid()) {
        resources.destroyTexture(m_ssaoFallback);
        m_ssaoFallback = {};
    }
    if (m_contactShadowFallback.valid()) {
        resources.destroyTexture(m_contactShadowFallback);
        m_contactShadowFallback = {};
    }
    if (m_ssaoSampler.valid()) {
        resources.destroyUniform(m_ssaoSampler);
        m_ssaoSampler = {};
    }
    if (m_contactShadowSampler.valid()) {
        resources.destroyUniform(m_contactShadowSampler);
        m_contactShadowSampler = {};
    }
    if (m_skinMatrices.valid()) {
        resources.destroyUniform(m_skinMatrices);
        m_skinMatrices = {};
    }
    if (m_skinPrevMatrices.valid()) {
        resources.destroyUniform(m_skinPrevMatrices);
        m_skinPrevMatrices = {};
    }
    if (m_deformParams.valid()) {
        resources.destroyUniform(m_deformParams);
        m_deformParams = {};
    }
    if (m_deformOffsets.valid()) {
        resources.destroyUniform(m_deformOffsets);
        m_deformOffsets = {};
    }
    if (m_morphParams.valid()) {
        resources.destroyUniform(m_morphParams);
        m_morphParams = {};
    }
    if (m_deformDrawParams.valid()) {
        resources.destroyUniform(m_deformDrawParams);
        m_deformDrawParams = {};
    }
    if (m_deformBoundsParams.valid()) {
        resources.destroyUniform(m_deformBoundsParams);
        m_deformBoundsParams = {};
    }
    releaseDeformedBoundsBuffers();
    m_deformationBuffers.shutdown(resources);
    m_skinComputeActive = false;
    m_skinComputeDispatches = 0;
    m_gpuDeformedBoundsActive = false;
    m_deformBoundsReadbacks = 0;
    if (m_ssaoInputSampler.valid()) {
        resources.destroyUniform(m_ssaoInputSampler);
        m_ssaoInputSampler = {};
    }
    if (m_ssaoHistorySampler.valid()) {
        resources.destroyUniform(m_ssaoHistorySampler);
        m_ssaoHistorySampler = {};
    }
    if (m_ssrSampler.valid()) {
        resources.destroyUniform(m_ssrSampler);
        m_ssrSampler = {};
    }
    if (m_ssrHistorySampler.valid()) {
        resources.destroyUniform(m_ssrHistorySampler);
        m_ssrHistorySampler = {};
    }
    if (m_ssgiSampler.valid()) {
        resources.destroyUniform(m_ssgiSampler);
        m_ssgiSampler = {};
    }
    if (m_ssgiRawSampler.valid()) {
        resources.destroyUniform(m_ssgiRawSampler);
        m_ssgiRawSampler = {};
    }
    if (m_ssgiHistorySampler.valid()) {
        resources.destroyUniform(m_ssgiHistorySampler);
        m_ssgiHistorySampler = {};
    }
    if (m_ssgiHistoryDepthSampler.valid()) {
        resources.destroyUniform(m_ssgiHistoryDepthSampler);
        m_ssgiHistoryDepthSampler = {};
    }
    if (m_ssgiHistoryNormalSampler.valid()) {
        resources.destroyUniform(m_ssgiHistoryNormalSampler);
        m_ssgiHistoryNormalSampler = {};
    }
    if (m_lightDataTexture.valid()) {
        resources.destroyTexture(m_lightDataTexture);
        m_lightDataTexture = {};
    }
    if (m_lightDataSampler.valid()) {
        resources.destroyUniform(m_lightDataSampler);
        m_lightDataSampler = {};
    }
    releaseLightListTexture();
    releaseLightBigTileTexture();
    releaseClusterLightListTextures();
    releaseClusterStatsReadbackTexture();
    releaseLightListBuffers();
    m_clusterStatsReadbackPending = false;
    m_clusterStatsReadbackRequested = false;
    m_clusterStatsReadbackFrame = 0;
    m_clusterStatsReferenceValid = false;
    if (m_lightScreenBoundsTexture.valid()) {
        resources.destroyTexture(m_lightScreenBoundsTexture);
        m_lightScreenBoundsTexture = {};
    }
    if (m_lightViewRowsTexture.valid()) {
        resources.destroyTexture(m_lightViewRowsTexture);
        m_lightViewRowsTexture = {};
    }
    if (m_lightListSampler.valid()) {
        resources.destroyUniform(m_lightListSampler);
        m_lightListSampler = {};
    }
    if (m_lightScreenBoundsSampler.valid()) {
        resources.destroyUniform(m_lightScreenBoundsSampler);
        m_lightScreenBoundsSampler = {};
    }
    if (m_lightBigTileSampler.valid()) {
        resources.destroyUniform(m_lightBigTileSampler);
        m_lightBigTileSampler = {};
    }
    if (m_lightViewRowsSampler.valid()) {
        resources.destroyUniform(m_lightViewRowsSampler);
        m_lightViewRowsSampler = {};
    }
    if (m_shadowCullParamsUniform.valid()) {
        resources.destroyUniform(m_shadowCullParamsUniform);
        m_shadowCullParamsUniform = {};
    }
    if (m_shadowSampler.valid()) {
        resources.destroyUniform(m_shadowSampler);
        m_shadowSampler = {};
    }
    if (m_shadowPunctualSampler.valid()) {
        resources.destroyUniform(m_shadowPunctualSampler);
        m_shadowPunctualSampler = {};
    }
    if (m_shadowPointSampler.valid()) {
        resources.destroyUniform(m_shadowPointSampler);
        m_shadowPointSampler = {};
    }
    if (m_shadowPointPunctualSampler.valid()) {
        resources.destroyUniform(m_shadowPointPunctualSampler);
        m_shadowPointPunctualSampler = {};
    }
    if (m_depthSourceSampler.valid()) {
        resources.destroyUniform(m_depthSourceSampler);
        m_depthSourceSampler = {};
    }
    for (gfx::UniformHandle& sampler : m_spriteSecondarySamplers) {
        if (sampler.valid()) {
            resources.destroyUniform(sampler);
            sampler = {};
        }
    }
    for (gfx::UniformHandle* uniform : {&m_planarColorUniform, &m_planarParamsUniform, &m_planarPointUniform,
                                        &m_planarPositionUniform, &m_planarNormalParamsUniform,
                                        &m_planarNormalSampler, &m_planarCookieUniform,
                                        &m_planarCookieParamsUniform, &m_planarCookieSampler,
                                        &m_planarShadowParamsUniform, &m_planarShadowSampler,
                                        &m_planarModelUniform, &m_planarWorldToLightUniform}) {
        if (uniform->valid()) {
            resources.destroyUniform(*uniform);
            *uniform = {};
        }
    }
    for (std::size_t index = 0; index < m_planarStyleSamplers.size(); ++index) {
        if (m_planarStyleSamplers[index].valid()) {
            resources.destroyUniform(m_planarStyleSamplers[index]);
            m_planarStyleSamplers[index] = {};
        }
        if (m_planarStyleUniforms[index].valid()) {
            resources.destroyUniform(m_planarStyleUniforms[index]);
            m_planarStyleUniforms[index] = {};
        }
    }
    if (m_normalSampler.valid()) {
        resources.destroyUniform(m_normalSampler);
        m_normalSampler = {};
    }
    if (m_motionVectorSampler.valid()) {
        resources.destroyUniform(m_motionVectorSampler);
        m_motionVectorSampler = {};
    }
    if (m_depthPyramidSampler.valid()) {
        resources.destroyUniform(m_depthPyramidSampler);
        m_depthPyramidSampler = {};
    }
    if (m_depthDebugSampler.valid()) {
        resources.destroyUniform(m_depthDebugSampler);
        m_depthDebugSampler = {};
    }
    if (m_pickViewProjUniform.valid()) {
        resources.destroyUniform(m_pickViewProjUniform);
        m_pickViewProjUniform = {};
    }
    if (m_pickModelUniform.valid()) {
        resources.destroyUniform(m_pickModelUniform);
        m_pickModelUniform = {};
    }
    if (m_pickIdUniform.valid()) {
        resources.destroyUniform(m_pickIdUniform);
        m_pickIdUniform = {};
    }
    if (m_pickAlphaClipUniform.valid()) {
        resources.destroyUniform(m_pickAlphaClipUniform);
        m_pickAlphaClipUniform = {};
    }
    if (m_shadowAtlasSampler.valid()) {
        resources.destroyUniform(m_shadowAtlasSampler);
        m_shadowAtlasSampler = {};
    }
    if (m_fogSourceSampler.valid()) {
        resources.destroyUniform(m_fogSourceSampler);
        m_fogSourceSampler = {};
    }
    if (m_fogHistorySampler.valid()) {
        resources.destroyUniform(m_fogHistorySampler);
        m_fogHistorySampler = {};
    }
    if (m_fogLowResSampler.valid()) {
        resources.destroyUniform(m_fogLowResSampler);
        m_fogLowResSampler = {};
    }
    for (gfx::UniformHandle& sampler : m_fogMaskSamplers) {
        if (sampler.valid()) {
            resources.destroyUniform(sampler);
        }
        sampler = {};
    }
    for (gfx::UniformHandle& sampler : m_gbufferSamplers) {
        if (sampler.valid()) {
            resources.destroyUniform(sampler);
        }
        sampler = {};
    }
    for (gfx::TextureHandle& texture : m_decalFallbackTextures) {
        if (texture.valid()) {
            resources.destroyTexture(texture);
        }
        texture = {};
    }
    for (gfx::UniformHandle& sampler : m_decalSamplers) {
        if (sampler.valid()) {
            resources.destroyUniform(sampler);
        }
        sampler = {};
    }
    if (m_decalAlbedoSampler.valid()) {
        resources.destroyUniform(m_decalAlbedoSampler);
        m_decalAlbedoSampler = {};
    }
    if (m_decalNormalSampler.valid()) {
        resources.destroyUniform(m_decalNormalSampler);
        m_decalNormalSampler = {};
    }
    if (m_decalMaskSampler.valid()) {
        resources.destroyUniform(m_decalMaskSampler);
        m_decalMaskSampler = {};
    }
    if (m_fullscreenVertexBuffer.valid()) {
        resources.destroyBuffer(m_fullscreenVertexBuffer);
        m_fullscreenVertexBuffer = {};
    }
    if (m_hdrSampler.valid()) {
        resources.destroyUniform(m_hdrSampler);
        m_hdrSampler = {};
    }

    m_globalBinder.shutdown(resources);
    m_passBinder.shutdown(resources);
    m_clusterBinder.shutdown(resources);
    m_ssaoBinder.shutdown(resources);
    m_ssrBinder.shutdown(resources);
    m_ssgiBinder.shutdown(resources);
    m_decalBinder.shutdown(resources);
    m_materialBinder.shutdown(resources);
    m_objectBinder.shutdown(resources);
    m_prepassBinder.shutdown(resources);
    m_environmentBinder.shutdown(resources);
    m_probeBinder.shutdown(resources);
    m_apvBinder.shutdown(resources);
    m_debugBinder.shutdown(resources);
    m_fogBinder.shutdown(resources);
    m_contactBinder.shutdown(resources);
    m_opaqueDrawList.clear();
    m_forwardOpaqueDrawList.clear();
    m_transparentDrawList.clear();
    m_shadowDrawList.clear();
    m_prepassDrawList.clear();
    m_motionVectorDrawList.clear();
    m_wireframeDrawList.clear();
    m_resources = nullptr;
}

} // namespace hbg::render

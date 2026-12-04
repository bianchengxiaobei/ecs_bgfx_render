#pragma once

#include <cstddef>
#include <cstdint>

namespace hbg::shader {

enum class PassId : uint8_t {
    Forward,
    ForwardInstanced,
    ForwardUnlit,
    ForwardUnlitInstanced,
    ForwardBaseColorInstanced,
    ForwardUnlitBaseColorInstanced,
    ForwardPropertyAlphaClipInstanced,
    ForwardUnlitPropertyAlphaClipInstanced,
    ForwardPropertyTextureInstanced,
    ForwardUnlitPropertyTextureInstanced,
    ForwardPropertyAlphaClipTextureInstanced,
    ForwardUnlitPropertyAlphaClipTextureInstanced,
    ForwardLightmapTextureInstanced,
    Tonemap,
    PostProcessExposure,
    PostProcessExposurePrepass,
    PostProcessExposureReduce,
    PostProcessExposureReduceFinal,
    PostProcessHistogramClear,
    PostProcessHistogramGen,
    PostProcessHistogramReduce,
    ApplyExposure,
    DebugExposure,
    Final,
    UberPost,
    DebugColorGrading,
    BloomPrefilter,
    BloomBlur,
    BloomDownsample,
    BloomUpsample,
    DebugBloom,
    Taa,
    TaaSharpen,
    DebugTaaHistory,
    DofCoc,
    DofGather,
    DofCombine,
    DebugDofCoc,
    DebugFxaa,
    MotionBlur,
    Shadow,
    ShadowInstanced,
    ShadowPropertyInstanced,
    ShadowPropertyTextureInstanced,
    ShadowCull,
    Prepass,
    PrepassInstanced,
    PrepassPropertyInstanced,
    PrepassPropertyTextureInstanced,
    MotionVectors,
    MotionVectorsCompute,
    MotionVectorsInstanced,
    CameraMotionVectors,
    DepthPyramidCopy,
    DepthPyramidDownsample,
    DepthPyramidMaxDownsample,
    Sky,
    VolumetricFog,
    VolumetricFogComposite,
    DebugLightData,
    DebugNormal,
    DebugMotionVectors,
    DebugDepth,
    DebugDepthPyramid,
    DebugLightCluster,
    DebugShadowAtlas,
    DebugColor,
    DebugAlbedo,
    DebugRoughness,
    DebugGBuffer,
    Wireframe,
    Sprite,
    SpritePlanarNormal,
    SpritePlanarLit,
    PlanarLight,
    PlanarLightVolume,
    PlanarShadow,
    PlanarShadowVolume,
    GBuffer,
    GBufferInstanced,
    GBufferPropertyInstanced,
    GBufferPropertyAlphaClipInstanced,
    GBufferPropertyTextureInstanced,
    GBufferPropertyAlphaClipTextureInstanced,
    GBufferClear,
    GBufferLightmap,
    GBufferShadowMask,
    GBufferDecals,
    Decal,
    DecalClear,
    DeferredLighting,
    DeferredLightmap,
    DeferredSHAmbient,
    SSAO,
    SSAOBlur,
    SSAOTemporal,
    SSAOUpsample,
    DebugSSAO,
    SSR,
    SSRTemporal,
    SSRComposite,
    DebugSSR,
    DebugDecals,
    SSGI,
    SSGIDenoise,
    SSGITemporal,
    SSGIComposite,
    DebugSSGI,
    DebugSSGIRaw,
    ContactShadows,
    LightScreenAABB,
    LightBigTile,
    LightFptl,
    LightCluster,
    LightScreenAABBBuffer,
    LightBigTileBuffer,
    LightFptlBuffer,
    LightClusterBuffer,
    LightIndirectArgs,
    EcsIndirectArgs,
    EcsCompactInstances,
    EcsShadowCull,
    EcsDeformSkin,
    EcsDeformSkin1,
    EcsDeformSkin2,
    EcsDeformSkinSparse,
    EcsDeformBounds,
    DebugContactShadows,
    DebugShadowCascade,
    DebugShadowFilter,
    Ui,
    Picking,
    PickingAlphaClip,
    PickingInstanced,
    PickingAlphaClipInstanced,
    SelectionOutline,
    ProbeDownsample,
    ProbeConvolve,
    DebugAPV,
};

enum MaterialVariant : uint32_t {
    MaterialVariantNone = 0,
    MaterialVariantNormalMap = 1u << 0,
    MaterialVariantMaskMap = 1u << 1,
    MaterialVariantAlphaClip = 1u << 2,
    MaterialVariantDoubleSided = 1u << 3,
    MaterialVariantTransparent = 1u << 4,
};

constexpr uint32_t kMaterialVariantMask =
    MaterialVariantNormalMap | MaterialVariantMaskMap | MaterialVariantAlphaClip | MaterialVariantDoubleSided;

constexpr uint32_t kInstancePropertyVariantCount = 8;

constexpr uint32_t instancePropertyVariant(uint64_t materialKey) {
    const uint32_t key = static_cast<uint32_t>(materialKey);
    return (key & (MaterialVariantNormalMap | MaterialVariantMaskMap)) |
           ((key & MaterialVariantDoubleSided) >> 1);
}

constexpr uint32_t apvVariant(uint64_t materialKey) {
    return (static_cast<uint32_t>(materialKey) & MaterialVariantNormalMap) != 0 ? 1u : 0u;
}

static_assert(instancePropertyVariant(MaterialVariantNone) == 0);
static_assert(instancePropertyVariant(MaterialVariantNormalMap) == 1);
static_assert(instancePropertyVariant(MaterialVariantMaskMap) == 2);
static_assert(instancePropertyVariant(MaterialVariantDoubleSided) == 4);
static_assert(instancePropertyVariant(MaterialVariantNormalMap | MaterialVariantMaskMap |
                                      MaterialVariantDoubleSided | MaterialVariantAlphaClip) == 7);

constexpr uint64_t kLightListBufferProgramKey = 1ull << 63;
constexpr uint64_t kLightLayersProgramKey = 1ull << 62;
constexpr uint64_t kApvProgramKey = 1ull << 61;
constexpr uint32_t kMaterialVariantCount = 16;

struct ProgramKey {
    PassId pass = PassId::Forward;
    uint64_t materialKey = 0;
    uint64_t pipelineKey = 0;

    friend bool operator==(const ProgramKey&, const ProgramKey&) = default;
};

struct ProgramKeyHash {
    std::size_t operator()(const ProgramKey& key) const noexcept {
        std::size_t seed = static_cast<std::size_t>(key.pass);
        seed ^= static_cast<std::size_t>(key.materialKey) + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
        seed ^= static_cast<std::size_t>(key.pipelineKey) + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
        return seed;
    }
};

} // namespace hbg::shader

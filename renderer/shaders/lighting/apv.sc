#ifndef HBG_APV_SC
#define HBG_APV_SC

#include "common/common.sc"
#include "lighting/sh9.sc"

#ifdef HBG_APV_FORWARD
#define HBG_APV_SH_STAGE 11
#define HBG_APV_AUX_STAGE 12
#define HBG_APV_INDEX_STAGE 13
#else
#define HBG_APV_SH_STAGE 5
#define HBG_APV_AUX_STAGE 6
#define HBG_APV_INDEX_STAGE 15
#endif

SAMPLER3D(s_apvPoolSH, HBG_APV_SH_STAGE);
SAMPLER3D(s_apvPoolAux, HBG_APV_AUX_STAGE);
#ifndef HBG_APV_FORWARD
SAMPLER3D(s_apvPoolL2, 7);
#endif

#ifdef HBG_APV_FORWARD
#if BGFX_SHADER_LANGUAGE_GLSL
layout(std430, binding = 13) readonly buffer HbgApvIndexBuffer
{
    uint s_apvIndices[];
};
#elif BGFX_SHADER_LANGUAGE_METAL || BGFX_SHADER_LANGUAGE_SPIRV || BGFX_SHADER_LANGUAGE_WGSL
StructuredBuffer<uint> s_apvIndices : register(t13);
#else
Buffer<uint> s_apvIndices : register(t13);
#endif
#else
#if BGFX_SHADER_LANGUAGE_GLSL
layout(std430, binding = 15) readonly buffer HbgApvIndexBuffer
{
    uint s_apvIndices[];
};
#elif BGFX_SHADER_LANGUAGE_METAL || BGFX_SHADER_LANGUAGE_SPIRV || BGFX_SHADER_LANGUAGE_WGSL
StructuredBuffer<uint> s_apvIndices : register(t15);
#else
Buffer<uint> s_apvIndices : register(t15);
#endif
#endif

vec3 hbgSampleApvVolume(int volumeIndex, vec3 worldPosition, vec3 n, vec3 viewDir,
                        out bool valid)
{
    valid = false;
    const vec4 volume0 = u_apv_volumeMin[volumeIndex];
    const vec4 volume1 = u_apv_cellCounts[volumeIndex];
    const vec4 volume2 = u_apv_rootDims[volumeIndex];
    const vec4 volume3 = u_apv_volumeParams[volumeIndex];

    const float biasScale = u_apv_sampling.z > 0.5 ? max(volume0.w, 0.0) : 1.0;
    const vec3 samplePosition = worldPosition +
                                n * (u_apv_sampling.x * biasScale) +
                                viewDir * (u_apv_sampling.y * biasScale);

    const vec3 volumeMin = volume0.xyz;
    const vec3 cellCounts = volume1.xyz;
    const float cellSize = volume3.x;
    const vec3 volumeMax = volumeMin + cellCounts * cellSize;
    if (samplePosition.x < volumeMin.x || samplePosition.y < volumeMin.y ||
        samplePosition.z < volumeMin.z || samplePosition.x >= volumeMax.x ||
        samplePosition.y >= volumeMax.y || samplePosition.z >= volumeMax.z)
    {
        return vec3(0.0, 0.0, 0.0);
    }

    const vec3 cellCoord = floor((samplePosition - volumeMin) / cellSize);
    if (cellCoord.x < 0.0 || cellCoord.y < 0.0 || cellCoord.z < 0.0 ||
        cellCoord.x >= cellCounts.x || cellCoord.y >= cellCounts.y ||
        cellCoord.z >= cellCounts.z)
    {
        return vec3(0.0, 0.0, 0.0);
    }

    const vec3 cellMin = volumeMin + cellCoord * cellSize;
    const float brickSize = max(volume0.w, 1.0e-4) * 3.0;
    const vec3 rootDims = volume2.xyz;
    const vec3 rootCoord = min(floor((samplePosition - cellMin) / brickSize),
                               rootDims - vec3(1.0, 1.0, 1.0));
    const int rootX = int(rootCoord.x + 0.5);
    const int rootY = int(rootCoord.y + 0.5);
    const int rootZ = int(rootCoord.z + 0.5);
    const int rootOffset = int(volume2.w + 0.5);
    const int rootIndex = rootOffset + (rootZ * int(rootDims.y) + rootY) * int(rootDims.x) + rootX;
    const uint entry = s_apvIndices[rootIndex];
    if (entry == 0u)
    {
        return vec3(0.0, 0.0, 0.0);
    }

    const int level = int((entry >> 16u) & 0xffu) - 1;
    const uint slotBits = entry & 0xffffu;
    if (level < 0 || slotBits == 0u)
    {
        return vec3(0.0, 0.0, 0.0);
    }
    const uint slot = slotBits - 1u;
    const float span = brickSize * pow(3.0, float(level));
    const vec3 brickMin = cellMin + floor((samplePosition - cellMin) / span) * span;
    const vec3 localProbe = clamp((samplePosition - brickMin) / span, 0.0, 1.0) * 3.0;

    const int slotsX = max(int(u_apv_params.z + 0.5), 1);
    const int slotsY = max(int(u_apv_params.w + 0.5), 1);
    const uint slotX = slot % uint(slotsX);
    const uint slotY = (slot / uint(slotsX)) % uint(slotsY);
    const uint slotZ = slot / (uint(slotsX) * uint(slotsY));
    const vec3 poolCoord = vec3(float(slotX * 4u), float(slotY * 4u), float(slotZ * 4u)) +
                           localProbe;

    const float poolDepth = max(u_apv_params2.w, 1.0);
    const float poolWidth = max(u_apv_params2.y, 1.0);
    const float poolHeight = max(u_apv_params2.z, 1.0);
    const vec2 poolUV = (poolCoord.xy + vec2(0.5, 0.5)) /
                        vec2(poolWidth, poolHeight);
    const float shDepth = poolDepth * 3.0;
    const float auxDepth = poolDepth * 2.0;
    const float l2Depth = poolDepth * 4.0;
    const float shZ = poolCoord.z + 0.5;
    const float auxZ = poolCoord.z + 0.5;

    const vec4 shR = texture3DLod(s_apvPoolSH, vec3(poolUV, (shZ + 0.0) / shDepth), 0.0);
    const vec4 shG = texture3DLod(s_apvPoolSH, vec3(poolUV, (shZ + poolDepth) / shDepth), 0.0);
    const vec4 shB = texture3DLod(s_apvPoolSH, vec3(poolUV, (shZ + poolDepth * 2.0) / shDepth), 0.0);
    vec4 shBr = vec4(0.0, 0.0, 0.0, 0.0);
    vec4 shBg = vec4(0.0, 0.0, 0.0, 0.0);
    vec4 shBb = vec4(0.0, 0.0, 0.0, 0.0);
    vec4 shC = vec4(0.0, 0.0, 0.0, 0.0);
    if (volume3.z > 1.5)
    {
        shBr = texture3DLod(s_apvPoolL2, vec3(poolUV, (shZ + 0.0) / l2Depth), 0.0);
        shBg = texture3DLod(s_apvPoolL2, vec3(poolUV, (shZ + poolDepth) / l2Depth), 0.0);
        shBb = texture3DLod(s_apvPoolL2, vec3(poolUV, (shZ + poolDepth * 2.0) / l2Depth), 0.0);
        shC = texture3DLod(s_apvPoolL2, vec3(poolUV, (shZ + poolDepth * 3.0) / l2Depth), 0.0);
    }
    const vec4 sky = texture3DLod(s_apvPoolAux, vec3(poolUV, auxZ / auxDepth), 0.0);
    const float weight = texture3DLod(s_apvPoolAux,
                                      vec3(poolUV, (auxZ + poolDepth) / auxDepth), 0.0).x;
    if (weight <= 1.0e-4)
    {
        return vec3(0.0, 0.0, 0.0);
    }

    vec3 irradiance = hbgSampleSH9Packed(n, shR / weight, shG / weight, shB / weight,
                                         shBr / weight, shBg / weight, shBb / weight,
                                         shC / weight);
    if (volume3.y > 0.5 && u_environment_skyParams.z > 0.5)
    {
        const float visibility = clamp(sky.x / weight +
                                           (sky.y / weight) * n.x +
                                           (sky.z / weight) * n.y +
                                           (sky.w / weight) * n.z,
                                       0.0, 1.0);
        const vec3 skyIrradiance = hbgSampleSH9Packed(n, u_environment_shAr, u_environment_shAg,
                                                      u_environment_shAb, u_environment_shBr,
                                                      u_environment_shBg, u_environment_shBb,
                                                      u_environment_shCr) *
                                   u_environment_skyParams.x;
        irradiance += skyIrradiance * visibility;
    }
    valid = true;
    return max(irradiance, vec3(0.0, 0.0, 0.0));
}

vec3 hbgSampleApvIrradiance(vec3 worldPosition, vec3 normal, vec3 viewDirection,
                            out bool valid)
{
    valid = false;
    if (u_apv_params.x < 0.5)
    {
        return vec3(0.0, 0.0, 0.0);
    }
    const vec3 n = normalize(normal);
    const float viewLengthSq = dot(viewDirection, viewDirection);
    const vec3 viewDir = viewLengthSq > 1.0e-8 ? viewDirection * inversesqrt(viewLengthSq)
                                                : vec3(0.0, 0.0, 0.0);
#ifdef HBG_APV_FORWARD
    const int volumeCount = min(int(u_apv_params.y + 0.5), 1);
#else
    const int volumeCount = min(int(u_apv_params.y + 0.5), 8);
#endif
    for (int volumeIndex = 0; volumeIndex < volumeCount; ++volumeIndex)
    {
        bool volumeValid = false;
        const vec3 result =
            hbgSampleApvVolume(volumeIndex, worldPosition, n, viewDir, volumeValid);
        if (volumeValid)
        {
            valid = true;
            return result;
        }
    }
    return vec3(0.0, 0.0, 0.0);
}

#endif // HBG_APV_SC

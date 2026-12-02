#ifndef HBG_APV_BUFFER_SC
#define HBG_APV_BUFFER_SC

#include "common/common.sc"
#include "lighting/sh9.sc"

#if BGFX_SHADER_LANGUAGE_GLSL
layout(std430, binding = 13) readonly buffer HbgApvForwardBuffer
{
    float s_apvData[];
};
#elif BGFX_SHADER_LANGUAGE_METAL || BGFX_SHADER_LANGUAGE_SPIRV || BGFX_SHADER_LANGUAGE_WGSL
StructuredBuffer<float> s_apvData : register(t13);
#else
Buffer<float> s_apvData : register(t13);
#endif

uint hbgApvRootEntry(int rootIndex)
{
    const int base = (rootIndex >> 2) * 4;
    const int lane = rootIndex & 3;
    return uint(s_apvData[base + lane] + 0.5);
}

vec3 hbgSampleApvVolume(int volumeIndex, int dataBase, vec3 worldPosition, vec3 n, out bool valid)
{
    valid = false;
    const vec4 volume0 = u_apv_volumeMin[volumeIndex];
    const vec4 volume1 = u_apv_cellCounts[volumeIndex];
    const vec4 volume2 = u_apv_rootDims[volumeIndex];
    const vec4 volume3 = u_apv_volumeParams[volumeIndex];

    const vec3 volumeMin = volume0.xyz;
    const vec3 cellCounts = volume1.xyz;
    const float cellSize = volume3.x;
    const vec3 volumeMax = volumeMin + cellCounts * cellSize;
    if (worldPosition.x < volumeMin.x || worldPosition.y < volumeMin.y ||
        worldPosition.z < volumeMin.z || worldPosition.x >= volumeMax.x ||
        worldPosition.y >= volumeMax.y || worldPosition.z >= volumeMax.z)
    {
        return vec3(0.0, 0.0, 0.0);
    }

    const vec3 cellCoord = floor((worldPosition - volumeMin) / cellSize);
    if (cellCoord.x < 0.0 || cellCoord.y < 0.0 || cellCoord.z < 0.0 ||
        cellCoord.x >= cellCounts.x || cellCoord.y >= cellCounts.y ||
        cellCoord.z >= cellCounts.z)
    {
        return vec3(0.0, 0.0, 0.0);
    }

    const vec3 cellMin = volumeMin + cellCoord * cellSize;
    const float brickSize = max(volume0.w, 1.0e-4) * 3.0;
    const vec3 rootDims = volume2.xyz;
    const vec3 rootCoord = min(floor((worldPosition - cellMin) / brickSize),
                               rootDims - vec3(1.0, 1.0, 1.0));
    const int rootX = int(rootCoord.x + 0.5);
    const int rootY = int(rootCoord.y + 0.5);
    const int rootZ = int(rootCoord.z + 0.5);
    const int rootOffset = int(volume2.w + 0.5);
    const int rootIndex = rootOffset + (rootZ * int(rootDims.y) + rootY) * int(rootDims.x) + rootX;
    const uint entry = hbgApvRootEntry(rootIndex);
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
    const vec3 brickMin = cellMin + floor((worldPosition - cellMin) / span) * span;
    const vec3 probeCoord = clamp((worldPosition - brickMin) / span, 0.0, 1.0) * 3.0;
    const ivec3 probe = clamp(ivec3(floor(probeCoord + 0.5)), ivec3(0, 0, 0), ivec3(3, 3, 3));
    const int localIndex = probe.x + 4 * (probe.y + 4 * probe.z);
    const int address = (dataBase + int(slot) * 64 * 5 + localIndex * 5) * 4;
    const vec4 shR = vec4(s_apvData[address + 0], s_apvData[address + 1],
                          s_apvData[address + 2], s_apvData[address + 3]);
    const vec4 shG = vec4(s_apvData[address + 4], s_apvData[address + 5],
                          s_apvData[address + 6], s_apvData[address + 7]);
    const vec4 shB = vec4(s_apvData[address + 8], s_apvData[address + 9],
                          s_apvData[address + 10], s_apvData[address + 11]);
    const vec4 sky = vec4(s_apvData[address + 12], s_apvData[address + 13],
                          s_apvData[address + 14], s_apvData[address + 15]);
    const float weight = s_apvData[address + 16];
    if (weight <= 1.0e-4)
    {
        return vec3(0.0, 0.0, 0.0);
    }

    vec3 irradiance = hbgSampleSH9Packed(n, shR / weight, shG / weight, shB / weight,
                                         vec4(0.0, 0.0, 0.0, 0.0), vec4(0.0, 0.0, 0.0, 0.0),
                                         vec4(0.0, 0.0, 0.0, 0.0), vec4(0.0, 0.0, 0.0, 0.0));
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

vec3 hbgSampleApvIrradiance(vec3 worldPosition, vec3 normal, out bool valid)
{
    valid = false;
    if (u_apv_params.x < 0.5)
    {
        return vec3(0.0, 0.0, 0.0);
    }
    const vec3 n = normalize(normal);
    const int volumeCount = min(int(u_apv_params.y + 0.5), 8);
    int rootWords = 0;
    for (int volumeIndex = 0; volumeIndex < volumeCount; ++volumeIndex)
    {
        const vec3 dims = u_apv_rootDims[volumeIndex].xyz;
        rootWords += int(dims.x) * int(dims.y) * int(dims.z);
    }
    rootWords = (rootWords + 3) >> 2;
    for (int volume = 0; volume < volumeCount; ++volume)
    {
        bool volumeValid = false;
        const vec3 result =
            hbgSampleApvVolume(volume, rootWords, worldPosition, n, volumeValid);
        if (volumeValid)
        {
            valid = true;
            return result;
        }
    }
    return vec3(0.0, 0.0, 0.0);
}

#endif // HBG_APV_BUFFER_SC

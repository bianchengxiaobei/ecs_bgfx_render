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

vec3 hbgApvSkyShadingDirection(vec3 normalWS, vec4 occlusion)
{
    if (u_apv_sampling.w < 0.5)
    {
        return normalWS;
    }
    const vec3 gradient = occlusion.yzw;
    const float lengthSq = dot(gradient, gradient);
    return lengthSq > 1.0e-6 ? gradient * inversesqrt(lengthSq) : normalWS;
}

bool hbgApvBrickAtRoot(int volumeIndex, vec3 rootCoord, out int level, out uint slot,
                       out vec3 brickMin)
{
    level = -1;
    slot = 0u;
    brickMin = vec3(0.0, 0.0, 0.0);
    const vec3 rootDims = u_apv_rootDims[volumeIndex].xyz;
    if (rootCoord.x < 0.0 || rootCoord.y < 0.0 || rootCoord.z < 0.0 ||
        rootCoord.x >= rootDims.x || rootCoord.y >= rootDims.y ||
        rootCoord.z >= rootDims.z)
    {
        return false;
    }
    const int rootX = int(rootCoord.x + 0.5);
    const int rootY = int(rootCoord.y + 0.5);
    const int rootZ = int(rootCoord.z + 0.5);
    const int rootOffset = int(u_apv_rootDims[volumeIndex].w + 0.5);
    const int rootIndex = rootOffset +
                          (rootZ * int(rootDims.y) + rootY) * int(rootDims.x) + rootX;
    const uint entry = hbgApvRootEntry(rootIndex);
    if (entry == 0u)
    {
        return false;
    }
    level = int((entry >> 16u) & 0xffu) - 1;
    const uint slotBits = entry & 0xffffu;
    if (level < 0 || slotBits == 0u)
    {
        level = -1;
        return false;
    }
    slot = slotBits - 1u;
    const float spanRoots = pow(3.0, float(level));
    const vec3 brickStartRoots = floor(rootCoord / spanRoots) * spanRoots;
    const float brickSize = max(u_apv_volumeMin[volumeIndex].w, 1.0e-4) * 3.0;
    brickMin = u_apv_volumeMin[volumeIndex].xyz + brickStartRoots * brickSize;
    return true;
}

vec3 hbgSampleApvBrick(int volumeIndex, int dataBase, vec3 samplePosition, vec3 n,
                       int level, uint slot, vec3 brickMin, out bool valid,
                       out vec4 probeOcclusion)
{
    valid = false;
    probeOcclusion = vec4(0.0, 0.0, 0.0, 0.0);
    const vec4 volume3 = u_apv_volumeParams[volumeIndex];
    const float brickSize = max(u_apv_volumeMin[volumeIndex].w, 1.0e-4) * 3.0;
    const float span = brickSize * pow(3.0, float(level));
    const vec3 localCoord = clamp((samplePosition - brickMin) / span, 0.0, 1.0) * 3.0;
    const ivec3 base = clamp(ivec3(floor(localCoord)), ivec3(0, 0, 0), ivec3(2, 2, 2));
    const vec3 fraction = clamp(localCoord - vec3(base), 0.0, 1.0);
    vec4 shR = vec4(0.0, 0.0, 0.0, 0.0);
    vec4 shG = vec4(0.0, 0.0, 0.0, 0.0);
    vec4 shB = vec4(0.0, 0.0, 0.0, 0.0);
    vec4 shBr = vec4(0.0, 0.0, 0.0, 0.0);
    vec4 shBg = vec4(0.0, 0.0, 0.0, 0.0);
    vec4 shBb = vec4(0.0, 0.0, 0.0, 0.0);
    vec4 shC = vec4(0.0, 0.0, 0.0, 0.0);
    vec4 sky = vec4(0.0, 0.0, 0.0, 0.0);
    vec4 occlusionSum = vec4(0.0, 0.0, 0.0, 0.0);
    float totalWeight = 0.0;
    const bool hasL2 = volume3.z > 1.5;
    for (int corner = 0; corner < 8; ++corner)
    {
        const bool useX1 = (corner & 1) != 0;
        const bool useY1 = (corner & 2) != 0;
        const bool useZ1 = (corner & 4) != 0;
        const ivec3 probe = base + ivec3(useX1 ? 1 : 0, useY1 ? 1 : 0, useZ1 ? 1 : 0);
        const int localIndex = probe.x + 4 * (probe.y + 4 * probe.z);
        const int address = (dataBase + int(slot) * 64 * 10 + localIndex * 10) * 4;
        const float probeWeight = s_apvData[address + 32];
        const float gridWeight = (useX1 ? fraction.x : 1.0 - fraction.x) *
                                 (useY1 ? fraction.y : 1.0 - fraction.y) *
                                 (useZ1 ? fraction.z : 1.0 - fraction.z);
        const float weight = gridWeight * probeWeight;
        if (weight <= 0.0)
        {
            continue;
        }
        shR += vec4(s_apvData[address + 0], s_apvData[address + 1],
                    s_apvData[address + 2], s_apvData[address + 3]) * gridWeight;
        shG += vec4(s_apvData[address + 4], s_apvData[address + 5],
                    s_apvData[address + 6], s_apvData[address + 7]) * gridWeight;
        shB += vec4(s_apvData[address + 8], s_apvData[address + 9],
                    s_apvData[address + 10], s_apvData[address + 11]) * gridWeight;
        if (hasL2)
        {
            shBr += vec4(s_apvData[address + 12], s_apvData[address + 13],
                         s_apvData[address + 14], s_apvData[address + 15]) * gridWeight;
            shBg += vec4(s_apvData[address + 16], s_apvData[address + 17],
                         s_apvData[address + 18], s_apvData[address + 19]) * gridWeight;
            shBb += vec4(s_apvData[address + 20], s_apvData[address + 21],
                         s_apvData[address + 22], s_apvData[address + 23]) * gridWeight;
            shC += vec4(s_apvData[address + 24], s_apvData[address + 25],
                        s_apvData[address + 26], s_apvData[address + 27]) * gridWeight;
        }
        sky += vec4(s_apvData[address + 28], s_apvData[address + 29],
                    s_apvData[address + 30], s_apvData[address + 31]) * gridWeight;
        if (u_apv_occlusion.x > 0.5)
        {
            occlusionSum += vec4(s_apvData[address + 33], s_apvData[address + 34],
                                 s_apvData[address + 35], s_apvData[address + 36]) *
                            gridWeight;
        }
        totalWeight += weight;
    }
    if (totalWeight <= 1.0e-6)
    {
        return vec3(0.0, 0.0, 0.0);
    }

    vec3 irradiance = hbgSampleSH9Packed(n, shR / totalWeight, shG / totalWeight,
                                         shB / totalWeight, shBr / totalWeight,
                                         shBg / totalWeight, shBb / totalWeight,
                                         shC / totalWeight);
    if (volume3.y > 0.5 && u_environment_skyParams.z > 0.5)
    {
        const vec4 occlusion = sky / totalWeight;
        const float visibility = clamp(occlusion.x + occlusion.y * n.x +
                                           occlusion.z * n.y + occlusion.w * n.z,
                                       0.0, 1.0);
        const vec3 skyDirection = hbgApvSkyShadingDirection(n, occlusion);
        const vec3 skyIrradiance = hbgSampleSH9Packed(skyDirection, u_environment_shAr,
                                                      u_environment_shAg, u_environment_shAb,
                                                      u_environment_shBr, u_environment_shBg,
                                                      u_environment_shBb, u_environment_shCr) *
                                   u_environment_skyParams.x;
        irradiance += skyIrradiance * visibility;
    }
    valid = true;
    probeOcclusion =
        u_apv_occlusion.x > 0.5 ? occlusionSum / totalWeight
                                : vec4(1.0, 1.0, 1.0, 1.0);
    return max(irradiance, vec3(0.0, 0.0, 0.0));
}

vec3 hbgSampleApvVolume(int volumeIndex, int dataBase, vec3 worldPosition, vec3 n,
                        vec3 viewDir, out bool valid, out vec4 probeOcclusion)
{
    valid = false;
    probeOcclusion = vec4(1.0, 1.0, 1.0, 1.0);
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

    const float brickSize = max(volume0.w, 1.0e-4) * 3.0;
    const vec3 rootDims = volume2.xyz;
    const vec3 rootCoord = clamp(floor((samplePosition - volumeMin) / brickSize),
                                 vec3(0.0, 0.0, 0.0), rootDims - vec3(1.0, 1.0, 1.0));
    int level = -1;
    uint slot = 0u;
    vec3 brickMin = vec3(0.0, 0.0, 0.0);
    if (!hbgApvBrickAtRoot(volumeIndex, rootCoord, level, slot, brickMin))
    {
        return vec3(0.0, 0.0, 0.0);
    }

    bool currentValid = false;
    vec4 currentOcclusion = vec4(1.0, 1.0, 1.0, 1.0);
    vec3 sum = hbgSampleApvBrick(volumeIndex, dataBase, samplePosition, n, level, slot,
                                 brickMin, currentValid, currentOcclusion);
    vec4 occlusionSum = currentValid ? currentOcclusion : vec4(0.0, 0.0, 0.0, 0.0);
    float totalWeight = currentValid ? 1.0 : 0.0;
    if (volume3.w > 0.5)
    {
        const float span = brickSize * pow(3.0, float(level));
        const vec3 brickMax = brickMin + vec3(span, span, span);
        const float blendWidth = span / 3.0;
        const float lowX = samplePosition.x - brickMin.x;
        const float highX = brickMax.x - samplePosition.x;
        const float lowY = samplePosition.y - brickMin.y;
        const float highY = brickMax.y - samplePosition.y;
        const float lowZ = samplePosition.z - brickMin.z;
        const float highZ = brickMax.z - samplePosition.z;
        const float distanceX = max(min(lowX, highX), 0.0);
        const float distanceY = max(min(lowY, highY), 0.0);
        const float distanceZ = max(min(lowZ, highZ), 0.0);
        float distance = distanceX;
        float low = lowX;
        float high = highX;
        int axis = 0;
        if (distanceY < distance)
        {
            distance = distanceY;
            low = lowY;
            high = highY;
            axis = 1;
        }
        if (distanceZ < distance)
        {
            distance = distanceZ;
            low = lowZ;
            high = highZ;
            axis = 2;
        }
        if (distance < blendWidth)
        {
            const float rootStep = low < high ? -1.0 : 1.0;
            vec3 neighborRoot = rootCoord;
            if (axis == 0)
            {
                neighborRoot.x += rootStep;
            }
            else if (axis == 1)
            {
                neighborRoot.y += rootStep;
            }
            else
            {
                neighborRoot.z += rootStep;
            }
            int neighborLevel = -1;
            uint neighborSlot = 0u;
            vec3 neighborMin = vec3(0.0, 0.0, 0.0);
            if (hbgApvBrickAtRoot(volumeIndex, neighborRoot, neighborLevel, neighborSlot,
                                  neighborMin) &&
                (neighborLevel != level || neighborSlot != slot))
            {
                const float blendWeight = 1.0 - smoothstep(0.0, blendWidth, distance);
                bool neighborValid = false;
                vec4 neighborOcclusion = vec4(1.0, 1.0, 1.0, 1.0);
                const vec3 neighbor = hbgSampleApvBrick(volumeIndex, dataBase, samplePosition,
                                                        n, neighborLevel, neighborSlot,
                                                        neighborMin, neighborValid,
                                                        neighborOcclusion);
                if (blendWeight > 0.0 && neighborValid)
                {
                    sum += neighbor * blendWeight;
                    occlusionSum += neighborOcclusion * blendWeight;
                    totalWeight += blendWeight;
                }
            }
        }
    }
    if (totalWeight <= 0.0)
    {
        return vec3(0.0, 0.0, 0.0);
    }
    valid = true;
    probeOcclusion = occlusionSum / totalWeight;
    return sum / totalWeight;
}

vec3 hbgSampleApvIrradianceWithOcclusion(vec3 worldPosition, vec3 normal,
                                         vec3 viewDirection, out bool valid,
                                         out vec4 probeOcclusion);

vec3 hbgSampleApvIrradiance(vec3 worldPosition, vec3 normal, vec3 viewDirection,
                            out bool valid)
{
    vec4 unusedOcclusion;
    return hbgSampleApvIrradianceWithOcclusion(worldPosition, normal, viewDirection,
                                               valid, unusedOcclusion);
}

vec3 hbgSampleApvIrradianceWithOcclusion(vec3 worldPosition, vec3 normal,
                                         vec3 viewDirection, out bool valid,
                                         out vec4 probeOcclusion)
{
    valid = false;
    probeOcclusion = vec4(1.0, 1.0, 1.0, 1.0);
    if (u_apv_params.x < 0.5)
    {
        return vec3(0.0, 0.0, 0.0);
    }
    const vec3 n = normalize(normal);
    const float viewLengthSq = dot(viewDirection, viewDirection);
    const vec3 viewDir = viewLengthSq > 1.0e-8 ? viewDirection * inversesqrt(viewLengthSq)
                                                : vec3(0.0, 0.0, 0.0);
    const int volumeCount = min(int(u_apv_params.y + 0.5), 8);
    int rootWords = 0;
    for (int volumeIndex = 0; volumeIndex < volumeCount; ++volumeIndex)
    {
        const vec3 dims = u_apv_rootDims[volumeIndex].xyz;
        rootWords += int(dims.x) * int(dims.y) * int(dims.z);
    }
    rootWords = (rootWords + 3) >> 2;
    vec3 result = vec3(0.0, 0.0, 0.0);
    bool found = false;
    for (int volume = 0; volume < volumeCount; ++volume)
    {
        bool volumeValid = false;
        vec4 volumeOcclusion = vec4(1.0, 1.0, 1.0, 1.0);
        const vec3 candidate = hbgSampleApvVolume(volume, rootWords, worldPosition, n,
                                                  viewDir, volumeValid, volumeOcclusion);
        if (volumeValid && !found)
        {
            result = candidate;
            probeOcclusion = volumeOcclusion;
            found = true;
        }
    }
    valid = found;
    return result;
}

#endif // HBG_APV_BUFFER_SC

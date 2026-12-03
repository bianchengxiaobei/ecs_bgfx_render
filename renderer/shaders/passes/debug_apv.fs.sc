$input v_texcoord0

#include "common/common.sc"

SAMPLER2D(s_apvDepth, 0);
SAMPLER3D(s_apvPoolAux, 6);

#if BGFX_SHADER_LANGUAGE_GLSL
layout(std430, binding = 15) readonly buffer HbgApvDebugIndexBuffer
{
    uint s_apvIndices[];
};
#elif BGFX_SHADER_LANGUAGE_METAL || BGFX_SHADER_LANGUAGE_SPIRV || BGFX_SHADER_LANGUAGE_WGSL
StructuredBuffer<uint> s_apvIndices : register(t15);
#else
Buffer<uint> s_apvIndices : register(t15);
#endif

void main()
{
    const float depth = texture2D(s_apvDepth, v_texcoord0).x;
    if (depth >= 0.999999)
    {
        gl_FragColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    const vec2 ndc = v_texcoord0 * 2.0 - 1.0;
    vec4 worldPosition = mul(u_global_invViewProj, vec4(ndc, depth, 1.0));
    worldPosition.xyz /= worldPosition.w;

    const int mode = int(floor(u_debug_clusterParams.y + 0.5));
    const int volumeCount = min(int(u_apv_params.y + 0.5), 8);
    vec3 color = vec3(0.10, 0.02, 0.02);
    bool found = false;
    for (int volumeIndex = 0; volumeIndex < volumeCount; ++volumeIndex)
    {
        const vec4 volume0 = u_apv_volumeMin[volumeIndex];
        const vec4 volume1 = u_apv_cellCounts[volumeIndex];
        const vec4 volume2 = u_apv_rootDims[volumeIndex];
        const vec4 volume3 = u_apv_volumeParams[volumeIndex];
        const vec3 volumeMin = volume0.xyz;
        const vec3 volumeMax = volumeMin + volume1.xyz * volume3.x;
        if (worldPosition.x < volumeMin.x || worldPosition.y < volumeMin.y ||
            worldPosition.z < volumeMin.z || worldPosition.x >= volumeMax.x ||
            worldPosition.y >= volumeMax.y || worldPosition.z >= volumeMax.z)
        {
            continue;
        }

        const float brickSize = max(volume0.w, 1.0e-4) * 3.0;
        const vec3 rootDims = volume2.xyz;
        const vec3 rootCoord = clamp(floor((worldPosition.xyz - volumeMin) / brickSize),
                                     vec3(0.0, 0.0, 0.0), rootDims - vec3(1.0, 1.0, 1.0));
        const int rootX = int(rootCoord.x + 0.5);
        const int rootY = int(rootCoord.y + 0.5);
        const int rootZ = int(rootCoord.z + 0.5);
        const int rootOffset = int(volume2.w + 0.5);
        const int rootIndex = rootOffset +
                              (rootZ * int(rootDims.y) + rootY) * int(rootDims.x) + rootX;
        const uint entry = s_apvIndices[rootIndex];
        if (entry == 0u)
        {
            continue;
        }
        const int level = int((entry >> 16u) & 0xffu) - 1;
        const uint slotBits = entry & 0xffffu;
        if (level < 0 || slotBits == 0u)
        {
            continue;
        }
        const uint slot = slotBits - 1u;
        const float spanRoots = pow(3.0, float(level));
        const vec3 brickStartRoots = floor(rootCoord / spanRoots) * spanRoots;
        const float span = brickSize * spanRoots;
        const vec3 brickMin = volumeMin + brickStartRoots * brickSize;
        const vec3 localProbe = clamp((worldPosition.xyz - brickMin) / span,
                                      0.0, 1.0) * 3.0;

        const int slotsX = max(int(u_apv_params.z + 0.5), 1);
        const int slotsY = max(int(u_apv_params.w + 0.5), 1);
        const uint slotX = slot % uint(slotsX);
        const uint slotY = (slot / uint(slotsX)) % uint(slotsY);
        const uint slotZ = slot / (uint(slotsX) * uint(slotsY));
        const vec3 poolCoord = vec3(float(slotX * 4u), float(slotY * 4u),
                                    float(slotZ * 4u)) + localProbe;
        const float poolDepth = max(u_apv_params2.w, 1.0);
        const float poolWidth = max(u_apv_params2.y, 1.0);
        const float poolHeight = max(u_apv_params2.z, 1.0);
        const vec2 poolUV = (poolCoord.xy + vec2(0.5, 0.5)) /
                            vec2(poolWidth, poolHeight);
        const float auxZ = poolCoord.z + 0.5;
        const float auxDepth = poolDepth * 2.0;

        if (mode == 0)
        {
            const float levelFraction = clamp(float(level) /
                                                  max(volume1.w, 1.0), 0.0, 1.0);
            color = mix(vec3(0.10, 0.35, 1.0), vec3(1.0, 0.15, 0.05),
                        levelFraction);
            const float checker = mod(brickStartRoots.x + brickStartRoots.y +
                                          brickStartRoots.z, 2.0);
            color *= mix(0.60, 1.0, checker);
        }
        else if (mode == 1)
        {
            const float weight = texture3DLod(
                s_apvPoolAux, vec3(poolUV, (auxZ + poolDepth) / auxDepth), 0.0).x;
            color = weight >= 0.999 ? vec3(0.10, 0.80, 0.15)
                    : weight > 0.5  ? vec3(0.95, 0.80, 0.10)
                                    : vec3(0.90, 0.10, 0.10);
        }
        else
        {
            const vec4 occlusion = texture3DLod(
                s_apvPoolAux, vec3(poolUV, auxZ / auxDepth), 0.0);
            color = clamp(vec3(0.5, 0.5, 0.5) +
                              occlusion.yzw * 0.5, 0.0, 1.0) *
                    clamp(occlusion.x, 0.0, 1.0);
        }
        found = true;
        break;
    }

    gl_FragColor = vec4(hbgLinearToSrgb(found ? color : vec3(0.10, 0.02, 0.02)), 1.0);
}
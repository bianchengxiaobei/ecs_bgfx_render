#include "bgfx_compute.sh"

BUFFER_RO(s_shadowRequests, vec4, 0);
BUFFER_RO(s_shadowCasterIndices, uint, 1);
BUFFER_RO(s_sourceInstances, vec4, 2);
BUFFER_RO(s_shadowBatchInfo, uint, 3);
BUFFER_RO(s_shadowBatchBounds, vec4, 4);
BUFFER_WO(s_shadowInstanceData, vec4, 5);
BUFFER_WO(s_shadowIndirectArgs, uvec4, 6);
BUFFER_WO(s_shadowCullStats, uvec4, 7);

uniform vec4 u_shadowCullParams;

SHARED uint s_visibleCount;

NUM_THREADS(64, 1, 1)

void main()
{
    const uint requestIndex = uint(u_shadowCullParams.x);
    const uint batchIndex = gl_WorkGroupID.x;
    const uint requestCount = s_shadowBatchInfo[0];
    const uint batchCount = s_shadowBatchInfo[1];
    const uint casterCount = s_shadowBatchInfo[2];
    if (requestIndex >= requestCount || batchIndex >= batchCount)
    {
        return;
    }

    const uint batchBase = 4u + batchIndex * 4u;
    const uint firstCaster = s_shadowBatchInfo[batchBase + 0u];
    const uint casterInBatch = s_shadowBatchInfo[batchBase + 1u];
    const uint indexOffset = s_shadowBatchInfo[batchBase + 2u];
    const uint indexCount = s_shadowBatchInfo[batchBase + 3u];
    const vec4 localCenter = s_shadowBatchBounds[batchIndex * 2u + 0u];
    const vec4 localExtents = s_shadowBatchBounds[batchIndex * 2u + 1u];

    const uint sourceStride = max(uint(u_shadowCullParams.y + 0.5), 4u);
    const uint outputStride = 5u;
    const uint thread = gl_LocalInvocationIndex;
    if (thread == 0u)
    {
        s_visibleCount = 0u;
    }
    barrier();

    for (uint item = thread; item < casterInBatch; item += 64u)
    {
        const uint casterIndex = firstCaster + item;
        if (casterIndex >= casterCount)
        {
            break;
        }

        const uint source = s_shadowCasterIndices[casterIndex];
        const uint sourceBase = source * sourceStride;
        const vec4 world0 = s_sourceInstances[sourceBase + 0u];
        const vec4 world1 = s_sourceInstances[sourceBase + 1u];
        const vec4 world2 = s_sourceInstances[sourceBase + 2u];
        const vec4 world3 = s_sourceInstances[sourceBase + 3u];
        const vec3 center = world0.xyz * localCenter.x + world1.xyz * localCenter.y +
                            world2.xyz * localCenter.z + world3.xyz;
        const vec3 extents = abs(world0.xyz) * localExtents.x + abs(world1.xyz) * localExtents.y +
                             abs(world2.xyz) * localExtents.z;

        bool visible = localExtents.w < 0.5;
        if (!visible)
        {
            visible = true;
            for (int planeIndex = 0; planeIndex < 6; ++planeIndex)
            {
                const vec4 plane = s_shadowRequests[requestIndex * 6u + uint(planeIndex)];
                const float distance = dot(plane.xyz, center) + plane.w;
                const float radius = abs(plane.x) * extents.x + abs(plane.y) * extents.y +
                                     abs(plane.z) * extents.z;
                if (distance + radius < 0.0)
                {
                    visible = false;
                    break;
                }
            }
        }

        if (visible)
        {
            uint slot;
            atomicFetchAndAdd(s_visibleCount, 1u, slot);
            const uint output = (firstCaster + slot) * outputStride;
            s_shadowInstanceData[output + 0u] = world0;
            s_shadowInstanceData[output + 1u] = world1;
            s_shadowInstanceData[output + 2u] = world2;
            s_shadowInstanceData[output + 3u] = world3;
            s_shadowInstanceData[output + 4u] =
                sourceStride >= 5u ? s_sourceInstances[sourceBase + 4u] : vec4(0.0, 0.0, 0.0, 0.0);
        }
    }
    barrier();

    if (thread == 0u)
    {
        const uint record = batchIndex;
        drawIndexedIndirect(s_shadowIndirectArgs, record, indexCount, s_visibleCount, indexOffset, 0u, 0u);
        s_shadowCullStats[record * 2u + 0u] = uvec4(s_visibleCount, casterInBatch - s_visibleCount, 0u, 0u);
        s_shadowCullStats[record * 2u + 1u] = uvec4(0u, 0u, 0u, 0u);
    }
}


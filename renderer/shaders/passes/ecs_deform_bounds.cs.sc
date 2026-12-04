#include "bgfx_compute.sh"

BUFFER_RAW_RO(s_boundsRanges, 0);
BUFFER_RAW_RO(s_deformedPositions, 1);
BUFFER_RAW_WO(s_boundsOutput, 2);

uniform vec4 u_boundsParams; // x itemCount, y groupsX

SHARED uint s_min[3];
SHARED uint s_max[3];

uint orderedFloat(float value)
{
    const uint bits = floatBitsToUint(value);
    return (bits & 0x80000000u) != 0u ? ~bits : (bits | 0x80000000u);
}

NUM_THREADS(64, 1, 1)

void main()
{
    const uint itemCount = uint(u_boundsParams.x + 0.5);
    const uint groupsX = max(uint(u_boundsParams.y + 0.5), 1u);
    const uint item = gl_WorkGroupID.y * groupsX + gl_WorkGroupID.x;
    if (item >= itemCount)
    {
        return;
    }

    const uint thread = gl_LocalInvocationIndex;
    const uint rangeBase = item * 4u;
    const uint vertexOffset = rawLoadUint(s_boundsRanges, rangeBase + 0u);
    const uint vertexCount = rawLoadUint(s_boundsRanges, rangeBase + 1u);

    if (thread == 0u)
    {
        s_min[0] = 0xffffffffu;
        s_min[1] = 0xffffffffu;
        s_min[2] = 0xffffffffu;
        s_max[0] = 0u;
        s_max[1] = 0u;
        s_max[2] = 0u;
    }
    barrier();

    uint minX = 0xffffffffu;
    uint minY = 0xffffffffu;
    uint minZ = 0xffffffffu;
    uint maxX = 0u;
    uint maxY = 0u;
    uint maxZ = 0u;
    for (uint vertex = thread; vertex < vertexCount; vertex += 64u)
    {
        const uint positionBase = (vertexOffset + vertex) * 3u;
        const float x = rawLoadFloat(s_deformedPositions, positionBase + 0u);
        const float y = rawLoadFloat(s_deformedPositions, positionBase + 1u);
        const float z = rawLoadFloat(s_deformedPositions, positionBase + 2u);
        const uint px = orderedFloat(x);
        const uint py = orderedFloat(y);
        const uint pz = orderedFloat(z);
        minX = min(minX, px);
        minY = min(minY, py);
        minZ = min(minZ, pz);
        maxX = max(maxX, px);
        maxY = max(maxY, py);
        maxZ = max(maxZ, pz);
    }

    atomicMin(s_min[0], minX);
    atomicMin(s_min[1], minY);
    atomicMin(s_min[2], minZ);
    atomicMax(s_max[0], maxX);
    atomicMax(s_max[1], maxY);
    atomicMax(s_max[2], maxZ);
    barrier();

    if (thread == 0u)
    {
        const uint outputBase = item * 8u;
        rawStoreUint(s_boundsOutput, outputBase + 0u, s_min[0]);
        rawStoreUint(s_boundsOutput, outputBase + 1u, s_min[1]);
        rawStoreUint(s_boundsOutput, outputBase + 2u, s_min[2]);
        rawStoreUint(s_boundsOutput, outputBase + 3u, 0u);
        rawStoreUint(s_boundsOutput, outputBase + 4u, s_max[0]);
        rawStoreUint(s_boundsOutput, outputBase + 5u, s_max[1]);
        rawStoreUint(s_boundsOutput, outputBase + 6u, s_max[2]);
        rawStoreUint(s_boundsOutput, outputBase + 7u, 0u);
    }
}

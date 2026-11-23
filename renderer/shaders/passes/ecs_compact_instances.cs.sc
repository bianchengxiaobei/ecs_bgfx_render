#include "bgfx_compute.sh"

BUFFER_RO(s_ecsSourceInstances, uvec4, 0);
BUFFER_RO(s_ecsInstanceIndices, uint, 1);
BUFFER_WO(s_ecsCompactInstances, uvec4, 2);

NUM_THREADS(64, 1, 1)

void main()
{
    const uint index = gl_GlobalInvocationID.x;
    const uint count = s_ecsInstanceIndices[0];
    if (index >= count)
    {
        return;
    }

    const uint stride = s_ecsInstanceIndices[1];
    const uint source = s_ecsInstanceIndices[index + 2u];
    const uint sourceBase = source * stride;
    const uint destinationBase = index * stride;
    for (uint i = 0u; i < stride; ++i)
    {
        s_ecsCompactInstances[destinationBase + i] = s_ecsSourceInstances[sourceBase + i];
    }
}

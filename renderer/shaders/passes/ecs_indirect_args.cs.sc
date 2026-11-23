#include "bgfx_compute.sh"

BUFFER_RO(s_ecsCommands, uvec4, 0);
BUFFER_WO(s_ecsIndirectArgs, uvec4, 1);

NUM_THREADS(1, 1, 1)

void main()
{
    const uint record = gl_WorkGroupID.x;
    const uint commandBase = record * 2u;
    const uvec4 draw = s_ecsCommands[commandBase];
    const uvec4 instance = s_ecsCommands[commandBase + 1u];
    drawIndexedIndirect(s_ecsIndirectArgs, record, draw.x, draw.y, draw.z, draw.w, instance.x);
}

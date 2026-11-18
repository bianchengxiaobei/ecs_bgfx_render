$input a_position, i_data0, i_data1, i_data2, i_data3, i_data4, i_data5, i_data6, i_data7
$output v_currentClip, v_prevClip

#include "common/common.sc"

void main()
{
    const mat4 model = mtxFromCols(i_data0, i_data1, i_data2, i_data3);
    const mat4 previousModel = mtxFromCols(i_data4, i_data5, i_data6, i_data7);

    const vec4 worldPosition = mul(model, vec4(a_position, 1.0));
    const vec4 previousWorldPosition = mul(previousModel, vec4(a_position, 1.0));

    v_currentClip = mul(u_global_nonJitteredViewProj, worldPosition);
    v_prevClip = mul(u_global_prevViewProj, previousWorldPosition);
    gl_Position = mul(u_global_viewProj, worldPosition);
}

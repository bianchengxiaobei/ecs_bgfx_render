$input a_position, a_texcoord0, i_data0, i_data1, i_data2, i_data3, i_data4
$output v_texcoord0, v_pickColor

#include "common/common.sc"

uniform mat4 u_pickViewProj;
void main()
{
    mat4 model = mtxFromCols(i_data0, i_data1, i_data2, i_data3);
    vec4 worldPosition = mul(model, vec4(a_position, 1.0));
    gl_Position = mul(u_pickViewProj, worldPosition);
    v_texcoord0 = a_texcoord0;
    v_pickColor = i_data4;
}

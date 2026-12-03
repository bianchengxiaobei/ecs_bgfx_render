$input a_position, a_texcoord0, a_color0, a_texcoord1, a_texcoord2, a_texcoord3
$output v_texcoord0, v_color0, v_texcoord1, v_tangent, v_bitangent

#include "common/common.sc"

void main()
{
    gl_Position = mul(u_global_viewProj, vec4(a_position, 1.0));
    v_texcoord0 = a_texcoord0;
    v_color0 = a_color0;
    v_texcoord1 = a_texcoord1;
    v_tangent = a_texcoord2;
    v_bitangent = a_texcoord3;
}
$input a_position, a_texcoord0
$output v_texcoord0

#include "common/common.sc"

uniform mat4 u_pickModel;
uniform mat4 u_pickViewProj;
void main()
{
    vec4 worldPosition = mul(u_pickModel, vec4(a_position, 1.0));
    gl_Position = mul(u_pickViewProj, worldPosition);
    v_texcoord0 = a_texcoord0;
}

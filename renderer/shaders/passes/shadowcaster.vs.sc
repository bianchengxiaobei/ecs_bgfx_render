$input a_position, a_texcoord0, a_texcoord2, a_texcoord3
$output v_texcoord0

#include "common/common.sc"
#include "common/skinning.sc"

void main()
{
    const mat4 skin = hbgSkinMatrix(a_texcoord2, a_texcoord3);
    const vec4 worldPosition = mul(u_model[0], mul(skin, vec4(a_position, 1.0)));
    v_texcoord0 = a_texcoord0;
    gl_Position = mul(u_pass_shadowViewProj, worldPosition);
}

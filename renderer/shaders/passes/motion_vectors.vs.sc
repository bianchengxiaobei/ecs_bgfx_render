$input a_position, a_texcoord2, a_texcoord3
$output v_currentClip, v_prevClip

#include "common/common.sc"
#define HBG_SKIN_PREVIOUS 1
#include "common/skinning.sc"

void main()
{
    const mat4 skin = hbgSkinMatrix(a_texcoord2, a_texcoord3);
    const mat4 previousSkin = hbgSkinMatrixPrevious(a_texcoord2, a_texcoord3);
    const vec4 worldPosition = mul(u_model[0], mul(skin, vec4(a_position, 1.0)));
    const vec4 previousWorldPosition = mul(u_object_prevModel, mul(previousSkin, vec4(a_position, 1.0)));

    v_currentClip = mul(u_global_nonJitteredViewProj, worldPosition);
    v_prevClip = mul(u_global_prevViewProj, previousWorldPosition);
    gl_Position = mul(u_global_viewProj, worldPosition);
}

$input v_texcoord0

#include "common/common.sc"

SAMPLER2D(s_baseColorMap, 0);

uniform vec4 u_pickId;
uniform vec4 u_pickAlphaClip;
void main()
{
    const float alpha = texture2D(s_baseColorMap, v_texcoord0).a * u_pickAlphaClip.x;
    if (alpha < u_pickAlphaClip.y)
    {
        discard;
    }
    gl_FragColor = u_pickId;
}

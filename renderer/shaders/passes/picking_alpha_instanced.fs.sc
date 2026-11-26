$input v_texcoord0, v_pickColor

#include "common/common.sc"

SAMPLER2D(s_baseColorMap, 0);
void main()
{
    const float alpha = texture2D(s_baseColorMap, v_texcoord0).a;
    if (alpha < v_pickColor.w)
    {
        discard;
    }
    gl_FragColor = vec4(v_pickColor.rgb, 1.0);
}

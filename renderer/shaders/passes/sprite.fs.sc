$input v_texcoord0, v_color0, v_texcoord1

#include "common/common.sc"

SAMPLER2D(s_baseColorMap, 0);

void main()
{
    vec4 color = texture2D(s_baseColorMap, v_texcoord0) * v_color0;
    if (v_texcoord1.y > 0.5 && color.a < v_texcoord1.x)
    {
        discard;
    }
    gl_FragColor = color;
}

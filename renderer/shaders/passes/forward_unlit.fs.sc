$input v_texcoord0, v_worldPos, v_normal, v_tangent, v_bitangent

#include "common/common.sc"

SAMPLER2D(s_baseColorMap, 0);

void main()
{
    vec4 color = texture2D(s_baseColorMap, v_texcoord0) * u_material_baseColorFactor;
#ifdef ALPHA_CLIP
    if (color.a < u_material_metallicRoughness.w)
    {
        discard;
    }
#endif
    gl_FragColor = color;
}

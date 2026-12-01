$input v_texcoord0

#include "common/common.sc"

SAMPLER2D(s_gbuffer4, 0);
SAMPLER2DARRAY(s_lightmapColor, 1);

void main()
{
    const vec2 gbufferUV = vec2(v_texcoord0.x, 1.0 - v_texcoord0.y);
    const vec4 lightmapData = texture2D(s_gbuffer4, gbufferUV);
    vec4 shadowMask = vec4(1.0, 1.0, 1.0, 1.0);
    if (lightmapData.a > 0.5 && u_pass_lightmapParams.z > 0.5)
    {
        const int layerStride = max(int(u_pass_lightmapParams.x + 0.5), 1);
        const int lightmapBase = int(lightmapData.z + 0.5) * layerStride;
        shadowMask = texture2DArray(s_lightmapColor,
                                    vec3(lightmapData.xy, lightmapBase + layerStride - 1));
    }
    gl_FragColor = shadowMask;
}

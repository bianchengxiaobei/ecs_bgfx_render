$input v_texcoord0

#include "common/common.sc"

void main()
{
    // The static-lighting raster pass writes gbufferLightmap.a=0.5 (SH) or
    // 1+set (lightmap) and the matching shadow-mask/ProbesOcclusion texel into
    // the second attachment.
    // This fullscreen clear runs first so opaque pixels without lightmap or SH
    // data retain the "no static lighting" value 1.
    gl_FragData[0] = vec4(0.0, 0.0, 0.0, 0.0);
    gl_FragData[1] = vec4(1.0, 1.0, 1.0, 1.0);
}
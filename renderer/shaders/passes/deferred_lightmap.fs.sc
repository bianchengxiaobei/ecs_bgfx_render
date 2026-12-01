$input v_texcoord0

#include "common/common.sc"
#include "lighting/gbuffer_decode.sc"
#include "lighting/sh9.sc"

SAMPLER2D(s_gbuffer4, 4);
SAMPLER2DARRAY(s_lightmapColor, 5);
SAMPLER2D(s_ssao, 6);

vec3 hbgDeferredLightmapAmbientDiffuse(SurfaceData surfaceData)
{
    const vec3 normalWS = normalize(surfaceData.normalWS);
    if (u_environment_skyParams.z > 0.5)
    {
        const vec3 ambientSH = hbgSampleSH9Packed(normalWS, u_environment_shAr, u_environment_shAg,
                                                  u_environment_shAb, u_environment_shBr,
                                                  u_environment_shBg, u_environment_shBb,
                                                  u_environment_shCr);
        return surfaceData.baseColor * (1.0 - surfaceData.metallic) *
               surfaceData.ambientOcclusion * ambientSH * u_environment_skyParams.x;
    }
    return surfaceData.baseColor * (1.0 - surfaceData.metallic) *
           surfaceData.ambientOcclusion * u_pass_ambientColor.rgb * u_pass_ambientColor.w;
}

void main()
{
    const vec2 gbufferUV = vec2(v_texcoord0.x, 1.0 - v_texcoord0.y);
    const vec4 lightmapData = texture2D(s_gbuffer4, gbufferUV);
    if (lightmapData.a <= 0.5 || lightmapData.a > 1.5)
    {
        gl_FragColor = vec4(0.0, 0.0, 0.0, 0.0);
        return;
    }

    SurfaceData surfaceData = hbgDecodeGBufferSurface(gbufferUV);
    if (u_ssao_params2.w > 0.5)
    {
        surfaceData.ambientOcclusion *= hbgSaturate(texture2D(s_ssao, v_texcoord0).r);
    }

    const vec2 lightmapUV = lightmapData.xy;
    const int layerStride = max(int(u_pass_lightmapParams.x + 0.5), 1);
    const int lightmapBase = int(lightmapData.z + 0.5) * layerStride;

    vec3 baked = texture2DArray(s_lightmapColor, vec3(lightmapUV, lightmapBase)).rgb;
    if (u_pass_lightmapParams.y > 0.5)
    {
        const vec4 direction = texture2DArray(s_lightmapColor, vec3(lightmapUV, lightmapBase + 1));
        const float halfLambert =
            dot(normalize(surfaceData.normalWS), direction.xyz - 0.5) + 0.5;
        baked *= halfLambert / max(1e-4, direction.w);
    }
    baked *= surfaceData.baseColor * (1.0 - surfaceData.metallic);

    const vec3 ambient = hbgDeferredLightmapAmbientDiffuse(surfaceData);
    gl_FragColor = vec4(max(baked - ambient, vec3(0.0, 0.0, 0.0)), 0.0);
}

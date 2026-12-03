$input v_texcoord0

#include "common/common.sc"
#include "lighting/gbuffer_decode.sc"
#include "lighting/sh9.sc"
#include "lighting/lightmap_sets.sc"

SAMPLER2D(s_gbuffer4, 4);
SAMPLER2DARRAY(s_lightmapColor, 5);
SAMPLER2D(s_ssao, 6);
SAMPLER2DARRAY(s_lightmapColor1, 7);
SAMPLER2DARRAY(s_lightmapColor2, 8);
SAMPLER2DARRAY(s_lightmapColor3, 9);
SAMPLER2DARRAY(s_lightmapColor4, 10);
SAMPLER2DARRAY(s_lightmapColor5, 11);
SAMPLER2DARRAY(s_lightmapColor6, 12);
SAMPLER2DARRAY(s_lightmapColor7, 13);

vec4 hbgSampleLightmapSet(int lightmapSet, vec3 uv)
{
    vec4 result = texture2DArray(s_lightmapColor, uv);
    if (lightmapSet == 1) result = texture2DArray(s_lightmapColor1, uv);
    if (lightmapSet == 2) result = texture2DArray(s_lightmapColor2, uv);
    if (lightmapSet == 3) result = texture2DArray(s_lightmapColor3, uv);
    if (lightmapSet == 4) result = texture2DArray(s_lightmapColor4, uv);
    if (lightmapSet == 5) result = texture2DArray(s_lightmapColor5, uv);
    if (lightmapSet == 6) result = texture2DArray(s_lightmapColor6, uv);
    if (lightmapSet == 7) result = texture2DArray(s_lightmapColor7, uv);
    return result;
}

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
    if (lightmapData.a < 0.75)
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
    const int lightmapSet = int(floor(lightmapData.a + 0.5)) - 1;
    const int groupBase = int(u_pass_lightmapGroupParams.x + 0.5);
    const int groupCount = int(u_pass_lightmapGroupParams.y + 0.5);
    const int localSet = lightmapSet - groupBase;
    if (localSet < 0 || localSet >= groupCount)
    {
        gl_FragColor = vec4(0.0, 0.0, 0.0, 0.0);
        return;
    }

    const vec4 lightmapSetParams = hbgLightmapSetParams(localSet);
    const int layerStride = max(int(lightmapSetParams.x + 0.5), 1);
    const int lightmapBase = int(lightmapSetParams.w + 0.5) +
                             int(lightmapData.z + 0.5) * layerStride;

    vec3 baked = hbgSampleLightmapSet(localSet, vec3(lightmapUV, lightmapBase)).rgb;
    if (lightmapSetParams.y > 0.5)
    {
        const vec4 direction =
            hbgSampleLightmapSet(localSet, vec3(lightmapUV, lightmapBase + 1));
        const float halfLambert =
            dot(normalize(surfaceData.normalWS), direction.xyz - 0.5) + 0.5;
        baked *= halfLambert / max(1e-4, direction.w);
    }
    baked *= surfaceData.baseColor * (1.0 - surfaceData.metallic);

    const vec3 ambient = hbgDeferredLightmapAmbientDiffuse(surfaceData);
    gl_FragColor = vec4(max(baked - ambient, vec3(0.0, 0.0, 0.0)), 0.0);
}

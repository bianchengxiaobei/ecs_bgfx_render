$input v_texcoord0

#include "common/common.sc"
#include "lighting/gbuffer_decode.sc"
#include "lighting/apv.sc"
#include "lighting/direct_lighting.sc"

SAMPLER2D(s_gbuffer4, 12);
SAMPLER2D(s_depthPyramid, 4);
SAMPLER2D(s_ssao, 11);

void main()
{
    const vec2 gbufferUV = vec2(v_texcoord0.x, 1.0 - v_texcoord0.y);
    const vec4 lightmapData = texture2D(s_gbuffer4, gbufferUV);
    if (lightmapData.a < 0.25 || lightmapData.a > 0.75)
    {
        gl_FragColor = vec4(0.0, 0.0, 0.0, 0.0);
        return;
    }
    SurfaceData surfaceData = hbgDecodeGBufferSurface(gbufferUV);
    if (u_ssao_params2.w > 0.5)
    {
        surfaceData.ambientOcclusion *= hbgSaturate(texture2D(s_ssao, v_texcoord0).r);
    }

    const float depth = texture2D(s_depthPyramid, v_texcoord0).r;
    const vec2 ndc = v_texcoord0 * vec2(2.0, 2.0) - vec2(1.0, 1.0);
    vec4 worldPosition = mul(u_global_invViewProj, vec4(ndc, depth, 1.0));
    worldPosition.xyz /= worldPosition.w;

    const vec3 viewWS = u_global_cameraPos.xyz - worldPosition.xyz;
    const vec3 globalAmbient =
        hbgEvaluateAmbient(surfaceData, viewWS, worldPosition.xyz,
                           u_pass_ambientColor.rgb, u_pass_ambientColor.w);
    bool apvValid = false;
    const vec3 apvIrradiance =
        hbgSampleApvIrradiance(worldPosition.xyz, surfaceData.normalWS, viewWS, apvValid);
    const vec3 shAmbient =
        apvValid ? hbgEvaluateAmbientSHFromIrradiance(surfaceData, viewWS, worldPosition.xyz,
                                                       apvIrradiance)
                 : hbgEvaluateAmbientSH(surfaceData, viewWS, worldPosition.xyz,
                                        u_pass_ambientColor.rgb, u_pass_ambientColor.w,
                                        lightmapData.rgb, true);
    gl_FragColor = vec4(shAmbient - globalAmbient, 0.0);
}
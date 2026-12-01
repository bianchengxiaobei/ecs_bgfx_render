$input v_texcoord0

#include "common/common.sc"
#include "lighting/gbuffer_decode.sc"
#include "lighting/light_loop.sc"

SAMPLER2D(s_depthPyramid, 4);
SAMPLER2D(s_ssao, 11);

void main()
{
    const vec2 gbufferUV = vec2(v_texcoord0.x, 1.0 - v_texcoord0.y);
    SurfaceData surfaceData = hbgDecodeGBufferSurface(gbufferUV);
    if (u_pass_lightmapParams.z > 1.5) {
        // Stage 12 carries the static shadow mask auxiliary data when the
        // renderer overrides lightmapParams.z to 2. Lightmap batches store the
        // packed unity_ShadowMasks texel; SH-only batches store the per-instance
        // unity_ProbesOcclusion texel. SH irradiance itself is applied by the
        // additive Deferred SH Ambient pass.
        surfaceData.shadowMask = texture2DLod(s_shadowMapPoint, v_texcoord0, 0.0);
    }
    const float depth = texture2D(s_depthPyramid, v_texcoord0).r;
    const vec2 ndc = v_texcoord0 * vec2(2.0, 2.0) - vec2(1.0, 1.0);
    vec4 worldPosition = mul(u_global_invViewProj, vec4(ndc, depth, 1.0));
    worldPosition.xyz /= worldPosition.w;

    if (u_ssao_params2.w > 0.5)
    {
        surfaceData.ambientOcclusion *= hbgSaturate(texture2D(s_ssao, v_texcoord0).r);
    }

    const vec3 viewWS = u_global_cameraPos.xyz - worldPosition.xyz;
    const float shadowVisibility =
        hbgSampleDirectionalShadow(worldPosition.xyz, surfaceData.normalWS);
    const vec3 color = hbgEvaluateLightLoop(surfaceData, viewWS, worldPosition.xyz,
                                            shadowVisibility) +
                       surfaceData.emissive;

    gl_FragColor = vec4(max(color, vec3(0.0, 0.0, 0.0)), 1.0);
}

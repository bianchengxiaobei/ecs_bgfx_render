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
    vec3 ambientSH = vec3(0.0, 0.0, 0.0);
    bool useAmbientSH = false;
    if (u_pass_lightmapParams.z > 1.5) {
        // Stage 12 carries the static lighting auxiliary data when the renderer
        // overrides lightmapParams.z to 2; stage 6 still holds dynamic shadows.
        // Alpha 4 selects SH irradiance, 2..2.5 carries a lightmap shadow mask,
        // and values <= 1 mean no static lighting data.
        const vec4 staticLighting = texture2DLod(s_shadowMapPoint, v_texcoord0, 0.0);
        if (staticLighting.a > 3.5) {
            ambientSH = staticLighting.rgb;
            useAmbientSH = true;
            surfaceData.shadowMask = vec4(1.0, 1.0, 1.0, 1.0);
        } else if (staticLighting.a > 1.5) {
            surfaceData.shadowMask =
                vec4(staticLighting.rgb, hbgSaturate((staticLighting.a - 2.0) * 2.0));
        } else {
            surfaceData.shadowMask = vec4(1.0, 1.0, 1.0, 1.0);
        }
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
    const vec3 color = hbgEvaluateLightLoopSH(surfaceData, viewWS, worldPosition.xyz, shadowVisibility,
                                              ambientSH, useAmbientSH) +
                       surfaceData.emissive;

    gl_FragColor = vec4(max(color, vec3(0.0, 0.0, 0.0)), 1.0);
}

$input v_texcoord0, v_worldPos, v_normal, v_tangent, v_bitangent

#include "material/surface_data.sc"
#include "lighting/light_loop.sc"
#include "lighting/apv_buffer.sc"

void main()
{
    vec3 viewWS = u_global_cameraPos.xyz - v_worldPos;
    vec3 normalWS = normalize(v_normal);

    float viewSign = gl_FrontFacing ? -1.0 : 1.0;
    SurfaceData surfaceData = hbgMakeSurfaceData(v_worldPos, normalWS, v_tangent, v_bitangent,
                                                 v_texcoord0, viewSign);
    surfaceData.lightLayerMask = u_object_lightLayerMask.x;

    hbgApplyApvMaskMap(surfaceData, v_texcoord0);
    const int materialFlags = int(u_object_lightLayerMask.z + 0.5);
    if ((materialFlags & 1) != 0)
    {
        hbgApplyApvDoubleSided(surfaceData, viewSign);
    }

    const vec2 contactShadowData = hbgSampleContactShadow(gl_FragCoord.xy * u_global_screenSize.zw);
    surfaceData.contactShadowMask = contactShadowData.x;
    surfaceData.contactShadowFade = contactShadowData.y;

    if (u_object_lightLayerMask.y > 0.5 &&
        surfaceData.alpha < u_material_metallicRoughness.w)
    {
        discard;
    }

    const float shadowVisibility = hbgSampleDirectionalShadow(v_worldPos, surfaceData.normalWS);
    bool apvValid = false;
    vec4 apvOcclusion = vec4(1.0, 1.0, 1.0, 1.0);
    const vec3 apvIrradiance = hbgSampleApvIrradianceWithOcclusion(
        v_worldPos, surfaceData.normalWS, viewWS, apvValid, apvOcclusion);
    if (apvValid && u_apv_occlusion.x > 0.5)
    {
        surfaceData.shadowMask = apvOcclusion;
    }

    vec3 color = hbgEvaluateLightLoop(surfaceData, viewWS, v_worldPos, shadowVisibility) +
                 surfaceData.emissive;
    if (apvValid)
    {
        const vec3 baseAmbient =
            hbgEvaluateAmbient(surfaceData, viewWS, v_worldPos, u_pass_ambientColor.rgb,
                               u_pass_ambientColor.w);
        const vec3 apvAmbient =
            hbgEvaluateAmbientSHFromIrradiance(surfaceData, viewWS, v_worldPos, apvIrradiance);
        color += apvAmbient - baseAmbient;
    }

    gl_FragColor = vec4(max(color, vec3(0.0, 0.0, 0.0)), surfaceData.alpha);
}

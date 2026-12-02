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

#ifdef ALPHA_CLIP
    if (surfaceData.alpha < u_material_metallicRoughness.w)
    {
        discard;
    }
#endif

    const float shadowVisibility = hbgSampleDirectionalShadow(v_worldPos, surfaceData.normalWS);
    vec3 color = hbgEvaluateLightLoop(surfaceData, viewWS, v_worldPos, shadowVisibility) +
                 surfaceData.emissive;

    bool apvValid = false;
    const vec3 apvIrradiance =
        hbgSampleApvIrradiance(v_worldPos, surfaceData.normalWS, apvValid);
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

$input v_texcoord0, v_worldPos, v_normal, v_tangent, v_bitangent, v_propertyWords

#include "material/surface_data.sc"
#include "material/instance_properties.sc"
#include "lighting/light_loop.sc"
#include "lighting/apv_buffer.sc"

void main()
{
    vec3 viewWS = u_global_cameraPos.xyz - v_worldPos;
    vec3 normalWS = normalize(v_normal);

    float viewSign = gl_FrontFacing ? -1.0 : 1.0;
    SurfaceData surfaceData = hbgMakeSurfaceData(v_worldPos, normalWS, v_tangent, v_bitangent,
                                                 v_texcoord0, viewSign);
    const InstancePropertyValues properties = hbgLoadInstanceProperties(v_propertyWords);
    hbgApplyInstanceProperties(surfaceData, v_texcoord0, properties);
    if (hbgLODFadeDiscard(properties.lodFade, gl_FragCoord.xy))
    {
        discard;
    }
    surfaceData.lightLayerMask = u_object_lightLayerMask.x;

    const float shadowVisibility = hbgSampleDirectionalShadow(v_worldPos, surfaceData.normalWS);
    vec3 ambientSH = vec3(0.0, 0.0, 0.0);
    bool useAmbientSH = false;
    if ((properties.mask & HBG_INSTANCE_PROPERTY_SH) != 0)
    {
        const int shBase = int(v_propertyWords.x + 0.5);
        ambientSH = hbgSampleInstanceSH9(shBase, normalWS);
        surfaceData.shadowMask = hbgSampleInstanceProbesOcclusion(shBase);
        useAmbientSH = true;
    }
    vec3 color = hbgEvaluateLightLoopSH(surfaceData, viewWS, v_worldPos, shadowVisibility,
                                        ambientSH, useAmbientSH) +
                 surfaceData.emissive;

    bool apvValid = false;
    const vec3 apvIrradiance =
        hbgSampleApvIrradiance(v_worldPos, surfaceData.normalWS, apvValid);
    if (apvValid)
    {
        const vec3 baseAmbient =
            hbgEvaluateAmbientSH(surfaceData, viewWS, v_worldPos, u_pass_ambientColor.rgb,
                                 u_pass_ambientColor.w, ambientSH, useAmbientSH);
        const vec3 apvAmbient =
            hbgEvaluateAmbientSHFromIrradiance(surfaceData, viewWS, v_worldPos, apvIrradiance);
        color += apvAmbient - baseAmbient;
    }

    gl_FragColor = vec4(max(color, vec3(0.0, 0.0, 0.0)), surfaceData.alpha);
}

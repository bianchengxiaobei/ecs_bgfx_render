$input v_texcoord0, v_worldPos, v_normal, v_tangent, v_bitangent, v_propertyWords

#include "material/surface_data.sc"
#include "material/instance_properties.sc"
#include "lighting/contact_shadow.sc"
#include "lighting/light_loop.sc"

void main()
{
    vec3 viewWS = u_global_cameraPos.xyz - v_worldPos;
    vec3 normalWS = normalize(v_normal);

    // bgfx reports the glTF CCW front face as back-facing on these
    // backends; invert the sign so double-sided normals still point outward.
    float viewSign = gl_FrontFacing ? -1.0 : 1.0;
    SurfaceData surfaceData = hbgMakeSurfaceData(v_worldPos, normalWS, v_tangent, v_bitangent,
                                                 v_texcoord0, viewSign);
    const InstancePropertyValues properties = hbgLoadInstanceProperties(v_propertyWords);
#ifdef HBG_INSTANCE_PROPERTY_TEXTURE
    hbgApplyApvMaskMap(surfaceData, v_texcoord0);
#endif
    hbgApplyInstanceProperties(surfaceData, v_texcoord0, properties);
#ifdef HBG_INSTANCE_PROPERTY_TEXTURE
    const int materialFlags = int(u_object_lightLayerMask.z + 0.5);
    if ((materialFlags & 2) != 0)
    {
        hbgApplyApvNormalMap(surfaceData, v_worldPos, v_tangent, v_bitangent, v_texcoord0);
    }
    if ((materialFlags & 1) != 0)
    {
        hbgApplyApvDoubleSided(surfaceData, viewSign);
    }
#endif

if (surfaceData.alpha < hbgInstanceAlphaCutoff(properties))
    {
        discard;
    }

#ifdef HBG_INSTANCE_PROPERTY_TEXTURE
    if (hbgLODFadeDiscard(properties.lodFade, gl_FragCoord.xy))
    {
        discard;
    }
#endif
    surfaceData.lightLayerMask = u_object_lightLayerMask.x;

    const vec2 contactShadowData = hbgSampleContactShadow(gl_FragCoord.xy * u_global_screenSize.zw);
    surfaceData.contactShadowMask = contactShadowData.x;
    surfaceData.contactShadowFade = contactShadowData.y;

    const float shadowVisibility = hbgSampleDirectionalShadow(v_worldPos, surfaceData.normalWS);
#ifdef HBG_INSTANCE_PROPERTY_TEXTURE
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
#else
    vec3 color = hbgEvaluateLightLoop(surfaceData, viewWS, v_worldPos, shadowVisibility) +
                 surfaceData.emissive;
#endif
    gl_FragColor = vec4(max(color, vec3(0.0, 0.0, 0.0)), surfaceData.alpha);
}


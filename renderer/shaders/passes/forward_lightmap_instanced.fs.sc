$input v_texcoord0, v_texcoord1, v_worldPos, v_normal, v_tangent, v_bitangent, v_propertyWords

#include "material/surface_data.sc"
#include "material/instance_properties.sc"
#include "lighting/contact_shadow.sc"
#include "lighting/light_loop.sc"

SAMPLER2DARRAY(s_lightmapColor, 12);

vec3 hbgAmbientDiffuse(SurfaceData surfaceData, vec3 ambientSH, bool useAmbientSH)
{
    if (useAmbientSH)
    {
        return surfaceData.baseColor * (1.0 - surfaceData.metallic) *
               surfaceData.ambientOcclusion * ambientSH;
    }
    const vec3 normalWS = normalize(surfaceData.normalWS);
    if (u_environment_skyParams.z > 0.5)
    {
        return surfaceData.baseColor * (1.0 - surfaceData.metallic) *
               surfaceData.ambientOcclusion * hbgSampleSH9(normalWS) *
               u_environment_skyParams.x;
    }
    return surfaceData.baseColor * (1.0 - surfaceData.metallic) *
           surfaceData.ambientOcclusion * u_pass_ambientColor.rgb * u_pass_ambientColor.w;
}

void main()
{
    vec3 viewWS = u_global_cameraPos.xyz - v_worldPos;
    vec3 normalWS = normalize(v_normal);

    // bgfx reports the glTF CCW front face as back-facing on these
    // backends; invert the sign so double-sided normals still point outward.
    float viewSign = gl_FrontFacing ? -1.0 : 1.0;
    SurfaceData surfaceData = hbgMakeSurfaceData(v_worldPos, normalWS, v_tangent, v_bitangent,
                                                 v_texcoord0, viewSign);
    const InstancePropertyValues properties =
        hbgLoadInstanceProperties(v_propertyWords);
    hbgApplyInstanceProperties(surfaceData, v_texcoord0, properties);
    if (gl_FrontFacing)
    {
        surfaceData.normalWS = -surfaceData.normalWS;
    }
    if (u_object_lightLayerMask.y > 0.5 &&
        surfaceData.alpha < hbgInstanceAlphaCutoff(properties))
    {
        discard;
    }
    if (hbgLODFadeDiscard(properties.lodFade, gl_FragCoord.xy))
    {
        discard;
    }
    surfaceData.lightLayerMask = u_object_lightLayerMask.x;

    const vec2 contactShadowData =
        hbgSampleContactShadow(gl_FragCoord.xy * u_global_screenSize.zw);
    surfaceData.contactShadowMask = contactShadowData.x;
    surfaceData.contactShadowFade = contactShadowData.y;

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
    const bool lightmapped = (properties.mask & HBG_INSTANCE_PROPERTY_LIGHTMAP) != 0;
    vec2 lightmapUV = vec2(0.0, 0.0);
    int lightmapBase = 0;
    int layerStride = 1;
    if (lightmapped)
    {
        const int base = int(v_propertyWords.x + 0.5);
        const vec4 lightmapST =
            hbgFetchInstanceProperty(base, HBG_INSTANCE_PROPERTY_UNITY_LIGHTMAP_ST_TEXEL);
        const float lightmapIndex =
            hbgFetchInstanceProperty(base, HBG_INSTANCE_PROPERTY_UNITY_LIGHTMAP_INDEX_TEXEL).x;
        lightmapUV = v_texcoord1 * lightmapST.xy + lightmapST.zw;
        layerStride = max(int(u_pass_lightmapParams.x + 0.5), 1);
        lightmapBase = int(u_pass_lightmapParams.w + 0.5) +
                       int(lightmapIndex + 0.5) * layerStride;

        // LIGHTMAP_ON path in HDRP SampleShadowMask uses unity_ShadowMasks, not
        // unity_ProbesOcclusion. Clear probe occlusion even when this lightmap
        // has no shadow mask. Sample before the light loop so direct lights use it.
        surfaceData.shadowMask = vec4(1.0, 1.0, 1.0, 1.0);
        if (u_pass_lightmapParams.z > 0.5)
        {
            surfaceData.shadowMask =
                texture2DArray(s_lightmapColor, vec3(lightmapUV, lightmapBase + layerStride - 1));
        }
    }

    vec3 color = hbgEvaluateLightLoopSH(surfaceData, viewWS, v_worldPos, shadowVisibility,
                                        ambientSH, useAmbientSH);
    color += surfaceData.emissive;

    if (lightmapped)
    {
        vec3 baked = texture2DArray(s_lightmapColor,
                                    vec3(lightmapUV, lightmapBase)).rgb;
        if (u_pass_lightmapParams.y > 0.5)
        {
            const vec4 direction =
                texture2DArray(s_lightmapColor, vec3(lightmapUV, lightmapBase + 1));
            const float halfLambert =
                dot(normalize(surfaceData.normalWS), direction.xyz - 0.5) + 0.5;
            baked *= halfLambert / max(1e-4, direction.w);
        }
        baked *= surfaceData.baseColor * (1.0 - surfaceData.metallic);
        color += baked - hbgAmbientDiffuse(surfaceData, ambientSH, useAmbientSH);
    }

    gl_FragColor = vec4(max(color, vec3(0.0, 0.0, 0.0)), surfaceData.alpha);
}

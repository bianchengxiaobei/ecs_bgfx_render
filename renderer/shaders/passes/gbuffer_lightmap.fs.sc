$input v_texcoord0, v_texcoord1, v_worldPos, v_normal, v_tangent, v_bitangent, v_propertyWords

#include "material/surface_data.sc"
#include "material/instance_properties.sc"
#include "lighting/apv_buffer.sc"

SAMPLER2DARRAY(s_lightmapColor, 5);

void main()
{
    const vec3 normalWS = normalize(v_normal);
    const float viewSign = gl_FrontFacing ? -1.0 : 1.0;
    SurfaceData surfaceData = hbgMakeSurfaceData(v_worldPos, normalWS, v_tangent, v_bitangent,
                                                 v_texcoord0, viewSign);
    const InstancePropertyValues properties = hbgLoadInstanceProperties(v_propertyWords);
    hbgApplyInstanceProperties(surfaceData, v_texcoord0, properties);

    if (u_object_lightLayerMask.y > 0.5 &&
        surfaceData.alpha < hbgInstanceAlphaCutoff(properties))
    {
        discard;
    }

    const int base = int(v_propertyWords.x + 0.5);
    if ((properties.mask & HBG_INSTANCE_PROPERTY_LIGHTMAP) == 0) {
        if ((properties.mask & HBG_INSTANCE_PROPERTY_SH) != 0) {
#ifdef HBG_INSTANCE_PROPERTY_TEXTURE
            const vec3 sh = hbgSampleInstanceSH9(base, surfaceData.normalWS);
            gl_FragData[0] = vec4(sh, 0.5);
            const vec3 viewWS = u_global_cameraPos.xyz - v_worldPos;
            bool apvOcclusionValid = false;
            vec4 apvOcclusion = vec4(1.0, 1.0, 1.0, 1.0);
            if (u_apv_occlusion.x > 0.5 && u_apv_params.x > 0.5)
            {
                vec3 unusedIrradiance = hbgSampleApvIrradianceWithOcclusion(
                    v_worldPos, surfaceData.normalWS, viewWS, apvOcclusionValid,
                    apvOcclusion);
            }
            gl_FragData[1] = apvOcclusionValid
                                 ? apvOcclusion
                                 : hbgSampleInstanceProbesOcclusion(base);
#else
            gl_FragData[0] = vec4(1.0, 1.0, 1.0, 0.5);
            gl_FragData[1] = vec4(1.0, 1.0, 1.0, 1.0);
#endif
        } else {
            gl_FragData[0] = vec4(0.0, 0.0, 0.0, 0.0);
            gl_FragData[1] = vec4(1.0, 1.0, 1.0, 1.0);
        }
        return;
    }

    const vec4 lightmapST =
        hbgFetchInstanceProperty(base, HBG_INSTANCE_PROPERTY_UNITY_LIGHTMAP_ST_TEXEL);
    const float lightmapIndex =
        hbgFetchInstanceProperty(base, HBG_INSTANCE_PROPERTY_UNITY_LIGHTMAP_INDEX_TEXEL).x;
    const vec2 lightmapUV = v_texcoord1 * lightmapST.xy + lightmapST.zw;
    const int lightmapSet = int(u_object_lightLayerMask.z + 0.5);
    gl_FragData[0] = vec4(lightmapUV, lightmapIndex, 1.0 + float(lightmapSet));

    vec4 shadowMask = vec4(1.0, 1.0, 1.0, 1.0);
    if (u_pass_lightmapParams.z > 0.5)
    {
        const int layerStride = max(int(u_pass_lightmapParams.x + 0.5), 1);
        const int lightmapBase = int(u_pass_lightmapParams.w + 0.5) +
                                 int(lightmapIndex + 0.5) * layerStride;
        shadowMask = texture2DArray(
            s_lightmapColor, vec3(lightmapUV, lightmapBase + layerStride - 1));
    }
    gl_FragData[1] = shadowMask;
}
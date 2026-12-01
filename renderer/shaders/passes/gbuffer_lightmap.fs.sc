$input v_texcoord0, v_texcoord1, v_worldPos, v_normal, v_tangent, v_bitangent, v_propertyWords

#include "material/surface_data.sc"
#include "material/instance_properties.sc"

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
            gl_FragColor = vec4(sh, 2.0);
#else
            gl_FragColor = vec4(1.0, 1.0, 1.0, 2.0);
#endif
        } else {
            gl_FragColor = vec4(0.0, 0.0, 0.0, 0.0);
        }
        return;
    }

    const vec4 lightmapST =
        hbgFetchInstanceProperty(base, HBG_INSTANCE_PROPERTY_UNITY_LIGHTMAP_ST_TEXEL);
    const float lightmapIndex =
        hbgFetchInstanceProperty(base, HBG_INSTANCE_PROPERTY_UNITY_LIGHTMAP_INDEX_TEXEL).x;
    gl_FragColor = vec4(v_texcoord1 * lightmapST.xy + lightmapST.zw, lightmapIndex, 1.0);
}

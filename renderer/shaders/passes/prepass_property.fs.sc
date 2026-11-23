$input v_texcoord0, v_worldPos, v_normal, v_tangent, v_bitangent, v_propertyWords

#include "material/surface_data.sc"
#include "material/instance_properties.sc"
#include "material/normal_buffer.sc"

void main()
{
    const vec3 normalWS = normalize(v_normal);
    const float viewSign = gl_FrontFacing ? -1.0 : 1.0;
    SurfaceData surfaceData = hbgMakeSurfaceData(v_worldPos, normalWS, v_tangent, v_bitangent,
                                                 v_texcoord0, viewSign);
    const InstancePropertyValues properties = hbgLoadInstanceProperties(v_propertyWords);
    hbgApplyInstanceProperties(surfaceData, v_texcoord0, properties);

    if (surfaceData.alpha < hbgInstanceAlphaCutoff(properties))
    {
        discard;
    }

    gl_FragColor = hbgEncodeNormalBuffer(surfaceData.normalWS, surfaceData.perceptualRoughness);
}


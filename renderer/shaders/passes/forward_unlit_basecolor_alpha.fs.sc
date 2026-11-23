$input v_texcoord0, v_worldPos, v_normal, v_tangent, v_bitangent, v_propertyWords

#include "common/common.sc"

SAMPLER2D(s_baseColorMap, 0);
SAMPLER2D(s_emissiveMap, 4);

#include "material/instance_properties.sc"

void main()
{
    const InstancePropertyValues properties = hbgLoadInstanceProperties(v_propertyWords);
    vec4 color = texture2D(s_baseColorMap, v_texcoord0) *
                 ((properties.mask & HBG_INSTANCE_PROPERTY_BASE_COLOR) != 0
                      ? properties.baseColor
                      : u_material_baseColorFactor);
    if ((properties.mask & HBG_INSTANCE_PROPERTY_EMISSIVE_COLOR) != 0)
    {
        color.rgb += max(texture2D(s_emissiveMap, v_texcoord0).rgb * properties.emissive,
                         vec3(0.0, 0.0, 0.0));
    }
    if (color.a < hbgInstanceAlphaCutoff(properties))
    {
        discard;
    }
    gl_FragColor = color;
}


$input v_texcoord0, v_propertyWords

#include "common/common.sc"

SAMPLER2D(s_baseColorMap, 0);
SAMPLER2D(s_emissiveMap, 4);

#include "material/instance_properties.sc"

void main()
{
    const InstancePropertyValues properties = hbgLoadInstanceProperties(v_propertyWords);
    float alpha = texture2D(s_baseColorMap, v_texcoord0).a;
    alpha *= (properties.mask & HBG_INSTANCE_PROPERTY_BASE_COLOR) != 0
                 ? properties.baseColor.a
                 : u_material_baseColorFactor.a;
    if (alpha < hbgInstanceAlphaCutoff(properties))
    {
        discard;
    }
    gl_FragColor = vec4(1.0, 1.0, 1.0, 1.0);
}


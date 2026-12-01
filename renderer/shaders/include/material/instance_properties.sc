#ifndef HBG_INSTANCE_PROPERTIES_SC
#define HBG_INSTANCE_PROPERTIES_SC

#include "common/common.sc"
#include "generated/instance_properties.sc"
#include "lighting/sh9.sc"
#include "material/surface_data_types.sc"

#define HBG_INSTANCE_PROPERTY_BASE_COLOR 1
#define HBG_INSTANCE_PROPERTY_EMISSIVE_COLOR 2
#define HBG_INSTANCE_PROPERTY_ALPHA_CUTOFF 4
#define HBG_INSTANCE_PROPERTY_METALLIC 8
#define HBG_INSTANCE_PROPERTY_SMOOTHNESS 16
#define HBG_INSTANCE_PROPERTY_LIGHTMAP 32
#define HBG_INSTANCE_PROPERTY_SH 64
#define HBG_INSTANCE_PROPERTY_LOD_FADE 128

#ifdef HBG_INSTANCE_PROPERTY_TEXTURE
SAMPLER2D(s_instancePropertyTexture, 15);
uniform vec4 u_instance_propertyTextureParams;
#endif

struct InstancePropertyValues
{
    vec4 baseColor;
    vec4 lodFade;
    vec3 emissive;
    float alphaCutoff;
    float metallic;
    float smoothness;
    int mask;
};

float hbgHalfToFloat(uint halfValue)
{
    const uint sign = (halfValue & 0x8000u) << 16u;
    const uint exponent = (halfValue >> 10u) & 0x1fu;
    const uint mantissa = halfValue & 0x3ffu;
    if (exponent == 0u)
    {
        return 0.0;
    }
    return uintBitsToFloat(sign | ((exponent + 112u) << 23u) | (mantissa << 13u));
}

InstancePropertyValues hbgUnpackInstanceProperties(vec4 propertyWords)
{
    const uvec4 bits = floatBitsToUint(propertyWords);
    const vec2 rg = vec2(hbgHalfToFloat(bits.x), hbgHalfToFloat(bits.x >> 16u));
    const vec2 bz = vec2(hbgHalfToFloat(bits.y), 0.0);

    const uint rgbe = bits.z;
    const float emissiveExponent = exp2(float((rgbe >> 24u) & 0xffu) - 128.0);
    const vec3 emissive =
        vec3(float(rgbe & 0xffu), float((rgbe >> 8u) & 0xffu), float((rgbe >> 16u) & 0xffu)) *
        (emissiveExponent / 255.0);

    InstancePropertyValues values;
    values.baseColor = vec4(rg, bz.x, float((bits.y >> 16u) & 0xffu) / 255.0);
    values.emissive = emissive;
    values.metallic = float(bits.w & 0xffu) / 255.0;
    values.smoothness = float((bits.w >> 8u) & 0xffu) / 255.0;
    values.alphaCutoff = float((bits.w >> 16u) & 0xffu) / 255.0;
    values.lodFade = vec4(1.0, 1.0, 0.0, 0.0);
    values.mask = int((bits.w >> 24u) & 0xffu);
    return values;
}

#ifdef HBG_INSTANCE_PROPERTY_TEXTURE
vec4 hbgFetchInstanceProperty(int base, int propertyIndex)
{
    const uint width = 2048u;
    const uint widthShift = 11u;
    const uint texels = max(uint(u_instance_propertyTextureParams.y + 0.5), 1u);
    const uint flat = uint(base) * texels + uint(propertyIndex);
    return texelFetch(s_instancePropertyTexture,
                      ivec2(flat & (width - 1u), flat >> widthShift), 0);
}

vec3 hbgSampleInstanceSH9(int base, vec3 normal)
{
    const int first = HBG_INSTANCE_PROPERTY_UNITY_SHCOEFFICIENTS_TEXEL;
    return hbgSampleSH9Packed(
        normal, hbgFetchInstanceProperty(base, first + 0),
        hbgFetchInstanceProperty(base, first + 1),
        hbgFetchInstanceProperty(base, first + 2),
        hbgFetchInstanceProperty(base, first + 3),
        hbgFetchInstanceProperty(base, first + 4),
        hbgFetchInstanceProperty(base, first + 5),
        hbgFetchInstanceProperty(base, first + 6));
}

vec4 hbgSampleInstanceProbesOcclusion(int base)
{
    return hbgFetchInstanceProperty(base, HBG_INSTANCE_PROPERTY_UNITY_SHCOEFFICIENTS_TEXEL + 7);
}

InstancePropertyValues hbgLoadInstanceProperties(vec4 propertyWords)
{
    const int base = int(propertyWords.x + 0.5);
    InstancePropertyValues values;
    values.baseColor =
        hbgFetchInstanceProperty(base, HBG_INSTANCE_PROPERTY_BASE_COLOR_TEXEL);
    values.emissive =
        hbgFetchInstanceProperty(base, HBG_INSTANCE_PROPERTY_EMISSIVE_COLOR_TEXEL).xyz;
    values.alphaCutoff =
        hbgFetchInstanceProperty(base, HBG_INSTANCE_PROPERTY_ALPHA_CUTOFF_TEXEL).x;
    values.metallic =
        hbgFetchInstanceProperty(base, HBG_INSTANCE_PROPERTY_METALLIC_TEXEL).x;
    values.smoothness =
        hbgFetchInstanceProperty(base, HBG_INSTANCE_PROPERTY_SMOOTHNESS_TEXEL).x;
    values.lodFade = vec4(1.0, 1.0, 0.0, 0.0);
    values.mask = int(u_instance_propertyTextureParams.w + 0.5);
    if ((values.mask & HBG_INSTANCE_PROPERTY_LOD_FADE) != 0)
    {
        values.lodFade =
            hbgFetchInstanceProperty(base, HBG_INSTANCE_PROPERTY_UNITY_LODFADE_TEXEL);
    }
    return values;
}
#else
InstancePropertyValues hbgLoadInstanceProperties(vec4 propertyWords)
{
    return hbgUnpackInstanceProperties(propertyWords);
}
#endif

float hbgInstanceAlphaCutoff(InstancePropertyValues values)
{
    return (values.mask & HBG_INSTANCE_PROPERTY_ALPHA_CUTOFF) != 0
        ? values.alphaCutoff
        : u_material_metallicRoughness.w;
}

bool hbgLODFadeDiscard(vec4 lodFade, vec2 screenPos)
{
    const float fade = hbgSaturate(lodFade.x);
    if (fade >= 1.0)
    {
        return false;
    }
    if (fade <= 0.0)
    {
        return true;
    }
    const uvec2 pixel = uvec2(screenPos);
    uint hash = pixel.x * 0x8da6b343u ^ pixel.y * 0xd8163841u;
    hash ^= hash >> 15u;
    hash *= 0x2c1b3c6du;
    hash ^= hash >> 12u;
    return float(hash & 0xffffu) / 65535.0 >= fade;
}

void hbgApplyInstanceProperties(inout SurfaceData surfaceData, vec2 uv,
                                InstancePropertyValues values)
{
    if ((values.mask & HBG_INSTANCE_PROPERTY_BASE_COLOR) != 0)
    {
        const vec4 baseColorTex = texture2D(s_baseColorMap, uv);
        surfaceData.baseColor = baseColorTex.rgb * values.baseColor.rgb;
        surfaceData.alpha = baseColorTex.a * values.baseColor.a;
    }

    if ((values.mask & HBG_INSTANCE_PROPERTY_METALLIC) != 0)
    {
#ifdef HAS_MASK_MAP
        surfaceData.metallic =
            hbgSaturate(values.metallic * texture2D(s_metallicRoughnessMap, uv).b);
#else
        surfaceData.metallic = hbgSaturate(values.metallic);
#endif
    }

    if ((values.mask & HBG_INSTANCE_PROPERTY_SMOOTHNESS) != 0)
    {
        float perceptualRoughness = 1.0 - hbgSaturate(values.smoothness);
#ifdef HAS_MASK_MAP
        perceptualRoughness *= texture2D(s_metallicRoughnessMap, uv).g;
#endif
        surfaceData.perceptualRoughness = perceptualRoughness;
        surfaceData.roughness = max(perceptualRoughness * perceptualRoughness, 0.001);
    }

    if ((values.mask & HBG_INSTANCE_PROPERTY_EMISSIVE_COLOR) != 0)
    {
        surfaceData.emissive =
            max(texture2D(s_emissiveMap, uv).rgb * values.emissive, vec3(0.0, 0.0, 0.0));
    }
}

#endif // HBG_INSTANCE_PROPERTIES_SC



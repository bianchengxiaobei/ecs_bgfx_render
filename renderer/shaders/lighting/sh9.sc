#ifndef HBG_SH9_SC
#define HBG_SH9_SC

#include "common/common.sc"

vec3 hbgSampleSH9Packed(vec3 normal, vec4 shAr, vec4 shAg, vec4 shAb, vec4 shBr,
                        vec4 shBg, vec4 shBb, vec4 shCr)
{
    const vec4 vA = vec4(normal, 1.0);
    vec3 result;
    result.r = dot(shAr, vA);
    result.g = dot(shAg, vA);
    result.b = dot(shAb, vA);

    const vec4 vB = normal.xyzz * normal.yzzx;
    vec3 quadratic;
    quadratic.r = dot(shBr, vB);
    quadratic.g = dot(shBg, vB);
    quadratic.b = dot(shBb, vB);

    const float vC = normal.x * normal.x - normal.y * normal.y;
    result += quadratic + shCr.xyz * vC;
    return max(result, vec3(0.0, 0.0, 0.0));
}

#endif // HBG_SH9_SC

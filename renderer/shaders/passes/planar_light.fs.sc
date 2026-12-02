$input v_color0, v_texcoord0, v_worldPos

#include "common/common.sc"

uniform vec4 u_planarColor;
uniform vec4 u_planarParams;
uniform vec4 u_planarPoint;
uniform mat4 u_planarWorldToLight;

// Matches the reference falloff lookup row: base = (0.5 * intensity + 0.125).
float planarFalloffCurve(float value, float intensity)
{
    const float base = clamp(0.5 * intensity + 0.125, 0.00390625, 0.99609375);
    const float exponent = log(1.0 - base) / log(base);
    return pow(clamp(value, 0.0, 1.0), exponent);
}

float planarPointAttenuation(vec3 worldPos)
{
    const vec2 local = mul(u_planarWorldToLight, vec4(worldPos, 1.0)).xy;
    const float outerRadius = max(u_planarPoint.y, 1.0e-4);
    const float distance = clamp(length(local) / outerRadius, 0.0, 1.0);
    const float innerRadius = clamp(u_planarPoint.x, 0.0, 0.9999);
    const float radial = hbgSaturate((1.0 - distance) / max(1.0 - innerRadius, 1.0e-4));

    const float innerAngle = u_planarPoint.z;
    const float outerAngle = u_planarPoint.w;
    const vec2 direction = length(local) > 1.0e-6 ? local / length(local) : vec2(0.0, -1.0);
    const float angle = acos(clamp(dot(vec2(0.0, -1.0), direction), -1.0, 1.0)) / HBG_PI;
    const float normalizedAngle = 1.0 - angle;
    const float fullSpot = innerAngle >= 0.9999 ? 1.0 : 0.0;
    const float spot = hbgSaturate((outerAngle - normalizedAngle + fullSpot) /
                                  max(outerAngle - innerAngle, 1.0e-4));
    return radial * spot;
}

void main()
{
    const float shape = u_planarParams.z;
    float falloff = 1.0;
    if (shape > 0.5 && shape < 1.5)
    {
        falloff = v_color0.a;
    }
    else if (shape > 2.5 && shape < 3.5)
    {
        falloff = planarPointAttenuation(v_worldPos);
    }

    falloff = planarFalloffCurve(falloff, u_planarParams.x);
    vec4 color = u_planarColor;
    if (u_planarParams.w < 0.5)
    {
        color.rgb *= falloff;
        color.a *= falloff;
    }
    else
    {
        color.a = falloff;
    }
    gl_FragColor = color;
}
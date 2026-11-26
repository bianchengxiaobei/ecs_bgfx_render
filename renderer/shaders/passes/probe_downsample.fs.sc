$input v_texcoord0

#include "common/common.sc"

SAMPLER2D(s_probeCaptureFace0, 0);

uniform vec4 u_probeMipParams;

void main()
{
    const vec2 halfTexel = u_probeMipParams.xy * 0.5;
    const vec2 uv = v_texcoord0;

    const vec3 a = texture2D(s_probeCaptureFace0, uv + vec2(-halfTexel.x, -halfTexel.y)).rgb;
    const vec3 b = texture2D(s_probeCaptureFace0, uv + vec2( halfTexel.x, -halfTexel.y)).rgb;
    const vec3 c = texture2D(s_probeCaptureFace0, uv + vec2(-halfTexel.x,  halfTexel.y)).rgb;
    const vec3 d = texture2D(s_probeCaptureFace0, uv + vec2( halfTexel.x,  halfTexel.y)).rgb;

    gl_FragColor = vec4((a + b + c + d) * 0.25, 1.0);
}

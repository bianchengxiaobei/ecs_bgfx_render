$input v_texcoord0

#include "common/common.sc"

SAMPLER2D(s_depthSource, 0);

void main()
{
    const vec2 sourceSize = 1.0 / u_prepass_depthPyramidParams.xy;
    const vec2 targetSize = u_prepass_depthPyramidParams.zw;
    const vec2 sourceOrigin = floor(v_texcoord0 * targetSize) * 8.0;

    float maxDepth = 0.0;
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            const vec2 pixel = sourceOrigin + vec2(float(x), float(y));
            if (pixel.x < sourceSize.x && pixel.y < sourceSize.y) {
                const vec2 uv = (pixel + vec2(0.5, 0.5)) * u_prepass_depthPyramidParams.xy;
                maxDepth = max(maxDepth, texture2D(s_depthSource, uv).r);
            }
        }
    }

    gl_FragColor = vec4(maxDepth, 0.0, 0.0, 1.0);
}

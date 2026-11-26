#include "bgfx_compute.sh"
#include "common/common.sc"

SAMPLER2D(s_probeCaptureFace0, 0);
SAMPLER2D(s_probeCaptureFace1, 1);
SAMPLER2D(s_probeCaptureFace2, 2);
SAMPLER2D(s_probeCaptureFace3, 3);
SAMPLER2D(s_probeCaptureFace4, 4);
SAMPLER2D(s_probeCaptureFace5, 5);

IMAGE2D_ARRAY_WO(s_probeAtlasOut, rgba32f, 6);

uniform vec4 u_probeConvolveParams;
uniform vec4 u_probeConvolveParams2;

#define HBG_PROBE_LOD_STEPS 6.0
#define HBG_PROBE_GOLDEN_RATIO 1.6180339887498949

vec2 hbgProbeRepeatOct(float u, float v)
{
    if (u < 0.0)
    {
        if (v < 0.0)
        {
            return vec2(1.0 + u, 1.0 + v);
        }
        if (v < 1.0)
        {
            return vec2(-u, 1.0 - v);
        }
        return vec2(1.0 + u, v - 1.0);
    }
    if (u < 1.0)
    {
        if (v < 0.0)
        {
            return vec2(1.0 - u, -v);
        }
        if (v < 1.0)
        {
            return vec2(u, v);
        }
        return vec2(1.0 - u, 2.0 - v);
    }
    if (v < 0.0)
    {
        return vec2(u - 1.0, 1.0 + v);
    }
    if (v < 1.0)
    {
        return vec2(2.0 - u, 1.0 - v);
    }
    return vec2(u - 1.0, v - 1.0);
}

vec3 hbgProbeDecodeOct(vec2 uv)
{
    vec2 f = vec2(uv.x * 2.0 - 1.0, uv.y * 2.0 - 1.0);
    vec3 n = vec3(f.x, f.y, 1.0 - abs(f.x) - abs(f.y));
    float t = max(-n.z, 0.0);
    n.x += n.x >= 0.0 ? -t : t;
    n.y += n.y >= 0.0 ? -t : t;
    float lengthSq = dot(n, n);
    return lengthSq > 1.0e-16 ? n * (1.0 / sqrt(lengthSq)) : vec3(0.0, 0.0, 1.0);
}

float hbgProbeMipRoughness(float mip)
{
    float x = hbgSaturate(mip / HBG_PROBE_LOD_STEPS);
    float root = sqrt(max(0.0, 2.89 / 1.96 - (2.8 / 1.96) * x));
    float perceptual = hbgSaturate(1.7 / 1.4 - root);
    return perceptual * perceptual;
}

int hbgProbeSampleCount(int mip)
{
    if (mip <= 1)
    {
        return 21;
    }
    if (mip == 2)
    {
        return 34;
    }
    if (mip == 3)
    {
        return 55;
    }
    return 89;
}

vec2 hbgProbeGolden2d(int index, float count)
{
    float i = float(index);
    return vec2(i / count + 0.5 / count, fract(i / HBG_PROBE_GOLDEN_RATIO));
}

vec3 hbgProbeSampleCaptureLod(vec3 direction, float lod)
{
    lod = clamp(lod, 0.0, max(u_probeConvolveParams2.z - 1.0, 0.0));
    vec3 d = normalize(direction);
    float ax = abs(d.x);
    float ay = abs(d.y);
    float az = abs(d.z);
    float u = 0.0;
    float v = 0.0;
    int face = 0;
    if (ax >= ay && ax >= az)
    {
        u = d.x >= 0.0 ? d.z / ax : -d.z / ax;
        v = d.y / ax;
        face = d.x >= 0.0 ? 0 : 1;
    }
    else if (ay >= az)
    {
        u = d.y >= 0.0 ? d.x / ay : -d.x / ay;
        v = d.z / ay;
        face = d.y >= 0.0 ? 2 : 3;
    }
    else
    {
        u = d.z >= 0.0 ? -d.x / az : d.x / az;
        v = d.y / az;
        face = d.z >= 0.0 ? 4 : 5;
    }

    vec2 uv = clamp(vec2(u * 0.5 + 0.5, 0.5 - v * 0.5), vec2(0.0, 0.0), vec2(1.0, 1.0));
    vec3 result = vec3(0.0, 0.0, 0.0);
    if (face == 0)
    {
        result = texture2DLod(s_probeCaptureFace0, uv, lod).rgb;
    }
    else if (face == 1)
    {
        result = texture2DLod(s_probeCaptureFace1, uv, lod).rgb;
    }
    else if (face == 2)
    {
        result = texture2DLod(s_probeCaptureFace2, uv, lod).rgb;
    }
    else if (face == 3)
    {
        result = texture2DLod(s_probeCaptureFace3, uv, lod).rgb;
    }
    else if (face == 4)
    {
        result = texture2DLod(s_probeCaptureFace4, uv, lod).rgb;
    }
    else
    {
        result = texture2DLod(s_probeCaptureFace5, uv, lod).rgb;
    }
    return result;
}

void hbgProbeLocalFrame(vec3 normal, out vec3 localX, out vec3 localY)
{
    float sz = normal.z >= 0.0 ? 1.0 : -1.0;
    float a = 1.0 / (sz + normal.z);
    float ya = normal.y * a;
    float b = normal.x * ya;
    float c = normal.x * sz;
    localX = vec3(c * normal.x * a - 1.0, sz * b, c);
    localY = vec3(b, normal.y * ya - sz, normal.y);
}

float hbgProbeDggx(float nDotH, float roughness)
{
    float a2 = roughness * roughness;
    float s = (nDotH * a2 - nDotH) * nDotH + 1.0;
    return HBG_INV_PI * a2 / max(s * s, 1.0e-8);
}

float hbgProbeVSmithJointGgx(float nDotL, float roughness)
{
    float a2 = roughness * roughness;
    float partLambdaV = 1.0;
    float lambdaV = nDotL * partLambdaV;
    float lambdaL = sqrt(max((-nDotL * a2 + nDotL) * nDotL + a2, 0.0));
    return 0.5 / max(lambdaV + lambdaL, 1.0e-6);
}

vec3 hbgProbePrefilter(vec3 normal, float roughness, int sampleCount, float invOmegaP)
{
    vec3 localX = vec3(0.0, 0.0, 0.0);
    vec3 localY = vec3(0.0, 0.0, 0.0);
    hbgProbeLocalFrame(normal, localX, localY);

    vec3 lightInt = vec3(0.0, 0.0, 0.0);
    float weightInt = 0.0;
    for (int index = 0; index < 89; ++index)
    {
        if (index >= sampleCount)
        {
            break;
        }

        vec2 u = hbgProbeGolden2d(index, float(sampleCount));
        float cosTheta = sqrt(max(0.0, (1.0 - u.x) / max(1.0 + (roughness * roughness - 1.0) * u.x, 1.0e-8)));
        float sinTheta = sqrt(max(0.0, 1.0 - cosTheta * cosTheta));
        float phi = 2.0 * HBG_PI * u.y;
        vec3 localH = vec3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);
        vec3 localL = vec3(0.0, 0.0, -1.0) + 2.0 * cosTheta * localH;
        float nDotL = localL.z;
        if (nDotL <= 0.0)
        {
            continue;
        }

        vec3 light = localL.x * localX + localL.y * localY + localL.z * normal;
        float pdf = 0.25 * hbgProbeDggx(cosTheta, roughness);
        float omegaS = 1.0 / max(float(sampleCount) * pdf, 1.0e-8);
        float mipBias = roughness;
        float sourceLod = max(0.5 * log2(max(omegaS * invOmegaP, 1.0e-8)) + mipBias, 0.0);
        vec3 radiance = hbgProbeSampleCaptureLod(light, sourceLod);
        float weight = hbgProbeVSmithJointGgx(nDotL, roughness) * nDotL;
        lightInt += radiance * weight;
        weightInt += weight;
    }

    vec3 result = lightInt * (1.0 / max(weightInt, 1.0e-8));
    if (weightInt <= 1.0e-8)
    {
        result = hbgProbeSampleCaptureLod(normal, 0.0);
    }
    return result;
}

NUM_THREADS(8, 8, 1)
void main()
{
    ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
    int outputSize = int(u_probeConvolveParams.x + 0.5);
    if (pixel.x >= outputSize || pixel.y >= outputSize)
    {
        return;
    }

    int mip = int(u_probeConvolveParams.w + 0.5);
    float contentSize = max(u_probeConvolveParams.y, 1.0);
    float padding = u_probeConvolveParams.z;
    float texU = (float(pixel.x) + 0.5 - 0.5 * padding) / contentSize;
    float texV = (float(pixel.y) + 0.5 - 0.5 * padding) / contentSize;
    vec2 uv = hbgProbeRepeatOct(texU, texV);
    vec3 normal = hbgProbeDecodeOct(uv);

    vec3 color;
    if (mip == 0)
    {
        color = hbgProbeSampleCaptureLod(normal, 0.0);
    }
    else
    {
        float sourceSize = max(u_probeConvolveParams2.y, 1.0);
        float invOmegaP = 6.0 * sourceSize * sourceSize / (4.0 * HBG_PI);
        color = hbgProbePrefilter(normal, hbgProbeMipRoughness(float(mip)), hbgProbeSampleCount(mip), invOmegaP);
    }

    int layer = int(u_probeConvolveParams2.x + 0.5);
    int atlasX = int(u_probeConvolveParams2.w + 0.5);
    imageStore(s_probeAtlasOut, ivec3(pixel.x + atlasX, pixel.y, layer), vec4(color, 1.0));
}

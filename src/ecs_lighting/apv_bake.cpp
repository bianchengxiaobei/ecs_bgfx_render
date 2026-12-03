#include "ecs_lighting/apv_bake.h"

#include "ecs_lighting/probes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hbg::ecs_lighting {
namespace {

constexpr std::uint32_t kBrickProbeCount = kApvProbesPerBrick;
constexpr std::uint32_t kBrickProbeAxis = kApvProbesPerBrickAxis;
constexpr std::uint32_t kChildCount = 27;
constexpr std::uint32_t kLeafTriangleCount = 4;
constexpr std::uint32_t kMaxBvhDepth = 32;
constexpr float kRayEpsilon = 1.0e-5f;
constexpr float kTriangleEpsilon = 1.0e-8f;
constexpr std::uint64_t kMaxRootProbes = 4'000'000ull;

bool setError(std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
    return false;
}

bool finiteVec3(const Vec3& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

std::uint64_t powerOfThree(const std::uint32_t level) {
    std::uint64_t result = 1;
    for (std::uint32_t index = 0; index < level; ++index) {
        result *= 3;
    }
    return result;
}

Bounds triangleBounds(const ApvBakeTriangle& triangle) {
    Bounds bounds{};
    bounds.expand(triangle.a);
    bounds.expand(triangle.b);
    bounds.expand(triangle.c);
    return bounds;
}

bool triangleValid(const ApvBakeTriangle& triangle) {
    if (!finiteVec3(triangle.a) || !finiteVec3(triangle.b) || !finiteVec3(triangle.c)) {
        return false;
    }
    const Vec3 ab = triangle.b - triangle.a;
    const Vec3 ac = triangle.c - triangle.a;
    return dot(cross(ab, ac), cross(ab, ac)) > 1.0e-20f;
}

Bounds expandBounds(const Bounds& bounds, const float padding) {
    if (!bounds.valid()) {
        return bounds;
    }
    const Vec3 amount(padding, padding, padding);
    Bounds result{};
    result.min = bounds.min - amount;
    result.max = bounds.max + amount;
    return result;
}

bool overlaps(const Bounds& lhs, const Bounds& rhs) {
    return lhs.valid() && rhs.valid() && lhs.min.x <= rhs.max.x &&
           lhs.max.x >= rhs.min.x && lhs.min.y <= rhs.max.y &&
           lhs.max.y >= rhs.min.y && lhs.min.z <= rhs.max.z &&
           lhs.max.z >= rhs.min.z;
}

float boundsDistanceSquared(const Bounds& bounds, const Vec3& point) {
    float distance = 0.0f;
    if (point.x < bounds.min.x) {
        const float delta = bounds.min.x - point.x;
        distance += delta * delta;
    } else if (point.x > bounds.max.x) {
        const float delta = point.x - bounds.max.x;
        distance += delta * delta;
    }
    if (point.y < bounds.min.y) {
        const float delta = bounds.min.y - point.y;
        distance += delta * delta;
    } else if (point.y > bounds.max.y) {
        const float delta = point.y - bounds.max.y;
        distance += delta * delta;
    }
    if (point.z < bounds.min.z) {
        const float delta = bounds.min.z - point.z;
        distance += delta * delta;
    } else if (point.z > bounds.max.z) {
        const float delta = point.z - bounds.max.z;
        distance += delta * delta;
    }
    return distance;
}

bool rayIntersectsBounds(const Bounds& bounds, const Vec3& origin, const Vec3& direction,
                         float& tMax) {
    float tMin = 0.0f;
    tMax = std::numeric_limits<float>::infinity();
    const float* originValues = &origin.x;
    const float* directionValues = &direction.x;
    const float* minValues = &bounds.min.x;
    const float* maxValues = &bounds.max.x;
    for (std::uint32_t axis = 0; axis < 3; ++axis) {
        const float axisOrigin = originValues[axis];
        const float axisDirection = directionValues[axis];
        if (std::fabs(axisDirection) < 1.0e-8f) {
            if (axisOrigin < minValues[axis] || axisOrigin > maxValues[axis]) {
                return false;
            }
            continue;
        }
        const float inverse = 1.0f / axisDirection;
        float nearValue = (minValues[axis] - axisOrigin) * inverse;
        float farValue = (maxValues[axis] - axisOrigin) * inverse;
        if (nearValue > farValue) {
            std::swap(nearValue, farValue);
        }
        tMin = std::max(tMin, nearValue);
        tMax = std::min(tMax, farValue);
        if (tMax < tMin) {
            return false;
        }
    }
    return tMax >= tMin;
}

bool rayIntersectsTriangle(const ApvBakeTriangle& triangle, const Vec3& origin,
                           const Vec3& direction, float& distance) {
    const Vec3 edge1 = triangle.b - triangle.a;
    const Vec3 edge2 = triangle.c - triangle.a;
    const Vec3 h = cross(direction, edge2);
    const float determinant = dot(edge1, h);
    if (std::fabs(determinant) < kTriangleEpsilon) {
        return false;
    }
    const float inverse = 1.0f / determinant;
    const Vec3 s = origin - triangle.a;
    const float u = dot(s, h) * inverse;
    if (u < 0.0f || u > 1.0f) {
        return false;
    }
    const Vec3 q = cross(s, edge1);
    const float v = dot(direction, q) * inverse;
    if (v < 0.0f || u + v > 1.0f) {
        return false;
    }
    distance = dot(edge2, q) * inverse;
    return distance > kRayEpsilon;
}

float pointTriangleDistanceSquared(const Vec3& point, const ApvBakeTriangle& triangle) {
    const Vec3 ab = triangle.b - triangle.a;
    const Vec3 ac = triangle.c - triangle.a;
    const Vec3 ap = point - triangle.a;
    const float d1 = dot(ab, ap);
    const float d2 = dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) {
        return dot(ap, ap);
    }

    const Vec3 bp = point - triangle.b;
    const float d3 = dot(ab, bp);
    const float d4 = dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) {
        return dot(bp, bp);
    }

    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        const float v = d1 / (d1 - d3);
        const Vec3 delta = point - (triangle.a + ab * v);
        return dot(delta, delta);
    }

    const Vec3 cp = point - triangle.c;
    const float d5 = dot(ab, cp);
    const float d6 = dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) {
        return dot(cp, cp);
    }

    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        const float w = d2 / (d2 - d6);
        const Vec3 delta = point - (triangle.a + ac * w);
        return dot(delta, delta);
    }

    const float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        const Vec3 delta = point - (triangle.b + (triangle.c - triangle.b) * w);
        return dot(delta, delta);
    }

    const float denominator = 1.0f / (va + vb + vc);
    const float v = vb * denominator;
    const float w = vc * denominator;
    const Vec3 closest = triangle.a + ab * v + ac * w;
    const Vec3 delta = point - closest;
    return dot(delta, delta);
}

struct ProbeKey {
    std::int64_t x = 0;
    std::int64_t y = 0;
    std::int64_t z = 0;

    friend bool operator==(const ProbeKey&, const ProbeKey&) = default;
};

struct ProbeKeyHash {
    std::size_t operator()(const ProbeKey& key) const noexcept {
        std::size_t hash = 1469598103934665603ull;
        const auto combine = [&hash](const std::int64_t value) {
            const auto bits = static_cast<std::uint64_t>(value);
            for (std::uint32_t byte = 0; byte < 8; ++byte) {
                hash ^= static_cast<std::size_t>((bits >> (byte * 8u)) & 0xffu);
                hash *= 1099511628211ull;
            }
        };
        combine(key.x);
        combine(key.y);
        combine(key.z);
        return hash;
    }
};

std::int64_t quantize(const float value, const float epsilon) {
    const double scaled = static_cast<double>(value) / static_cast<double>(epsilon);
    if (scaled >= static_cast<double>(std::numeric_limits<std::int64_t>::max())) {
        return std::numeric_limits<std::int64_t>::max();
    }
    if (scaled <= static_cast<double>(std::numeric_limits<std::int64_t>::min())) {
        return std::numeric_limits<std::int64_t>::min();
    }
    return static_cast<std::int64_t>(std::llround(scaled));
}

ProbeKey probeKey(const Vec3& position, const float epsilon) {
    return ProbeKey{quantize(position.x, epsilon), quantize(position.y, epsilon),
                    quantize(position.z, epsilon)};
}

std::int64_t floorCellValue(const float value, const float cellSize) {
    const double scaled =
        std::floor(static_cast<double>(value) / static_cast<double>(cellSize));
    if (scaled >= static_cast<double>(std::numeric_limits<std::int64_t>::max())) {
        return std::numeric_limits<std::int64_t>::max();
    }
    if (scaled <= static_cast<double>(std::numeric_limits<std::int64_t>::min())) {
        return std::numeric_limits<std::int64_t>::min();
    }
    return static_cast<std::int64_t>(scaled);
}

std::uint32_t cellCountForAxis(const float minValue, const float maxValue,
                               const float cellSize) {
    const double extent = static_cast<double>(maxValue) - static_cast<double>(minValue);
    const double count = std::ceil(extent / static_cast<double>(cellSize) - 1.0e-6);
    if (count < 1.0) {
        return 1;
    }
    if (count >= static_cast<double>(std::numeric_limits<std::uint32_t>::max())) {
        return std::numeric_limits<std::uint32_t>::max();
    }
    return static_cast<std::uint32_t>(count);
}

std::array<Vec3, 26> virtualOffsetDirections() {
    std::array<Vec3, 26> directions{};
    std::size_t index = 0;
    for (std::int32_t z = -1; z <= 1; ++z) {
        for (std::int32_t y = -1; y <= 1; ++y) {
            for (std::int32_t x = -1; x <= 1; ++x) {
                if (x == 0 && y == 0 && z == 0) {
                    continue;
                }
                directions[index++] = normalize(
                    Vec3(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)));
            }
        }
    }
    return directions;
}

ecs::SHCoefficients weightedAverageSH(
    const std::vector<const ecs::SHCoefficients*>& samples,
    const std::vector<float>& weights, const float totalWeight) {
    ecs::SHCoefficients result{};
    for (std::size_t sampleIndex = 0; sampleIndex < samples.size(); ++sampleIndex) {
        const ecs::SHCoefficients& source = *samples[sampleIndex];
        const float weight = weights[sampleIndex] / totalWeight;
        for (std::size_t coefficient = 0; coefficient < result.sh.size(); ++coefficient) {
            const Vec4& value = source.sh[coefficient];
            Vec4& destination = result.sh[coefficient];
            destination.x += value.x * weight;
            destination.y += value.y * weight;
            destination.z += value.z * weight;
            destination.w += value.w * weight;
        }
    }
    return result;
}

void denoiseUniqueProbes(const std::vector<Vec3>& positions,
                         const std::vector<std::uint8_t>& validity,
                         std::vector<ecs::SHCoefficients>& sh,
                         std::vector<Vec4>* skyOcclusion, const float distance,
                         const std::uint32_t iterations, const float strength,
                         ApvBakeStats& stats) {
    if (iterations == 0 || distance <= 0.0f || sh.empty()) {
        return;
    }
    const float cellSize = std::max(distance, 1.0e-4f);
    std::unordered_map<ProbeKey, std::vector<std::uint32_t>, ProbeKeyHash> cells;
    cells.reserve(sh.size());
    for (std::size_t index = 0; index < positions.size(); ++index) {
        if (validity[index] == 0) {
            continue;
        }
        const Vec3& position = positions[index];
        const ProbeKey key{floorCellValue(position.x, cellSize),
                           floorCellValue(position.y, cellSize),
                           floorCellValue(position.z, cellSize)};
        cells[key].push_back(static_cast<std::uint32_t>(index));
    }

    std::vector<ecs::SHCoefficients> previousSH = sh;
    std::vector<std::uint8_t> touched(sh.size(), 0);
    std::vector<Vec4> previousSky;
    if (skyOcclusion != nullptr) {
        previousSky = *skyOcclusion;
    }
    for (std::uint32_t iteration = 0; iteration < iterations; ++iteration) {
        bool changed = false;
        for (std::size_t index = 0; index < positions.size(); ++index) {
            if (validity[index] == 0) {
                continue;
            }
            const Vec3& position = positions[index];
            const ProbeKey center{floorCellValue(position.x, cellSize),
                                  floorCellValue(position.y, cellSize),
                                  floorCellValue(position.z, cellSize)};
            const float selfWeight = 1.0f;
            float totalWeight = selfWeight;
            ecs::SHCoefficients sum = previousSH[index];
            Vec4 skySum{};
            if (skyOcclusion != nullptr) {
                skySum = previousSky[index];
            }
            for (std::int32_t z = -1; z <= 1; ++z) {
                for (std::int32_t y = -1; y <= 1; ++y) {
                    for (std::int32_t x = -1; x <= 1; ++x) {
                        const ProbeKey key{center.x + x, center.y + y, center.z + z};
                        const auto it = cells.find(key);
                        if (it == cells.end()) {
                            continue;
                        }
                        for (const std::uint32_t donor : it->second) {
                            if (donor == index) {
                                continue;
                            }
                            const float donorDistance =
                                length(positions[donor] - position);
                            if (donorDistance > distance) {
                                continue;
                            }
                            const float weight =
                                std::max(1.0e-4f, 1.0f - donorDistance / distance);
                            totalWeight += weight;
                            ++stats.denoiseSamples;
                            for (std::size_t coefficient = 0;
                                 coefficient < sum.sh.size(); ++coefficient) {
                                const Vec4& value = previousSH[donor].sh[coefficient];
                                Vec4& destination = sum.sh[coefficient];
                                destination.x += value.x * weight;
                                destination.y += value.y * weight;
                                destination.z += value.z * weight;
                                destination.w += value.w * weight;
                            }
                            if (skyOcclusion != nullptr) {
                                const Vec4& value = previousSky[donor];
                                skySum.x += value.x * weight;
                                skySum.y += value.y * weight;
                                skySum.z += value.z * weight;
                                skySum.w += value.w * weight;
                            }
                        }
                    }
                }
            }
            const float neighborFraction = 1.0f - selfWeight / totalWeight;
            const float blend = std::clamp(strength * neighborFraction, 0.0f, 1.0f);
            if (blend <= 0.0f) {
                continue;
            }
            touched[index] = 1;
            const float inverse = 1.0f / totalWeight;
            for (std::size_t coefficient = 0; coefficient < sh[index].sh.size();
                 ++coefficient) {
                const Vec4& current = previousSH[index].sh[coefficient];
                const Vec4& average = sum.sh[coefficient];
                Vec4& destination = sh[index].sh[coefficient];
                destination.x = current.x + (average.x * inverse - current.x) * blend;
                destination.y = current.y + (average.y * inverse - current.y) * blend;
                destination.z = current.z + (average.z * inverse - current.z) * blend;
                destination.w = current.w + (average.w * inverse - current.w) * blend;
            }
            if (skyOcclusion != nullptr) {
                const Vec4& current = previousSky[index];
                Vec4& destination = (*skyOcclusion)[index];
                destination.x = current.x + (skySum.x * inverse - current.x) * blend;
                destination.y = current.y + (skySum.y * inverse - current.y) * blend;
                destination.z = current.z + (skySum.z * inverse - current.z) * blend;
                destination.w = current.w + (skySum.w * inverse - current.w) * blend;
            }
            changed = true;
        }
        if (!changed) {
            break;
        }
        previousSH = sh;
        if (skyOcclusion != nullptr) {
            previousSky = *skyOcclusion;
        }
    }
    for (std::size_t index = 0; index < positions.size(); ++index) {
        if (validity[index] != 0 && touched[index] != 0) {
            ++stats.denoisedProbes;
        }
    }
}

constexpr float kLightEpsilon = 1.0e-4f;
constexpr std::uint32_t kAreaLightSamples = 8;

float channelValue(const Vec3& value, const std::size_t channel) {
    return channel == 0 ? value.x : (channel == 1 ? value.y : value.z);
}

std::array<float, 9> shBasis(const Vec3& direction) {
    const Vec3 d = normalize(direction);
    return {1.0f,
            d.y,
            d.z,
            d.x,
            d.x * d.y,
            d.y * d.z,
            3.0f * d.z * d.z - 1.0f,
            d.z * d.x,
            d.x * d.x - d.y * d.y};
}

std::array<float, 9> clampedCosineLobe(const Vec3& direction) {
    const Vec3 d = normalize(direction);
    std::array<float, 9> result{};
    result[0] = 0.25f;
    result[1] = 0.5f * d.y;
    result[2] = 0.5f * d.z;
    result[3] = 0.5f * d.x;
    result[4] = 0.9375f * d.x * d.y;
    result[5] = 0.9375f * d.y * d.z;
    result[6] = 0.15625f * (d.z * d.z - 0.5f * (d.x * d.x + d.y * d.y));
    result[7] = 0.9375f * d.z * d.x;
    result[8] = 0.234375f * (d.x * d.x - d.y * d.y);
    return result;
}

std::uint32_t shCoefficientCount(const std::uint32_t bands) {
    return bands == 2 ? 9u : 4u;
}

struct ShAccumulator {
    std::array<std::array<double, 9>, 3> coefficients{};

    void addBasis(const Vec3& direction, const Vec3& radiance, const double weight,
                  const std::uint32_t bands) {
        const std::array<float, 9> basis = shBasis(direction);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            const double value = static_cast<double>(channelValue(radiance, channel)) * weight;
            for (std::uint32_t index = 0; index < shCoefficientCount(bands); ++index) {
                coefficients[channel][index] += value * basis[index];
            }
        }
    }

    void addLobe(const Vec3& direction, const Vec3& radiance, const double weight,
                 const std::uint32_t bands) {
        const std::array<float, 9> basis = clampedCosineLobe(direction);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            const double value = static_cast<double>(channelValue(radiance, channel)) * weight;
            for (std::uint32_t index = 0; index < shCoefficientCount(bands); ++index) {
                coefficients[channel][index] += value * basis[index];
            }
        }
    }

    ecs::SHCoefficients toSH(const std::uint32_t bands) const {
        std::array<std::array<float, 9>, 3> values{};
        for (std::size_t channel = 0; channel < 3; ++channel) {
            for (std::uint32_t index = 0; index < shCoefficientCount(bands); ++index) {
                const double value = coefficients[channel][index];
                values[channel][index] = std::isfinite(value) ? static_cast<float>(value) : 0.0f;
            }
        }
        return packUnitySHCoefficients(values);
    }
};

std::uint64_t mixSeed(std::uint64_t value) {
    value += 0x9e3779b97f4a7c15ull;
    value = (value ^ (value >> 30u)) * 0xbf58476d1ce4e5b9ull;
    value = (value ^ (value >> 27u)) * 0x94d049bb133111ebull;
    return value ^ (value >> 31u);
}

class Rng {
  public:
    explicit Rng(const std::uint64_t seed) : m_state(mixSeed(seed)) {
        if (m_state == 0) {
            m_state = 0x9e3779b97f4a7c15ull;
        }
    }

    std::uint32_t next() {
        m_state ^= m_state >> 12u;
        m_state ^= m_state << 25u;
        m_state ^= m_state >> 27u;
        return static_cast<std::uint32_t>((m_state * 2685821657736338717ull) >> 32u);
    }

    float unit() {
        return static_cast<float>(next() >> 8u) * (1.0f / 16777216.0f);
    }

  private:
    std::uint64_t m_state = 0;
};

Vec3 sampleUniformSphere(Rng& rng) {
    const float z = 2.0f * rng.unit() - 1.0f;
    const float phi = 6.28318530718f * rng.unit();
    const float radius = std::sqrt(std::max(0.0f, 1.0f - z * z));
    return Vec3(radius * std::cos(phi), radius * std::sin(phi), z);
}

Vec3 sampleCosineHemisphere(const Vec3& normal, Rng& rng) {
    const float u = rng.unit();
    const float v = rng.unit();
    const float radius = std::sqrt(u);
    const float phi = 6.28318530718f * v;
    const Vec3 n = normalize(normal);
    const Vec3 helper = std::fabs(n.z) < 0.999f ? Vec3(0.0f, 0.0f, 1.0f)
                                               : Vec3(1.0f, 0.0f, 0.0f);
    const Vec3 tangent = normalize(cross(helper, n));
    const Vec3 bitangent = cross(n, tangent);
    return normalize(tangent * (radius * std::cos(phi)) +
                     bitangent * (radius * std::sin(phi)) + n * std::sqrt(std::max(0.0f, 1.0f - u)));
}

Vec3 lightPosition(const ApvBakeLight& light) {
    return Vec3(light.world.values[12], light.world.values[13], light.world.values[14]);
}

Vec3 lightForward(const ApvBakeLight& light) {
    return normalize(transformDirection(light.world, Vec3(0.0f, 0.0f, 1.0f)));
}

Vec3 lightSpotForward(const ApvBakeLight& light) {
    return normalize(transformDirection(light.world, Vec3(0.0f, 0.0f, -1.0f)));
}

Vec3 lightRight(const ApvBakeLight& light) {
    return normalize(transformDirection(light.world, Vec3(1.0f, 0.0f, 0.0f)));
}

Vec3 lightUp(const ApvBakeLight& light) {
    return normalize(transformDirection(light.world, Vec3(0.0f, 1.0f, 0.0f)));
}

Vec3 lightRadiance(const ApvBakeLight& light) {
    const float intensity = std::max(light.intensity, 0.0f);
    return Vec3(light.color.x * intensity, light.color.y * intensity,
                light.color.z * intensity);
}

float distanceAttenuation(const float distanceSquared, const float range) {
    constexpr float kMinimumDistanceSquared = 1.0e-4f;
    const float rangeSquared = std::max(range * range, kMinimumDistanceSquared);
    const float ratioSquared = std::max(distanceSquared, kMinimumDistanceSquared) / rangeSquared;
    const float window = std::clamp(1.0f - ratioSquared * ratioSquared, 0.0f, 1.0f);
    return window * window / std::max(distanceSquared, kMinimumDistanceSquared);
}

float spotAttenuation(const float cosTheta, const float cosOuter, const float cosInner) {
    const float denominator = std::max(cosInner - cosOuter, 1.0e-4f);
    const float t = std::clamp((cosTheta - cosOuter) / denominator, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

Vec3 sampleAreaLight(const ApvBakeLight& light, Rng& rng);

float lightOcclusionAt(const Vec3& position, const ApvBakeLight& light,
                       const ApvBvh& bvh, Rng& rng, ApvBakeStats& stats) {
    if (light.type == ApvBakeLightType::Area) {
        const Vec3 forward = lightSpotForward(light);
        float visible = 0.0f;
        for (std::uint32_t sample = 0; sample < kAreaLightSamples; ++sample) {
            const Vec3 samplePosition = sampleAreaLight(light, rng);
            const Vec3 toLight = samplePosition - position;
            const float distanceSquared = dot(toLight, toLight);
            if (distanceSquared <= kLightEpsilon * kLightEpsilon) {
                continue;
            }
            const float distance = std::sqrt(distanceSquared);
            const Vec3 direction = toLight * (1.0f / distance);
            if (dot(forward, Vec3(-direction.x, -direction.y, -direction.z)) <= 0.0f) {
                continue;
            }
            ++stats.probeOcclusionRays;
            if (!bvh.occluded(position + direction * kLightEpsilon, direction,
                              distance - kLightEpsilon)) {
                visible += 1.0f / static_cast<float>(kAreaLightSamples);
            }
        }
        return std::clamp(visible, 0.0f, 1.0f);
    }

    Vec3 direction;
    float distance = std::numeric_limits<float>::infinity();
    if (light.type == ApvBakeLightType::Directional) {
        direction = lightForward(light);
    } else {
        const Vec3 toLight = lightPosition(light) - position;
        const float distanceSquared = dot(toLight, toLight);
        if (distanceSquared <= kLightEpsilon * kLightEpsilon) {
            return 1.0f;
        }
        distance = std::sqrt(distanceSquared);
        direction = toLight * (1.0f / distance);
        if (light.type == ApvBakeLightType::Point && distance > light.range) {
            return 1.0f;
        }
        if (light.type == ApvBakeLightType::Spot) {
            const float cosOuter = std::cos(light.outerConeAngle);
            const float cosTheta =
                dot(lightSpotForward(light),
                    Vec3(-direction.x, -direction.y, -direction.z));
            if (cosTheta < cosOuter) {
                return 1.0f;
            }
        }
    }

    ++stats.probeOcclusionRays;
    return bvh.occluded(position + direction * kLightEpsilon, direction,
                        std::isfinite(distance) ? distance - kLightEpsilon
                                                : std::numeric_limits<float>::infinity())
               ? 0.0f
               : 1.0f;
}

Vec4 bakeProbeOcclusionAt(const Vec3& position, const ApvBvh& bvh,
                          const std::vector<ApvBakeLight>& lights, Rng& rng,
                          ApvBakeStats& stats) {
    Vec4 occlusion(1.0f, 1.0f, 1.0f, 1.0f);
    for (const ApvBakeLight& light : lights) {
        if (light.occlusionMaskChannel < 0 || light.occlusionMaskChannel > 3) {
            continue;
        }
        const float visibility = lightOcclusionAt(position, light, bvh, rng, stats);
        switch (light.occlusionMaskChannel) {
        case 0:
            occlusion.x = visibility;
            break;
        case 1:
            occlusion.y = visibility;
            break;
        case 2:
            occlusion.z = visibility;
            break;
        case 3:
            occlusion.w = visibility;
            break;
        default:
            break;
        }
    }
    return occlusion;
}

Vec3 sampleAreaLight(const ApvBakeLight& light, Rng& rng) {
    const Vec3 center = lightPosition(light);
    const Vec3 right = lightRight(light);
    const Vec3 up = lightUp(light);
    const float width = std::max(light.areaWidth, 0.0f);
    const float height = std::max(light.areaHeight, 0.0f);
    if (light.areaShape == ApvBakeAreaShape::Tube) {
        return center + right * ((rng.unit() - 0.5f) * width);
    }
    if (light.areaShape == ApvBakeAreaShape::Disc) {
        const float radius = 0.5f * width * std::sqrt(rng.unit());
        const float angle = 6.28318530718f * rng.unit();
        return center + right * (radius * std::cos(angle)) + up * (radius * std::sin(angle));
    }
    return center + right * ((rng.unit() - 0.5f) * width) +
           up * ((rng.unit() - 0.5f) * height);
}

void addProbeDirectLight(ShAccumulator& accumulator, const ApvBakeLight& light,
                         const Vec3& position, const ApvBvh& bvh, const std::uint32_t bands,
                         Rng& rng, ApvBakeStats& stats) {
    const Vec3 radiance = lightRadiance(light);
    if (radiance.x <= 0.0f && radiance.y <= 0.0f && radiance.z <= 0.0f) {
        return;
    }
    if (light.type == ApvBakeLightType::Area) {
        const Vec3 forward = lightSpotForward(light);
        for (std::uint32_t sample = 0; sample < kAreaLightSamples; ++sample) {
            const Vec3 samplePosition = sampleAreaLight(light, rng);
            const Vec3 toLight = samplePosition - position;
            const float distanceSquared = dot(toLight, toLight);
            if (distanceSquared <= kLightEpsilon * kLightEpsilon) {
                continue;
            }
            const float distance = std::sqrt(distanceSquared);
            const Vec3 direction = toLight * (1.0f / distance);
            if (dot(forward, Vec3(-direction.x, -direction.y, -direction.z)) <= 0.0f) {
                continue;
            }
            ++stats.shadowRays;
            if (bvh.occluded(position + direction * kLightEpsilon, direction,
                             distance - kLightEpsilon)) {
                continue;
            }
            accumulator.addLobe(direction, radiance, 1.0 / static_cast<double>(kAreaLightSamples),
                                bands);
        }
        return;
    }

    Vec3 direction;
    float distance = std::numeric_limits<float>::infinity();
    Vec3 contribution = radiance;
    if (light.type == ApvBakeLightType::Directional) {
        direction = lightForward(light);
    } else {
        const Vec3 toLight = lightPosition(light) - position;
        const float distanceSquared = dot(toLight, toLight);
        if (distanceSquared <= kLightEpsilon * kLightEpsilon) {
            return;
        }
        distance = std::sqrt(distanceSquared);
        direction = toLight * (1.0f / distance);
        contribution = contribution * distanceAttenuation(distanceSquared, light.range);
        if (light.type == ApvBakeLightType::Spot) {
            const float cosOuter = std::cos(light.outerConeAngle);
            const float cosInner = std::cos(light.innerConeAngle);
            const float cosTheta = dot(lightSpotForward(light), Vec3(-direction.x, -direction.y, -direction.z));
            if (cosTheta < cosOuter) {
                return;
            }
            contribution = contribution * spotAttenuation(cosTheta, cosOuter, cosInner);
        }
    }
    if (contribution.x <= 0.0f && contribution.y <= 0.0f && contribution.z <= 0.0f) {
        return;
    }
    ++stats.shadowRays;
    if (bvh.occluded(position + direction * kLightEpsilon, direction,
                     std::isfinite(distance) ? distance - kLightEpsilon
                                             : std::numeric_limits<float>::infinity())) {
        return;
    }
    accumulator.addLobe(direction, contribution, 1.0, bands);
}

Vec3 directIrradianceAt(const Vec3& position, const Vec3& normal, const ApvBvh& bvh,
                        const std::vector<ApvBakeLight>& lights, Rng& rng,
                        ApvBakeStats& stats) {
    Vec3 irradiance;
    const Vec3 shadowOrigin = position + normal * kLightEpsilon;
    for (const ApvBakeLight& light : lights) {
        const Vec3 radiance = lightRadiance(light);
        if (radiance.x <= 0.0f && radiance.y <= 0.0f && radiance.z <= 0.0f) {
            continue;
        }
        if (light.type == ApvBakeLightType::Area) {
            const Vec3 forward = lightSpotForward(light);
            for (std::uint32_t sample = 0; sample < kAreaLightSamples; ++sample) {
                const Vec3 samplePosition = sampleAreaLight(light, rng);
                const Vec3 toLight = samplePosition - position;
                const float distanceSquared = dot(toLight, toLight);
                if (distanceSquared <= kLightEpsilon * kLightEpsilon) {
                    continue;
                }
                const float distance = std::sqrt(distanceSquared);
                const Vec3 direction = toLight * (1.0f / distance);
                const float ndotl = dot(normal, direction);
                if (ndotl <= 0.0f || dot(forward, Vec3(-direction.x, -direction.y, -direction.z)) <= 0.0f) {
                    continue;
                }
                ++stats.shadowRays;
                if (bvh.occluded(shadowOrigin, direction, distance - kLightEpsilon)) {
                    continue;
                }
                irradiance = irradiance +
                             radiance * (ndotl / static_cast<float>(kAreaLightSamples));
            }
            continue;
        }

        Vec3 direction;
        float distance = std::numeric_limits<float>::infinity();
        Vec3 contribution = radiance;
        if (light.type == ApvBakeLightType::Directional) {
            direction = lightForward(light);
        } else {
            const Vec3 toLight = lightPosition(light) - position;
            const float distanceSquared = dot(toLight, toLight);
            if (distanceSquared <= kLightEpsilon * kLightEpsilon) {
                continue;
            }
            distance = std::sqrt(distanceSquared);
            direction = toLight * (1.0f / distance);
            contribution = contribution * distanceAttenuation(distanceSquared, light.range);
            if (light.type == ApvBakeLightType::Spot) {
                const float cosOuter = std::cos(light.outerConeAngle);
                const float cosInner = std::cos(light.innerConeAngle);
                const float cosTheta = dot(lightSpotForward(light), Vec3(-direction.x, -direction.y, -direction.z));
                if (cosTheta < cosOuter) {
                    continue;
                }
                contribution = contribution * spotAttenuation(cosTheta, cosOuter, cosInner);
            }
        }
        const float ndotl = dot(normal, direction);
        if (ndotl <= 0.0f ||
            (contribution.x <= 0.0f && contribution.y <= 0.0f && contribution.z <= 0.0f)) {
            continue;
        }
        ++stats.shadowRays;
        if (bvh.occluded(shadowOrigin, direction,
                         std::isfinite(distance) ? distance - kLightEpsilon
                                                 : std::numeric_limits<float>::infinity())) {
            continue;
        }
        irradiance = irradiance + contribution * ndotl;
    }
    return irradiance;
}

Vec3 traceIndirect(const Vec3& origin, const Vec3& direction, const ApvBvh& bvh,
                   const ApvBakeLighting& lighting, const std::uint32_t bounces, Rng& rng,
                   ApvBakeStats& stats) {
    Vec3 radiance;
    Vec3 throughput(1.0f, 1.0f, 1.0f);
    Vec3 rayOrigin = origin;
    Vec3 rayDirection = normalize(direction);
    const Vec3 skyColor = lighting.environment.skyColor;
    const float skyIntensity = std::max(lighting.environment.skyIntensity, 0.0f);
    for (std::uint32_t bounce = 0; bounce < bounces; ++bounce) {
        ApvRayHit hit;
        ++stats.pathRays;
        if (!bvh.intersectRay(rayOrigin, rayDirection,
                              std::numeric_limits<float>::infinity(), hit)) {
            if (lighting.environment.enabled) {
                radiance = radiance + Vec3(throughput.x * skyColor.x * skyIntensity,
                                           throughput.y * skyColor.y * skyIntensity,
                                           throughput.z * skyColor.z * skyIntensity);
            }
            break;
        }
        const ApvBakeTriangle& triangle = bvh.triangles()[hit.triangle];
        const Vec3 hitPosition = rayOrigin + rayDirection * hit.distance;
        Vec3 normal = hit.normal;
        if (dot(normal, rayDirection) > 0.0f) {
            normal = Vec3(-normal.x, -normal.y, -normal.z);
        }
        if (triangle.emissive.x > 0.0f || triangle.emissive.y > 0.0f ||
            triangle.emissive.z > 0.0f) {
            ++stats.emissiveHits;
            radiance = radiance + Vec3(throughput.x * triangle.emissive.x,
                                       throughput.y * triangle.emissive.y,
                                       throughput.z * triangle.emissive.z);
        }
        const Vec3 direct = directIrradianceAt(hitPosition, normal, bvh, lighting.lights, rng, stats);
        radiance = radiance + Vec3(throughput.x * triangle.albedo.x * direct.x,
                                   throughput.y * triangle.albedo.y * direct.y,
                                   throughput.z * triangle.albedo.z * direct.z);
        if (bounce + 1u >= bounces) {
            break;
        }
        throughput = Vec3(throughput.x * triangle.albedo.x, throughput.y * triangle.albedo.y,
                          throughput.z * triangle.albedo.z);
        if (throughput.x <= 1.0e-5f && throughput.y <= 1.0e-5f &&
            throughput.z <= 1.0e-5f) {
            break;
        }
        rayOrigin = hitPosition + normal * kLightEpsilon;
        rayDirection = sampleCosineHemisphere(normal, rng);
    }
    return radiance;
}

ecs::SHCoefficients bakeProbeSH(const Vec3& position, const ApvBvh& bvh,
                                const ApvBakeLighting& lighting, const ApvBakeSettings& settings,
                                const std::uint32_t shBands, const std::uint64_t probeIndex,
                                ApvBakeStats& stats) {
    ShAccumulator accumulator;
    const std::uint64_t seed = mixSeed(static_cast<std::uint64_t>(settings.seed) ^
                                       (probeIndex * 0x9e3779b97f4a7c15ull));
    Rng rng(seed);
    const Vec3 skyColor = lighting.environment.skyColor;
    const float skyIntensity = std::max(lighting.environment.skyIntensity, 0.0f);
    if (bvh.empty()) {
        if (lighting.environment.enabled) {
            for (std::size_t channel = 0; channel < 3; ++channel) {
                accumulator.coefficients[channel][0] +=
                    static_cast<double>(channelValue(skyColor, channel) * skyIntensity);
            }
        }
    } else {
        const std::uint32_t sampleCount = std::max(settings.samplesPerProbe, 1u);
        const std::uint32_t bounces = std::max(settings.indirectBounces, 1u);
        for (std::uint32_t sample = 0; sample < sampleCount; ++sample) {
            const Vec3 direction = sampleUniformSphere(rng);
            const Vec3 radiance =
                traceIndirect(position + direction * kLightEpsilon, direction, bvh, lighting,
                              bounces, rng, stats);
            accumulator.addBasis(direction, radiance, 1.0 / static_cast<double>(sampleCount),
                                 shBands);
            ++stats.lightSamples;
        }
    }
    for (const ApvBakeLight& light : lighting.lights) {
        addProbeDirectLight(accumulator, light, position, bvh, shBands, rng, stats);
    }
    return accumulator.toSH(shBands);
}

Vec4 bakeProbeSkyOcclusion(const Vec3& position, const ApvBvh& bvh,
                           const ApvBakeSettings& settings,
                           const std::uint64_t probeIndex) {
    if (bvh.empty()) {
        return Vec4(1.0f, 0.0f, 0.0f, 0.0f);
    }
    const std::uint32_t sampleCount = std::max(settings.skyOcclusionSamples, 1u);
    const std::uint64_t seed = mixSeed(static_cast<std::uint64_t>(settings.seed) ^
                                       (probeIndex * 0x9e3779b97f4a7c15ull));
    Rng rng(seed);
    double dc = 0.0;
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    for (std::uint32_t sample = 0; sample < sampleCount; ++sample) {
        const Vec3 direction = sampleUniformSphere(rng);
        const float visibility =
            bvh.occluded(position + direction * kLightEpsilon, direction,
                         std::numeric_limits<float>::infinity())
                ? 0.0f
                : 1.0f;
        dc += visibility;
        x += visibility * direction.x;
        y += visibility * direction.y;
        z += visibility * direction.z;
    }
    const double inverse = 1.0 / static_cast<double>(sampleCount);
    return Vec4(static_cast<float>(dc * inverse), static_cast<float>(x * inverse),
                static_cast<float>(y * inverse), static_cast<float>(z * inverse));
}

bool validateLighting(const ApvBakeLighting& lighting, std::string* error) {
    if (!finiteVec3(lighting.environment.skyColor) ||
        lighting.environment.skyColor.x < 0.0f ||
        lighting.environment.skyColor.y < 0.0f ||
        lighting.environment.skyColor.z < 0.0f ||
        !std::isfinite(lighting.environment.skyIntensity) ||
        lighting.environment.skyIntensity < 0.0f) {
        return setError(error, "APV sky color and intensity must be finite and non-negative");
    }
    std::array<bool, 4> occlusionChannels{};
    for (const ApvBakeLight& light : lighting.lights) {
        if (light.occlusionMaskChannel < -1 || light.occlusionMaskChannel > 3) {
            return setError(error, "APV bake light occlusionMaskChannel must be in [-1, 3]");
        }
        if (light.occlusionMaskChannel >= 0) {
            if (occlusionChannels[static_cast<std::size_t>(light.occlusionMaskChannel)]) {
                return setError(error, "APV bake lights contain duplicate occlusion channels");
            }
            occlusionChannels[static_cast<std::size_t>(light.occlusionMaskChannel)] = true;
        }
        if (!finiteVec3(light.color) || !std::isfinite(light.intensity) ||
            !std::isfinite(light.range) || !std::isfinite(light.innerConeAngle) ||
            !std::isfinite(light.outerConeAngle) || !std::isfinite(light.areaWidth) ||
            !std::isfinite(light.areaHeight) || light.color.x < 0.0f ||
            light.color.y < 0.0f || light.color.z < 0.0f ||
            light.intensity < 0.0f || light.range < 0.0f ||
            light.innerConeAngle < 0.0f || light.outerConeAngle < light.innerConeAngle ||
            light.outerConeAngle > 3.14159265359f || light.areaWidth < 0.0f ||
            light.areaHeight < 0.0f) {
            return setError(error, "APV bake light values must be finite and non-negative");
        }
        for (const float value : light.world.values) {
            if (!std::isfinite(value)) {
                return setError(error, "APV bake light transform must be finite");
            }
        }
    }
    return true;
}

} // namespace

void ApvBvh::build(std::vector<ApvBakeTriangle> triangles) {
    m_triangles = std::move(triangles);
    m_triangleBounds.clear();
    m_centroids.clear();
    m_nodes.clear();
    m_indices.clear();
    m_bounds = Bounds{};
    m_solidCount = 0;

    m_triangleBounds.resize(m_triangles.size());
    m_centroids.resize(m_triangles.size());
    m_indices.reserve(m_triangles.size());
    for (std::uint32_t index = 0; index < m_triangles.size(); ++index) {
        const ApvBakeTriangle& triangle = m_triangles[index];
        if (!triangleValid(triangle)) {
            continue;
        }
        const Bounds bounds = triangleBounds(triangle);
        m_triangleBounds[index] = bounds;
        m_centroids[index] = bounds.center();
        m_bounds.expand(bounds);
        if (triangle.solid) {
            ++m_solidCount;
        }
        m_indices.push_back(index);
    }
    if (m_indices.empty()) {
        return;
    }
    m_nodes.reserve(m_indices.size() * 2u);
    buildNode(0, static_cast<std::uint32_t>(m_indices.size()), 0);
}

std::uint32_t ApvBvh::buildNode(const std::uint32_t first, const std::uint32_t count,
                                const std::uint32_t depth) {
    ApvBvhNode node{};
    node.first = first;
    node.count = count;
    Bounds centroidBounds{};
    const std::uint32_t begin = first;
    const std::uint32_t end = first + count;
    for (std::uint32_t position = begin; position < end; ++position) {
        const std::uint32_t triangleIndex = m_indices[position];
        node.bounds.expand(m_triangleBounds[triangleIndex]);
        centroidBounds.expand(m_centroids[triangleIndex]);
        if (m_triangles[triangleIndex].solid) {
            ++node.solidCount;
        }
    }

    const std::uint32_t nodeIndex = static_cast<std::uint32_t>(m_nodes.size());
    m_nodes.push_back(node);
    if (count <= kLeafTriangleCount || depth >= kMaxBvhDepth ||
        !centroidBounds.valid()) {
        return nodeIndex;
    }

    const Vec3 extent = centroidBounds.extents();
    std::uint32_t axis = 0;
    if (extent.y > extent.x) {
        axis = 1;
    }
    if ((axis == 0 ? extent.x : extent.y) < extent.z) {
        axis = 2;
    }
    const auto axisValue = [axis](const Vec3& value) {
        return axis == 0 ? value.x : (axis == 1 ? value.y : value.z);
    };
    std::sort(m_indices.begin() + begin, m_indices.begin() + end,
              [this, &axisValue](const std::uint32_t lhs, const std::uint32_t rhs) {
                  return axisValue(m_centroids[lhs]) < axisValue(m_centroids[rhs]);
              });

    const std::uint32_t middle = first + count / 2u;
    const std::uint32_t left = buildNode(first, middle - first, depth + 1u);
    const std::uint32_t right = buildNode(middle, end - middle, depth + 1u);
    m_nodes[nodeIndex].left = left;
    m_nodes[nodeIndex].right = right;
    return nodeIndex;
}

bool ApvBvh::intersects(const Bounds& bounds) const {
    if (m_nodes.empty() || !bounds.valid()) {
        return false;
    }
    std::vector<std::uint32_t> stack;
    stack.push_back(0);
    while (!stack.empty()) {
        const std::uint32_t nodeIndex = stack.back();
        stack.pop_back();
        const ApvBvhNode& node = m_nodes[nodeIndex];
        if (!overlaps(node.bounds, bounds)) {
            continue;
        }
        if (node.leaf()) {
            for (std::uint32_t local = 0; local < node.count; ++local) {
                const std::uint32_t triangleIndex = m_indices[node.first + local];
                if (overlaps(m_triangleBounds[triangleIndex], bounds)) {
                    return true;
                }
            }
            continue;
        }
        stack.push_back(node.left);
        stack.push_back(node.right);
    }
    return false;
}

std::size_t ApvBvh::countIntersecting(const Bounds& bounds, const std::size_t limit) const {
    if (m_nodes.empty() || !bounds.valid() || limit == 0) {
        return 0;
    }
    std::size_t count = 0;
    std::vector<std::uint32_t> stack;
    stack.push_back(0);
    while (!stack.empty()) {
        const std::uint32_t nodeIndex = stack.back();
        stack.pop_back();
        const ApvBvhNode& node = m_nodes[nodeIndex];
        if (!overlaps(node.bounds, bounds)) {
            continue;
        }
        if (node.leaf()) {
            for (std::uint32_t local = 0; local < node.count; ++local) {
                const std::uint32_t triangleIndex = m_indices[node.first + local];
                if (overlaps(m_triangleBounds[triangleIndex], bounds)) {
                    ++count;
                    if (count >= limit) {
                        return count;
                    }
                }
            }
            continue;
        }
        stack.push_back(node.left);
        stack.push_back(node.right);
    }
    return count;
}

bool ApvBvh::pointInside(const Vec3 point) const {
    if (m_nodes.empty() || m_solidCount == 0 || !finiteVec3(point)) {
        return false;
    }
    static const std::array<Vec3, 3> directions = {
        normalize(Vec3(0.887f, 0.321f, 0.331f)),
        normalize(Vec3(-0.311f, 0.902f, 0.301f)),
        normalize(Vec3(0.271f, -0.337f, 0.902f))};
    std::uint32_t oddCounts = 0;
    for (const Vec3& direction : directions) {
        std::uint32_t hits = 0;
        std::vector<std::uint32_t> stack;
        stack.push_back(0);
        while (!stack.empty()) {
            const std::uint32_t nodeIndex = stack.back();
            stack.pop_back();
            const ApvBvhNode& node = m_nodes[nodeIndex];
            if (node.solidCount == 0) {
                continue;
            }
            float tMax = 0.0f;
            if (!rayIntersectsBounds(node.bounds, point, direction, tMax)) {
                continue;
            }
            if (node.leaf()) {
                for (std::uint32_t local = 0; local < node.count; ++local) {
                    const std::uint32_t triangleIndex = m_indices[node.first + local];
                    if (!m_triangles[triangleIndex].solid) {
                        continue;
                    }
                    float distance = 0.0f;
                    if (rayIntersectsTriangle(m_triangles[triangleIndex], point, direction,
                                              distance)) {
                        ++hits;
                    }
                }
                continue;
            }
            stack.push_back(node.left);
            stack.push_back(node.right);
        }
        if ((hits & 1u) != 0) {
            ++oddCounts;
        }
    }
    return oddCounts >= 2;
}

float ApvBvh::distanceToSurface(const Vec3 point) const {
    if (m_nodes.empty() || !finiteVec3(point)) {
        return std::numeric_limits<float>::infinity();
    }
    float nearest = std::numeric_limits<float>::infinity();
    std::vector<std::uint32_t> stack;
    stack.push_back(0);
    while (!stack.empty()) {
        const std::uint32_t nodeIndex = stack.back();
        stack.pop_back();
        const ApvBvhNode& node = m_nodes[nodeIndex];
        if (boundsDistanceSquared(node.bounds, point) >= nearest) {
            continue;
        }
        if (node.leaf()) {
            for (std::uint32_t local = 0; local < node.count; ++local) {
                const std::uint32_t triangleIndex = m_indices[node.first + local];
                nearest = std::min(
                    nearest, pointTriangleDistanceSquared(point, m_triangles[triangleIndex]));
            }
            continue;
        }
        stack.push_back(node.left);
        stack.push_back(node.right);
    }
    return std::sqrt(nearest);
}

bool ApvBvh::intersectRay(const Vec3 origin, const Vec3 direction, const float maxDistance,
                          ApvRayHit& hit) const {
    hit = {};
    if (m_nodes.empty() || !finiteVec3(origin) || !finiteVec3(direction) ||
        std::isnan(maxDistance) || maxDistance <= 0.0f) {
        return false;
    }
    const float directionLengthSquared = dot(direction, direction);
    if (directionLengthSquared <= 1.0e-20f) {
        return false;
    }
    const Vec3 rayDirection = direction * (1.0f / std::sqrt(directionLengthSquared));
    float nearest = maxDistance;
    std::uint32_t bestTriangle = UINT32_MAX;
    std::vector<std::uint32_t> stack;
    stack.push_back(0);
    while (!stack.empty()) {
        const std::uint32_t nodeIndex = stack.back();
        stack.pop_back();
        const ApvBvhNode& node = m_nodes[nodeIndex];
        float tMax = 0.0f;
        if (!rayIntersectsBounds(node.bounds, origin, rayDirection, tMax)) {
            continue;
        }
        if (node.leaf()) {
            for (std::uint32_t local = 0; local < node.count; ++local) {
                const std::uint32_t triangleIndex = m_indices[node.first + local];
                float distance = 0.0f;
                if (rayIntersectsTriangle(m_triangles[triangleIndex], origin, rayDirection,
                                          distance) &&
                    distance < nearest && distance <= maxDistance) {
                    nearest = distance;
                    bestTriangle = triangleIndex;
                }
            }
            continue;
        }
        stack.push_back(node.left);
        stack.push_back(node.right);
    }
    if (bestTriangle == UINT32_MAX) {
        return false;
    }
    const ApvBakeTriangle& triangle = m_triangles[bestTriangle];
    Vec3 normal = normalize(cross(triangle.b - triangle.a, triangle.c - triangle.a));
    if (dot(normal, rayDirection) > 0.0f) {
        normal = Vec3(-normal.x, -normal.y, -normal.z);
    }
    hit.triangle = bestTriangle;
    hit.distance = nearest;
    hit.normal = normal;
    return true;
}

bool ApvBvh::occluded(const Vec3 origin, const Vec3 direction, const float maxDistance) const {
    ApvRayHit hit;
    return intersectRay(origin, direction, maxDistance, hit);
}

} // namespace hbg::ecs_lighting
namespace hbg::ecs_lighting {
namespace {

bool bakeApvVolumeInternal(const ApvVolumeDesc& desc, const ApvBvh& bvh,
                           const Vec3& constantColor, const ApvBakeLighting* lighting,
                           ApvBakeResult& result, std::string* error) {
    result = {};
    if (desc.name.empty()) {
        return setError(error, "APV volume description requires a name");
    }
    if (!finiteVec3(desc.min) || !finiteVec3(desc.max) ||
        (lighting == nullptr && !finiteVec3(constantColor))) {
        return setError(error, "APV volume bounds and constant color must be finite");
    }
    if (desc.max.x <= desc.min.x || desc.max.y <= desc.min.y ||
        desc.max.z <= desc.min.z) {
        return setError(error, "APV volume max must be greater than min on every axis");
    }
    if (!std::isfinite(desc.minDistanceBetweenProbes) ||
        desc.minDistanceBetweenProbes <= 0.0f) {
        return setError(error, "APV minDistanceBetweenProbes must be greater than zero");
    }
    if (desc.simplificationLevels < 2 || desc.simplificationLevels > 5) {
        return setError(error, "APV simplificationLevels must be between 2 and 5");
    }
    if (desc.shBands != 1 && desc.shBands != 2) {
        return setError(error, "APV shBands must be 1 or 2");
    }
    if (desc.skyOcclusionBands != 1) {
        return setError(error, "APV skyOcclusionBands must be 1");
    }
    if (desc.sky == ApvSkyMode::Occlusion && lighting == nullptr) {
        return setError(error, "APV sky=occlusion requires lighting");
    }
    if (desc.sky == ApvSkyMode::Occlusion && desc.bake.skyOcclusionSamples == 0) {
        return setError(error, "APV sky occlusion samples must be greater than zero");
    }
    if (desc.bake.probeOcclusion && lighting == nullptr) {
        return setError(error, "APV probe occlusion baking requires lighting");
    }
    if (desc.bake.maxProbes == 0) {
        return setError(error, "APV bake maxProbes must be greater than zero");
    }
    if (!std::isfinite(desc.bake.dilationDistance) ||
        desc.bake.dilationDistance < 0.0f ||
        !std::isfinite(desc.bake.virtualOffsetDistance) ||
        desc.bake.virtualOffsetDistance < 0.0f ||
        !std::isfinite(desc.bake.denoiseDistance) ||
        desc.bake.denoiseDistance < 0.0f ||
        !std::isfinite(desc.bake.denoiseStrength) ||
        desc.bake.denoiseStrength < 0.0f || desc.bake.denoiseStrength > 1.0f ||
        desc.bake.denoiseIterations > 8) {
        return setError(error, "APV bake distances and denoise settings are invalid");
    }
    if (lighting != nullptr && !validateLighting(*lighting, error)) {
        return false;
    }

    const float brickSize0 = 3.0f * desc.minDistanceBetweenProbes;
    const double cellSize =
        static_cast<double>(brickSize0) *
        static_cast<double>(powerOfThree(desc.simplificationLevels));
    if (!(cellSize > 0.0) || !std::isfinite(cellSize)) {
        return setError(error, "APV cell size is invalid");
    }

    std::uint32_t cellCounts[3]{};
    cellCounts[0] = cellCountForAxis(desc.min.x, desc.max.x, static_cast<float>(cellSize));
    cellCounts[1] = cellCountForAxis(desc.min.y, desc.max.y, static_cast<float>(cellSize));
    cellCounts[2] = cellCountForAxis(desc.min.z, desc.max.z, static_cast<float>(cellSize));
    std::uint64_t cellCount = 1;
    for (const std::uint32_t axisCount : cellCounts) {
        const std::uint64_t maximumCells = kMaxRootProbes / kBrickProbeCount;
        if (axisCount == 0 || cellCount > maximumCells / axisCount) {
            return setError(error, "APV volume requires too many root probes");
        }
        cellCount *= axisCount;
    }
    const std::uint64_t rootProbes = cellCount * kBrickProbeCount;

    ApvVolume volume;
    volume.name = desc.name;
    volume.header.min = desc.min;
    volume.header.minDistanceBetweenProbes = desc.minDistanceBetweenProbes;
    volume.header.simplificationLevels = desc.simplificationLevels;
    volume.header.shBands = desc.shBands;
    volume.header.cellCounts[0] = cellCounts[0];
    volume.header.cellCounts[1] = cellCounts[1];
    volume.header.cellCounts[2] = cellCounts[2];

    ApvBakeStats stats;
    stats.cells = static_cast<std::uint32_t>(cellCount);
    stats.triangles = bvh.triangleCount();
    if (rootProbes > desc.bake.maxProbes) {
        stats.rootBudgetExceeded = true;
        stats.budgetLimited = true;
    }

    const float cellSizeFloat = static_cast<float>(cellSize);
    std::uint64_t committedProbes = 0;
    const std::uint64_t maxProbes = desc.bake.maxProbes;
    const std::uint32_t maxLevel = desc.simplificationLevels;
    const float dilation = desc.bake.dilationDistance;

    struct PendingBrick {
        std::uint32_t level = 0;
        std::int32_t x = 0;
        std::int32_t y = 0;
        std::int32_t z = 0;
    };
    struct BrickRecord {
        ApvBrick brick{};
    };

    std::uint64_t processedCells = 0;
    volume.cells.reserve(static_cast<std::size_t>(cellCount));
    for (std::uint32_t cellZ = 0; cellZ < cellCounts[2]; ++cellZ) {
        for (std::uint32_t cellY = 0; cellY < cellCounts[1]; ++cellY) {
            for (std::uint32_t cellX = 0; cellX < cellCounts[0]; ++cellX) {
                const std::uint64_t remainingCells = cellCount - processedCells - 1u;
                const Vec3 cellMin(
                    desc.min.x + static_cast<float>(cellX) * cellSizeFloat,
                    desc.min.y + static_cast<float>(cellY) * cellSizeFloat,
                    desc.min.z + static_cast<float>(cellZ) * cellSizeFloat);
                std::vector<PendingBrick> stack;
                stack.push_back(PendingBrick{maxLevel, 0, 0, 0});
                std::vector<BrickRecord> bricks;
                while (!stack.empty()) {
                    const PendingBrick pending = stack.back();
                    stack.pop_back();
                    const std::uint64_t spanTiles = powerOfThree(pending.level);
                    const float spanMeters = brickSize0 * static_cast<float>(spanTiles);
                    const float spacing = spanMeters / 3.0f;
                    const Vec3 brickMin(
                        cellMin.x + static_cast<float>(pending.x) * brickSize0,
                        cellMin.y + static_cast<float>(pending.y) * brickSize0,
                        cellMin.z + static_cast<float>(pending.z) * brickSize0);
                    Bounds bounds{};
                    bounds.expand(brickMin);
                    bounds.expand(Vec3(brickMin.x + spanMeters, brickMin.y + spanMeters,
                                       brickMin.z + spanMeters));

                    bool split = pending.level > 0;
                    if (split) {
                        const Bounds padded = expandBounds(bounds, spacing + dilation);
                        const std::size_t threshold =
                            static_cast<std::size_t>(desc.bake.splitTriangleThreshold);
                        const bool nearGeometry = bvh.intersects(padded);
                        const bool dense = bvh.countIntersecting(bounds, threshold + 1) >
                                           threshold;
                        split = nearGeometry || dense;
                    }
                    if (split) {
                        const std::uint64_t minimumAfterSplit =
                            committedProbes +
                            (static_cast<std::uint64_t>(stack.size()) + kChildCount +
                             remainingCells) *
                                kBrickProbeCount;
                        if (minimumAfterSplit > maxProbes) {
                            split = false;
                            stats.budgetLimited = true;
                        }
                    }

                    if (split) {
                        const std::uint32_t childLevel = pending.level - 1;
                        const std::int32_t childSpan =
                            static_cast<std::int32_t>(powerOfThree(childLevel));
                        for (std::int32_t childZ = 0; childZ < 3; ++childZ) {
                            for (std::int32_t childY = 0; childY < 3; ++childY) {
                                for (std::int32_t childX = 0; childX < 3; ++childX) {
                                    stack.push_back(PendingBrick{
                                        childLevel, pending.x + childX * childSpan,
                                        pending.y + childY * childSpan,
                                        pending.z + childZ * childSpan});
                                }
                            }
                        }
                        continue;
                    }

                    BrickRecord record;
                    record.brick.position[0] = pending.x;
                    record.brick.position[1] = pending.y;
                    record.brick.position[2] = pending.z;
                    record.brick.subdivisionLevel = pending.level;
                    bricks.push_back(record);
                    committedProbes += kBrickProbeCount;
                }

                std::sort(bricks.begin(), bricks.end(),
                          [](const BrickRecord& lhs, const BrickRecord& rhs) {
                              if (lhs.brick.subdivisionLevel != rhs.brick.subdivisionLevel) {
                                  return lhs.brick.subdivisionLevel >
                                         rhs.brick.subdivisionLevel;
                              }
                              if (lhs.brick.position[2] != rhs.brick.position[2]) {
                                  return lhs.brick.position[2] < rhs.brick.position[2];
                              }
                              if (lhs.brick.position[1] != rhs.brick.position[1]) {
                                  return lhs.brick.position[1] < rhs.brick.position[1];
                              }
                              return lhs.brick.position[0] < rhs.brick.position[0];
                          });

                ApvCellDesc cell;
                cell.coord[0] = static_cast<std::int32_t>(cellX);
                cell.coord[1] = static_cast<std::int32_t>(cellY);
                cell.coord[2] = static_cast<std::int32_t>(cellZ);
                cell.brickStart = static_cast<std::uint32_t>(volume.bricks.size());
                cell.brickCount = static_cast<std::uint32_t>(bricks.size());
                volume.cells.push_back(cell);
                for (const BrickRecord& record : bricks) {
                    volume.bricks.push_back(record.brick);
                }
                ++processedCells;
            }
        }
    }

    const std::size_t slotCount =
        static_cast<std::size_t>(volume.bricks.size()) * kBrickProbeCount;
    if (slotCount > std::numeric_limits<std::uint32_t>::max()) {
        return setError(error, "APV probe count exceeds the format limit");
    }

    std::vector<std::uint32_t> slotToUnique;
    slotToUnique.reserve(slotCount);
    std::vector<Vec3> uniquePositions;
    uniquePositions.reserve(slotCount / 2u + 1u);
    std::unordered_map<ProbeKey, std::uint32_t, ProbeKeyHash> uniqueByPosition;
    uniqueByPosition.reserve(slotCount);

    const float dedupEpsilon =
        std::max(1.0e-4f, desc.minDistanceBetweenProbes * 1.0e-3f);
    for (const ApvCellDesc& cell : volume.cells) {
        const Vec3 cellMin(
            desc.min.x + static_cast<float>(cell.coord[0]) * cellSizeFloat,
            desc.min.y + static_cast<float>(cell.coord[1]) * cellSizeFloat,
            desc.min.z + static_cast<float>(cell.coord[2]) * cellSizeFloat);
        for (std::uint32_t local = 0; local < cell.brickCount; ++local) {
            const ApvBrick& brick = volume.bricks[cell.brickStart + local];
            const std::uint64_t spanTiles = powerOfThree(brick.subdivisionLevel);
            const float spanMeters = brickSize0 * static_cast<float>(spanTiles);
            const float spacing = spanMeters / 3.0f;
            const Vec3 brickMin(
                cellMin.x + static_cast<float>(brick.position[0]) * brickSize0,
                cellMin.y + static_cast<float>(brick.position[1]) * brickSize0,
                cellMin.z + static_cast<float>(brick.position[2]) * brickSize0);
            for (std::uint32_t localZ = 0; localZ < kBrickProbeAxis; ++localZ) {
                for (std::uint32_t localY = 0; localY < kBrickProbeAxis; ++localY) {
                    for (std::uint32_t localX = 0; localX < kBrickProbeAxis; ++localX) {
                        const Vec3 position(
                            brickMin.x + static_cast<float>(localX) * spacing,
                            brickMin.y + static_cast<float>(localY) * spacing,
                            brickMin.z + static_cast<float>(localZ) * spacing);
                        const ProbeKey key = probeKey(position, dedupEpsilon);
                        const auto [it, inserted] = uniqueByPosition.emplace(
                            key, static_cast<std::uint32_t>(uniquePositions.size()));
                        if (inserted) {
                            uniquePositions.push_back(position);
                        }
                        slotToUnique.push_back(it->second);
                    }
                }
            }
        }
    }

    const std::size_t uniqueCount = uniquePositions.size();
    std::vector<std::uint8_t> uniqueValidity(uniqueCount, 0);
    std::vector<Vec3> uniqueSupport;
    const bool wantsOffsets = desc.bake.virtualOffsetDistance > 0.0f;
    if (wantsOffsets) {
        uniqueSupport.assign(uniqueCount, Vec3(0.0f, 0.0f, 0.0f));
    }

    const float surfaceEpsilon =
        std::max(1.0e-4f, desc.minDistanceBetweenProbes * 1.0e-3f);
    const Vec3 volumeMax(
        desc.min.x + static_cast<float>(cellCounts[0]) * cellSizeFloat,
        desc.min.y + static_cast<float>(cellCounts[1]) * cellSizeFloat,
        desc.min.z + static_cast<float>(cellCounts[2]) * cellSizeFloat);
    const auto validPosition = [&](const Vec3& position) {
        return bvh.distanceToSurface(position) > surfaceEpsilon &&
               !bvh.pointInside(position);
    };
    const auto inVolume = [&](const Vec3& position) {
        return position.x >= desc.min.x && position.y >= desc.min.y &&
               position.z >= desc.min.z && position.x <= volumeMax.x &&
               position.y <= volumeMax.y && position.z <= volumeMax.z;
    };

    std::uint32_t offsetProbes = 0;
    const std::array<Vec3, 26> offsetDirections = virtualOffsetDirections();
    for (std::size_t unique = 0; unique < uniqueCount; ++unique) {
        const Vec3 position = uniquePositions[unique];
        const Vec3 samplePosition = position + desc.probeOffset;
        if (validPosition(samplePosition)) {
            uniqueValidity[unique] = 255;
            continue;
        }
        if (!wantsOffsets) {
            continue;
        }
        for (const Vec3& direction : offsetDirections) {
            const Vec3 candidate =
                samplePosition + direction * desc.bake.virtualOffsetDistance;
            if (!inVolume(candidate) || !validPosition(candidate)) {
                continue;
            }
            uniqueSupport[unique] = candidate - position;
            uniqueValidity[unique] = 255;
            ++offsetProbes;
            break;
        }
    }

    const bool bakeSkyOcclusion = desc.sky == ApvSkyMode::Occlusion;
    const bool bakeProbeOcclusion = desc.bake.probeOcclusion;
    std::vector<ecs::SHCoefficients> uniqueSH(uniqueCount);
    std::vector<Vec4> uniqueSkyOcclusion;
    std::vector<Vec4> uniqueProbeOcclusion;
    if (bakeSkyOcclusion) {
        uniqueSkyOcclusion.assign(uniqueCount, Vec4());
    }
    if (bakeProbeOcclusion) {
        uniqueProbeOcclusion.assign(uniqueCount, Vec4(1.0f, 1.0f, 1.0f, 1.0f));
    }
    if (lighting != nullptr) {
        ApvBakeLighting staticLighting;
        const ApvBakeLighting* probeLighting = lighting;
        Rng occlusionRng(mixSeed(static_cast<std::uint64_t>(desc.bake.seed) ^
                               0x6a09e667f3bcc909ull));
        if (bakeSkyOcclusion) {
            staticLighting = *lighting;
            staticLighting.environment.enabled = false;
            probeLighting = &staticLighting;
        }
        for (std::size_t unique = 0; unique < uniqueCount; ++unique) {
            if (uniqueValidity[unique] == 0) {
                continue;
            }
            const Vec3 probePosition = uniquePositions[unique] + desc.probeOffset;
            uniqueSH[unique] = bakeProbeSH(probePosition, bvh, *probeLighting, desc.bake,
                                           desc.shBands, unique, stats);
            if (bakeSkyOcclusion) {
                uniqueSkyOcclusion[unique] =
                    bakeProbeSkyOcclusion(probePosition, bvh, desc.bake, unique);
                if (!bvh.empty()) {
                    stats.skyOcclusionRays +=
                        std::max(desc.bake.skyOcclusionSamples, 1u);
                }
                ++stats.skyOcclusionProbes;
            }
            if (bakeProbeOcclusion) {
                uniqueProbeOcclusion[unique] =
                    bakeProbeOcclusionAt(probePosition, bvh, probeLighting->lights,
                                         occlusionRng, stats);
                ++stats.probeOcclusionProbes;
            }
        }
    } else {
        for (std::size_t unique = 0; unique < uniqueCount; ++unique) {
            uniqueSH[unique] = makeConstantSH(constantColor);
        }
    }

    const float denoiseDistance =
        desc.bake.denoiseDistance > 0.0f
            ? desc.bake.denoiseDistance
            : desc.minDistanceBetweenProbes * 3.0f;
    denoiseUniqueProbes(uniquePositions, uniqueValidity, uniqueSH,
                        bakeSkyOcclusion ? &uniqueSkyOcclusion : nullptr,
                        denoiseDistance, desc.bake.denoiseIterations,
                        desc.bake.denoiseStrength, stats);

    const float dilationDistance = desc.bake.dilationDistance;
    std::uint32_t dilatedProbes = 0;
    if (dilationDistance > 0.0f) {
        const float cellSizeHash = std::max(dilationDistance, 1.0e-4f);
        std::unordered_map<ProbeKey, std::vector<std::uint32_t>, ProbeKeyHash> validCells;
        validCells.reserve(uniqueCount);
        for (std::size_t unique = 0; unique < uniqueCount; ++unique) {
            if (uniqueValidity[unique] == 0) {
                continue;
            }
            const Vec3& position = uniquePositions[unique];
            const ProbeKey key{floorCellValue(position.x, cellSizeHash),
                               floorCellValue(position.y, cellSizeHash),
                               floorCellValue(position.z, cellSizeHash)};
            validCells[key].push_back(static_cast<std::uint32_t>(unique));
        }

        for (std::size_t unique = 0; unique < uniqueCount; ++unique) {
            if (uniqueValidity[unique] != 0) {
                continue;
            }
            const Vec3& position = uniquePositions[unique];
            const ProbeKey center{floorCellValue(position.x, cellSizeHash),
                                  floorCellValue(position.y, cellSizeHash),
                                  floorCellValue(position.z, cellSizeHash)};
            std::vector<const ecs::SHCoefficients*> samples;
            std::vector<const Vec4*> skySamples;
            std::vector<const Vec4*> probeOcclusionSamples;
            std::vector<float> weights;
            float totalWeight = 0.0f;
            for (std::int32_t z = -1; z <= 1; ++z) {
                for (std::int32_t y = -1; y <= 1; ++y) {
                    for (std::int32_t x = -1; x <= 1; ++x) {
                        const ProbeKey key{center.x + x, center.y + y, center.z + z};
                        const auto it = validCells.find(key);
                        if (it == validCells.end()) {
                            continue;
                        }
                        for (const std::uint32_t donor : it->second) {
                            const float distance =
                                length(uniquePositions[donor] - position);
                            if (distance > dilationDistance) {
                                continue;
                            }
                            const float weight = std::max(
                                1.0e-4f, 1.0f - distance / dilationDistance);
                            samples.push_back(&uniqueSH[donor]);
                            if (bakeSkyOcclusion) {
                                skySamples.push_back(&uniqueSkyOcclusion[donor]);
                            }
                            if (bakeProbeOcclusion) {
                                probeOcclusionSamples.push_back(
                                    &uniqueProbeOcclusion[donor]);
                            }
                            weights.push_back(weight);
                            totalWeight += weight;
                        }
                    }
                }
            }
            if (samples.empty() || totalWeight <= 0.0f) {
                continue;
            }
            uniqueSH[unique] = weightedAverageSH(samples, weights, totalWeight);
            if (bakeSkyOcclusion) {
                Vec4 occlusion;
                for (std::size_t sample = 0; sample < skySamples.size(); ++sample) {
                    occlusion.x += skySamples[sample]->x * weights[sample];
                    occlusion.y += skySamples[sample]->y * weights[sample];
                    occlusion.z += skySamples[sample]->z * weights[sample];
                    occlusion.w += skySamples[sample]->w * weights[sample];
                }
                uniqueSkyOcclusion[unique] =
                    Vec4(occlusion.x / totalWeight, occlusion.y / totalWeight,
                         occlusion.z / totalWeight, occlusion.w / totalWeight);
            }
            if (bakeProbeOcclusion) {
                Vec4 occlusion;
                for (std::size_t sample = 0; sample < probeOcclusionSamples.size();
                     ++sample) {
                    occlusion.x += probeOcclusionSamples[sample]->x * weights[sample];
                    occlusion.y += probeOcclusionSamples[sample]->y * weights[sample];
                    occlusion.z += probeOcclusionSamples[sample]->z * weights[sample];
                    occlusion.w += probeOcclusionSamples[sample]->w * weights[sample];
                }
                uniqueProbeOcclusion[unique] =
                    Vec4(occlusion.x / totalWeight, occlusion.y / totalWeight,
                         occlusion.z / totalWeight, occlusion.w / totalWeight);
            }
            uniqueValidity[unique] = 32;
            ++dilatedProbes;
        }
    }

    volume.probes.resize(slotCount);
    volume.validity.resize(slotCount);
    if (bakeSkyOcclusion) {
        volume.skyOcclusion.resize(slotCount);
    }
    if (bakeProbeOcclusion) {
        volume.probeOcclusion.resize(slotCount);
    }
    for (std::size_t slot = 0; slot < slotCount; ++slot) {
        const std::uint32_t unique = slotToUnique[slot];
        volume.probes[slot] = uniqueSH[unique];
        volume.validity[slot] = uniqueValidity[unique];
        if (bakeSkyOcclusion) {
            volume.skyOcclusion[slot] = uniqueSkyOcclusion[unique];
        }
        if (bakeProbeOcclusion) {
            volume.probeOcclusion[slot] = uniqueProbeOcclusion[unique];
        }
    }

    if (offsetProbes > 0) {
        volume.support.resize(slotCount);
        for (std::size_t slot = 0; slot < slotCount; ++slot) {
            volume.support[slot] = uniqueSupport[slotToUnique[slot]];
        }
    }

    std::uint32_t validProbes = 0;
    for (const std::uint8_t validity : uniqueValidity) {
        if (validity != 0) {
            ++validProbes;
        }
    }
    stats.bricks = static_cast<std::uint32_t>(volume.bricks.size());
    stats.probes = static_cast<std::uint32_t>(slotCount);
    stats.uniqueProbes = static_cast<std::uint32_t>(uniqueCount);
    stats.validProbes = validProbes;
    stats.invalidProbes = static_cast<std::uint32_t>(uniqueCount) - validProbes;
    stats.dilatedProbes = dilatedProbes;
    stats.offsetProbes = offsetProbes;
    stats.sharedProbeSlots =
        static_cast<std::uint32_t>(slotCount - uniqueCount);

    volume.header.cellCount = static_cast<std::uint32_t>(volume.cells.size());
    volume.header.brickCount = static_cast<std::uint32_t>(volume.bricks.size());
    volume.header.probeCount = static_cast<std::uint32_t>(volume.probes.size());
    if (desc.shBands == 2) {
        volume.header.flags |= ApvFlagHasL2;
    }
    if (!volume.skyOcclusion.empty()) {
        volume.header.flags |= ApvFlagHasSkyOcclusion;
    }
    if (!volume.probeOcclusion.empty()) {
        volume.header.flags |= ApvFlagHasProbeOcclusion;
    }
    if (!volume.support.empty()) {
        volume.header.flags |= ApvFlagHasVirtualOffsets;
    }

    if (!validateApvVolume(volume, error)) {
        return false;
    }

    result.volume = std::move(volume);
    result.stats = stats;
    return true;
}

} // namespace

bool bakeApvPlacement(const ApvVolumeDesc& desc, const ApvBvh& bvh,
                      const Vec3& constantColor, ApvBakeResult& result,
                      std::string* error) {
    return bakeApvVolumeInternal(desc, bvh, constantColor, nullptr, result, error);
}

bool bakeApvVolume(const ApvVolumeDesc& desc, const ApvBvh& bvh,
                   const ApvBakeLighting& lighting, ApvBakeResult& result,
                   std::string* error) {
    return bakeApvVolumeInternal(desc, bvh, Vec3(0.5f, 0.5f, 0.5f), &lighting, result,
                                 error);
}

} // namespace hbg::ecs_lighting

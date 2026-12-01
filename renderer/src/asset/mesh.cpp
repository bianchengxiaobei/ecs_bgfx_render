#include "asset/mesh.h"

#include "mikktspace.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <numeric>

namespace hbg::asset {
namespace {

Vec3 subtract(const Vec3& lhs, const Vec3& rhs) {
    return Vec3(lhs.x - rhs.x, lhs.y - rhs.y, lhs.z - rhs.z);
}

Vec3 crossProduct(const Vec3& lhs, const Vec3& rhs) {
    return Vec3(lhs.y * rhs.z - lhs.z * rhs.y, lhs.z * rhs.x - lhs.x * rhs.z,
                lhs.x * rhs.y - lhs.y * rhs.x);
}

void normalize(Vec3& value) {
    const float length = std::sqrt(value.x * value.x + value.y * value.y + value.z * value.z);
    if (length > 1.0e-8f) {
        value.x /= length;
        value.y /= length;
        value.z /= length;
    }
}

struct MikkUserData {
    Mesh* mesh = nullptr;
};

int mikkGetNumFaces(const SMikkTSpaceContext* context) {
    const auto* userData = static_cast<const MikkUserData*>(context->m_pUserData);
    return static_cast<int>(userData->mesh->indices.size() / 3);
}

int mikkGetNumVerticesOfFace(const SMikkTSpaceContext*, int) { return 3; }

void mikkGetPosition(const SMikkTSpaceContext* context, float out[3], int face, int vertex) {
    const auto* userData = static_cast<const MikkUserData*>(context->m_pUserData);
    const MeshVertex& meshVertex =
        userData->mesh->vertices[userData->mesh->indices[static_cast<std::size_t>(face * 3 + vertex)]];
    out[0] = meshVertex.position.x;
    out[1] = meshVertex.position.y;
    out[2] = meshVertex.position.z;
}

void mikkGetNormal(const SMikkTSpaceContext* context, float out[3], int face, int vertex) {
    const auto* userData = static_cast<const MikkUserData*>(context->m_pUserData);
    const MeshVertex& meshVertex =
        userData->mesh->vertices[userData->mesh->indices[static_cast<std::size_t>(face * 3 + vertex)]];
    out[0] = meshVertex.normal.x;
    out[1] = meshVertex.normal.y;
    out[2] = meshVertex.normal.z;
}

void mikkGetTexCoord(const SMikkTSpaceContext* context, float out[2], int face, int vertex) {
    const auto* userData = static_cast<const MikkUserData*>(context->m_pUserData);
    const MeshVertex& meshVertex =
        userData->mesh->vertices[userData->mesh->indices[static_cast<std::size_t>(face * 3 + vertex)]];
    out[0] = meshVertex.texcoord0.x;
    out[1] = meshVertex.texcoord0.y;
}

void mikkSetTSpaceBasic(const SMikkTSpaceContext* context, const float tangent[3], float sign, int face, int vertex) {
    auto* userData = static_cast<MikkUserData*>(context->m_pUserData);
    MeshVertex& meshVertex =
        userData->mesh->vertices[userData->mesh->indices[static_cast<std::size_t>(face * 3 + vertex)]];
    meshVertex.tangent = Vec4(tangent[0], tangent[1], tangent[2], sign);
}

} // namespace

void Mesh::recomputeBounds() {
    bounds = {};
    for (const MeshVertex& vertex : vertices) {
        bounds.expand(vertex.position);
    }
}

void Mesh::generateNormals() {
    if (hasNormals || vertices.empty() || indices.size() < 3) {
        return;
    }

    for (std::size_t index = 0; index + 2 < indices.size(); index += 3) {
        MeshVertex& a = vertices[indices[index + 0]];
        MeshVertex& b = vertices[indices[index + 1]];
        MeshVertex& c = vertices[indices[index + 2]];

        const Vec3 normal =
            crossProduct(subtract(b.position, a.position), subtract(c.position, a.position));
        const float length = std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
        if (length <= 1.0e-8f) {
            continue;
        }

        const Vec3 weighted(normal.x / length, normal.y / length, normal.z / length);
        for (MeshVertex* vertex : {&a, &b, &c}) {
            vertex->normal.x += weighted.x;
            vertex->normal.y += weighted.y;
            vertex->normal.z += weighted.z;
        }
    }

    for (MeshVertex& vertex : vertices) {
        normalize(vertex.normal);
        if (vertex.normal.x == 0.0f && vertex.normal.y == 0.0f && vertex.normal.z == 0.0f) {
            vertex.normal = Vec3(0.0f, 0.0f, 1.0f);
        }
    }
    hasNormals = true;
}

void Mesh::generateTangents() {
    if (hasTangents || !hasUv0 || indices.size() < 3) {
        return;
    }
    if (!hasNormals) {
        generateNormals();
    }

    MikkUserData userData{this};
    SMikkTSpaceInterface interface{};
    interface.m_getNumFaces = mikkGetNumFaces;
    interface.m_getNumVerticesOfFace = mikkGetNumVerticesOfFace;
    interface.m_getPosition = mikkGetPosition;
    interface.m_getNormal = mikkGetNormal;
    interface.m_getTexCoord = mikkGetTexCoord;
    interface.m_setTSpaceBasic = mikkSetTSpaceBasic;

    SMikkTSpaceContext context{};
    context.m_pInterface = &interface;
    context.m_pUserData = &userData;

    hasTangents = genTangSpaceDefault(&context) != 0;
}

void Mesh::generateLightmapUVs() {
    if (hasUv1 || vertices.empty()) {
        return;
    }

    const auto component = [](const Vec3& value, const int axis) {
        return axis == 0 ? value.x : (axis == 1 ? value.y : value.z);
    };
    const std::size_t oldVertexCount = vertices.size();
    bool streamsCompatible =
        (boneWeights.empty() || boneWeights.size() == oldVertexCount) &&
        (skinInfluenceRanges.empty() || skinInfluenceRanges.size() == oldVertexCount);
    for (const MorphTarget& target : morphTargets) {
        streamsCompatible =
            streamsCompatible &&
            (target.positionDeltas.empty() ||
             target.positionDeltas.size() == oldVertexCount) &&
            (target.normalDeltas.empty() || target.normalDeltas.size() == oldVertexCount) &&
            (target.tangentDeltas.empty() ||
             target.tangentDeltas.size() == oldVertexCount);
    }
    const bool canUnwrap =
        streamsCompatible && indices.size() >= 9 && indices.size() % 3 == 0;
    if (canUnwrap) {
        struct Face {
            std::uint32_t indices[3];
            int axisU;
            int axisV;
            float minU;
            float maxU;
            float minV;
            float maxV;
            float width;
            float height;
        };

        const std::size_t faceCount = indices.size() / 3;
        constexpr float padding = 0.01f;
        std::vector<Face> faces;
        faces.reserve(faceCount);
        float maxFaceWidth = 0.0f;
        float maxFaceHeight = 0.0f;
        for (std::size_t face = 0; face < faceCount; ++face) {
            Face projected{};
            for (int index = 0; index < 3; ++index) {
                projected.indices[index] = indices[face * 3 + static_cast<std::size_t>(index)];
            }
            const MeshVertex& a = vertices[projected.indices[0]];
            const MeshVertex& b = vertices[projected.indices[1]];
            const MeshVertex& c = vertices[projected.indices[2]];
            const Vec3 normal = crossProduct(subtract(b.position, a.position),
                                             subtract(c.position, a.position));
            projected.axisU = 0;
            projected.axisV = 1;
            if (std::abs(normal.x) >= std::abs(normal.y) &&
                std::abs(normal.x) >= std::abs(normal.z)) {
                projected.axisU = 1;
                projected.axisV = 2;
            } else if (std::abs(normal.y) >= std::abs(normal.z)) {
                projected.axisU = 0;
                projected.axisV = 2;
            }
            projected.minU = std::min({component(a.position, projected.axisU),
                                       component(b.position, projected.axisU),
                                       component(c.position, projected.axisU)});
            projected.maxU = std::max({component(a.position, projected.axisU),
                                       component(b.position, projected.axisU),
                                       component(c.position, projected.axisU)});
            projected.minV = std::min({component(a.position, projected.axisV),
                                       component(b.position, projected.axisV),
                                       component(c.position, projected.axisV)});
            projected.maxV = std::max({component(a.position, projected.axisV),
                                       component(b.position, projected.axisV),
                                       component(c.position, projected.axisV)});
            projected.width = projected.maxU - projected.minU;
            projected.height = projected.maxV - projected.minV;
            maxFaceWidth = std::max(maxFaceWidth, projected.width);
            maxFaceHeight = std::max(maxFaceHeight, projected.height);
            faces.push_back(projected);
        }

        std::vector<std::size_t> packOrder(faces.size());
        std::iota(packOrder.begin(), packOrder.end(), std::size_t{0});
        std::sort(packOrder.begin(), packOrder.end(), [&](const std::size_t lhs,
                                                          const std::size_t rhs) {
            return faces[lhs].height > faces[rhs].height;
        });
        const auto tryPack = [&](const float scale, std::vector<Vec2>& origins) {
            origins.assign(faces.size(), Vec2(padding, padding));
            float cursorX = padding;
            float cursorY = padding;
            float rowHeight = 0.0f;
            for (const std::size_t faceIndex : packOrder) {
                const float width = faces[faceIndex].width * scale;
                const float height = faces[faceIndex].height * scale;
                if (width > 1.0f - padding * 2.0f || height > 1.0f - padding * 2.0f) {
                    return false;
                }
                if (cursorX + width > 1.0f - padding && cursorX > padding) {
                    cursorX = padding;
                    cursorY += rowHeight + padding;
                    rowHeight = 0.0f;
                }
                if (cursorY + height > 1.0f - padding) {
                    return false;
                }
                origins[faceIndex] = Vec2(cursorX, cursorY);
                cursorX += width + padding;
                rowHeight = std::max(rowHeight, height);
            }
            return true;
        };

        float faceScale = 0.0f;
        std::vector<Vec2> faceOrigins;
        float high = 1.0f;
        if (maxFaceWidth > 1.0e-8f) {
            high = std::min(high, (1.0f - padding * 2.0f) / maxFaceWidth);
        }
        if (maxFaceHeight > 1.0e-8f) {
            high = std::min(high, (1.0f - padding * 2.0f) / maxFaceHeight);
        }
        float low = 0.0f;
        for (int iteration = 0; iteration < 24; ++iteration) {
            const float mid = (low + high) * 0.5f;
            std::vector<Vec2> candidate;
            if (tryPack(mid, candidate)) {
                low = mid;
                faceOrigins = std::move(candidate);
            } else {
                high = mid;
            }
        }
        faceScale = low;
        if (faceOrigins.empty()) {
            tryPack(faceScale, faceOrigins);
        }
        std::vector<std::uint32_t> sourceIndices;
        std::vector<MeshVertex> unwrapped;
        std::vector<std::uint32_t> unwrappedIndices;
        sourceIndices.reserve(faceCount * 3);
        unwrapped.reserve(faceCount * 3);
        unwrappedIndices.reserve(indices.size());
        for (std::size_t faceIndex = 0; faceIndex < faces.size(); ++faceIndex) {
            const Face& face = faces[faceIndex];
            const Vec2 origin = faceOrigins[faceIndex];
            const auto mapUV = [&](const Vec3& position) {
                return Vec2(origin.x + (component(position, face.axisU) - face.minU) * faceScale,
                            origin.y + (component(position, face.axisV) - face.minV) * faceScale);
            };

            for (const std::uint32_t sourceIndex : face.indices) {
                MeshVertex vertex = vertices[sourceIndex];
                vertex.texcoord1 = mapUV(vertex.position);
                unwrapped.push_back(vertex);
                sourceIndices.push_back(sourceIndex);
                unwrappedIndices.push_back(static_cast<std::uint32_t>(unwrapped.size() - 1));
            }
        }

        if (!boneWeights.empty()) {
            std::vector<BoneWeight> duplicated;
            duplicated.reserve(unwrapped.size());
            for (const std::uint32_t sourceIndex : sourceIndices) {
                duplicated.push_back(boneWeights[sourceIndex]);
            }
            boneWeights = std::move(duplicated);
        }
        if (!skinInfluenceRanges.empty()) {
            const std::vector<SkinInfluenceRange> sourceRanges = skinInfluenceRanges;
            const std::vector<SkinInfluence> sourceInfluences = skinInfluences;
            std::vector<SkinInfluenceRange> duplicatedRanges;
            std::vector<SkinInfluence> duplicatedInfluences;
            duplicatedRanges.reserve(unwrapped.size());
            duplicatedInfluences.reserve(sourceInfluences.size());
            for (const std::uint32_t sourceIndex : sourceIndices) {
                const SkinInfluenceRange& range = sourceRanges[sourceIndex];
                const std::uint32_t first =
                    static_cast<std::uint32_t>(duplicatedInfluences.size());
                const std::size_t begin =
                    std::min<std::size_t>(range.first, sourceInfluences.size());
                const std::size_t end =
                    std::min<std::size_t>(begin + range.count, sourceInfluences.size());
                duplicatedInfluences.insert(duplicatedInfluences.end(),
                                            sourceInfluences.begin() +
                                                static_cast<std::ptrdiff_t>(begin),
                                            sourceInfluences.begin() +
                                                static_cast<std::ptrdiff_t>(end));
                duplicatedRanges.push_back(
                    SkinInfluenceRange{first,
                                       static_cast<std::uint32_t>(end - begin)});
            }
            skinInfluenceRanges = std::move(duplicatedRanges);
            skinInfluences = std::move(duplicatedInfluences);
        }
        for (MorphTarget& target : morphTargets) {
            const auto duplicate = [&](std::vector<Vec3>& values) {
                if (values.empty()) {
                    return;
                }
                std::vector<Vec3> duplicated;
                duplicated.reserve(unwrapped.size());
                for (const std::uint32_t sourceIndex : sourceIndices) {
                    duplicated.push_back(values[sourceIndex]);
                }
                values = std::move(duplicated);
            };
            duplicate(target.positionDeltas);
            duplicate(target.normalDeltas);
            duplicate(target.tangentDeltas);
        }

        vertices = std::move(unwrapped);
        indices = std::move(unwrappedIndices);
        hasUv1 = true;
        return;
    }

    const Vec3 extents(bounds.max.x - bounds.min.x, bounds.max.y - bounds.min.y,
                       bounds.max.z - bounds.min.z);
    std::array<int, 3> axes{0, 1, 2};
    std::sort(axes.begin(), axes.end(), [&](const int lhs, const int rhs) {
        return component(extents, lhs) > component(extents, rhs);
    });
    const int axisU = axes[0];
    const int axisV = axes[1];
    const float minU = component(bounds.min, axisU);
    const float minV = component(bounds.min, axisV);
    const float rangeU = component(extents, axisU);
    const float rangeV = component(extents, axisV);
    const float scaleU = rangeU > 1.0e-8f ? 1.0f / rangeU : 0.0f;
    const float scaleV = rangeV > 1.0e-8f ? 1.0f / rangeV : 0.0f;

    for (MeshVertex& vertex : vertices) {
        vertex.texcoord1 =
            Vec2(rangeU > 1.0e-8f ? (component(vertex.position, axisU) - minU) * scaleU : 0.5f,
                 rangeV > 1.0e-8f ? (component(vertex.position, axisV) - minV) * scaleV : 0.5f);
    }
    hasUv1 = true;
}

} // namespace hbg::asset

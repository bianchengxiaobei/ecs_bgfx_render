#include "ecs_asset/apv_bake_input.h"

#include "ecs_asset/instance_blob.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hbg::ecs_asset {
namespace {

using PositionKey = std::array<std::int64_t, 3>;

bool setError(std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
    return false;
}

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

PositionKey positionKey(const Vec3& position, const float epsilon) {
    return PositionKey{quantize(position.x, epsilon), quantize(position.y, epsilon),
                       quantize(position.z, epsilon)};
}

std::array<std::int64_t, 6> edgeKey(const PositionKey& lhs, const PositionKey& rhs) {
    const PositionKey& first = lhs < rhs ? lhs : rhs;
    const PositionKey& second = lhs < rhs ? rhs : lhs;
    return {first[0], first[1], first[2], second[0], second[1], second[2]};
}

bool meshTriangleIndices(const asset::Mesh& mesh, std::size_t& triangleCount) {
    if (mesh.indices.size() >= 3) {
        triangleCount = mesh.indices.size() / 3u;
        return true;
    }
    if (mesh.vertices.size() >= 3) {
        triangleCount = mesh.vertices.size() / 3u;
        return true;
    }
    return false;
}

void applyApvMaterial(ecs_lighting::ApvBakeTriangle& triangle,
                      const asset::Material* material) {
    if (material == nullptr) {
        return;
    }
    triangle.albedo = Vec3(std::clamp(material->baseColorFactor.x, 0.0f, 1.0f),
                           std::clamp(material->baseColorFactor.y, 0.0f, 1.0f),
                           std::clamp(material->baseColorFactor.z, 0.0f, 1.0f));
    const float emissiveStrength = std::max(material->emissiveStrength, 0.0f);
    triangle.emissive = Vec3(std::max(material->emissiveFactor.x, 0.0f) * emissiveStrength,
                             std::max(material->emissiveFactor.y, 0.0f) * emissiveStrength,
                             std::max(material->emissiveFactor.z, 0.0f) * emissiveStrength);
}

std::vector<const asset::Material*> collectTriangleMaterials(
    const asset::Mesh& mesh, const std::size_t triangleCount,
    const asset::Material* material, const std::vector<asset::Material>* meshMaterials) {
    if (material != nullptr) {
        return std::vector<const asset::Material*>(triangleCount, material);
    }
    if (meshMaterials == nullptr || mesh.submeshes.empty()) {
        return {};
    }
    std::vector<const asset::Material*> result(triangleCount, nullptr);
    for (const asset::SubMesh& submesh : mesh.submeshes) {
        if (submesh.materialIndex >= meshMaterials->size()) {
            continue;
        }
        const std::size_t first = static_cast<std::size_t>(submesh.indexOffset) / 3u;
        const std::size_t end = (static_cast<std::size_t>(submesh.indexOffset) +
                                 static_cast<std::size_t>(submesh.indexCount)) /
                                3u;
        for (std::size_t triangle = first;
             triangle < std::min(end, triangleCount); ++triangle) {
            result[triangle] = &(*meshMaterials)[submesh.materialIndex];
        }
    }
    return result;
}

} // namespace

bool isApvMeshClosed(const asset::Mesh& mesh) {
    std::size_t triangleCount = 0;
    if (!meshTriangleIndices(mesh, triangleCount) || triangleCount == 0) {
        return false;
    }

    const Bounds bounds = mesh.bounds.valid() ? mesh.bounds : Bounds{};
    Bounds computed{};
    if (!bounds.valid()) {
        for (const asset::MeshVertex& vertex : mesh.vertices) {
            computed.expand(vertex.position);
        }
    } else {
        computed = bounds;
    }
    if (!computed.valid()) {
        return false;
    }
    const Vec3 extent = computed.extents();
    const float epsilon = std::max(
        1.0e-4f, std::max(extent.x, std::max(extent.y, extent.z)) * 1.0e-4f);

    std::map<std::array<std::int64_t, 6>, std::uint32_t> edgeCounts;
    const bool indexed = mesh.indices.size() >= 3u;
    const auto vertexIndex = [&mesh, indexed](const std::size_t triangle,
                                              const std::size_t corner) {
        if (indexed) {
            return static_cast<std::size_t>(mesh.indices[triangle * 3u + corner]);
        }
        return triangle * 3u + corner;
    };

    for (std::size_t triangle = 0; triangle < triangleCount; ++triangle) {
        const std::size_t i0 = vertexIndex(triangle, 0);
        const std::size_t i1 = vertexIndex(triangle, 1);
        const std::size_t i2 = vertexIndex(triangle, 2);
        if (i0 >= mesh.vertices.size() || i1 >= mesh.vertices.size() ||
            i2 >= mesh.vertices.size()) {
            return false;
        }
        const PositionKey p0 = positionKey(mesh.vertices[i0].position, epsilon);
        const PositionKey p1 = positionKey(mesh.vertices[i1].position, epsilon);
        const PositionKey p2 = positionKey(mesh.vertices[i2].position, epsilon);
        if (p0 == p1 || p1 == p2 || p2 == p0) {
            continue;
        }
        ++edgeCounts[edgeKey(p0, p1)];
        ++edgeCounts[edgeKey(p1, p2)];
        ++edgeCounts[edgeKey(p2, p0)];
    }

    if (edgeCounts.empty()) {
        return false;
    }
    return std::all_of(edgeCounts.begin(), edgeCounts.end(),
                       [](const auto& entry) { return entry.second == 2; });
}

std::vector<ecs_lighting::ApvBakeTriangle> makeApvMeshTriangles(
    const asset::Mesh& mesh, const Mat4& transform, const bool solid,
    const asset::Material* material, const std::vector<asset::Material>* meshMaterials) {
    std::vector<ecs_lighting::ApvBakeTriangle> triangles;
    std::size_t triangleCount = 0;
    if (!meshTriangleIndices(mesh, triangleCount)) {
        return triangles;
    }
    triangles.reserve(triangleCount);
    const std::vector<const asset::Material*> materials =
        collectTriangleMaterials(mesh, triangleCount, material, meshMaterials);
    const bool indexed = mesh.indices.size() >= 3u;
    const auto vertexIndex = [&mesh, indexed](const std::size_t triangle,
                                              const std::size_t corner) {
        if (indexed) {
            return static_cast<std::size_t>(mesh.indices[triangle * 3u + corner]);
        }
        return triangle * 3u + corner;
    };
    for (std::size_t triangle = 0; triangle < triangleCount; ++triangle) {
        const std::size_t i0 = vertexIndex(triangle, 0);
        const std::size_t i1 = vertexIndex(triangle, 1);
        const std::size_t i2 = vertexIndex(triangle, 2);
        if (i0 >= mesh.vertices.size() || i1 >= mesh.vertices.size() ||
            i2 >= mesh.vertices.size()) {
            continue;
        }
        ecs_lighting::ApvBakeTriangle result;
        result.a = transformPoint(transform, mesh.vertices[i0].position);
        result.b = transformPoint(transform, mesh.vertices[i1].position);
        result.c = transformPoint(transform, mesh.vertices[i2].position);
        result.solid = solid;
        if (!materials.empty() && materials[triangle] != nullptr) {
            applyApvMaterial(result, materials[triangle]);
        }
        triangles.push_back(result);
    }
    return triangles;
}

bool collectApvStaticGroupTriangles(
    const EcsSidecar& sidecar, const std::filesystem::path& sidecarPath,
    const std::vector<ApvStaticMeshSource>& meshes,
    std::vector<ecs_lighting::ApvBakeTriangle>& triangles,
    ApvSceneGeometryStats* stats, std::vector<std::string>* warnings,
    std::string* error,
    const std::unordered_map<std::string, const asset::Material*>* materialSources) {
    if (stats != nullptr) {
        *stats = {};
    }
    if (warnings != nullptr) {
        warnings->clear();
    }
    triangles.clear();

    std::unordered_map<std::string, std::size_t> meshByName;
    meshByName.reserve(meshes.size());
    for (std::size_t index = 0; index < meshes.size(); ++index) {
        const ApvStaticMeshSource& source = meshes[index];
        if (source.name.empty() || source.mesh == nullptr) {
            continue;
        }
        if (!meshByName.emplace(source.name, index).second && warnings != nullptr) {
            warnings->push_back("duplicate mesh name for APV bake: " + source.name);
        }
    }

    const std::filesystem::path baseDirectory = sidecarPath.parent_path();
    for (const InstanceGroup& group : sidecar.instanceGroups) {
        if (!group.isStatic) {
            if (stats != nullptr) {
                ++stats->skippedDynamicGroups;
            }
            continue;
        }
        const auto meshIt = meshByName.find(group.mesh);
        if (meshIt == meshByName.end()) {
            return setError(error, "static instance group references an unknown mesh: " +
                                       group.mesh);
        }
        const ApvStaticMeshSource& source = meshes[meshIt->second];
        const asset::Mesh& mesh = *source.mesh;
        if (mesh.hasSkin || mesh.hasMorphTargets()) {
            if (stats != nullptr) {
                ++stats->skippedSkinnedGroups;
            }
            if (warnings != nullptr) {
                warnings->push_back("skipping skinned or morphed mesh for APV bake: " +
                                    group.mesh);
            }
            continue;
        }

        const asset::Material* material = nullptr;
        if (!group.material.empty() && materialSources != nullptr) {
            const auto materialIt = materialSources->find(group.material);
            if (materialIt != materialSources->end()) {
                material = materialIt->second;
            } else if (warnings != nullptr) {
                warnings->push_back("unknown material for APV bake: " + group.material);
            }
        }

        const std::filesystem::path transformsPath =
            group.transforms.is_absolute() ? group.transforms
                                           : baseDirectory / group.transforms;
        InstanceBlob blob;
        if (!loadInstanceBlob(transformsPath, blob, error)) {
            return false;
        }
        if (blob.count == 0 || blob.transforms.size() != blob.count) {
            return setError(error, "instance blob has no transforms for group: " +
                                       group.name);
        }

        for (const Mat4& transform : blob.transforms) {
            std::vector<ecs_lighting::ApvBakeTriangle> groupTriangles =
                makeApvMeshTriangles(mesh, transform, source.solid, material);
            triangles.insert(triangles.end(), groupTriangles.begin(),
                             groupTriangles.end());
        }
        if (stats != nullptr) {
            ++stats->staticGroups;
            stats->instances += blob.count;
            stats->triangles = triangles.size();
            if (triangles.empty()) {
                ++stats->skippedInvalidMeshes;
            }
        }
    }
    return true;
}

} // namespace hbg::ecs_asset

#pragma once

#include "asset/material.h"
#include "asset/mesh.h"
#include "ecs_asset/sidecar.h"
#include "ecs_lighting/apv_bake.h"

#include <cstddef>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace hbg::ecs_asset {

struct ApvStaticMeshSource {
    std::string name;
    const asset::Mesh* mesh = nullptr;
    bool solid = true;
};

struct ApvSceneGeometryStats {
    std::size_t staticGroups = 0;
    std::size_t instances = 0;
    std::size_t triangles = 0;
    std::size_t skippedDynamicGroups = 0;
    std::size_t skippedSkinnedGroups = 0;
    std::size_t skippedInvalidMeshes = 0;
};

bool isApvMeshClosed(const asset::Mesh& mesh);

std::vector<ecs_lighting::ApvBakeTriangle> makeApvMeshTriangles(
    const asset::Mesh& mesh, const Mat4& transform, bool solid,
    const asset::Material* material = nullptr,
    const std::vector<asset::Material>* meshMaterials = nullptr);

bool collectApvStaticGroupTriangles(
    const EcsSidecar& sidecar, const std::filesystem::path& sidecarPath,
    const std::vector<ApvStaticMeshSource>& meshes,
    std::vector<ecs_lighting::ApvBakeTriangle>& triangles,
    ApvSceneGeometryStats* stats = nullptr,
    std::vector<std::string>* warnings = nullptr, std::string* error = nullptr,
    const std::unordered_map<std::string, const asset::Material*>* materials = nullptr);

} // namespace hbg::ecs_asset

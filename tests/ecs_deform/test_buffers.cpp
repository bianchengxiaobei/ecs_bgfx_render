#include "ecs_deform/buffers.h"
#include "render/deformation/deformation_buffers.h"
#include "render/deformation/deformation_dispatch.h"

#include <doctest/doctest.h>

using namespace hbg;
using namespace hbg::ecs_deform;

namespace {

asset::Mesh makeMesh(const std::uint32_t vertexCount) {
    asset::Mesh mesh;
    mesh.name = "deform-test";
    mesh.vertices.resize(vertexCount);
    for (std::uint32_t index = 0; index < vertexCount; ++index) {
        mesh.vertices[index].position = Vec3(static_cast<float>(index), 1.0f, 2.0f);
        mesh.vertices[index].normal = Vec3(0.0f, 0.0f, 1.0f);
        mesh.vertices[index].tangent = Vec4(1.0f, 0.0f, 0.0f, 1.0f);
        mesh.vertices[index].texcoord0 = Vec2(static_cast<float>(index), 0.5f);
        mesh.vertices[index].skinJoints = Vec4(0.0f, 0.0f, 0.0f, 0.0f);
        mesh.vertices[index].skinWeights = Vec4(1.0f, 0.0f, 0.0f, 0.0f);
    }
    return mesh;
}

asset::Skin makeSkin(const std::uint32_t boneCount, const float translation) {
    asset::Skin skin;
    skin.boneCount = boneCount;
    skin.matrices.resize(boneCount);
    for (std::uint32_t index = 0; index < boneCount; ++index) {
        skin.matrices[index] = Mat4::identity();
        skin.matrices[index][12] = translation + static_cast<float>(index);
    }
    skin.inverseBindMatrices.resize(boneCount, Mat4::identity());
    skin.jointWorld.resize(boneCount, Mat4::identity());
    return skin;
}

} // namespace

TEST_CASE("DeformationLayout reserves index zero and packs instances") {
    DeformationLayout layout;
    layout.reset();
    CHECK(layout.deformedVertexCount() == kDeformBufferStartIndex);
    CHECK(layout.skinMatrixCount() == kDeformBufferStartIndex);
    CHECK(layout.instanceCount() == 0);

    const DeformationAllocation first = layout.allocate(3, 2);
    REQUIRE(first.valid());
    CHECK(first.deformedVertexOffset == 1);
    CHECK(first.sourceVertexOffset == 1);
    CHECK(first.skinMatrixOffset == 1);
    CHECK(first.vertexCount == 3);
    CHECK(first.boneCount == 2);
    CHECK(first.instanceIndex == 0);
    CHECK(layout.deformedVertexCount() == 4);
    CHECK(layout.sourceVertexCount() == 4);
    CHECK(layout.skinMatrixCount() == 3);
    CHECK(layout.instanceCount() == 1);

    const DeformationAllocation second = layout.allocate(2, 4);
    REQUIRE(second.valid());
    CHECK(second.deformedVertexOffset == 4);
    CHECK(second.sourceVertexOffset == 4);
    CHECK(second.skinMatrixOffset == 3);
    CHECK(second.instanceIndex == 1);
    CHECK(layout.deformedVertexCount() == 6);
    CHECK(layout.sourceVertexCount() == 6);
    CHECK(layout.skinMatrixCount() == 7);
}

TEST_CASE("DeformationLayout reset reuses the reserved start indices") {
    DeformationLayout layout;
    layout.reset();
    REQUIRE(layout.allocate(8, 3).valid());
    CHECK(layout.deformedVertexCount() == 9);
    CHECK(layout.skinMatrixCount() == 4);

    layout.reset();
    CHECK(layout.deformedVertexCount() == kDeformBufferStartIndex);
    CHECK(layout.sourceVertexCount() == kDeformBufferStartIndex);
    CHECK(layout.skinMatrixCount() == kDeformBufferStartIndex);
    CHECK(layout.instanceCount() == 0);
    const DeformationAllocation reused = layout.allocate(2, 1);
    REQUIRE(reused.valid());
    CHECK(reused.deformedVertexOffset == kDeformBufferStartIndex);
    CHECK(reused.sourceVertexOffset == kDeformBufferStartIndex);
    CHECK(reused.skinMatrixOffset == kDeformBufferStartIndex);
    CHECK(reused.instanceIndex == 0);
}

TEST_CASE("DeformationLayout rejects empty and overflowing allocations") {
    DeformationLayout layout;
    layout.reset();
    CHECK(!layout.allocate(0, 1).valid());
    CHECK(!layout.allocate(1, 0).valid());
    CHECK(layout.instanceCount() == 0);
    CHECK(!layout.allocate(UINT32_MAX, 1).valid());
    CHECK(layout.deformedVertexCount() == kDeformBufferStartIndex);
    CHECK(layout.skinMatrixCount() == kDeformBufferStartIndex);
}

TEST_CASE("Deformation selects and packs dense skin influences") {
    asset::Mesh oneBone = makeMesh(2);
    oneBone.boneWeights.resize(oneBone.vertices.size());
    for (std::size_t index = 0; index < oneBone.vertices.size(); ++index) {
        oneBone.boneWeights[index].weights = Vec4(0.0f, 1.0f, 0.0f, 0.0f);
        oneBone.boneWeights[index].joints = {0, 1, 0, 0};
        oneBone.vertices[index].skinWeights = Vec4(0.0f, 1.0f, 0.0f, 0.0f);
        oneBone.vertices[index].skinJoints = Vec4(0.0f, 1.0f, 0.0f, 0.0f);
    }
    CHECK(maxSkinInfluences(oneBone) == 1);

    DeformationFrame frame;
    frame.beginFrame();
    const DeformationAllocation one = frame.push(oneBone, makeSkin(2, 0.0f));
    REQUIRE(one.valid());
    CHECK(one.influenceCount == 1);
    const asset::MeshVertex& oneSource = frame.sourceVertices()[one.sourceVertexOffset];
    CHECK(oneSource.skinWeights.x == 1.0f);
    CHECK(oneSource.skinWeights.y == 0.0f);
    CHECK(oneSource.skinJoints.x == 1.0f);
    CHECK(oneSource.skinJoints.y == 0.0f);

    asset::Mesh twoBones = makeMesh(2);
    twoBones.boneWeights.resize(twoBones.vertices.size());
    for (std::size_t index = 0; index < twoBones.vertices.size(); ++index) {
        twoBones.boneWeights[index].weights = Vec4(0.5f, 0.0f, 0.5f, 0.0f);
        twoBones.boneWeights[index].joints = {2, 0, 4, 0};
        twoBones.vertices[index].skinWeights = Vec4(0.5f, 0.0f, 0.5f, 0.0f);
        twoBones.vertices[index].skinJoints = Vec4(2.0f, 0.0f, 4.0f, 0.0f);
    }
    CHECK(maxSkinInfluences(twoBones) == 2);
    frame.beginFrame();
    const DeformationAllocation two = frame.push(twoBones, makeSkin(5, 0.0f));
    REQUIRE(two.valid());
    CHECK(two.influenceCount == 2);
    const asset::MeshVertex& twoSource = frame.sourceVertices()[two.sourceVertexOffset];
    CHECK(twoSource.skinWeights.x == doctest::Approx(0.5f));
    CHECK(twoSource.skinWeights.y == doctest::Approx(0.5f));
    CHECK(twoSource.skinWeights.z == 0.0f);
    CHECK(twoSource.skinJoints.x == 2.0f);
    CHECK(twoSource.skinJoints.y == 4.0f);

    asset::Mesh fourBones = makeMesh(1);
    fourBones.boneWeights.resize(1);
    fourBones.boneWeights.front().weights = Vec4(0.4f, 0.3f, 0.2f, 0.1f);
    fourBones.boneWeights.front().joints = {0, 1, 2, 3};
    fourBones.vertices.front().skinWeights = Vec4(0.4f, 0.3f, 0.2f, 0.1f);
    fourBones.vertices.front().skinJoints = Vec4(0.0f, 1.0f, 2.0f, 3.0f);
    CHECK(maxSkinInfluences(fourBones) == 4);

    asset::Mesh unweighted = makeMesh(1);
    unweighted.vertices.front().skinWeights = Vec4(0.0f, 0.0f, 0.0f, 0.0f);
    CHECK(maxSkinInfluences(unweighted) == 1);
}

TEST_CASE("Sparse skin data packs eight influences and shares ranges per mesh") {
    asset::Mesh mesh = makeMesh(1);
    asset::BoneWeight weight;
    weight.weights = Vec4(0.125f, 0.125f, 0.125f, 0.125f);
    weight.extraWeights = Vec4(0.125f, 0.125f, 0.125f, 0.125f);
    weight.joints = {0, 1, 2, 3};
    weight.extraJoints = {4, 5, 6, 7};
    mesh.boneWeights.push_back(weight);
    mesh.vertices.front().skinWeights = weight.weights;
    mesh.vertices.front().skinJoints = Vec4(0.0f, 1.0f, 2.0f, 3.0f);
    CHECK(maxSkinInfluences(mesh) == 8);

    const SparseSkinMeshData sparse = buildSparseSkinData(mesh);
    REQUIRE(sparse.ranges.size() == 1);
    REQUIRE(sparse.influences.size() == 8);
    CHECK(sparse.ranges[0].x == 0.0f);
    CHECK(sparse.ranges[0].y == 8.0f);
    CHECK(sparse.influences[0].x == doctest::Approx(0.125f));
    CHECK(sparse.influences[0].y == doctest::Approx(0.0f));
    CHECK(sparse.influences[7].x == doctest::Approx(0.125f));
    CHECK(sparse.influences[7].y == doctest::Approx(7.0f));

    const asset::Skin skin = makeSkin(8, 10.0f);
    DeformationFrame frame;
    frame.beginFrame();
    const DeformationAllocation first = frame.push(mesh, skin, 0, {}, true);
    REQUIRE(first.valid());
    CHECK(first.influenceCount == 8);
    CHECK(first.hasSparseSkin());
    CHECK(first.sparseRangeOffset == 0);
    CHECK(first.sparseInfluenceOffset == 1);
    CHECK(first.sparseInfluenceCount == 8);
    CHECK(frame.sparseSkin().size() == 9);
    CHECK(frame.sparseSkin()[0].x == 1.0f);
    CHECK(frame.sparseSkin()[0].y == 9.0f);
    CHECK(frame.sparseSkin()[1].x == doctest::Approx(0.125f));
    CHECK(frame.cpuDeformedVertices()[first.deformedVertexOffset].position.x ==
          doctest::Approx(13.5f));

    const DeformationAllocation second = frame.push(mesh, skin, 0, {}, true);
    REQUIRE(second.valid());
    CHECK(second.sourceVertexOffset == first.sourceVertexOffset);
    CHECK(second.sparseRangeOffset == first.sparseRangeOffset);
    CHECK(second.sparseInfluenceOffset == first.sparseInfluenceOffset);
    CHECK(second.sparseInfluenceCount == first.sparseInfluenceCount);
}

TEST_CASE("Sparse skin data supports more than eight influences") {
    asset::Mesh mesh = makeMesh(1);
    mesh.hasSkin = true;
    constexpr std::uint32_t kInfluenceCount = 12;
    mesh.skinInfluenceRanges.push_back(asset::SkinInfluenceRange{0, kInfluenceCount});
    for (std::uint32_t influence = 0; influence < kInfluenceCount; ++influence) {
        mesh.skinInfluences.push_back(
            asset::SkinInfluence{1.0f / static_cast<float>(kInfluenceCount), influence});
    }
    mesh.vertices.front().skinJoints = Vec4(0.0f, 1.0f, 2.0f, 3.0f);
    mesh.vertices.front().skinWeights = Vec4(0.25f, 0.25f, 0.25f, 0.25f);

    CHECK(mesh.hasVariableSkinInfluences());
    CHECK(maxSkinInfluences(mesh) == kInfluenceCount);
    const SparseSkinMeshData sparse = buildSparseSkinData(mesh);
    REQUIRE(sparse.ranges.size() == 1);
    REQUIRE(sparse.influences.size() == kInfluenceCount);
    CHECK(sparse.ranges[0].x == 0.0f);
    CHECK(sparse.ranges[0].y == 12.0f);
    CHECK(sparse.influences[11].y == doctest::Approx(11.0f));

    const asset::Skin skin = makeSkin(kInfluenceCount, 0.0f);
    DeformationFrame frame;
    frame.beginFrame();
    const DeformationAllocation allocation = frame.push(mesh, skin, 0, {}, true);
    REQUIRE(allocation.valid());
    CHECK(allocation.influenceCount == kInfluenceCount);
    CHECK(allocation.hasSparseSkin());
    CHECK(allocation.sparseInfluenceCount == kInfluenceCount);
    CHECK(frame.sparseSkin().size() == kInfluenceCount + 1);
    CHECK(frame.sparseSkin()[0].x == 1.0f);
    CHECK(frame.sparseSkin()[0].y == 13.0f);
    CHECK(frame.cpuDeformedVertices()[allocation.deformedVertexOffset].position.x ==
          doctest::Approx(5.5f));
}

TEST_CASE("CPU skinning fallback blends dense influences and writes motion positions") {
    asset::Mesh mesh = makeMesh(2);
    mesh.vertices[1].skinJoints = Vec4(1.0f, 0.0f, 0.0f, 0.0f);
    const asset::Skin skin = makeSkin(2, 10.0f);
    std::vector<asset::MeshVertex> deformed(4);
    std::vector<Vec3> positions(4);

    CHECK(skinMeshCpu(mesh, skin, 1, 2, {}, deformed, positions));
    CHECK(deformed[1].position.x == doctest::Approx(10.0f));
    CHECK(deformed[2].position.x == doctest::Approx(12.0f));
    CHECK(deformed[1].normal.z == doctest::Approx(1.0f));
    CHECK(deformed[1].tangent.x == doctest::Approx(1.0f));
    CHECK(deformed[1].skinWeights.x == 0.0f);
    CHECK(deformed[1].skinJoints.x == 0.0f);
    CHECK(positions[1].x == doctest::Approx(10.0f));
    CHECK(positions[2].x == doctest::Approx(12.0f));

    mesh.vertices[0].skinWeights = Vec4(0.5f, 0.0f, 0.5f, 0.0f);
    mesh.vertices[0].skinJoints = Vec4(0.0f, 0.0f, 1.0f, 0.0f);
    CHECK(skinMeshCpu(mesh, skin, 1, 2, {}, deformed, positions));
    CHECK(deformed[1].position.x == doctest::Approx(10.5f));

    mesh.vertices[0].skinWeights = Vec4(0.4f, 0.3f, 0.2f, 0.1f);
    mesh.vertices[0].skinJoints = Vec4(0.0f, 1.0f, 2.0f, 3.0f);
    const asset::Skin fourBoneSkin = makeSkin(4, 10.0f);
    CHECK(skinMeshCpu(mesh, fourBoneSkin, 1, 2, {}, deformed, positions));
    CHECK(deformed[1].position.x == doctest::Approx(11.0f));

    DeformationFrame frame;
    frame.beginFrame();
    const DeformationAllocation allocation = frame.push(mesh, fourBoneSkin, 0, {}, true);
    REQUIRE(allocation.valid());
    CHECK(allocation.cpuSkinning);
    REQUIRE(frame.cpuDeformedVertices().size() > allocation.deformedVertexOffset);
    CHECK(frame.cpuDeformedVertices()[allocation.deformedVertexOffset].position.x ==
          doctest::Approx(11.0f));
    CHECK(frame.cpuDeformedPositions()[allocation.deformedVertexOffset].x ==
          doctest::Approx(11.0f));
}

TEST_CASE("DeformationFrame computes optional deformed local bounds") {
    asset::Mesh mesh = makeMesh(2);
    const asset::Skin skin = makeSkin(2, 10.0f);
    DeformationFrame frame;
    frame.beginFrame();

    const DeformationAllocation bounds = frame.push(mesh, skin, 0, {}, false, true);
    REQUIRE(bounds.valid());
    CHECK(bounds.boundsValid);
    CHECK_FALSE(bounds.cpuSkinning);
    CHECK(bounds.localBounds.min.x == doctest::Approx(10.0f));
    CHECK(bounds.localBounds.min.y == doctest::Approx(1.0f));
    CHECK(bounds.localBounds.min.z == doctest::Approx(2.0f));
    CHECK(bounds.localBounds.max.x == doctest::Approx(11.0f));
    CHECK(bounds.localBounds.max.y == doctest::Approx(1.0f));
    CHECK(bounds.localBounds.max.z == doctest::Approx(2.0f));

    const DeformationAllocation noBounds = frame.push(mesh, skin, 0, {});
    REQUIRE(noBounds.valid());
    CHECK_FALSE(noBounds.boundsValid);

    asset::Mesh morph = makeMesh(2);
    asset::MorphTarget target;
    target.positionDeltas.assign(2, Vec3(0.35f, 0.0f, 0.0f));
    morph.morphTargets.push_back(target);
    morph.morphWeights = {1.0f};
    frame.beginFrame();
    const DeformationAllocation morphBounds =
        frame.push(morph, makeSkin(1, 0.0f), 0, {}, false, true);
    REQUIRE(morphBounds.valid());
    CHECK(morphBounds.boundsValid);
    CHECK(morphBounds.localBounds.min.x == doctest::Approx(0.35f));
    CHECK(morphBounds.localBounds.max.x == doctest::Approx(1.35f));
}

TEST_CASE("DeformationFrame shares source vertices across instances of one mesh") {
    asset::Mesh mesh = makeMesh(2);
    DeformationFrame frame;
    frame.beginFrame();

    const DeformationAllocation first = frame.push(mesh, makeSkin(1, 0.0f));
    const DeformationAllocation second = frame.push(mesh, makeSkin(1, 1.0f));
    REQUIRE(first.valid());
    REQUIRE(second.valid());
    CHECK(first.sourceVertexOffset == kDeformBufferStartIndex);
    CHECK(second.sourceVertexOffset == first.sourceVertexOffset);
    CHECK(first.deformedVertexOffset == kDeformBufferStartIndex);
    CHECK(second.deformedVertexOffset == 3);
    CHECK(frame.activeLayout().sourceVertexCount() == 3);
    CHECK(frame.sourceVertices().size() == 3);
}

TEST_CASE("DeformationBuffer copies mesh vertices and skin matrices") {
    const asset::Mesh mesh = makeMesh(2);
    const asset::Skin skin = makeSkin(2, 10.0f);

    DeformationLayout layout;
    layout.reset();
    const DeformationAllocation allocation = layout.allocate(2, 2);
    REQUIRE(allocation.valid());

    DeformationBuffer buffer;
    buffer.reset(layout);
    REQUIRE(buffer.copyMesh(mesh, allocation));
    REQUIRE(buffer.copySkin(skin, allocation));

    REQUIRE(buffer.vertices().size() == layout.deformedVertexCount());
    CHECK(buffer.vertices()[allocation.deformedVertexOffset].position.x == 0.0f);
    CHECK(buffer.vertices()[allocation.deformedVertexOffset + 1].position.x == 1.0f);
    REQUIRE(buffer.sourceVertices().size() == layout.sourceVertexCount());
    CHECK(buffer.sourceVertices()[allocation.sourceVertexOffset].texcoord0.x == 0.0f);
    CHECK(buffer.sourceVertices()[allocation.sourceVertexOffset + 1].texcoord0.x == 1.0f);
    CHECK(buffer.sourceVertices()[allocation.sourceVertexOffset].skinWeights.x == 1.0f);
    CHECK(buffer.skinMatrices()[allocation.skinMatrixOffset][12] == 10.0f);
    CHECK(buffer.skinMatrices()[allocation.skinMatrixOffset + 1][12] == 11.0f);
}

TEST_CASE("DeformationFrame keeps previous frame data across flip") {
    DeformationFrame frame;
    frame.beginFrame();
    const DeformationAllocation first = frame.push(makeMesh(2), makeSkin(1, 5.0f));
    REQUIRE(first.valid());
    CHECK(frame.activeIndex() == 0);
    CHECK(frame.activeLayout().instanceCount() == 1);
    CHECK(frame.previousLayout().instanceCount() == 0);
    CHECK(frame.activeBuffer().vertices()[first.deformedVertexOffset].position.x == 0.0f);

    frame.beginFrame();
    CHECK(frame.activeIndex() == 1);
    CHECK(frame.previousLayout().instanceCount() == 1);
    CHECK(frame.previousBuffer().vertices()[first.deformedVertexOffset].position.x == 0.0f);
    CHECK(frame.previousBuffer().skinMatrices()[first.skinMatrixOffset][12] == 5.0f);
    CHECK(frame.activeLayout().instanceCount() == 0);

    const DeformationAllocation second = frame.push(makeMesh(3), makeSkin(2, 7.0f));
    REQUIRE(second.valid());
    CHECK(second.deformedVertexOffset == 1);
    CHECK(second.skinMatrixOffset == 1);
    CHECK(frame.activeBuffer().vertices().size() == 4);
}

TEST_CASE("DeformationFrame rejects invalid skin") {
    DeformationFrame frame;
    frame.beginFrame();
    CHECK(!frame.push(makeMesh(2), asset::Skin{}).valid());
    CHECK(frame.activeLayout().instanceCount() == 0);
}

TEST_CASE("buildMorphData packs sparse targets and vertex ranges") {
    asset::Mesh mesh = makeMesh(2);
    mesh.morphTargets.resize(2);
    mesh.morphTargets[0].positionDeltas.resize(2);
    mesh.morphTargets[0].positionDeltas[1] = Vec3(1.0f, 2.0f, 3.0f);
    mesh.morphTargets[1].normalDeltas.resize(2);
    mesh.morphTargets[1].normalDeltas[0] = Vec3(0.0f, 1.0f, 0.0f);

    const MorphMeshData data = buildMorphData(mesh);
    CHECK(data.targetCount == 2);
    REQUIRE(data.ranges.size() == 2);
    CHECK(data.ranges[0].first == 0.0f);
    CHECK(data.ranges[0].last == 10.0f);
    CHECK(data.ranges[1].first == 10.0f);
    CHECK(data.ranges[1].last == 20.0f);
    REQUIRE(data.deltas.size() == 20);

    CHECK(data.deltas[0] == 1.0f);
    CHECK(data.deltas[1] == doctest::Approx(0.0f));
    CHECK(data.deltas[5] == doctest::Approx(1.0f));
    CHECK(data.deltas[10] == 0.0f);
    CHECK(data.deltas[11] == doctest::Approx(1.0f));
    CHECK(data.deltas[12] == doctest::Approx(2.0f));
    CHECK(data.deltas[13] == doctest::Approx(3.0f));

    asset::Mesh limited = makeMesh(1);
    limited.morphTargets.resize(asset::kMaxMorphTargets + 1);
    CHECK(buildMorphData(limited).targetCount == asset::kMaxMorphTargets);
}

TEST_CASE("buildMorphData keeps targets beyond the old eight-target limit") {
    asset::Mesh mesh = makeMesh(1);
    mesh.morphTargets.resize(9);
    mesh.morphTargets[8].positionDeltas.resize(1);
    mesh.morphTargets[8].positionDeltas[0] = Vec3(9.0f, 0.0f, 0.0f);

    const MorphMeshData data = buildMorphData(mesh);
    CHECK(data.targetCount == 9);
    REQUIRE(data.ranges.size() == 1);
    CHECK(data.ranges[0].first == 0.0f);
    CHECK(data.ranges[0].last == 10.0f);
    REQUIRE(data.deltas.size() == 10);
    CHECK(data.deltas[0] == 8.0f);
    CHECK(data.deltas[1] == doctest::Approx(9.0f));
}

TEST_CASE("DeformationFrame shares morph data and stores per-instance weights") {
    asset::Mesh mesh = makeMesh(2);
    mesh.morphTargets.resize(1);
    mesh.morphTargets[0].positionDeltas.resize(2);
    mesh.morphTargets[0].positionDeltas[0] = Vec3(1.0f, 0.0f, 0.0f);
    mesh.morphWeights = {0.25f};

    DeformationFrame frame;
    frame.beginFrame();
    const std::array<float, 1> firstWeights = {0.25f};
    const std::array<float, 1> secondWeights = {0.75f};
    const DeformationAllocation first =
        frame.push(mesh, makeSkin(1, 0.0f), 0, std::span<const float>(firstWeights));
    const DeformationAllocation second =
        frame.push(mesh, makeSkin(1, 0.0f), 0, std::span<const float>(secondWeights));
    REQUIRE(first.valid());
    REQUIRE(second.valid());
    REQUIRE(first.hasMorph());
    CHECK(second.hasMorph());
    CHECK(first.morphTargetCount == 1);
    CHECK(first.morphRangeOffset == second.morphRangeOffset);
    CHECK(first.morphDeltaOffset == second.morphDeltaOffset);
    CHECK(first.morphWeightOffset + kMorphWeightsPerInstance == second.morphWeightOffset);
    CHECK(frame.activeLayout().morphRangeCount() == 4);
    CHECK(frame.activeLayout().morphDeltaCount() == 10);
    CHECK(frame.activeLayout().morphWeightCount() == kMorphWeightsPerInstance * 2);
    REQUIRE(frame.morphWeights().size() == kMorphWeightsPerInstance * 2);
    CHECK(frame.morphWeights()[first.morphWeightOffset] == doctest::Approx(0.25f));
    CHECK(frame.morphWeights()[second.morphWeightOffset] == doctest::Approx(0.75f));
    CHECK(frame.morphWeights()[first.morphWeightOffset + 1] == doctest::Approx(0.0f));
    REQUIRE(frame.morphRanges().size() == 4);
    CHECK(frame.morphRanges()[first.morphRangeOffset].first == 0.0f);
    CHECK(frame.morphRanges()[first.morphRangeOffset].last == 10.0f);
    CHECK(frame.morphRanges()[first.morphRangeOffset + 1].first == 10.0f);
    CHECK(frame.morphRanges()[first.morphRangeOffset + 1].last == 10.0f);
    REQUIRE(frame.morphDeltas().size() == 10);
    CHECK(frame.morphDeltas()[0] == 0.0f);
    CHECK(frame.morphDeltas()[1] == doctest::Approx(1.0f));
}

TEST_CASE("Skinning dispatch covers all vertices and rejects overflow") {
    const render::SkinningDispatch single = render::makeSkinningDispatch(6, 1);
    REQUIRE(single.valid());
    CHECK(single.vertexCount == 6);
    CHECK(single.instanceCount == 1);
    CHECK(single.groups == 1);

    const render::SkinningDispatch batch = render::makeSkinningDispatch(64, 3);
    REQUIRE(batch.valid());
    CHECK(batch.groups == 3);

    CHECK(!render::makeSkinningDispatch(0, 1).valid());
    CHECK(!render::makeSkinningDispatch(UINT32_MAX, 2).valid());
}

TEST_CASE("Deformation GPU buffer capacity uses EG chunk hysteresis") {
    CHECK(render::DeformationBuffers::resizeCapacity(19, 0) == 2048);
    CHECK(render::DeformationBuffers::resizeCapacity(19, 2048) == 2048);
    CHECK(render::DeformationBuffers::resizeCapacity(4096, 2048) == 6144);
    CHECK(render::DeformationBuffers::resizeCapacity(2048, 2048) == 4096);
    CHECK(render::DeformationBuffers::resizeCapacity(0, 2048) == 2048);
    CHECK(render::DeformationBuffers::resizeCapacity(19, 6144) == 2048);
    CHECK(render::DeformationBuffers::resizeCapacity(19, 4096) == 2048);
    CHECK(render::DeformationBuffers::resizeCapacity(2050, 4096) == 4096);
}

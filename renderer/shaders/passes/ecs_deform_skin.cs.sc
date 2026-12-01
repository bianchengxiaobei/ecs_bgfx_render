#include "bgfx_compute.sh"

#ifndef SKIN_INFLUENCES
#define SKIN_INFLUENCES 4
#endif

#ifndef SKIN_SPARSE
#define SKIN_SPARSE 0
#endif

// Dense skinning for the ECS deformation path. The CPU uploads the
// bind-pose MeshVertex stream and the per-instance skin matrix palette. The
// output uses the same MeshVertex layout as the regular mesh stream, with
// skin weights cleared so the vertex shader applies an identity palette.
// The vertex stride is 26 floats, which is not a vec4 multiple; raw buffers
// keep addressing in floats on both HLSL and SPIR-V.
BUFFER_RAW_RO(s_sourceVertices, 0);
BUFFER_RAW_WO(s_deformedVertices, 1);
BUFFER_RAW_RO(s_skinMatrices, 2);
BUFFER_RAW_WO(s_deformedPositions, 3);
BUFFER_RAW_RO(s_morphRanges, 4);
BUFFER_RAW_RO(s_morphDeltas, 5);
BUFFER_RAW_RO(s_morphWeights, 6);
#if SKIN_SPARSE
BUFFER_RAW_RO(s_sparseSkin, 7);
#endif

uniform vec4 u_deformParams;   // x vertexCount, y boneCount, z instanceCount, w deformedVertexOffset
uniform vec4 u_deformOffsets;  // x skinMatrixOffset, y sourceVertexOffset
uniform vec4 u_morphParams;    // x morphRangeOffset, y morphWeightOffset, z useMorph, w unused

#define MESH_VERTEX_FLOATS 26u
#define MESH_POSITION 0u
#define MESH_NORMAL 3u
#define MESH_TANGENT 6u
#define MESH_JOINTS 18u
#define MESH_WEIGHTS 22u
#define MORPH_TARGETS 32u

vec4 loadColumn(uint matrixIndex, uint column)
{
    const uint base = matrixIndex * 16u + column * 4u;
    return vec4(rawLoadFloat(s_skinMatrices, base + 0u),
                rawLoadFloat(s_skinMatrices, base + 1u),
                rawLoadFloat(s_skinMatrices, base + 2u),
                rawLoadFloat(s_skinMatrices, base + 3u));
}

float sourceFloat(uint index)
{
    return rawLoadFloat(s_sourceVertices, index);
}

void storeFloat(uint index, float value)
{
    rawStoreFloat(s_deformedVertices, index, value);
}

void storePosition(uint index, vec3 position)
{
    rawStoreFloat(s_deformedPositions, index + 0u, position.x);
    rawStoreFloat(s_deformedPositions, index + 1u, position.y);
    rawStoreFloat(s_deformedPositions, index + 2u, position.z);
}

void applyMorph(inout vec3 position, inout vec3 normal, inout vec3 tangent,
                uint sharedVertex, uint weightBase, uint rangeOffset)
{
    const uint rangeBase = (rangeOffset + sharedVertex) * 2u;
    const uint first = uint(rawLoadFloat(s_morphRanges, rangeBase + 0u) + 0.5);
    const uint last = uint(rawLoadFloat(s_morphRanges, rangeBase + 1u) + 0.5);
    for (uint cursor = first; cursor + 9u <= last; cursor += 10u)
    {
        const uint target = uint(rawLoadFloat(s_morphDeltas, cursor + 0u) + 0.5);
        if (target >= MORPH_TARGETS)
        {
            continue;
        }
        const float weight = rawLoadFloat(s_morphWeights, weightBase + target);
        position += vec3(rawLoadFloat(s_morphDeltas, cursor + 1u),
                         rawLoadFloat(s_morphDeltas, cursor + 2u),
                         rawLoadFloat(s_morphDeltas, cursor + 3u)) * weight;
        normal += vec3(rawLoadFloat(s_morphDeltas, cursor + 4u),
                       rawLoadFloat(s_morphDeltas, cursor + 5u),
                       rawLoadFloat(s_morphDeltas, cursor + 6u)) * weight;
        tangent += vec3(rawLoadFloat(s_morphDeltas, cursor + 7u),
                        rawLoadFloat(s_morphDeltas, cursor + 8u),
                        rawLoadFloat(s_morphDeltas, cursor + 9u)) * weight;
    }
}

NUM_THREADS(64, 1, 1)

void main()
{
    const uint vertexCount = uint(u_deformParams.x + 0.5);
    const uint boneCount = uint(u_deformParams.y + 0.5);
    const uint instanceCount = uint(u_deformParams.z + 0.5);
    const uint deformedOffset = uint(u_deformParams.w + 0.5);
    const uint skinOffset = uint(u_deformOffsets.x + 0.5);
    const uint sourceOffset = uint(u_deformOffsets.y + 0.5);
    const uint sparseRangeOffset = uint(u_deformOffsets.z + 0.5);

    const uint id = gl_GlobalInvocationID.x;
    const uint total = vertexCount * instanceCount;
    if (id >= total || vertexCount == 0u || boneCount == 0u)
    {
        return;
    }

    const uint sharedVertex = id % vertexCount;
    const uint instance = id / vertexCount;
    const uint sourceBase = (sourceOffset + sharedVertex) * MESH_VERTEX_FLOATS;
    const uint outputBase = (deformedOffset + id) * MESH_VERTEX_FLOATS;
    const uint positionBase = (deformedOffset + id) * 3u;

    for (uint copyIndex = 0u; copyIndex < MESH_VERTEX_FLOATS; ++copyIndex)
    {
        storeFloat(outputBase + copyIndex, sourceFloat(sourceBase + copyIndex));
    }

    const vec4 position = vec4(sourceFloat(sourceBase + MESH_POSITION + 0u),
                               sourceFloat(sourceBase + MESH_POSITION + 1u),
                               sourceFloat(sourceBase + MESH_POSITION + 2u), 1.0);
    const vec4 normal = vec4(sourceFloat(sourceBase + MESH_NORMAL + 0u),
                             sourceFloat(sourceBase + MESH_NORMAL + 1u),
                             sourceFloat(sourceBase + MESH_NORMAL + 2u), 0.0);
    const vec4 tangent = vec4(sourceFloat(sourceBase + MESH_TANGENT + 0u),
                              sourceFloat(sourceBase + MESH_TANGENT + 1u),
                              sourceFloat(sourceBase + MESH_TANGENT + 2u), 0.0);
    const vec4 joints = vec4(sourceFloat(sourceBase + MESH_JOINTS + 0u),
                             sourceFloat(sourceBase + MESH_JOINTS + 1u),
                             sourceFloat(sourceBase + MESH_JOINTS + 2u),
                             sourceFloat(sourceBase + MESH_JOINTS + 3u));
    const vec4 weights = vec4(sourceFloat(sourceBase + MESH_WEIGHTS + 0u),
                              sourceFloat(sourceBase + MESH_WEIGHTS + 1u),
                              sourceFloat(sourceBase + MESH_WEIGHTS + 2u),
                              sourceFloat(sourceBase + MESH_WEIGHTS + 3u));

#if SKIN_SPARSE
    const uint rangeBase = (sparseRangeOffset + sharedVertex) * 2u;
    const uint firstInfluence = uint(rawLoadFloat(s_sparseSkin, rangeBase + 0u) + 0.5);
    const uint lastInfluence = uint(rawLoadFloat(s_sparseSkin, rangeBase + 1u) + 0.5);
    float weightSum = 0.0;
    for (uint cursor = firstInfluence; cursor < lastInfluence; ++cursor)
    {
        weightSum += rawLoadFloat(s_sparseSkin, cursor * 2u);
    }
#else
    const float weightSum = weights.x + weights.y + weights.z + weights.w;
#endif
    vec3 resultPosition = position.xyz;
    vec3 resultNormal = normal.xyz;
    vec3 resultTangent = tangent.xyz;
    if (weightSum > 0.0)
    {
        vec4 skinnedPosition = vec4(0.0, 0.0, 0.0, 0.0);
        vec4 skinnedNormal = vec4(0.0, 0.0, 0.0, 0.0);
        vec4 skinnedTangent = vec4(0.0, 0.0, 0.0, 0.0);
        const uint boneBase = skinOffset + instance * boneCount;

#if SKIN_SPARSE
        for (uint cursor = firstInfluence; cursor < lastInfluence; ++cursor)
        {
            const float weight = rawLoadFloat(s_sparseSkin, cursor * 2u);
            if (weight <= 0.0)
            {
                continue;
            }
            const uint joint = uint(rawLoadFloat(s_sparseSkin, cursor * 2u + 1u) + 0.5);
            const uint matrixIndex = boneBase + joint;
            const vec4 c0 = loadColumn(matrixIndex, 0u);
            const vec4 c1 = loadColumn(matrixIndex, 1u);
            const vec4 c2 = loadColumn(matrixIndex, 2u);
            const vec4 c3 = loadColumn(matrixIndex, 3u);
            skinnedPosition += (c0 * position.x + c1 * position.y + c2 * position.z + c3 * position.w) * weight;
            skinnedNormal += (c0 * normal.x + c1 * normal.y + c2 * normal.z) * weight;
            skinnedTangent += (c0 * tangent.x + c1 * tangent.y + c2 * tangent.z) * weight;
        }
#else
        const float weightsArray[4] = {weights.x, weights.y, weights.z, weights.w};
        const float jointsArray[4] = {joints.x, joints.y, joints.z, joints.w};
#if SKIN_INFLUENCES == 1
        // The CPU packs the single nonzero influence into slot 0.
        const float weight = weights.x;
        if (weight > 0.0)
        {
            const uint matrixIndex = boneBase + uint(joints.x + 0.5);
            const vec4 c0 = loadColumn(matrixIndex, 0u);
            const vec4 c1 = loadColumn(matrixIndex, 1u);
            const vec4 c2 = loadColumn(matrixIndex, 2u);
            const vec4 c3 = loadColumn(matrixIndex, 3u);
            skinnedPosition += (c0 * position.x + c1 * position.y + c2 * position.z + c3 * position.w) * weight;
            skinnedNormal += (c0 * normal.x + c1 * normal.y + c2 * normal.z) * weight;
            skinnedTangent += (c0 * tangent.x + c1 * tangent.y + c2 * tangent.z) * weight;
        }
#else
        for (uint influence = 0u; influence < SKIN_INFLUENCES; ++influence)
        {
            const float weight = weightsArray[influence];
            if (weight <= 0.0)
            {
                continue;
            }
            const uint matrixIndex = boneBase + uint(jointsArray[influence] + 0.5);
            const vec4 c0 = loadColumn(matrixIndex, 0u);
            const vec4 c1 = loadColumn(matrixIndex, 1u);
            const vec4 c2 = loadColumn(matrixIndex, 2u);
            const vec4 c3 = loadColumn(matrixIndex, 3u);
            skinnedPosition += (c0 * position.x + c1 * position.y + c2 * position.z + c3 * position.w) * weight;
            skinnedNormal += (c0 * normal.x + c1 * normal.y + c2 * normal.z) * weight;
            skinnedTangent += (c0 * tangent.x + c1 * tangent.y + c2 * tangent.z) * weight;
        }
#endif
#endif

        const float inverseWeightSum = 1.0 / weightSum;
        skinnedPosition *= inverseWeightSum;
        skinnedNormal *= inverseWeightSum;
        skinnedTangent *= inverseWeightSum;
        resultPosition = skinnedPosition.xyz;
        resultNormal = skinnedNormal.xyz;
        resultTangent = skinnedTangent.xyz;
    }

    const uint useMorph = uint(u_morphParams.z + 0.5);
    if (useMorph != 0u)
    {
        const uint rangeOffset = uint(u_morphParams.x + 0.5);
        const uint weightOffset = uint(u_morphParams.y + 0.5);
        const uint weightBase = weightOffset + instance * MORPH_TARGETS;
        applyMorph(resultPosition, resultNormal, resultTangent, sharedVertex, weightBase,
                   rangeOffset);
    }

    storeFloat(outputBase + MESH_POSITION + 0u, resultPosition.x);
    storeFloat(outputBase + MESH_POSITION + 1u, resultPosition.y);
    storeFloat(outputBase + MESH_POSITION + 2u, resultPosition.z);
    storeFloat(outputBase + MESH_NORMAL + 0u, resultNormal.x);
    storeFloat(outputBase + MESH_NORMAL + 1u, resultNormal.y);
    storeFloat(outputBase + MESH_NORMAL + 2u, resultNormal.z);
    storeFloat(outputBase + MESH_TANGENT + 0u, resultTangent.x);
    storeFloat(outputBase + MESH_TANGENT + 1u, resultTangent.y);
    storeFloat(outputBase + MESH_TANGENT + 2u, resultTangent.z);
    storeFloat(outputBase + MESH_JOINTS + 0u, 0.0);
    storeFloat(outputBase + MESH_JOINTS + 1u, 0.0);
    storeFloat(outputBase + MESH_JOINTS + 2u, 0.0);
    storeFloat(outputBase + MESH_JOINTS + 3u, 0.0);
    storeFloat(outputBase + MESH_WEIGHTS + 0u, 0.0);
    storeFloat(outputBase + MESH_WEIGHTS + 1u, 0.0);
    storeFloat(outputBase + MESH_WEIGHTS + 2u, 0.0);
    storeFloat(outputBase + MESH_WEIGHTS + 3u, 0.0);
    storePosition(positionBase, resultPosition);
}

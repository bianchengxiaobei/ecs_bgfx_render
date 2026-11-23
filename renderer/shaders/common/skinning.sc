// Dense 4-bone linear blend skinning. Skin matrices are uploaded per draw so
// skinned ECS entities take the non-instanced draw path.
#ifndef HBG_SKINNING_SC
#define HBG_SKINNING_SC
uniform mat4 u_skinMatrices[64];

mat4 hbgSkinMatrix(vec4 joints, vec4 weights)
{
    mat4 result = mtxFromCols(vec4(1.0, 0.0, 0.0, 0.0),
                              vec4(0.0, 1.0, 0.0, 0.0),
                              vec4(0.0, 0.0, 1.0, 0.0),
                              vec4(0.0, 0.0, 0.0, 1.0));
    float weightSum = weights.x + weights.y + weights.z + weights.w;
    if (weightSum > 0.0)
    {
        result = u_skinMatrices[int(joints.x + 0.5)] * weights.x +
                 u_skinMatrices[int(joints.y + 0.5)] * weights.y +
                 u_skinMatrices[int(joints.z + 0.5)] * weights.z +
                 u_skinMatrices[int(joints.w + 0.5)] * weights.w;
        result = result * (1.0 / weightSum);
    }
    return result;
}

#ifdef HBG_SKIN_PREVIOUS
uniform mat4 u_skinPrevMatrices[64];

mat4 hbgSkinMatrixPrevious(vec4 joints, vec4 weights)
{
    mat4 result = mtxFromCols(vec4(1.0, 0.0, 0.0, 0.0),
                              vec4(0.0, 1.0, 0.0, 0.0),
                              vec4(0.0, 0.0, 1.0, 0.0),
                              vec4(0.0, 0.0, 0.0, 1.0));
    float weightSum = weights.x + weights.y + weights.z + weights.w;
    if (weightSum > 0.0)
    {
        result = u_skinPrevMatrices[int(joints.x + 0.5)] * weights.x +
                 u_skinPrevMatrices[int(joints.y + 0.5)] * weights.y +
                 u_skinPrevMatrices[int(joints.z + 0.5)] * weights.z +
                 u_skinPrevMatrices[int(joints.w + 0.5)] * weights.w;
        result = result * (1.0 / weightSum);
    }
    return result;
}
#endif

#endif // HBG_SKINNING_SC

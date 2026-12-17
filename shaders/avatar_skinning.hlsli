#ifndef PRISM_AVATAR_SKINNING
#define PRISM_AVATAR_SKINNING

struct AvatarInfluence { uint2 packedJoints; float4 weights; };
uint4 avatar_joints(AvatarInfluence influence)
{
    return uint4(influence.packedJoints.x & 65535, influence.packedJoints.x >> 16,
                 influence.packedJoints.y & 65535, influence.packedJoints.y >> 16);
}
struct AvatarDeformed { float3 position; float3 normal; uint normalFallback; uint reserved; };
float3x3 avatar_normalized_linear(row_major float4x4 matrix)
{
    float3 a = matrix[0].xyz, b = matrix[1].xyz, c = matrix[2].xyz;
    float3 largest = max(max(abs(a), abs(b)), abs(c));
    float scale = max(max(largest.x, largest.y), largest.z);
    return scale > 0 && isfinite(scale) ? float3x3(a / scale, b / scale, c / scale) : (float3x3)0;
}

AvatarDeformed deform_avatar(float3 position, float3 normal, row_major float4x4 blended, row_major float4x4 dominant)
{
    AvatarDeformed result;
    result.position = mul(float4(position, 1), blended).xyz;
    float3x3 basis = avatar_normalized_linear(blended);
    float3 a = basis[0], b = basis[1], c = basis[2];
    float determinant = dot(a, cross(b, c));
    result.normalFallback = !isfinite(determinant) || abs(determinant) < 1e-10;
    if (result.normalFallback)
    {
        basis = avatar_normalized_linear(dominant);
        a = basis[0]; b = basis[1]; c = basis[2];
        determinant = dot(a, cross(b, c));
    }
    // Cofactors implement the inverse transpose of the blended linear transform.
    float3x3 cofactors = float3x3(cross(b, c), cross(c, a), cross(a, b));
    result.normal = normalize(mul(normal, cofactors) / determinant);
    result.reserved = 0;
    return result;
}
#endif

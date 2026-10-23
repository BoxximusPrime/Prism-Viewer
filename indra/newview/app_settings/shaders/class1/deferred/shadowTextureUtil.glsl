/**
 * Shared shadow storage access. Directional maps stay separate; projector layers share one texture.
 * Copyright (C) 2026 Prism Viewer contributors. SPDX-License-Identifier: LGPL-2.1-only
 */
uniform int projector_shadow_layer_base;
#if defined(SUN_SHADOW) || defined(VF_LIGHTING)
uniform sampler2DShadow shadowMap0;
uniform sampler2DShadow shadowMap1;
uniform sampler2DShadow shadowMap2;
uniform sampler2DShadow shadowMap3;
#endif
#if defined(SPOT_SHADOW) || defined(VF_LIGHTING)
#ifdef PROJECTOR_SHADOW_ARRAY
uniform sampler2DArrayShadow shadowMap4;
#else
uniform sampler2DShadow shadowMap4;
uniform sampler2DShadow shadowMap5;
#endif
#endif
#if defined(SUN_SHADOW) || defined(VF_LIGHTING)
uniform sampler2D pcssDepthMap0;
uniform sampler2D pcssDepthMap1;
uniform sampler2D pcssDepthMap2;
uniform sampler2D pcssDepthMap3;
#endif
#if defined(SPOT_SHADOW) || defined(VF_LIGHTING)
#ifdef PROJECTOR_SHADOW_ARRAY
uniform sampler2DArray pcssDepthMap4;
#else
uniform sampler2D pcssDepthMap4;
uniform sampler2D pcssDepthMap5;
#endif
#endif
float shadowCompare(int index, vec3 coordinate)
{
#if defined(SUN_SHADOW) || defined(VF_LIGHTING)
    if (index == 0) return texture(shadowMap0, coordinate);
    if (index == 1) return texture(shadowMap1, coordinate);
    if (index == 2) return texture(shadowMap2, coordinate);
    if (index == 3) return texture(shadowMap3, coordinate);
#endif
#if defined(SPOT_SHADOW) || defined(VF_LIGHTING)
#ifdef PROJECTOR_SHADOW_ARRAY
    if (index >= 4 && index < 4 + PROJECTOR_SHADOW_CAPACITY) return texture(shadowMap4, vec4(coordinate.xy, float(index-4+projector_shadow_layer_base), coordinate.z));
#else
    if (index == 4) return texture(shadowMap4, coordinate);
    if (index == 5) return texture(shadowMap5, coordinate);
#endif
#endif
    return float(1);
}
// Array shadow samplers lack textureLod in GLSL 330; zero gradients preserve level-zero texel comparisons.
float shadowCompareLevel0(int index, vec3 coordinate)
{
#if defined(SUN_SHADOW) || defined(VF_LIGHTING)
    if (index == 0) return textureGrad(shadowMap0, coordinate, vec2(0), vec2(0));
    if (index == 1) return textureGrad(shadowMap1, coordinate, vec2(0), vec2(0));
    if (index == 2) return textureGrad(shadowMap2, coordinate, vec2(0), vec2(0));
    if (index == 3) return textureGrad(shadowMap3, coordinate, vec2(0), vec2(0));
#endif
#if defined(SPOT_SHADOW) || defined(VF_LIGHTING)
#ifdef PROJECTOR_SHADOW_ARRAY
    if (index >= 4 && index < 4 + PROJECTOR_SHADOW_CAPACITY) return textureGrad(shadowMap4, vec4(coordinate.xy, float(index-4+projector_shadow_layer_base), coordinate.z), vec2(0), vec2(0));
#else
    if (index == 4) return textureGrad(shadowMap4, coordinate, vec2(0), vec2(0));
    if (index == 5) return textureGrad(shadowMap5, coordinate, vec2(0), vec2(0));
#endif
#endif
    return float(1);
}
ivec2 shadowCompareSize(int index)
{
#if defined(SUN_SHADOW) || defined(VF_LIGHTING)
    if (index == 0) return textureSize(shadowMap0, 0);
    if (index == 1) return textureSize(shadowMap1, 0);
    if (index == 2) return textureSize(shadowMap2, 0);
    if (index == 3) return textureSize(shadowMap3, 0);
#endif
#if defined(SPOT_SHADOW) || defined(VF_LIGHTING)
#ifdef PROJECTOR_SHADOW_ARRAY
    if (index >= 4 && index < 4 + PROJECTOR_SHADOW_CAPACITY) return textureSize(shadowMap4, 0).xy;
#else
    if (index == 4) return textureSize(shadowMap4, 0);
    if (index == 5) return textureSize(shadowMap5, 0);
#endif
#endif
    return ivec2(1);
}
ivec2 shadowDepthSize(int index)
{
#if defined(SUN_SHADOW) || defined(VF_LIGHTING)
    if (index == 0) return textureSize(pcssDepthMap0, 0);
    if (index == 1) return textureSize(pcssDepthMap1, 0);
    if (index == 2) return textureSize(pcssDepthMap2, 0);
    if (index == 3) return textureSize(pcssDepthMap3, 0);
#endif
#if defined(SPOT_SHADOW) || defined(VF_LIGHTING)
#ifdef PROJECTOR_SHADOW_ARRAY
    if (index >= 4 && index < 4 + PROJECTOR_SHADOW_CAPACITY) return textureSize(pcssDepthMap4, 0).xy;
#else
    if (index == 4) return textureSize(pcssDepthMap4, 0);
    if (index == 5) return textureSize(pcssDepthMap5, 0);
#endif
#endif
    return ivec2(1);
}
float shadowDepthFetch(int index, ivec2 texel)
{
#if defined(SUN_SHADOW) || defined(VF_LIGHTING)
    if (index == 0) return texelFetch(pcssDepthMap0, texel, 0).r;
    if (index == 1) return texelFetch(pcssDepthMap1, texel, 0).r;
    if (index == 2) return texelFetch(pcssDepthMap2, texel, 0).r;
    if (index == 3) return texelFetch(pcssDepthMap3, texel, 0).r;
#endif
#if defined(SPOT_SHADOW) || defined(VF_LIGHTING)
#ifdef PROJECTOR_SHADOW_ARRAY
    if (index >= 4 && index < 4 + PROJECTOR_SHADOW_CAPACITY) return texelFetch(pcssDepthMap4, ivec3(texel, index-4+projector_shadow_layer_base), 0).r;
#else
    if (index == 4) return texelFetch(pcssDepthMap4, texel, 0).r;
    if (index == 5) return texelFetch(pcssDepthMap5, texel, 0).r;
#endif
#endif
    return float(1);
}
#if __VERSION__ >= 400
vec4 shadowDepthGather(int index, vec2 uv)
{
#if defined(SUN_SHADOW) || defined(VF_LIGHTING)
    if (index == 0) return textureGather(pcssDepthMap0, uv);
    if (index == 1) return textureGather(pcssDepthMap1, uv);
    if (index == 2) return textureGather(pcssDepthMap2, uv);
    if (index == 3) return textureGather(pcssDepthMap3, uv);
#endif
#if defined(SPOT_SHADOW) || defined(VF_LIGHTING)
#ifdef PROJECTOR_SHADOW_ARRAY
    if (index >= 4 && index < 4 + PROJECTOR_SHADOW_CAPACITY) return textureGather(pcssDepthMap4, vec3(uv, float(index-4+projector_shadow_layer_base)));
#else
    if (index == 4) return textureGather(pcssDepthMap4, uv);
    if (index == 5) return textureGather(pcssDepthMap5, uv);
#endif
#endif
    return vec4(1);
}
#endif

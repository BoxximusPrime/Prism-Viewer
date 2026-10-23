/**
 * @file alphaV.glsl
 *
 * $LicenseInfo:firstyear=2007&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2007, Linden Research, Inc.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */

// Cancel world translation before projection to preserve high-altitude depth.
uniform mat4 modelview_matrix;
uniform mat4 projection_matrix;


#define INDEXED 1
#define NON_INDEXED 2
#define NON_INDEXED_NO_COLOR 3

uniform mat3 normal_matrix;
uniform mat4 texture_matrix0;

in vec3 position;

#ifdef USE_INDEXED_TEX
void passTextureIndex();
#endif

in vec3 normal;

#ifdef USE_VERTEX_COLOR
in vec4 diffuse_color;
#endif

in vec2 texcoord0;
#ifndef IS_AVATAR_SKIN
in vec4 tangent;
in vec2 texcoord3;
out vec4 vary_hair_tangent;
out vec2 vary_hair_texcoord;
#endif

#ifdef HAS_SKIN
mat4 getObjectSkinnedTransform();
#else
#ifdef IS_AVATAR_SKIN
mat4 getSkinnedTransform();
#endif
#endif

out vec3 vary_fragcoord;
out vec3 vary_position;

#ifdef USE_VERTEX_COLOR
out vec4 vertex_color;
#endif

out vec2 vary_texcoord0;
out vec3 vary_norm;

uniform float near_clip;

mat4 getHairSkinnedTransform(mat4 skin, vec3 position);
vec3 getHairDeformedPosition(vec3 position);

void main()
{
    vec3 hair_position = position;
#ifndef IS_AVATAR_SKIN
#ifndef HAS_SKIN
    hair_position = getHairDeformedPosition(hair_position);
#endif
#endif

    vec4 pos;
    vec3 norm;

    //transform vertex
#ifdef HAS_SKIN
    mat4 trans = getHairSkinnedTransform(getObjectSkinnedTransform(), position);
    trans = modelview_matrix * trans;

    pos = trans * vec4(hair_position.xyz, 1.0);

    norm = normalize((mat3(trans) * normal));
    vary_hair_tangent = vec4(mat3(trans) * tangent.xyz, tangent.w);
    vec4 frag_pos = projection_matrix * pos;
    gl_Position = frag_pos;
#else

#ifdef IS_AVATAR_SKIN
    mat4 trans = getSkinnedTransform();
    vec4 pos_in = vec4(hair_position.xyz, 1.0);
    pos.x = dot(trans[0], pos_in);
    pos.y = dot(trans[1], pos_in);
    pos.z = dot(trans[2], pos_in);
    pos.w = 1.0;

    norm.x = dot(trans[0].xyz, normal);
    norm.y = dot(trans[1].xyz, normal);
    norm.z = dot(trans[2].xyz, normal);
    norm = normalize(norm);

    vec4 frag_pos = projection_matrix * pos;
    gl_Position = frag_pos;
#else
    norm = normalize(normal_matrix * normal);
    vary_hair_tangent = vec4(normal_matrix * tangent.xyz, tangent.w);
    vec4 vert = vec4(hair_position.xyz, 1.0);
    pos = (modelview_matrix * vert);
    gl_Position = projection_matrix * (modelview_matrix * vec4(hair_position.xyz, 1.0));
#endif //IS_AVATAR_SKIN

#endif // HAS_SKIN

#ifdef USE_INDEXED_TEX
    passTextureIndex();
#endif

    vary_texcoord0 = (texture_matrix0 * vec4(texcoord0,0,1)).xy;

#ifndef IS_AVATAR_SKIN
    vary_hair_texcoord = texcoord3;
#endif
    vary_norm = norm;
    vary_position = pos.xyz;

#ifdef USE_VERTEX_COLOR
    vertex_color = diffuse_color;
#endif

#ifdef HAS_SKIN
    vary_fragcoord.xyz = frag_pos.xyz + vec3(0,0,near_clip);
#else

#ifdef IS_AVATAR_SKIN
    vary_fragcoord.xyz = pos.xyz + vec3(0,0,near_clip);
#else
    pos = projection_matrix * (modelview_matrix * vert);
    vary_fragcoord.xyz = pos.xyz + vec3(0,0,near_clip);
#endif

#endif

}


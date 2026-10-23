/**
 * @file diffuseV.glsl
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

uniform mat3 normal_matrix;
uniform mat4 texture_matrix0;

in vec3 position;
in vec4 diffuse_color;
in vec3 normal;
in vec2 texcoord0;
in vec2 texcoord3;
in vec4 tangent;
out vec4 vary_hair_tangent;
out vec2 vary_hair_texcoord;


out vec3 vary_normal;

out vec4 vertex_color;
out vec2 vary_texcoord0;
out vec3 vary_position;

void passTextureIndex();


#ifdef HAS_SKIN
mat4 getObjectSkinnedTransform();

#endif

mat4 getHairSkinnedTransform(mat4 skin, vec3 position);
vec3 getHairDeformedPosition(vec3 position);

void main()
{
    vec3 hair_position = position;
#ifndef HAS_SKIN
    hair_position = getHairDeformedPosition(hair_position);
#endif

#ifdef HAS_SKIN
    mat4 mat = getHairSkinnedTransform(getObjectSkinnedTransform(), position);
    mat = modelview_matrix * mat;
    vec4 pos = mat * vec4(hair_position.xyz, 1.0);
    vary_hair_tangent = vec4(mat3(mat) * tangent.xyz, tangent.w);
    vary_position = pos.xyz;
    gl_Position = projection_matrix * pos;
    vary_normal = normalize((mat3(mat) * normal));
#else
    vary_position = (modelview_matrix * vec4(hair_position.xyz, 1.0)).xyz;
    gl_Position = projection_matrix * (modelview_matrix * vec4(hair_position.xyz, 1.0));
    vary_normal = normalize(normal_matrix * normal);
    vary_hair_tangent = vec4(normal_matrix * tangent.xyz, tangent.w);
#endif

    vary_texcoord0 = (texture_matrix0 * vec4(texcoord0,0,1)).xy;

    vary_hair_texcoord = texcoord3;
    passTextureIndex();

    vertex_color = diffuse_color;
}

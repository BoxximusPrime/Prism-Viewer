/**
 * @file bumpV.glsl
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
in vec4 tangent;
in vec2 texcoord3;
out vec4 vary_hair_tangent;
out vec2 vary_hair_texcoord;


out vec3 vary_mat0;
out vec3 vary_mat1;
out vec3 vary_mat2;
out vec4 vertex_color;
out vec2 vary_texcoord0;
out vec3 vary_position;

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

    //transform vertex
#ifdef HAS_SKIN
    mat4 mat = getHairSkinnedTransform(getObjectSkinnedTransform(), position);
    mat = modelview_matrix * mat;
    vec3 pos = (mat*vec4(hair_position.xyz, 1.0)).xyz;
    vary_position = pos;
    gl_Position = projection_matrix*vec4(pos, 1.0);

    vec3 n = normalize((mat3(mat) * normal));
    vec3 t = normalize((mat * vec4(tangent.xyz+hair_position.xyz, 1.0)).xyz-pos.xyz);
#else
    vary_position = (modelview_matrix*vec4(hair_position.xyz, 1.0)).xyz;
    gl_Position = projection_matrix * (modelview_matrix * vec4(hair_position.xyz, 1.0));
    vec3 n = normalize(normal_matrix * normal);
    vec3 t = normalize(normal_matrix * tangent.xyz);
#endif

    vary_hair_tangent = vec4(t, tangent.w);
    vary_hair_texcoord = texcoord3;
    vec3 b = cross(n, t) * tangent.w;
    vary_texcoord0 = (texture_matrix0 * vec4(texcoord0,0,1)).xy;

    vary_mat0 = vec3(t.x, b.x, n.x);
    vary_mat1 = vec3(t.y, b.y, n.y);
    vary_mat2 = vec3(t.z, b.z, n.z);

    vertex_color = diffuse_color;
}

/**
 * @file diffuseNoColorV.glsl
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
in vec3 normal;
in vec2 texcoord0;

out vec3 vary_normal;

out vec2 vary_texcoord0;

mat4 getHairSkinnedTransform(mat4 skin, vec3 position);
vec3 getHairDeformedPosition(vec3 position);

void main()
{
    vec3 hair_position = position;
#ifndef HAS_SKIN
    hair_position = getHairDeformedPosition(hair_position);
#endif

    //transform vertex
    gl_Position = projection_matrix * (modelview_matrix * vec4(hair_position.xyz, 1.0));
    vary_texcoord0 = (texture_matrix0 * vec4(texcoord0,0,1)).xy;

    vary_normal = normalize(normal_matrix * normal);
}

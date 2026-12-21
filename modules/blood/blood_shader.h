/**************************************************************************/
/*  blood_shader.h                                                        */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

// Drops in flight. Each instance is a quad stretched back along the drop's
// travel and turned to the camera, cut into a teardrop with a rounded normal so
// it catches the light like liquid. Opaque, so drops need no sorting.
// INSTANCE_CUSTOM: xyz = the stretch (velocity times exposure), w = width.
// COLOR: rgb = the blood (linear, except in Compatibility), a = its roughness.
static const char *BLOOD_DROP_SHADER = R"(
shader_type spatial;
render_mode cull_disabled, world_vertex_coords;

varying flat vec4 blood;
varying vec2 local;
varying flat float stretch_length;
varying flat float half_width;
varying flat vec3 side_view;
varying flat vec3 tail_view;
varying flat vec3 toward_view;

void vertex() {
	// The mesh is a point; UV says which corner this is.
	vec3 head = VERTEX;
	vec3 stretch = INSTANCE_CUSTOM.xyz;
	half_width = INSTANCE_CUSTOM.w * 0.5;
	stretch_length = length(stretch);
	vec3 toward = normalize(CAMERA_POSITION_WORLD - head);
	vec3 along = stretch_length > 0.00001 ? stretch / stretch_length : normalize(cross(toward, vec3(1.0, 0.0, 0.0)));
	vec3 side = cross(along, toward);
	side = dot(side, side) > 0.000001 ? normalize(side) : normalize(cross(toward, vec3(0.0, 1.0, 0.0)));
	local = vec2(UV.x * half_width, mix(-half_width, stretch_length + half_width, UV.y));
	VERTEX = head - along * local.y + side * local.x;
	side_view = (VIEW_MATRIX * vec4(side, 0.0)).xyz;
	tail_view = (VIEW_MATRIX * vec4(-along, 0.0)).xyz;
	toward_view = (VIEW_MATRIX * vec4(toward, 0.0)).xyz;
	NORMAL = toward;
	blood = COLOR;
}

void fragment() {
	float t = clamp(local.y, 0.0, stretch_length);
	// A full head and a thinner tail.
	float radius = half_width * mix(1.0, 0.3, t / max(stretch_length, 0.00001));
	vec2 offset = vec2(local.x, local.y - t);
	float d = length(offset) / max(radius, 0.00001);
	if (d > 1.0) {
		discard;
	}
	vec2 bend = offset / max(radius, 0.00001);
	NORMAL = normalize(side_view * bend.x + tail_view * bend.y + toward_view * sqrt(1.0 - d * d));
	ALBEDO = blood.rgb;
	ROUGHNESS = blood.a;
	SPECULAR = 0.6;
}
)";

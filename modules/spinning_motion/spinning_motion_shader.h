/**************************************************************************/
/*  spinning_motion_shader.h                                              */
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

// The disc is drawn on the inside of a cylinder (so it also works from within)
// and each pixel works out where its view ray crosses the volume. Writing DEPTH
// at the middle of that crossing lets opaque things hide the disc correctly
// without reading the depth texture, which the Mobile renderer would have to copy.
static const char *SPINNING_MOTION_SHADER = R"(
uniform vec4 blade_color : source_color;
uniform vec4 tip_color : source_color;
uniform float disc_radius;
uniform float half_depth;
uniform float hub_radius;
uniform float blade_width;
uniform float opacity;
// Already scaled for the speed: a faster rotor shows less of its blades.
uniform float contrast;
// 0 when the model's own blades are drawn: then the disc is only a haze.
uniform float disc_blades;
// Fades the whole disc while the rotor winds up or down.
uniform float presence;
// Part of the space between two blades that the exposure smears them over.
uniform float blur_amount;
uniform int blade_count;
uniform float spin_direction;
uniform float phase;
uniform float ghost_phase;

varying vec3 local_position;
varying flat vec3 local_camera;
varying flat vec3 local_forward;

void vertex() {
	local_position = VERTEX;
	mat4 to_local = inverse(MODEL_MATRIX);
	local_camera = (to_local * vec4(CAMERA_POSITION_WORLD, 1.0)).xyz;
	local_forward = (to_local * vec4(-INV_VIEW_MATRIX[2].xyz, 0.0)).xyz;
}

// How much of the angles from 0 to x a blade of this width covers, repeated
// every spacing. Differences of it are exact box filters, so no angle aliases.
float covered(float x, float spacing, float width) {
	return floor(x / spacing) * width + min(x - floor(x / spacing) * spacing, width);
}

// A blade smeared by the exposure, brighter at the leading edge than in its tail.
float smeared(float angle, float spacing, float width, float blur) {
	float start = covered(angle, spacing, width);
	float wide = (covered(angle + blur, spacing, width) - start) / blur;
	float narrow = (covered(angle + blur * 0.5, spacing, width) - start) / (blur * 0.5);
	return (wide + narrow) * 0.5;
}

float hash(vec3 p) {
	p = fract(p * 0.3183099 + vec3(0.1, 0.17, 0.23));
	p *= 17.0;
	return fract(p.x * p.y * p.z * (p.x + p.y + p.z));
}

float noise(vec3 x) {
	vec3 i = floor(x);
	vec3 f = fract(x);
	f = f * f * (3.0 - 2.0 * f);
	return mix(mix(mix(hash(i), hash(i + vec3(1.0, 0.0, 0.0)), f.x),
					   mix(hash(i + vec3(0.0, 1.0, 0.0)), hash(i + vec3(1.0, 1.0, 0.0)), f.x), f.y),
			mix(mix(hash(i + vec3(0.0, 0.0, 1.0)), hash(i + vec3(1.0, 0.0, 1.0)), f.x),
					mix(hash(i + vec3(0.0, 1.0, 1.0)), hash(i + vec3(1.0, 1.0, 1.0)), f.x), f.y),
			f.z);
}

// Density of blades at a point of the disc, around 1.0 on average.
float blades_at(vec2 p, float r) {
	float spacing = TAU / float(blade_count);
	float width = clamp(blade_width / max(r, 0.001), 0.002, spacing * 0.6);
	float blur = blur_amount * spacing;
	float angle = atan(p.y, p.x) * spin_direction;
	float main_blades = smeared(angle - phase, spacing, width, blur);
	// A fainter set that drifts the other way, as a camera sees a fast rotor.
	float ghost = smeared(angle - ghost_phase, spacing, width, blur * 1.3);
	return mix(main_blades, ghost, 0.3) * spacing / width;
}

void fragment() {
	bool orthogonal = PROJECTION_MATRIX[3][3] != 0.0;
	vec3 direction;
	vec3 origin;
	if (orthogonal) {
		direction = normalize(local_forward);
		origin = local_position - direction * (disc_radius + half_depth) * 8.0;
	} else {
		direction = normalize(local_position - local_camera);
		origin = local_camera;
	}

	// Where the ray is inside the slab and inside the cylinder.
	float t_in = 0.0;
	float t_out = 1e20;
	if (abs(direction.y) > 1e-5) {
		float a = (-half_depth - origin.y) / direction.y;
		float b = (half_depth - origin.y) / direction.y;
		t_in = max(t_in, min(a, b));
		t_out = min(t_out, max(a, b));
	} else if (abs(origin.y) > half_depth) {
		discard;
	}
	float qa = dot(direction.xz, direction.xz);
	float qb = dot(origin.xz, direction.xz);
	float qc = dot(origin.xz, origin.xz) - disc_radius * disc_radius;
	if (qa > 1e-8) {
		float disc_part = qb * qb - qa * qc;
		if (disc_part <= 0.0) {
			discard;
		}
		float root = sqrt(disc_part);
		t_in = max(t_in, (-qb - root) / qa);
		t_out = min(t_out, (-qb + root) / qa);
	} else if (qc > 0.0) {
		discard;
	}
	if (t_out <= t_in) {
		discard;
	}

	// The middle of the disc where the ray crosses it, or the nearest it gets.
	float t_mid;
	if (abs(direction.y) > 1e-4) {
		t_mid = clamp(-origin.y / direction.y, t_in, t_out);
	} else {
		t_mid = clamp(-qb / max(qa, 1e-8), t_in, t_out);
	}
	vec3 mid = origin + direction * t_mid;
	float r = length(mid.xz);

	// Capped: seen along the disc r changes by meters from one pixel to the
	// next, and an uncapped edge would fade the whole disc away.
	float edge = clamp(fwidth(r), disc_radius * 0.012, disc_radius * 0.04);
	float hub = min(hub_radius, disc_radius * 0.9);

	// Averaged along the ray, not taken at one point: along the disc the one
	// point would be on the rim, where it fades out.
	float blades = 0.0;
	float radial = 0.0;
	float tip = 0.0;
	for (int i = 0; i < 4; i++) {
		vec3 p = origin + direction * mix(t_in, t_out, (float(i) + 0.5) * 0.25);
		float pr = length(p.xz);
		blades += blades_at(p.xz, pr);
		radial += smoothstep(hub, hub * 1.3 + edge, pr) * (1.0 - smoothstep(disc_radius - edge * 2.0, disc_radius, pr));
		tip += smoothstep(disc_radius * 0.928, disc_radius * 0.945, pr) * (1.0 - smoothstep(disc_radius * 0.965, disc_radius * 0.985, pr));
	}
	blades *= 0.25;
	radial *= 0.25;
	// The model's blades carry their own paint.
	tip *= 0.25 * tip_color.a * disc_blades;

	// Thin circular streaks, the trails of marks on the blades.
	float arc_frequency = 38.0 / disc_radius;
	float turn = atan(mid.z, mid.x) * spin_direction - phase;
	float arcs = noise(vec3(r * arc_frequency, cos(turn) * 1.6, sin(turn) * 1.6)) - 0.5;
	arcs *= 1.0 - smoothstep(0.3, 0.9, fwidth(r) * arc_frequency);

	float density = mix(1.0, blades, contrast * disc_blades) * (1.0 + arcs * contrast);
	// The blades overlap themselves more near the hub.
	density *= mix(1.25, 0.85, clamp(r / disc_radius, 0.0, 1.0));

	float alpha = clamp(opacity * mix(0.2, 1.0, disc_blades) * density + tip * 0.2, 0.0, 0.95);
	// Seen along the disc the ray crosses much more of it, and leaving it from
	// inside, very little.
	float thickness = min((t_out - t_in) / max(half_depth * 2.0, 0.001), 3.0);
	alpha = 1.0 - pow(1.0 - alpha, thickness);
	alpha *= radial;
	// Thinner with the eye among the blades.
	float inside = min(half_depth - abs(origin.y), disc_radius - length(origin.xz));
	if (!orthogonal) {
		alpha *= mix(1.0, 0.4, clamp(inside / half_depth, 0.0, 1.0));
	}
	// Soft top and bottom when seen from the side.
	alpha *= 1.0 - smoothstep(0.55, 1.0, abs(mid.y) / half_depth);

	ALBEDO = mix(blade_color.rgb, tip_color.rgb, tip);
	ALPHA = alpha * presence;
	ROUGHNESS = 0.6;

	vec4 view_mid = VIEW_MATRIX * MODEL_MATRIX * vec4(mid, 1.0);
	LIGHT_VERTEX = view_mid.xyz;
	NORMAL = normalize((VIEW_MATRIX * MODEL_MATRIX * vec4(0.0, direction.y < 0.0 ? 1.0 : -1.0, 0.0, 0.0)).xyz);

	vec4 clip = PROJECTION_MATRIX * view_mid;
#if CURRENT_RENDERER == RENDERER_COMPATIBILITY
	DEPTH = clip.z / clip.w * 0.5 + 0.5;
#else
	DEPTH = clip.z / clip.w;
#endif
}
)";

// One faint copy of the model's blades. INSTANCE_CUSTOM.x = how faint.
static const char *SPINNING_BLADE_SHADER = R"(
uniform sampler2D albedo_texture : source_color, filter_linear_mipmap_anisotropic, repeat_enable, hint_default_white;
uniform vec4 albedo : source_color = vec4(0.5, 0.5, 0.5, 1.0);
uniform vec3 uv_scale = vec3(1.0);
uniform vec3 uv_offset = vec3(0.0);
uniform float roughness = 0.6;
uniform float metallic = 0.0;

varying flat float copy_alpha;

void vertex() {
	UV = UV * uv_scale.xy + uv_offset.xy;
	copy_alpha = INSTANCE_CUSTOM.x;
}

void fragment() {
	ALBEDO = albedo.rgb * texture(albedo_texture, UV).rgb;
	ROUGHNESS = roughness;
	METALLIC = metallic;
	ALPHA = copy_alpha;
}
)";

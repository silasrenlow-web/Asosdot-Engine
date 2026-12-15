/**************************************************************************/
/*  grass_shader.h                                                        */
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

// The blade shader. A plain spatial shader, so grass is lit, shadowed, fogged
// and wetted like everything else, in all three renderers.
//
// The blade mesh carries, per vertex: CUSTOM0.xyz the blade's root in the
// clump and .w a random number per blade; CUSTOM1.xyz the vertex's offset
// across the blade and .w how far up the blade it is (0 root, 1 tip).
// Per instance: COLOR.rgb the ground's colour under the clump and .a how dry
// its patch is; INSTANCE_CUSTOM.xyz the ground's normal in the instance's own
// space and .w the clump's rank in its chunk, which thins distant grass.
//
// Grass3D puts "#define" lines for the variants after the shader_type line.
inline constexpr const char *GRASS_3D_SHADER = R"GLSL(
render_mode cull_disabled, world_vertex_coords, diffuse_burley, specular_schlick_ggx;

uniform vec4 color_base : source_color = vec4(0.05, 0.11, 0.015, 1.0);
uniform vec4 color_tip : source_color = vec4(0.36, 0.53, 0.13, 1.0);
uniform vec4 color_dry : source_color = vec4(0.62, 0.52, 0.24, 1.0);
uniform float dry_amount = 0.25;
uniform float color_variation = 0.35;
uniform float ground_tint = 0.0;
uniform float roughness_value = 0.55;
uniform float specular_value = 0.35;
uniform float translucency = 0.6;
uniform vec4 translucency_color : source_color = vec4(0.75, 0.9, 0.3, 1.0);
uniform float ao_strength = 0.7;
uniform float ground_normal_blend = 0.35;

// A user's own blade mesh carries no blade data: the whole instance bends.
uniform bool blade_data = true;
uniform float mesh_height = 1.0;

uniform float view_distance = 60.0;
uniform float thinning_start = 8.0;
uniform float far_density = 0.07;

uniform vec2 wind_dir = vec2(1.0, 0.0);
uniform float wind_strength = 0.45;
uniform float wind_speed = 1.0;
uniform float wind_gusts = 0.7;
uniform float gust_size = 6.0;
uniform float wind_flutter = 0.35;

// What has been walking through: xy the lean, z how trampled, w the height of
// whatever did it, over a square of the world (field_rect: x, z, size, on).
uniform sampler2D bend_field : filter_linear, repeat_disable, hint_default_transparent;
uniform vec4 field_rect = vec4(0.0);
uniform float field_reach = 1.5;

#ifdef ALBEDO_TEXTURE
uniform sampler2D albedo_texture : source_color, filter_linear_mipmap_anisotropic, repeat_disable;
uniform vec4 texture_tint : source_color = vec4(1.0);
uniform float alpha_threshold = 0.5;
#endif
#ifdef NORMAL_TEXTURE
uniform sampler2D normal_texture : hint_normal, filter_linear_mipmap_anisotropic, repeat_disable;
uniform float normal_depth = 1.0;
#endif

varying vec3 v_data; // Height up the blade, patch dryness, blade random.
varying vec3 v_ground;

float hash21(vec2 p) {
	vec3 q = fract(vec3(p.xyx) * 0.1031);
	q += dot(q, q.yzx + 33.33);
	return fract((q.x + q.y) * q.z);
}

float value_noise(vec2 p) {
	vec2 i = floor(p);
	vec2 f = fract(p);
	f = f * f * (3.0 - 2.0 * f);
	float a = hash21(i);
	float b = hash21(i + vec2(1.0, 0.0));
	float c = hash21(i + vec2(0.0, 1.0));
	float d = hash21(i + vec2(1.0, 1.0));
	return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

void vertex() {
	vec3 origin = MODEL_MATRIX[3].xyz;
	vec3 up = normalize(MODEL_MATRIX[1].xyz);
	vec3 camera = MAIN_CAM_INV_VIEW_MATRIX[3].xyz;

	vec3 root;
	vec3 across = vec3(0.0);
	float t;
	float blade;
	if (blade_data) {
		root = (MODEL_MATRIX * vec4(CUSTOM0.xyz, 1.0)).xyz;
		across = mat3(MODEL_MATRIX) * CUSTOM1.xyz;
		t = CUSTOM1.w;
		blade = fract(CUSTOM0.w + hash21(origin.xz * 7.31));
	} else {
		root = origin;
		t = clamp(dot(VERTEX - origin, up) / max(mesh_height * length(MODEL_MATRIX[1].xyz), 0.001), 0.0, 1.0);
		blade = hash21(origin.xz * 7.31);
	}

	// Far grass thins out: clumps past the rank kept shrink away, and the
	// ones that stay grow wider to cover the same ground.
	float rank = INSTANCE_CUSTOM.w;
	float dist = distance(origin, camera);
	float keep = max(far_density, pow(thinning_start / max(dist, thinning_start), 1.5));
	float grow = 1.0 - smoothstep(keep, keep + 0.08, rank);
	grow *= 1.0 - smoothstep(view_distance * 0.85, view_distance, dist);
	float widen = min(1.0 / sqrt(max(keep, 0.05)), 3.0);
	VERTEX += across * (widen - 1.0);

	// A blade seen edge on would vanish to a line, so it is given a little
	// thickness toward the sides of the view.
	if (blade_data) {
		vec3 to_camera = normalize(camera - VERTEX);
		float facing = abs(dot(normalize(NORMAL), to_camera));
		vec3 side = cross(up, to_camera);
		float side_length = length(side);
		if (side_length > 0.001) {
			side /= side_length;
			float lean_side = sign(dot(across, side) + 0.00001);
			VERTEX += side * lean_side * length(across) * (1.0 - smoothstep(0.0, 0.45, facing)) * 0.8;
		}
	}

	vec3 rel = (VERTEX - root) * grow;

	// Wind: gusts rolling across the field, a travelling wave, each blade's own
	// sway and a fast flutter.
	float time = TIME * wind_speed;
	vec2 wp = root.xz;
	vec2 scroll = wp - wind_dir * time * 3.0;
	float gust = value_noise(scroll / gust_size) * 0.65 + value_noise(scroll / (gust_size * 0.37) + vec2(17.0)) * 0.35;
	gust = smoothstep(0.3, 0.8, gust);
	float wave = sin(dot(wp, wind_dir) * 2.1 - time * 3.1 + value_noise(wp * 0.3) * 6.0);
	float sway = wind_strength * (mix(0.6, 0.15 + gust * 1.35, wind_gusts) + 0.14 * wave + 0.1 * sin(time * 1.9 + blade * 6.283));
	float flutter = sin(time * (9.0 + blade * 6.0) + blade * 37.0 + dot(wp, vec2(3.1, 1.7))) * wind_flutter * wind_strength * (0.35 + gust);
	vec3 push = vec3(wind_dir.x, 0.0, wind_dir.y) * sway + vec3(-wind_dir.y, 0.0, wind_dir.x) * flutter * 0.45;

	float trampled = 0.0;
	if (field_rect.w > 0.5) {
		vec2 field_uv = (root.xz - field_rect.xy) / field_rect.z;
		if (all(greaterThan(field_uv, vec2(0.0))) && all(lessThan(field_uv, vec2(1.0)))) {
			vec4 field = textureLod(bend_field, field_uv, 0.0);
			float near_height = 1.0 - smoothstep(field_reach, field_reach * 1.5, abs(field.a - root.y));
			push += vec3(field.r, 0.0, field.g) * 1.35 * near_height;
			trampled = field.b * near_height;
		}
	}

#ifdef NORMAL_TEXTURE
	float handed = sign(dot(cross(NORMAL, TANGENT), BINORMAL) + 0.00001);
#endif

	// Bend by turning each vertex about its root, so blades never stretch.
	push -= up * dot(push, up);
	float amount = length(push);
	vec3 dir = amount > 0.0001 ? push / amount : normalize(cross(up, across + vec3(0.001, 0.0, 0.0007)));
	float angle = min(amount * pow(t, 1.15) + trampled * 1.45 * min(t * 3.0, 1.0), 1.5);
	float c = cos(angle);
	float s = sin(angle);
	float along = dot(rel, dir);
	float high = dot(rel, up);
	rel += dir * (along * c + high * s - along) + up * (high * c - along * s - high);
	VERTEX = root + rel;

	float n_along = dot(NORMAL, dir);
	float n_high = dot(NORMAL, up);
	NORMAL += dir * (n_along * c + n_high * s - n_along) + up * (n_high * c - n_along * s - n_high);
#ifdef NORMAL_TEXTURE
	float t_along = dot(TANGENT, dir);
	float t_high = dot(TANGENT, up);
	TANGENT += dir * (t_along * c + t_high * s - t_along) + up * (t_high * c - t_along * s - t_high);
	BINORMAL = cross(NORMAL, TANGENT) * handed;
#endif

	v_data = vec3(t, COLOR.a, blade);
	v_ground = mat3(MODEL_MATRIX) * INSTANCE_CUSTOM.xyz;
}

void fragment() {
	// Held in range: at a sliver's edge it can be carried past either end.
	float t = clamp(v_data.x, 0.0, 1.0);
	float blade = v_data.z;

#ifdef ALBEDO_TEXTURE
	vec4 tex = texture(albedo_texture, UV);
	vec3 albedo = tex.rgb * texture_tint.rgb;
	ALPHA = tex.a;
	ALPHA_SCISSOR_THRESHOLD = alpha_threshold;
#else
	vec3 albedo = mix(color_base.rgb, color_tip.rgb, pow(t, 1.2));
	// The midrib and veins, faded out before they would shimmer.
	float detail = 1.0 - smoothstep(0.03, 0.18, fwidth(UV.x));
	albedo *= 1.0 + detail * (0.16 * (1.0 - smoothstep(0.0, 0.16, abs(UV.x - 0.5))) - 0.07 * step(0.55, fract(UV.x * 6.0)));
#endif

	// Dry patches, and the odd dead blade among the green.
	float dry = 0.0;
	if (dry_amount > 0.001) {
		float level = v_data.y * 0.75 + fract(blade * 13.7) * 0.25;
		dry = smoothstep(1.0 - dry_amount, 1.0 - dry_amount + 0.2, level);
		dry = max(dry, step(1.0 - dry_amount * 0.12, fract(blade * 91.3)));
	}
	albedo = mix(albedo, color_dry.rgb * (0.45 + 0.75 * t), dry * (0.55 + 0.45 * t));

	// No two blades the same green: brightness and a lean toward yellow.
	albedo *= 1.0 + (blade - 0.5) * color_variation * 0.9;
	albedo *= mix(vec3(1.0), vec3(1.25, 1.08, 0.7), fract(blade * 7.31) * color_variation);
	albedo = mix(albedo, COLOR.rgb * (0.55 + 0.9 * t), ground_tint);

	// Both sides are lit, and more like the ground the further away, which
	// keeps a distant field calm instead of glittering.
	vec3 n = normalize(NORMAL);
	if (dot(n, VIEW) < 0.0) {
		n = -n;
	}
	float far = smoothstep(3.0, max(view_distance * 0.6, 4.0), length(VERTEX));
	vec3 ground = normalize((VIEW_MATRIX * vec4(v_ground, 0.0)).xyz);
	NORMAL = normalize(mix(n, ground, mix(ground_normal_blend, 0.92, far)));

#ifdef NORMAL_TEXTURE
	NORMAL_MAP = texture(normal_texture, UV).rgb;
	NORMAL_MAP_DEPTH = normal_depth * (1.0 - far);
#endif

	ALBEDO = albedo;
	ROUGHNESS = mix(roughness_value, 0.92, far);
	SPECULAR = specular_value * (0.25 + 0.75 * t) * (1.0 - far * 0.6);
	// Deep in the sward little light gets in, from the sky or the sun.
	AO = mix(1.0 - ao_strength, 1.0, smoothstep(0.0, 0.85, t));
	AO_LIGHT_AFFECT = 0.65;
	// Sunlight through the blade, when it is behind.
	BACKLIGHT = albedo * translucency_color.rgb * translucency * (0.35 + 0.65 * t) * 2.0;
}
)GLSL";

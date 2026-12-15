/**************************************************************************/
/*  water_shader.h                                                        */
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

// The shaders of Water3D. They are ordinary spatial shaders that read the screen
// and depth textures, so Water3D works with every renderer without changes to it.
//
// The wave sum here and Water3D::_get_wave_height() must stay the same formula:
// floating bodies sit on what is drawn.

// Shared by the surface and the underwater view.
static const char *WATER_SHADER_COMMON = R"(
uniform float water_time = 0.0;
uniform float surface_y = 0.0; // Global height of the flat surface.
uniform float wave_height = 0.03;
uniform float wave_length = 2.0;
uniform float wave_speed = 1.0;
uniform float wave_angle = 0.5;

uniform vec4 shallow_color : source_color = vec4(0.3, 0.6, 0.55, 1.0);
uniform vec4 deep_color : source_color = vec4(0.02, 0.1, 0.12, 1.0);
uniform float clarity = 3.0;
uniform float caustics_strength = 0.6;
uniform sampler2D caustics_texture : filter_linear_mipmap, repeat_enable;

float wave_sum(vec2 p, out vec2 slope) {
	const float lengths[4] = { 1.0, 0.61, 0.37, 0.23 };
	const float heights[4] = { 0.46, 0.28, 0.16, 0.10 };
	const float turns[4] = { 0.0, 0.65, -0.90, 1.62 };
	float h = 0.0;
	slope = vec2(0.0);
	for (int i = 0; i < 4; i++) {
		float k = 6.2831853 / (wave_length * lengths[i]);
		float a = wave_angle + turns[i];
		vec2 d = vec2(cos(a), sin(a));
		float phase = dot(d, p) * k - sqrt(9.81 * k) * wave_speed * water_time + float(i) * 1.7;
		float amplitude = wave_height * heights[i];
		h += amplitude * sin(phase);
		slope += d * (amplitude * k * cos(phase));
	}
	return h;
}

vec3 view_position(vec2 uv, float depth, mat4 inverse_projection) {
#if CURRENT_RENDERER == RENDERER_COMPATIBILITY
	vec3 ndc = vec3(uv * 2.0 - 1.0, depth * 2.0 - 1.0);
#else
	vec3 ndc = vec3(uv * 2.0 - 1.0, depth);
#endif
	vec4 position = inverse_projection * vec4(ndc, 1.0);
	return position.xyz / position.w;
}

// How much of the light gets through this many metres, per colour: the water's own
// colour survives longest.
vec3 transmission(float metres) {
	vec3 tint = max(shallow_color.rgb, vec3(0.02));
	tint /= max(max(tint.r, tint.g), tint.b);
	vec3 absorption = (vec3(1.08) - tint) * (1.6 / max(clarity, 0.05)) + vec3(0.25 / max(clarity, 0.05));
	return exp(-absorption * metres);
}

// Light focused by the waves onto a surface below them.
float caustic_light(vec2 p) {
	float a = texture(caustics_texture, p * 0.55 + vec2(0.031, 0.017) * water_time).r;
	float b = texture(caustics_texture, p * 0.47 - vec2(0.019, 0.029) * water_time + 0.37).r;
	return min(a, b);
}
)";

static const char *WATER_SURFACE_SHADER = R"(
// WATER_LOW (Low quality) never reads the screen, which saves copying it each frame:
// no refraction or reflections, the water is blended over what is behind it.
#ifndef WATER_LOW
uniform sampler2D screen_texture : hint_screen_texture, repeat_disable, filter_linear;
#endif
uniform sampler2D depth_texture : hint_depth_texture, repeat_disable, filter_nearest;

uniform sampler2D normal_texture : hint_normal, filter_linear_mipmap_anisotropic, repeat_enable;
uniform sampler2D foam_texture : filter_linear_mipmap, repeat_enable;
uniform sampler2D ripple_texture : filter_linear, repeat_disable; // Height, slope x, slope z, foam.
uniform bool ripples_on = false;
uniform vec2 water_size = vec2(4.0);

uniform float detail_strength = 0.5;
uniform float detail_scale = 1.6;
uniform float roughness : hint_range(0.0, 1.0) = 0.04;
uniform float reflection_strength = 1.0;
uniform float refraction_strength = 0.35;
uniform float foam_amount = 0.4;
uniform vec4 foam_color : source_color = vec4(0.75, 0.78, 0.78, 1.0);
uniform int reflection_steps = 20;
uniform float reflection_stride = 0.12; // The first step of the trace, in metres.
uniform float reflection_growth = 1.2; // Each step is this much longer.

// Drains: local x, local z, radius, strength.
uniform vec4 drains[8];
uniform int drain_count = 0;
uniform float flow = 0.0; // 0 still, 1 running into the drains (or in from them).
uniform float flow_direction = 1.0;
uniform float recede = 0.0; // The last of the water pulls back into the drains.
uniform float side_depth = 1.0; // How deep the water is, for the side faces.

varying vec3 world_position;
varying vec3 local_position; // In metres, before the waves.
varying flat float side_face;

// Where the water at p is heading: towards the drains, mostly the nearest ones.
vec2 drain_flow(vec2 p, out float dent, out float swirl_foam, out float nearest) {
	vec2 total = vec2(0.0);
	float weight = 0.0;
	dent = 0.0;
	swirl_foam = 0.0;
	nearest = 1e6;
	for (int i = 0; i < drain_count; i++) {
		vec2 to = drains[i].xy - p;
		float radius = max(drains[i].z, 0.02);
		float d = length(to);
		float w = drains[i].w / (d * d + 0.05);
		vec2 dir = to / max(d, 0.001);
		// A swirl close to the hole.
		vec2 swirl = vec2(-dir.y, dir.x);
		float close = exp(-d * d / (radius * radius * 9.0));
		total += w * (dir + swirl * close * 1.6) * min(d / radius, 1.0);
		weight += w;
		if (drains[i].w > 0.0) {
			float core = exp(-d * d / (radius * radius));
			dent = max(dent, core);
			swirl_foam = max(swirl_foam, exp(-pow(d / radius - 0.9, 2.0) * 5.0));
			nearest = min(nearest, d / sqrt(max(drains[i].w, 0.05)));
		}
	}
	return weight > 0.0 ? total / weight : vec2(0.0);
}

vec4 ripple_at(vec2 local_xz) {
	if (!ripples_on) {
		return vec4(0.0);
	}
	return texture(ripple_texture, local_xz / water_size + 0.5);
}

void vertex() {
	side_face = UV2.x;
	vec3 scale = vec3(length(MODEL_MATRIX[0].xyz), length(MODEL_MATRIX[1].xyz), length(MODEL_MATRIX[2].xyz));
	if (side_face > 0.5 && UV2.y < 0.5) {
		VERTEX.y = -side_depth;
	}
	local_position = VERTEX * scale;
	vec3 world = (MODEL_MATRIX * vec4(VERTEX, 1.0)).xyz;
	// The top edge of a side face follows the surface; its bottom stays put.
	if (side_face < 0.5 || UV2.y > 0.5) {
		vec2 slope;
		float h = wave_sum(world.xz, slope);
		h += ripple_at(local_position.xz).r;
		float dent;
		float swirl_foam;
		float nearest;
		drain_flow(local_position.xz, dent, swirl_foam, nearest);
		float radius = drain_count > 0 ? drains[0].z : 0.3;
		h -= dent * flow * min(radius * 0.5, 0.25) * (0.85 + 0.15 * sin(water_time * 7.0));
		VERTEX.y += h / max(scale.y, 0.001);
		world.y += h;
	}
	world_position = world;
}

vec2 detail_slope(vec2 uv) {
	// Only red and green: compressed normal maps have no blue.
	vec2 n = texture(normal_texture, uv).xy * 2.0 - 1.0;
	return n / sqrt(max(1.0 - dot(n, n), 0.09));
}

#ifndef WATER_LOW
// Follows a ray from the surface across the screen until it goes behind something.
// Returns the colour there and how much to trust it.
vec4 trace(vec3 origin, vec3 ray, mat4 projection, mat4 inverse_projection) {
	float travelled = 0.0;
	float stride = reflection_stride;
	vec3 previous = origin;
	for (int i = 0; i < reflection_steps; i++) {
		travelled += stride;
		stride *= reflection_growth;
		vec3 point = origin + ray * travelled;
		vec4 clip = projection * vec4(point, 1.0);
		if (clip.w <= 0.0) {
			break;
		}
		vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
		if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
			break;
		}
		vec3 seen = view_position(uv, textureLod(depth_texture, uv, 0.0).r, inverse_projection);
		float behind_by = seen.z - point.z;
		if (behind_by > 0.0 && behind_by < stride * 2.0 + 0.3) {
			// Close in on the hit.
			vec3 from = previous;
			vec3 to = point;
			for (int j = 0; j < 3; j++) {
				vec3 middle = (from + to) * 0.5;
				vec4 c = projection * vec4(middle, 1.0);
				vec2 m = c.xy / c.w * 0.5 + 0.5;
				if (view_position(m, textureLod(depth_texture, m, 0.0).r, inverse_projection).z > middle.z) {
					to = middle;
					uv = m;
				} else {
					from = middle;
				}
			}
			vec2 edge = smoothstep(vec2(0.0), vec2(0.08), uv) * smoothstep(vec2(0.0), vec2(0.08), vec2(1.0) - uv);
			return vec4(textureLod(screen_texture, uv, 0.0).rgb, edge.x * edge.y);
		}
		previous = point;
	}
	return vec4(0.0);
}
#endif

void fragment() {
	vec3 view = VIEW;
	bool under = !FRONT_FACING;
	float dent;
	float swirl_foam;
	float nearest;
	vec2 heading = drain_flow(local_position.xz, dent, swirl_foam, nearest) * flow;

	// The surface normal: waves, ripples and the fine detail of the normal map.
	vec2 slope;
	wave_sum(world_position.xz, slope);
	vec4 ripple = ripple_at(local_position.xz);
	slope += ripple.gb;
	vec2 base_uv = world_position.xz / detail_scale;
	vec2 wind = vec2(cos(wave_angle), sin(wave_angle)) * water_time * wave_speed * 0.035;
	vec2 detail = detail_slope(base_uv + wind);
	detail += detail_slope(base_uv * 1.73 + vec2(0.41, 0.13) - wind.yx * 1.3);
	if (flow > 0.001 && drain_count > 0) {
		// Two layers that take turns, so the pattern runs into the drain without stretching.
		float speed = 0.9 * flow_direction;
		float a = fract(water_time * 0.6);
		float b = fract(water_time * 0.6 + 0.5);
		vec2 into = heading * speed / detail_scale;
		vec2 run = mix(detail_slope(base_uv * 1.2 - into * a), detail_slope(base_uv * 1.2 - into * b + 0.5), abs(1.0 - 2.0 * a));
		detail = mix(detail, run * 2.6, clamp(length(heading) * 1.2, 0.0, 0.85));
	}
	slope += detail * detail_strength * 0.5;

	vec3 world_normal = normalize(vec3(-slope.x, 1.0, -slope.y));
	if (side_face > 0.5) {
		world_normal = normalize((INV_VIEW_MATRIX * vec4(NORMAL, 0.0)).xyz + vec3(-slope.x, 0.0, -slope.y) * 0.15);
	}
	vec3 normal = normalize((VIEW_MATRIX * vec4(world_normal, 0.0)).xyz);
	if (under && side_face < 0.5) {
		normal = -normal;
	}
	NORMAL = normal;

	float scene_depth = texture(depth_texture, SCREEN_UV).r;
	vec3 scene = view_position(SCREEN_UV, scene_depth, INV_PROJECTION_MATRIX);
	float thickness = max(length(scene) - length(VERTEX), 0.0);
	// The same as the thickness, measured straight down.
	vec3 floor_world = (INV_VIEW_MATRIX * vec4(scene, 1.0)).xyz;
	float below = max(world_position.y - floor_world.y, 0.0);

#ifdef WATER_LOW
	float water_path = thickness;
	vec3 refracted = scene;
#else
	// Refraction: what is behind, moved by the slope of the surface.
	vec3 flat_normal = normalize((VIEW_MATRIX * vec4(0.0, under ? -1.0 : 1.0, 0.0, 0.0)).xyz);
	vec2 offset = (normal.xy - flat_normal.xy) * refraction_strength * 0.12 * clamp(thickness * 2.0, 0.0, 1.0) / max(1.0, -VERTEX.z * 0.35);
	offset.y = -offset.y;
	vec2 refracted_uv = clamp(SCREEN_UV + offset, vec2(0.001), vec2(0.999));
	vec3 refracted = view_position(refracted_uv, texture(depth_texture, refracted_uv).r, INV_PROJECTION_MATRIX);
	if (refracted.z > VERTEX.z) {
		// Something in front of the water: it must not smear into it.
		refracted_uv = SCREEN_UV;
		refracted = scene;
	}
	float water_path = max(length(refracted) - length(VERTEX), 0.0);
	vec3 behind = textureLod(screen_texture, refracted_uv, 0.0).rgb;
#endif

	if (under) {
		// Seen from below: the world above through Snell's window, the rest mirrored.
		vec3 incoming = -(INV_VIEW_MATRIX * vec4(view, 0.0)).xyz;
		float cos_up = abs(dot(incoming, world_normal));
		float window = smoothstep(0.55, 0.78, cos_up);
		vec3 through = transmission(length(VERTEX));
		ALBEDO = vec3(0.0);
		ROUGHNESS = 1.0;
		SPECULAR = 0.0;
#ifdef WATER_LOW
		EMISSION = deep_color.rgb * 0.2;
		ALPHA = mix(0.92, 0.25, window);
#else
		// The mirror shows what is under the water: the floor and the walls.
		vec3 mirrored = deep_color.rgb * 0.5;
		if (window < 0.99) {
			// A calmer mirror than the surface: a ragged one breaks into speckles.
			vec3 calm = normalize(mix(normalize((VIEW_MATRIX * vec4(0.0, -1.0, 0.0, 0.0)).xyz), normal, 0.35));
			vec4 hit = trace(VERTEX, reflect(-view, calm), PROJECTION_MATRIX, INV_PROJECTION_MATRIX);
			mirrored = mix(mirrored, hit.rgb * 0.8, hit.a);
		}
		EMISSION = mix(deep_color.rgb * 0.45, mix(mirrored, behind, window), through);
		ALPHA = 1.0;
#endif
	} else {
#ifndef WATER_LOW
		if (caustics_strength > 0.0 && water_path < 40.0) {
			vec3 bottom = (INV_VIEW_MATRIX * vec4(refracted, 1.0)).xyz;
			float depth_below = world_position.y - bottom.y;
			if (depth_below > 0.0) {
				float light = caustic_light(bottom.xz + bottom.y * 0.3);
				float fade = smoothstep(0.0, 0.15, depth_below) * exp(-depth_below * 0.5);
				behind *= 1.0 + light * caustics_strength * 3.0 * fade;
			}
		}
#endif
		vec3 through = transmission(water_path);

		float foam = 0.0;
		if (foam_amount > 0.0 || ripple.a > 0.001) {
			float pattern = texture(foam_texture, world_position.xz * 0.9 + wind * 2.0).r * texture(foam_texture, world_position.xz * 0.57 - wind.yx).r * 2.0;
			// A thin line where the water meets walls and things in it.
			float shore = 1.0 - smoothstep(0.0, 0.05, min(below, thickness));
			foam = shore * foam_amount + ripple.a * 0.8 + swirl_foam * flow * 0.8;
			foam = clamp(foam * smoothstep(0.1, 0.7, pattern + foam * 0.3), 0.0, 1.0);
		}

		// The body colour is lit by the scene's own lights, so water in a dark room is dark.
		ALBEDO = mix(deep_color.rgb * (vec3(1.0) - through), foam_color.rgb, foam);
#ifndef WATER_LOW
		EMISSION = behind * through * (1.0 - foam);
#endif
		ROUGHNESS = mix(roughness, 0.8, foam);
		METALLIC = 0.0;
		SPECULAR = 0.36 * reflection_strength;

#ifndef WATER_LOW
		// Reflections of what is on screen; the environment and probes take over elsewhere.
		// Water looked down into reflects almost nothing, so only the slanted part is traced.
		float mirror = 0.02 + 0.98 * pow(1.0 - clamp(dot(normal, view), 0.0, 1.0), 5.0);
		if (reflection_steps > 0 && reflection_strength > 0.0 && side_face < 0.5 && mirror > 0.024) {
			vec4 hit = trace(VERTEX, reflect(-view, normal), PROJECTION_MATRIX, INV_PROJECTION_MATRIX);
			RADIANCE = vec4(hit.rgb, hit.a * smoothstep(0.024, 0.036, mirror));
		}
#endif
		// A soft edge where the water meets the walls.
		ALPHA = smoothstep(0.0, 0.025, thickness + 0.004);
#ifdef WATER_LOW
		// Deeper water, and water seen at a slant, covers more of what is behind it.
		// The ripples shade the tint, or a still view would show no water at all.
		float slant = pow(1.0 - clamp(dot(normal, view), 0.0, 1.0), 2.0);
		float cover = clamp(0.45 + (1.0 - dot(through, vec3(0.3333))) * 0.55 + slant * 0.3, 0.0, 0.96);
		ALBEDO = mix(shallow_color.rgb * 0.3, deep_color.rgb, clamp(1.0 - through.g, 0.0, 1.0));
		ALBEDO *= 1.0 + clamp((slope.x + slope.y) * 1.6, -0.45, 0.6);
		ALBEDO = mix(ALBEDO, foam_color.rgb, foam);
		ALPHA *= max(cover, foam);
#endif
		if (side_face > 0.5) {
#ifndef WATER_LOW
			ALPHA = 1.0;
#endif
		}
	}

	if (recede > 0.0 && drain_count > 0) {
		// The last water gathers round the drains, the far parts first to go.
		float reach = (1.0 - recede) * max(water_size.x, water_size.y) * 0.5;
		float ragged = texture(foam_texture, local_position.xz * 0.21).r;
		ALPHA *= 1.0 - smoothstep(reach * 0.7, reach, nearest + ragged * reach * 0.45);
	}
}
)";

// Drawn only by a camera that is inside the water, before every other transparent
// thing: it fogs the opaque scene by the distance through the water.
static const char *WATER_UNDERWATER_SHADER = R"(
#ifndef WATER_LOW
uniform sampler2D screen_texture : hint_screen_texture, repeat_disable, filter_linear;
#endif
uniform sampler2D depth_texture : hint_depth_texture, repeat_disable, filter_nearest;
uniform mat4 to_box; // World to the water's local space.
uniform vec3 box_extents = vec3(2.0, 1.0, 2.0);
uniform float wobble = 1.0;

void vertex() {
	vec3 camera = CAMERA_POSITION_WORLD;
	vec3 local = (to_box * vec4(camera, 1.0)).xyz;
	vec2 slope;
	float height = surface_y + wave_sum(camera.xz, slope);
	bool inside = abs(local.x) < box_extents.x && abs(local.z) < box_extents.z && local.y > -box_extents.y - 0.05 && camera.y < height;
	// Outside the water this covers nothing.
	POSITION = inside ? vec4(VERTEX.xy, 1.0, 1.0) : vec4(2.0, 2.0, 2.0, 1.0);
}

void fragment() {
#ifdef WATER_LOW
	vec2 uv = SCREEN_UV;
#else
	vec2 sway = vec2(sin(SCREEN_UV.y * 23.0 + water_time * 1.7) + sin(SCREEN_UV.y * 51.0 - water_time * 2.3) * 0.4,
			sin(SCREEN_UV.x * 27.0 + water_time * 1.3)) * 0.0022 * wobble;
	vec2 uv = clamp(SCREEN_UV + sway, vec2(0.001), vec2(0.999));
#endif
	vec3 scene = view_position(uv, texture(depth_texture, uv).r, INV_PROJECTION_MATRIX);
	vec3 world = (INV_VIEW_MATRIX * vec4(scene, 1.0)).xyz;
	float distance_to_scene = length(scene);
	// Only the part of the way that is in the water.
	float path = distance_to_scene;
	if (world.y > surface_y && world.y > CAMERA_POSITION_WORLD.y) {
		path *= (surface_y - CAMERA_POSITION_WORLD.y) / max(world.y - CAMERA_POSITION_WORLD.y, 0.001);
	}
	vec3 through = transmission(path * 0.7 + 0.2);
#ifdef WATER_LOW
	ALBEDO = deep_color.rgb * 0.45;
	ALPHA = 1.0 - dot(through, vec3(0.3333));
#else
	vec3 color = textureLod(screen_texture, uv, 0.0).rgb;
	if (world.y < surface_y && caustics_strength > 0.0) {
		float fade = exp(-(surface_y - world.y) * 0.5);
		color *= 1.0 + caustic_light(world.xz + world.y * 0.3) * caustics_strength * 3.0 * fade;
	}
	ALBEDO = mix(deep_color.rgb * 0.45, color, through);
	ALPHA = 1.0;
#endif
}
)";

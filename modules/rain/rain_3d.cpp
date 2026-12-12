/**************************************************************************/
/*  rain_3d.cpp                                                           */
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

#include "rain_3d.h"

#include "rain_assets.gen.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/io/image.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "scene/3d/audio_stream_player_3d.h"
#include "scene/3d/camera_3d.h"
#include "scene/3d/gpu_particles_3d.h"
#include "scene/3d/gpu_particles_collision_3d.h"
#include "scene/3d/light_3d.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/audio/audio_stream_player.h"
#include "scene/main/viewport.h"
#include "scene/main/window.h"
#include "scene/resources/3d/primitive_meshes.h"
#include "scene/resources/3d/world_3d.h"
#include "scene/resources/image_texture.h"
#include "scene/resources/mesh.h"
#include "scene/resources/particle_process_material.h"
#include "scene/resources/shader.h"
#include "scene/resources/texture_rd.h"
#include "servers/audio/audio_server.h"
#include "servers/rendering/rendering_server.h"

#include "modules/modules_enabled.gen.h" // For vorbis.

#ifndef PHYSICS_3D_DISABLED
#include "servers/physics_3d/physics_server_3d.h"
#endif

#ifdef MODULE_VORBIS_ENABLED
#include "modules/vorbis/audio_stream_ogg_vorbis.h"
#endif

#ifdef TOOLS_ENABLED
#include "editor/scene/3d/node_3d_editor_plugin.h"
#include "editor/settings/editor_settings.h"
#endif

Ref<Texture2DArray> Rain3D::builtin_streaks;
Ref<Texture2DArray> Rain3D::builtin_splash;
Ref<AudioStream> Rain3D::builtin_sounds[10];
bool Rain3D::builtin_sounds_loaded = false;

namespace {

// Built in sounds, in the order of Rain3D::builtin_sounds.
enum BuiltinSound {
	SOUND_LIGHT,
	SOUND_MEDIUM,
	SOUND_HEAVY,
	SOUND_WINDOW,
	SOUND_THUNDER_NEAR_1,
	SOUND_THUNDER_NEAR_2,
	SOUND_THUNDER_FAR_1,
	SOUND_THUNDER_FAR_2,
	SOUND_THUNDER_FAR_3,
	SOUND_THUNDER_ROLLING,
};

// Drops, splashes, the veil and the bolts are made by Rain3D, so they never
// get wet themselves (rain_disabled) and never stop the rain: they live on the
// rain's own render layer, which the height field leaves out.

// One falling drop: a thin streak along the drop's velocity, facing the camera.
// The head of the drop sits on the particle and the tail trails above it, so a
// streak never pokes through the roof or floor it is about to hit. Its look
// comes from one of eight streaks of an oscillating, motion blurred drop
// (Rain3D::_get_builtin_streaks).
const char *DROP_SHADER = R"(
shader_type spatial;
render_mode blend_mix, depth_draw_never, cull_disabled, diffuse_lambert, specular_disabled, skip_vertex_transform, rain_disabled;

uniform vec4 rain_color : source_color = vec4(0.72, 0.78, 0.88, 1.0);
uniform sampler2DArray streak_texture : filter_linear_mipmap, repeat_disable;
uniform float streak_length = 0.9;
uniform float streak_width = 0.011;
uniform float size_variation = 0.45;
uniform float opacity = 0.7;
uniform float emission_strength = 0.06;
uniform float scatter_strength = 1.6;
uniform float near_fade = 1.2;
uniform float far_fade_start = 8.0;
uniform float far_fade_end = 14.0;
// The height field the drops collide with, so a drop under a roof (spawned
// there, or the field a step behind the camera) is not drawn at all instead
// of falling through the room. occlusion_origin.w is 0 until the field has
// been drawn once: then everything counts as open sky. The test itself is
// rain_exposure() from the renderer's wet surfaces, without the step out
// along a normal (a drop has none).
uniform sampler2D occlusion_texture : filter_linear, repeat_disable, hint_default_black;
uniform vec4 occlusion_origin = vec4(0.0);
uniform vec3 occlusion_extents = vec3(1.0);

varying float v_alpha;
varying float v_variant;

float hash11(float p) {
	p = fract(p * 0.1031);
	p *= p + 33.33;
	p *= p + p;
	return fract(p);
}

// How open to the sky a point is: 1 in the open, 0 under a roof.
float rain_openness(vec3 p_world) {
	if (occlusion_origin.w < 0.5) {
		return 1.0;
	}
	vec3 uvw = (p_world - occlusion_origin.xyz) / (occlusion_extents * 2.0) + 0.5;
	if (uvw.x <= 0.0 || uvw.x >= 1.0 || uvw.z <= 0.0 || uvw.z >= 1.0 || uvw.y >= 1.0 || uvw.y <= 0.0) {
		return 1.0;
	}
	// Reversed depth from above: 1 is the top of the box.
	float roof_top = textureLod(occlusion_texture, uvw.xz, 0.0).r;
	float above_metres = (roof_top - uvw.y) * occlusion_extents.y * 2.0;
	float open = 1.0 - smoothstep(0.06, 0.3, above_metres);
	// Fade to "open" towards the sides of the box, so the edge never shows.
	float edge = min(min(uvw.x, 1.0 - uvw.x), min(uvw.z, 1.0 - uvw.z));
	return mix(1.0, open, smoothstep(0.0, 0.06, edge));
}

void vertex() {
	vec3 centre = MODEL_MATRIX[3].xyz;
	vec3 axis = normalize(MODEL_MATRIX[1].xyz);
	vec3 to_camera = CAMERA_POSITION_WORLD - centre;
	float distance_to_camera = length(to_camera);
	to_camera /= max(distance_to_camera, 0.0001);
	vec3 side = cross(axis, to_camera);
	float side_length = length(side);
	side /= max(side_length, 0.0001);

	float seed = float(INSTANCE_ID);
	float variety = 1.0 + (hash11(seed) - 0.5) * 2.0 * size_variation;
	float length_here = streak_length * variety;
	// A little wider far away, so it does not shimmer into nothing.
	float width_here = streak_width * (0.8 + hash11(seed * 1.7) * 0.6) * (1.0 + distance_to_camera * 0.018);

	vec3 world_position = centre + side * VERTEX.x * width_here + axis * (VERTEX.y - 0.5) * length_here;
	VERTEX = (VIEW_MATRIX * vec4(world_position, 1.0)).xyz;
	NORMAL = normalize((VIEW_MATRIX * vec4(to_camera, 0.0)).xyz);

	float near = smoothstep(near_fade * 0.5, near_fade, distance_to_camera);
	float far = 1.0 - smoothstep(far_fade_start, far_fade_end, distance_to_camera);
	// Looking straight along a streak it would be a dot: it fades.
	float along_view = smoothstep(0.05, 0.35, side_length);
	float brightness = mix(0.45, 1.0, hash11(seed * 3.1));
	// Under a roof a drop is not drawn, however it got there.
	v_alpha = near * far * along_view * brightness * rain_openness(centre);
	v_variant = floor(hash11(seed * 5.3) * 7.999);
}

void fragment() {
	float streak = texture(streak_texture, vec3(UV, v_variant)).r;
	ALBEDO = rain_color.rgb;
	ALPHA = clamp(streak * v_alpha * opacity * rain_color.a, 0.0, 1.0);
	EMISSION = rain_color.rgb * emission_strength;
	ROUGHNESS = 1.0;
}

void light() {
	// A light behind the drop shines through it: lamp-lit rain glows.
	float behind = max(dot(normalize(LIGHT), -normalize(VIEW)), 0.0);
	DIFFUSE_LIGHT += LIGHT_COLOR * ATTENUATION * (pow(behind, 3.0) * scatter_strength + 0.12) * ALBEDO;
}
)";

// Where a drop lands: a crown of water thrown up (frames of
// Rain3D::_get_builtin_splash on a quad that turns to the camera) and a few
// droplets flung out of it, animated from the particle's age. The rings on the
// water are not drawn here: the wet surface shader makes them.
// Vertex colour: R = part (0 crown, 1 droplet), G = index.
const char *SPLASH_SHADER = R"(
shader_type spatial;
render_mode blend_mix, depth_draw_never, cull_disabled, specular_disabled, diffuse_lambert, skip_vertex_transform, rain_disabled;

uniform vec4 water_color : source_color = vec4(0.82, 0.88, 0.95, 1.0);
uniform sampler2DArray crown_texture : filter_linear_mipmap, repeat_disable;
uniform float crown_size = 0.08;
uniform float crown_seconds = 0.18;
uniform float splash_height = 0.14;
uniform float splash_opacity = 0.7;
uniform float droplet_size = 0.008;
uniform float impact_lifetime = 0.6;
uniform float density = 1.0;
uniform float emission_strength = 0.03;
uniform float scatter_strength = 1.6;
uniform float fade_start = 8.0;
uniform float fade_end = 14.0;
// The height field, as in the drop shader: a splash under a roof (the field
// a step behind, a roof that moved) is not drawn.
uniform sampler2D occlusion_texture : filter_linear, repeat_disable, hint_default_black;
uniform vec4 occlusion_origin = vec4(0.0);
uniform vec3 occlusion_extents = vec3(1.0);

varying float v_alpha;
varying float v_part;
varying float v_frame;
varying vec2 v_uv;

float hash21(vec2 p) {
	p = fract(p * vec2(123.34, 456.21));
	p += dot(p, p + 45.32);
	return fract(p.x * p.y);
}

// How open to the sky a point is: 1 in the open, 0 under a roof.
float rain_openness(vec3 p_world) {
	if (occlusion_origin.w < 0.5) {
		return 1.0;
	}
	vec3 uvw = (p_world - occlusion_origin.xyz) / (occlusion_extents * 2.0) + 0.5;
	if (uvw.x <= 0.0 || uvw.x >= 1.0 || uvw.z <= 0.0 || uvw.z >= 1.0 || uvw.y >= 1.0 || uvw.y <= 0.0) {
		return 1.0;
	}
	// Reversed depth from above: 1 is the top of the box.
	float roof_top = textureLod(occlusion_texture, uvw.xz, 0.0).r;
	float above_metres = (roof_top - uvw.y) * occlusion_extents.y * 2.0;
	float open = 1.0 - smoothstep(0.06, 0.3, above_metres);
	// Fade to "open" towards the sides of the box, so the edge never shows.
	float edge = min(min(uvw.x, 1.0 - uvw.x), min(uvw.z, 1.0 - uvw.z));
	return mix(1.0, open, smoothstep(0.0, 0.06, edge));
}

void vertex() {
	vec3 centre = MODEL_MATRIX[3].xyz;
	float age = clamp(INSTANCE_CUSTOM.y, 0.0, 1.0);
	float seconds = age * impact_lifetime;
	float random = hash21(centre.xz * 7.13 + centre.y);
	float part = COLOR.r;
	float index = COLOR.g;
	float distance_to_camera = distance(centre, CAMERA_POSITION_WORLD);
	float shown = step(random, density) * (1.0 - smoothstep(fade_start, fade_end, distance_to_camera));
	vec3 to_camera = normalize(CAMERA_POSITION_WORLD - centre);

	vec3 world_position;
	float alpha = 0.0;
	v_frame = 0.0;
	if (part < 0.5) {
		// The crown: stands on the ground and turns about the vertical to face
		// the camera. Its ground line is a fifth of the way up the frame.
		float t = seconds / crown_seconds;
		float size = crown_size * mix(0.7, 1.3, hash21(vec2(random, 3.7)));
		vec3 side = normalize(cross(vec3(0.0, 1.0, 0.0), to_camera) + vec3(0.0001, 0.0, 0.0));
		float up = 0.5 - VERTEX.z; // 0 at the bottom, 1 at the top.
		world_position = centre + side * VERTEX.x * size + vec3(0.0, (up - 0.2) * size, 0.0);
		v_frame = clamp(t, 0.0, 1.0) * 7.0;
		alpha = step(t, 1.0) * splash_opacity;
	} else {
		// A droplet flung up and out of the crown's rim, on a ballistic path.
		float angle = index * 1.13 + random * 6.28318;
		float speed = mix(0.6, 1.0, hash21(vec2(index, random * 31.0)));
		float spread = mix(0.15, 0.6, hash21(vec2(random * 17.0, index)));
		float flight = max(seconds - crown_seconds * 0.35, 0.0);
		float up_speed = sqrt(2.0 * 9.8 * splash_height) * speed;
		float height = up_speed * flight - 4.9 * flight * flight;
		vec3 droplet_centre = centre + vec3(cos(angle), 0.0, sin(angle)) * (crown_size * 0.3 + spread * flight) + vec3(0.0, max(height, 0.0) + crown_size * 0.3, 0.0);
		float vertical_speed = up_speed - 9.8 * flight;
		vec3 to_eye = normalize(CAMERA_POSITION_WORLD - droplet_centre);
		vec3 axis = normalize(vec3(cos(angle) * spread, vertical_speed, sin(angle) * spread) + vec3(0.0, 0.0001, 0.0));
		vec3 side = normalize(cross(axis, to_eye) + vec3(0.0001));
		// Motion blur: a little longer the faster it goes.
		float stretch = 1.0 + clamp(length(vec2(spread, vertical_speed)) * 0.25, 0.0, 2.0);
		world_position = droplet_centre + side * VERTEX.x * droplet_size * 2.0 + axis * VERTEX.z * droplet_size * 2.0 * stretch;
		alpha = (1.0 - age * age) * splash_opacity * step(0.0, height + 0.001) * step(0.0001, flight);
	}
	VERTEX = (VIEW_MATRIX * vec4(world_position, 1.0)).xyz;
	NORMAL = normalize((VIEW_MATRIX * vec4(to_camera, 0.0)).xyz);
	// A splash on a roof is in the open; one under it is not drawn. The step
	// up keeps the surface it landed on from sheltering it.
	v_alpha = alpha * shown * rain_openness(centre + vec3(0.0, 0.05, 0.0));
	v_part = part;
	v_uv = UV;
}

void fragment() {
	float shade;
	float coverage;
	if (v_part < 0.5) {
		// Blend two frames of the crown.
		float f0 = floor(v_frame);
		float f1 = min(f0 + 1.0, 7.0);
		vec4 a = texture(crown_texture, vec3(v_uv, f0));
		vec4 b = texture(crown_texture, vec3(v_uv, f1));
		vec4 c = mix(a, b, v_frame - f0);
		shade = c.r;
		coverage = c.a;
	} else {
		// A round droplet, brighter on its rim (it bends light round it).
		float r = length(v_uv - 0.5) * 2.0;
		coverage = smoothstep(1.0, 0.6, r);
		shade = mix(0.75, 1.0, smoothstep(0.2, 0.8, r));
	}
	ALBEDO = water_color.rgb * shade;
	ALPHA = clamp(coverage * v_alpha * water_color.a, 0.0, 1.0);
	EMISSION = water_color.rgb * shade * emission_strength;
	ROUGHNESS = 1.0;
}

void light() {
	// Lit water glows towards the camera when a light is behind it.
	float behind = max(dot(normalize(LIGHT), -normalize(VIEW)), 0.0);
	DIFFUSE_LIGHT += LIGHT_COLOR * ATTENUATION * (pow(behind, 3.0) * scatter_strength + 0.2) * ALBEDO;
}
)";

// Rain past the particles: the inside of a cylinder around the camera, with
// three layers of falling streaks at different sizes and speeds (the smaller
// and slower, the farther away it looks) and a faint haze.
const char *VEIL_SHADER = R"(
shader_type spatial;
render_mode blend_mix, depth_draw_never, cull_disabled, diffuse_lambert, specular_disabled, rain_disabled;

uniform vec4 rain_color : source_color = vec4(0.72, 0.78, 0.88, 1.0);
uniform float opacity = 0.5;
uniform float fall_speed = 13.0;
uniform float radius = 15.0;
uniform float bottom = -10.0;
uniform float top = 18.0;
uniform vec2 lean = vec2(0.0);
uniform float emission_strength = 0.06;
uniform float scatter_strength = 1.6;
// The height field, as in the drop shader. The veil is only a cylinder
// around the camera, so without this it rains and hazes inside every room:
// each fragment now asks whether it is under a roof, and fades out there.
// Seen through a window the veil outside is still in the open, and stays.
uniform sampler2D occlusion_texture : filter_linear, repeat_disable, hint_default_black;
uniform vec4 occlusion_origin = vec4(0.0);
uniform vec3 occlusion_extents = vec3(1.0);

varying vec3 v_world;

float hash11(float p) {
	p = fract(p * 0.1031);
	p *= p + 33.33;
	p *= p + p;
	return fract(p);
}

// How open to the sky a point is: 1 in the open, 0 under a roof.
float rain_openness(vec3 p_world) {
	if (occlusion_origin.w < 0.5) {
		return 1.0;
	}
	vec3 uvw = (p_world - occlusion_origin.xyz) / (occlusion_extents * 2.0) + 0.5;
	if (uvw.x <= 0.0 || uvw.x >= 1.0 || uvw.z <= 0.0 || uvw.z >= 1.0 || uvw.y >= 1.0 || uvw.y <= 0.0) {
		return 1.0;
	}
	// Reversed depth from above: 1 is the top of the box.
	float roof_top = textureLod(occlusion_texture, uvw.xz, 0.0).r;
	float above_metres = (roof_top - uvw.y) * occlusion_extents.y * 2.0;
	float open = 1.0 - smoothstep(0.06, 0.3, above_metres);
	// Fade to "open" towards the sides of the box, so the edge never shows.
	float edge = min(min(uvw.x, 1.0 - uvw.x), min(uvw.z, 1.0 - uvw.z));
	return mix(1.0, open, smoothstep(0.0, 0.06, edge));
}

float streaks(vec2 p, float columns, float speed, float length_fraction, float seed) {
	float column = floor(p.x * columns);
	float r = hash11(column * 1.37 + seed);
	float x = fract(p.x * columns) - 0.5;
	float width = smoothstep(0.5, 0.0, abs(x - (r - 0.5) * 0.6) * 2.4);
	float y = p.y * (0.6 + r * 0.5) + TIME * speed * (0.85 + r * 0.3) + r * 37.0;
	float cell = fract(y);
	float present = step(0.35, hash11(floor(y) * 3.1 + column * 0.71 + seed));
	float streak = smoothstep(0.0, 0.08, cell) * smoothstep(length_fraction, length_fraction * 0.4, cell);
	return width * streak * present;
}

void vertex() {
	v_world = (MODEL_MATRIX * vec4(VERTEX, 1.0)).xyz;
}

void fragment() {
	vec3 from_centre = v_world - NODE_POSITION_WORLD;
	float angle = atan(from_centre.z, from_centre.x) / 6.28318 + 0.5;
	float circumference = 6.28318 * radius;
	// Wind leans the streaks: the higher, the farther upwind.
	vec2 dir = normalize(vec2(from_centre.x, from_centre.z) + vec2(0.0001));
	float shear = dot(vec2(-dir.y, dir.x), lean);
	vec2 p = vec2(angle * circumference + from_centre.y * shear, from_centre.y);
	float rain = 0.0;
	rain += streaks(p * vec2(1.0, 0.09), 9.0, fall_speed * 0.09, 0.45, 1.0) * 0.55;
	rain += streaks(p * vec2(1.0, 0.13), 17.0, fall_speed * 0.12, 0.35, 7.0) * 0.4;
	rain += streaks(p * vec2(1.0, 0.2), 31.0, fall_speed * 0.18, 0.3, 13.0) * 0.3;
	float haze = 0.18;
	// Fades out at the top and bottom of the cylinder.
	float height_fade = smoothstep(bottom, bottom + 3.0, from_centre.y) * (1.0 - smoothstep(top * 0.2, top * 0.8, from_centre.y));
	// Only near the horizon: looking up, the veil's top edge would show (and
	// the streaks would smear); the particles fill the view there.
	float view_fade = 1.0 - smoothstep(0.12, 0.45, abs(normalize(v_world - CAMERA_POSITION_WORLD).y));
	ALBEDO = rain_color.rgb;
	ALPHA = clamp((rain + haze) * opacity * height_fade * view_fade * rain_openness(v_world), 0.0, 1.0);
	EMISSION = rain_color.rgb * emission_strength;
	NORMAL = vec3(0.0, 0.0, 1.0);
	ROUGHNESS = 1.0;
}

void light() {
	float behind = max(dot(normalize(LIGHT), -normalize(VIEW)), 0.0);
	DIFFUSE_LIGHT += LIGHT_COLOR * ATTENUATION * (pow(behind, 3.0) * scatter_strength + 0.12) * ALBEDO;
}
)";

// A lightning bolt: lines (VERTEX = point, NORMAL = direction of the line,
// UV.x = side, UV.y = width, COLOR.a = brightness) widened to face the camera.
// A white hot core in a colored glow.
const char *BOLT_SHADER = R"(
shader_type spatial;
render_mode blend_add, unshaded, depth_draw_never, cull_disabled, skip_vertex_transform, rain_disabled, shadows_disabled;

uniform vec4 bolt_color : source_color = vec4(0.78, 0.86, 1.0, 1.0);
uniform float energy = 0.0;
uniform float width = 1.2;

varying float v_across;
varying float v_brightness;

void vertex() {
	vec3 p = (MODEL_MATRIX * vec4(VERTEX, 1.0)).xyz;
	vec3 dir = normalize((MODEL_MATRIX * vec4(NORMAL, 0.0)).xyz);
	vec3 to_camera = CAMERA_POSITION_WORLD - p;
	float d = length(to_camera);
	vec3 side = normalize(cross(dir, to_camera / max(d, 0.001)) + vec3(0.0, 0.0, 0.0001));
	// Never thinner than about two pixels.
	float w = max(width * UV.y, d * 0.0025);
	p += side * UV.x * w;
	VERTEX = (VIEW_MATRIX * vec4(p, 1.0)).xyz;
	v_across = UV.x;
	v_brightness = COLOR.a;
}

void fragment() {
	float a = abs(v_across);
	float core = smoothstep(0.35, 0.0, a);
	float glow = pow(1.0 - a, 2.0) * 0.5;
	ALBEDO = mix(bolt_color.rgb, vec3(1.0), core * 0.8) * (core * 3.0 + glow) * energy * v_brightness;
	ALPHA = 1.0;
}
)";

// Strengths for the presets: drizzle, rain, downpour, storm.
struct PresetValues {
	float intensity, fall_speed, drop_length, drop_width, drop_opacity;
	float wind, gusts, gust_speed;
	float splash_amount, splash_size, splash_height, splash_opacity;
	bool lightning;
	float lightning_min, lightning_max, lightning_strength;
	float max_wetness, max_puddles, wetting_time, drying_time, sound_db;
};

const PresetValues PRESETS[Rain3D::PRESET_MAX] = {
	{ 0.3, 9.0, 0.6, 0.008, 0.5, 0.04, 0.1, 0.4, 0.5, 0.05, 0.05, 0.4, false, 25.0, 70.0, 1.0, 0.55, 0.15, 60.0, 90.0, -14.0 },
	{ 0.65, 13.0, 0.9, 0.011, 0.7, 0.08, 0.3, 0.4, 0.8, 0.07, 0.14, 0.7, false, 25.0, 70.0, 1.0, 1.0, 0.6, 30.0, 120.0, -6.0 },
	{ 1.0, 14.0, 1.1, 0.013, 0.8, 0.12, 0.35, 0.4, 1.0, 0.08, 0.17, 0.8, true, 30.0, 80.0, 1.0, 1.0, 0.85, 12.0, 150.0, -3.0 },
	{ 1.0, 15.5, 1.3, 0.014, 0.9, 0.42, 0.8, 0.7, 1.0, 0.09, 0.2, 0.85, true, 7.0, 28.0, 1.2, 1.0, 1.0, 8.0, 180.0, -1.0 },
};

// Per quality: radius of the drops around the camera, drops and splashes at
// full rain, the height field (resolution, size) and whether it is drawn again
// every frame.
struct QualityValues {
	float radius;
	int drops;
	int splashes;
	GPUParticlesCollisionHeightField3D::Resolution resolution;
	float size;
	bool always;
};

const QualityValues QUALITY[RSE::RAIN_QUALITY_MAX] = {
	{ 9.0, 2500, 0, GPUParticlesCollisionHeightField3D::RESOLUTION_512, 24.0, false },
	{ 12.0, 5000, 2500, GPUParticlesCollisionHeightField3D::RESOLUTION_1024, 32.0, false },
	{ 15.0, 9000, 4500, GPUParticlesCollisionHeightField3D::RESOLUTION_1024, 40.0, true },
	{ 18.0, 15000, 7500, GPUParticlesCollisionHeightField3D::RESOLUTION_2048, 48.0, true },
};

// One crown quad and five droplet quads, flat in XZ (the shader stands them up).
Ref<ArrayMesh> make_splash_mesh() {
	PackedVector3Array vertices;
	PackedVector2Array uvs;
	PackedColorArray colors;
	PackedInt32Array indices;
	Color quads[6] = { Color(0, 0, 0, 1) };
	for (int i = 0; i < 5; i++) {
		quads[1 + i] = Color(1, i, 0, 1);
	}
	const Vector2 corners[4] = { Vector2(-0.5, -0.5), Vector2(0.5, -0.5), Vector2(0.5, 0.5), Vector2(-0.5, 0.5) };
	for (const Color &c : quads) {
		int base = vertices.size();
		for (const Vector2 &corner : corners) {
			vertices.push_back(Vector3(corner.x, 0.0, corner.y));
			uvs.push_back(corner + Vector2(0.5, 0.5));
			colors.push_back(c);
		}
		for (int k : { 0, 1, 2, 0, 2, 3 }) {
			indices.push_back(base + k);
		}
	}
	Array arrays;
	arrays.resize(Mesh::ARRAY_MAX);
	arrays[Mesh::ARRAY_VERTEX] = vertices;
	arrays[Mesh::ARRAY_TEX_UV] = uvs;
	arrays[Mesh::ARRAY_COLOR] = colors;
	arrays[Mesh::ARRAY_INDEX] = indices;
	Ref<ArrayMesh> mesh;
	mesh.instantiate();
	mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, arrays);
	return mesh;
}

Ref<ShaderMaterial> make_material(const char *p_code) {
	Ref<Shader> shader;
	shader.instantiate();
	shader->set_code(String::utf8(p_code));
	Ref<ShaderMaterial> material;
	material.instantiate();
	material->set_shader(shader);
	return material;
}

Vector<uint8_t> to_vector(const unsigned char *p_data, int p_size) {
	Vector<uint8_t> v;
	v.resize(p_size);
	memcpy(v.ptrw(), p_data, p_size);
	return v;
}

float smoothstepf(float p_from, float p_to, float p_value) {
	float t = CLAMP((p_value - p_from) / (p_to - p_from), 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

} // namespace

// Built in resources, shared by every Rain3D.

// Eight rain streaks, as a camera sees a falling drop in a frame: motion
// blurred into a line with soft ends, a bright core in a fainter halo (the
// drop is a little lens), and beads along it where the drop wobbles
// (oscillates) as it falls (after Garg and Nayar's rain streak study). Made
// here rather than loaded: there is no openly licensed set like it.
Ref<Texture2DArray> Rain3D::_get_builtin_streaks() {
	if (builtin_streaks.is_valid()) {
		return builtin_streaks;
	}
	const int width = 16;
	const int height = 256;
	RandomPCG rng(0x53545245u);
	Vector<Ref<Image>> layers;
	for (int n = 0; n < 8; n++) {
		const float cycles = 2.5f + rng.randf() * 4.0f;
		const float phase = rng.randf() * Math::TAU;
		const float beads = 0.12f + rng.randf() * 0.28f;
		const float wobble = (rng.randf() - 0.5f) * 0.14f;
		const float wobble_cycles = 0.4f + rng.randf() * 0.8f;
		const float head_boost = rng.randf() * 0.35f;
		const float core_width = 0.24f + rng.randf() * 0.08f;
		Vector<uint8_t> data;
		data.resize(width * height);
		uint8_t *w = data.ptrw();
		for (int y = 0; y < height; y++) {
			// v = 0 is the head (the drop now), 1 the end of the tail.
			const float v = (y + 0.5f) / height;
			float along = smoothstepf(0.0f, 0.05f, v) * smoothstepf(1.0f, 0.75f, v) * (1.0f - 0.45f * smoothstepf(0.25f, 1.0f, v));
			along *= 1.0f - beads * (0.5f + 0.5f * Math::sin(v * cycles * Math::TAU + phase));
			along *= 1.0f + head_boost * (1.0f - v);
			const float centre = 0.5f + wobble * Math::sin(v * wobble_cycles * Math::TAU + phase);
			for (int x = 0; x < width; x++) {
				const float d = ((x + 0.5f) / width - centre) * 2.0f;
				const float core = Math::exp(-(d * d) / (core_width * core_width));
				const float halo = 0.28f * Math::exp(-(d * d) / 0.36f);
				const float edge = smoothstepf(1.0f, 0.8f, Math::abs(d));
				w[y * width + x] = uint8_t(CLAMP((core + halo) * along * edge, 0.0f, 1.0f) * 255.0f + 0.5f);
			}
		}
		Ref<Image> image = Image::create_from_data(width, height, false, Image::FORMAT_L8, data);
		image->generate_mipmaps();
		layers.push_back(image);
	}
	builtin_streaks.instantiate();
	builtin_streaks->create_from_images(layers);
	return builtin_streaks;
}

// Eight frames of the crown a drop throws up where it lands: a thin wall of
// water that rises and spreads, jets at its rim that throw off droplets, then
// falls back. Drawn as seen a little from above (the ring is an ellipse), the
// wall brightest where it is seen edge on. RGB = how bright, A = coverage. The
// ground line is a fifth of the way up the frame.
Ref<Texture2DArray> Rain3D::_get_builtin_splash() {
	if (builtin_splash.is_valid()) {
		return builtin_splash;
	}
	const int size = 64;
	const int jets = 11;
	RandomPCG rng(0x53504c41u);
	float jet_angle[jets], jet_length[jets], jet_lean[jets];
	for (int k = 0; k < jets; k++) {
		jet_angle[k] = (k + rng.randf() * 0.6f) * Math::TAU / jets;
		jet_length[k] = 0.4f + rng.randf() * 0.6f;
		jet_lean[k] = 0.2f + rng.randf() * 0.35f;
	}
	const float ground = 0.2f; // Of the frame, from the bottom.
	const float squash = 0.25f; // How flat the ring looks.

	Vector<Ref<Image>> layers;
	for (int f = 0; f < 8; f++) {
		const float t = (f + 0.5f) / 8.0f;
		const float radius = 0.3f + 0.5f * Math::pow(t, 0.6f); // Half widths of the frame.
		const float rise = 0.45f * Math::pow(Math::sin(float(Math::PI) * MIN(t * 1.15f, 1.0f)), 0.7f);
		const float fade = 1.0f - smoothstepf(0.7f, 1.0f, t);
		const float wall_alpha = 0.22f * (1.0f - 0.5f * t) * fade;

		Vector<uint8_t> data;
		data.resize(size * size * 4);
		uint8_t *w = data.ptrw();
		for (int py = 0; py < size; py++) {
			for (int px = 0; px < size; px++) {
				float light_sum = 0.0f;
				float cover_sum = 0.0f;
				// 3 x 3 samples a pixel.
				for (int sy = 0; sy < 3; sy++) {
					for (int sx = 0; sx < 3; sx++) {
						const float x = ((px + (sx + 0.5f) / 3.0f) / size) * 2.0f - 1.0f;
						const float y = 1.0f - (py + (sy + 0.5f) / 3.0f) / size; // 0 bottom, 1 top.
						float cover = 0.0f;
						float bright = 0.0f;
						auto add = [&](float p_alpha, float p_bright) {
							// Layers of water over each other.
							bright = (bright * cover + p_bright * p_alpha * (1.0f - cover)) / MAX(cover + p_alpha * (1.0f - cover), 0.0001f);
							cover = cover + p_alpha * (1.0f - cover);
						};
						if (Math::abs(x) < radius) {
							const float s = Math::sqrt(radius * radius - x * x) * squash;
							const float edge_on = Math::pow(Math::abs(x) / radius, 6.0f);
							// Back of the wall, then the front over it.
							for (int side = 0; side < 2; side++) {
								const float base = ground + (side == 0 ? s : -s);
								const float h = (y - base) / MAX(rise, 0.001f);
								if (h >= 0.0f && h <= 1.0f) {
									// Thinner towards its lip, which is bright.
									const float lip = smoothstepf(0.75f, 1.0f, h);
									// Clear water: hardly there face on, bright seen edge on and at the lip.
									add((wall_alpha * (1.0f - 0.45f * h) * (side == 0 ? 0.6f : 1.0f)) * (1.0f + 2.5f * edge_on) + lip * 0.4f * fade, (side == 0 ? 0.55f : 0.75f) + 0.25f * edge_on + 0.25f * lip);
								}
							}
						}
						// The pool at its foot, early on.
						{
							const float ex = x / MAX(radius * 0.9f, 0.001f);
							const float ey = (y - ground) / MAX(radius * squash * 0.9f, 0.001f);
							if (ex * ex + ey * ey < 1.0f) {
								add(0.3f * (1.0f - smoothstepf(0.0f, 0.4f, t)), 0.8f);
							}
						}
						// Jets at the rim, and the droplets they throw off.
						for (int k = 0; k < jets; k++) {
							const float c = Math::cos(jet_angle[k]);
							const float sn = Math::sin(jet_angle[k]);
							const float bx = radius * c;
							const float by = ground + radius * squash * sn + rise;
							const float len = rise * jet_length[k] * 0.8f * smoothstepf(0.15f, 0.5f, t);
							const float tx = bx + c * jet_lean[k] * len;
							const float ty = by + len;
							// Distance to the jet's line.
							const float vx = tx - bx, vy = ty - by;
							const float l2 = MAX(vx * vx + vy * vy, 0.00001f);
							const float along = CLAMP(((x - bx) * vx + (y - by) * vy) / l2, 0.0f, 1.0f);
							const float dx = x - (bx + vx * along), dy = y - (by + vy * along);
							const float width = 0.035f * (1.0f - along * 0.5f);
							const float back = sn > 0.0f ? 0.7f : 1.0f;
							if (len > 0.001f && dx * dx + dy * dy < width * width) {
								add(0.8f * fade * back, 0.95f);
							}
							// A droplet pinched off the tip, flying on.
							if (t > 0.4f) {
								const float fly = (t - 0.4f) * 0.6f;
								const float ddx = x - (tx + c * jet_lean[k] * fly);
								const float ddy = y - (ty + fly * (1.0f - t) * 1.2f);
								const float r = 0.04f * jet_length[k];
								if (ddx * ddx + ddy * ddy < r * r) {
									add(0.9f * fade * back, 1.0f);
								}
							}
						}
						light_sum += bright * cover;
						cover_sum += cover;
					}
				}
				const float cover = cover_sum / 9.0f;
				const float bright = cover_sum > 0.0f ? light_sum / cover_sum : 0.0f;
				// RGBA rather than LA: a texture array has no swizzle for LA.
				const uint8_t l = uint8_t(CLAMP(bright, 0.0f, 1.0f) * 255.0f + 0.5f);
				w[(py * size + px) * 4 + 0] = l;
				w[(py * size + px) * 4 + 1] = l;
				w[(py * size + px) * 4 + 2] = l;
				w[(py * size + px) * 4 + 3] = uint8_t(CLAMP(cover, 0.0f, 1.0f) * 255.0f + 0.5f);
			}
		}
		Ref<Image> image = Image::create_from_data(size, size, false, Image::FORMAT_RGBA8, data);
		image->generate_mipmaps();
		layers.push_back(image);
	}
	builtin_splash.instantiate();
	builtin_splash->create_from_images(layers);
	return builtin_splash;
}

void Rain3D::_load_builtin_sounds() {
	if (builtin_sounds_loaded) {
		return;
	}
	builtin_sounds_loaded = true;
#ifdef MODULE_VORBIS_ENABLED
	struct Source {
		const unsigned char *data;
		int size;
		bool loop;
	};
	const Source sources[10] = {
		{ _rain_asset_rain_light, _rain_asset_rain_light_size, true },
		{ _rain_asset_rain_medium, _rain_asset_rain_medium_size, true },
		{ _rain_asset_rain_heavy, _rain_asset_rain_heavy_size, true },
		{ _rain_asset_rain_window, _rain_asset_rain_window_size, true },
		{ _rain_asset_thunder_near_1, _rain_asset_thunder_near_1_size, false },
		{ _rain_asset_thunder_near_2, _rain_asset_thunder_near_2_size, false },
		{ _rain_asset_thunder_far_1, _rain_asset_thunder_far_1_size, false },
		{ _rain_asset_thunder_far_2, _rain_asset_thunder_far_2_size, false },
		{ _rain_asset_thunder_far_3, _rain_asset_thunder_far_3_size, false },
		{ _rain_asset_thunder_rolling, _rain_asset_thunder_rolling_size, false },
	};
	for (int i = 0; i < 10; i++) {
		Ref<AudioStreamOggVorbis> ogg = AudioStreamOggVorbis::load_from_buffer(to_vector(sources[i].data, sources[i].size));
		if (ogg.is_valid()) {
			ogg->set_loop(sources[i].loop);
			builtin_sounds[i] = ogg;
		}
	}
#endif
}

void Rain3D::free_static_resources() {
	builtin_streaks.unref();
	builtin_splash.unref();
	for (Ref<AudioStream> &sound : builtin_sounds) {
		sound.unref();
	}
	builtin_sounds_loaded = false;
}

// Building.

void Rain3D::_build() {
	if (built) {
		return;
	}
	built = true;
	const uint32_t own_layer = 1u << (rain_layer - 1);
#ifdef TOOLS_ENABLED
	// View Rain as it was left last time, from the first frame rather than
	// the first poll.
	if (Engine::get_singleton()->is_editor_hint()) {
		editor_rain_shown = EDITOR_GET("editors/3d/show_rain");
	}
#endif

	splashes = memnew(GPUParticles3D);
	splashes->set_name("Splashes");
	splashes->set_as_top_level(true);
	splashes->set_emitting(false);
	splashes->set_use_local_coordinates(false);
	splashes->set_fixed_fps(60);
	splashes->set_draw_pass_mesh(0, make_splash_mesh());
	splash_process.instantiate();
	splash_process->set_gravity(Vector3());
	splash_process->set_param_min(ParticleProcessMaterial::PARAM_INITIAL_LINEAR_VELOCITY, 0.0);
	splash_process->set_param_max(ParticleProcessMaterial::PARAM_INITIAL_LINEAR_VELOCITY, 0.0);
	// A landing drop is born a step inside the surface with the drop's speed and
	// collides at once with no bounce: it ends up lying on whatever was hit.
	splash_process->set_collision_mode(ParticleProcessMaterial::COLLISION_RIGID);
	splash_process->set_collision_bounce(0.0);
	splash_process->set_collision_friction(1.0);
	splashes->set_process_material(splash_process);
	splash_material = make_material(SPLASH_SHADER);
	splashes->set_material_override(splash_material);
	add_child(splashes, false, INTERNAL_MODE_FRONT);

	drops = memnew(GPUParticles3D);
	drops->set_name("Drops");
	drops->set_as_top_level(true);
	drops->set_use_local_coordinates(false);
	drops->set_fixed_fps(60);
	drops->set_interpolate(true);
	drop_process.instantiate();
	drop_process->set_emission_shape(ParticleProcessMaterial::EMISSION_SHAPE_BOX);
	drop_process->set_spread(1.0);
	drop_process->set_gravity(Vector3());
	drop_process->set_particle_flag(ParticleProcessMaterial::PARTICLE_FLAG_ALIGN_Y_TO_VELOCITY, true);
	drop_process->set_collision_mode(ParticleProcessMaterial::COLLISION_HIDE_ON_CONTACT);
	drop_process->set_sub_emitter_mode(ParticleProcessMaterial::SUB_EMITTER_AT_COLLISION);
	drop_process->set_sub_emitter_amount_at_collision(1);
	drop_process->set_sub_emitter_keep_velocity(true);
	drops->set_process_material(drop_process);
	Ref<QuadMesh> quad;
	quad.instantiate();
	quad->set_size(Size2(1, 1));
	drops->set_draw_pass_mesh(0, quad);
	drop_material = make_material(DROP_SHADER);
	drops->set_material_override(drop_material);
	drops->set_sub_emitter(NodePath("../Splashes"));
	add_child(drops, false, INTERNAL_MODE_FRONT);

	// The scene seen from above around the camera: stops the drops, and tells
	// the renderer what is under a roof.
	height_field = memnew(GPUParticlesCollisionHeightField3D);
	height_field->set_name("Occlusion");
	height_field->set_as_top_level(true);
	add_child(height_field, false, INTERNAL_MODE_FRONT);

	veil = memnew(MeshInstance3D);
	veil->set_name("DistantRain");
	veil->set_as_top_level(true);
	Ref<CylinderMesh> cylinder;
	cylinder.instantiate();
	cylinder->set_radial_segments(48);
	cylinder->set_rings(1);
	cylinder->set_cap_top(false);
	cylinder->set_cap_bottom(false);
	veil->set_mesh(cylinder);
	veil_material = make_material(VEIL_SHADER);
	veil->set_material_override(veil_material);
	add_child(veil, false, INTERNAL_MODE_FRONT);

	bolt = memnew(MeshInstance3D);
	bolt->set_name("Bolt");
	bolt->set_as_top_level(true);
	bolt->set_visible(false);
	bolt->set_extra_cull_margin(100.0);
	bolt_material = make_material(BOLT_SHADER);
	bolt->set_material_override(bolt_material);
	add_child(bolt, false, INTERNAL_MODE_FRONT);

	GeometryInstance3D *own[4] = { drops, splashes, veil, bolt };
	for (GeometryInstance3D *instance : own) {
		instance->set_layer_mask(own_layer);
		instance->set_cast_shadows_setting(GeometryInstance3D::SHADOW_CASTING_SETTING_OFF);
		instance->set_gi_mode(GeometryInstance3D::GI_MODE_DISABLED);
		instance->set_rain_wettable(false);
	}

	// The height field's texture for the shaders' roof test. It has no
	// texture until the field is first drawn; until then the origin's w is 0
	// and the shaders count everything as open sky.
	occlusion_texture.instantiate();
	ShaderMaterial *roof_tested[3] = { drop_material.ptr(), splash_material.ptr(), veil_material.ptr() };
	for (ShaderMaterial *material : roof_tested) {
		material->set_shader_parameter("occlusion_texture", occlusion_texture);
		material->set_shader_parameter("occlusion_origin", Vector4());
		material->set_shader_parameter("occlusion_extents", Vector3(1, 1, 1));
	}

	flash_light = memnew(DirectionalLight3D);
	flash_light->set_name("LightningLight");
	flash_light->set_as_top_level(true);
	flash_light->set_param(Light3D::PARAM_ENERGY, 0.0);
	flash_light->set_shadow(true);
	flash_light->set_shadow_mode(DirectionalLight3D::SHADOW_PARALLEL_2_SPLITS);
	flash_light->set_param(Light3D::PARAM_SHADOW_MAX_DISTANCE, 60.0);
	flash_light->set_sky_mode(DirectionalLight3D::SKY_MODE_LIGHT_ONLY);
	flash_light->set_bake_mode(Light3D::BAKE_DISABLED);
	flash_light->set_visible(false);
	add_child(flash_light, false, INTERNAL_MODE_FRONT);

	const char *loop_names[4] = { "RainLight", "RainMedium", "RainHeavy", "RainSheltered" };
	for (int i = 0; i < 4; i++) {
		loop_players[i] = memnew(AudioStreamPlayer);
		loop_players[i]->set_name(loop_names[i]);
		loop_players[i]->set_volume_db(-80.0);
		add_child(loop_players[i], false, INTERNAL_MODE_FRONT);
	}
	next_strike = _roll_interval();
}

void Rain3D::_apply_quality() {
	if (!built) {
		return;
	}
	applied_quality = CLAMP((int)RS::get_singleton()->rain_get_quality(), 0, (int)RSE::RAIN_QUALITY_MAX - 1);
	const QualityValues &q = QUALITY[applied_quality];
	radius = q.radius;
	const uint32_t own_layer = 1u << (rain_layer - 1);
	const float total_height = rain_height + fall_below;
	// Strong wind makes the drops travel farther before they land.
	const float max_lean = wind_strength * (1.0 + wind_gusts * 2.0);
	const float lifetime = total_height / MAX(fall_speed, 1.0f) * Math::sqrt(1.0f + max_lean * max_lean) * 1.05;
	const float reach = radius + max_lean * total_height + 2.0;

	drops->set_amount(q.drops);
	drops->set_lifetime(lifetime);
	drops->set_pre_process_time(lifetime);
	drops->set_visibility_aabb(AABB(Vector3(-reach, -total_height - 2.0, -reach), Vector3(reach * 2.0, total_height + 6.0, reach * 2.0)));
	drop_process->set_emission_box_extents(Vector3(radius, 0.05, radius));
	drop_process->set_param_min(ParticleProcessMaterial::PARAM_INITIAL_LINEAR_VELOCITY, fall_speed * 0.95);
	drop_process->set_param_max(ParticleProcessMaterial::PARAM_INITIAL_LINEAR_VELOCITY, fall_speed * 1.05);
	drop_process->set_sub_emitter_mode(q.splashes > 0 ? ParticleProcessMaterial::SUB_EMITTER_AT_COLLISION : ParticleProcessMaterial::SUB_EMITTER_DISABLED);
	GeometryInstance3D *own[4] = { drops, splashes, veil, bolt };
	for (GeometryInstance3D *instance : own) {
		instance->set_layer_mask(own_layer);
	}

	splashes->set_amount(MAX(q.splashes, 1));
	splashes->set_lifetime(0.6);
	splashes->set_visibility_aabb(AABB(Vector3(-reach, -fall_below - 2.0, -reach), Vector3(reach * 2.0, total_height + 4.0, reach * 2.0)));

	height_field->set_resolution(q.resolution);
	height_field->set_size(Vector3(q.size, total_height + 6.0, q.size));
	height_field->set_heightfield_mask(collision_mask & ~own_layer);
	height_field->set_cull_mask(own_layer);
	height_field->set_update_mode((q.always || always_update_occlusion) ? GPUParticlesCollisionHeightField3D::UPDATE_MODE_ALWAYS : GPUParticlesCollisionHeightField3D::UPDATE_MODE_WHEN_MOVED);

	Ref<CylinderMesh> cylinder = veil->get_mesh();
	if (cylinder.is_valid()) {
		cylinder->set_top_radius(radius);
		cylinder->set_bottom_radius(radius);
		cylinder->set_height(total_height);
	}

	// The light of a flash needs shadows (or a roof would not keep it out), so
	// on Low there is no light, only the sky.
	flash_light->set_shadow(applied_quality >= RSE::RAIN_QUALITY_MEDIUM);

	_apply_looks();
	_apply_wind(0.0);
	have_anchor = false;
	_update_anchor(true);
	applied_ratio = -1.0;
}

void Rain3D::_apply_looks() {
	if (!built) {
		return;
	}
	drop_material->set_shader_parameter("rain_color", drop_color);
	drop_material->set_shader_parameter("streak_texture", _get_builtin_streaks());
	drop_material->set_shader_parameter("streak_length", drop_length);
	drop_material->set_shader_parameter("streak_width", drop_width);
	drop_material->set_shader_parameter("opacity", drop_opacity);
	drop_material->set_shader_parameter("emission_strength", drop_glow);
	drop_material->set_shader_parameter("scatter_strength", drop_light_scatter);
	drop_material->set_shader_parameter("far_fade_start", radius * 0.55);
	drop_material->set_shader_parameter("far_fade_end", radius * 0.95);

	splash_material->set_shader_parameter("water_color", drop_color.lerp(Color(1, 1, 1), 0.45));
	splash_material->set_shader_parameter("crown_texture", _get_builtin_splash());
	splash_material->set_shader_parameter("crown_size", splash_size);
	splash_material->set_shader_parameter("splash_height", splash_height);
	splash_material->set_shader_parameter("splash_opacity", splash_opacity * 0.6f);
	splash_material->set_shader_parameter("emission_strength", drop_glow * 0.5f);
	splash_material->set_shader_parameter("scatter_strength", drop_light_scatter);
	splash_material->set_shader_parameter("droplet_size", splash_size * 0.09f);
	splash_material->set_shader_parameter("density", splash_amount);
	splash_material->set_shader_parameter("fade_start", radius * 0.6);
	splash_material->set_shader_parameter("fade_end", radius * 0.95);

	veil_material->set_shader_parameter("rain_color", drop_color);
	veil_material->set_shader_parameter("fall_speed", fall_speed);
	veil_material->set_shader_parameter("radius", radius);
	veil_material->set_shader_parameter("bottom", -(rain_height + fall_below) * 0.5);
	veil_material->set_shader_parameter("top", (rain_height + fall_below) * 0.5);
	veil_material->set_shader_parameter("emission_strength", drop_glow);
	veil_material->set_shader_parameter("scatter_strength", drop_light_scatter);

	bolt_material->set_shader_parameter("bolt_color", lightning_color);
	flash_light->set_color(lightning_color);

	// No texture of the game's own: the renderer's built-in ripples.
	RS::get_singleton()->rain_set_ripple_texture(rain, ripple_texture.is_valid() ? ripple_texture->get_rid() : RID(), ripple_fps, ripple_size);
}

void Rain3D::_apply_wind(float p_gust) {
	const float heading = Math::deg_to_rad(wind_direction);
	const float lean = wind_strength * (1.0 + p_gust * wind_gusts * 2.0);
	const Vector3 across(Math::sin(heading), 0.0, Math::cos(heading));
	wind_velocity = across * lean * fall_speed;
	if (!built) {
		return;
	}
	drop_process->set_direction((across * lean + Vector3(0, -1, 0)).normalized());
	veil_material->set_shader_parameter("lean", Vector2(across.x, across.z) * lean);
}

// Every frame.

Camera3D *Rain3D::_get_camera() const {
#ifdef TOOLS_ENABLED
	if (Engine::get_singleton()->is_editor_hint() && Node3DEditor::get_singleton()) {
		Node3DEditorViewport *viewport = Node3DEditor::get_singleton()->get_editor_viewport(0);
		if (viewport) {
			return viewport->get_camera_3d();
		}
	}
#endif
	Viewport *viewport = get_viewport();
	return viewport ? viewport->get_camera_3d() : nullptr;
}

bool Rain3D::_is_running_game() const {
	return !Engine::get_singleton()->is_editor_hint();
}

void Rain3D::_update_anchor(bool p_force) {
	if (!built || !is_inside_tree()) {
		return;
	}
	Vector3 position = get_global_position();
	Node3D *target = follow_target.is_empty() ? nullptr : Object::cast_to<Node3D>(get_node_or_null(follow_target));
	if (target) {
		position = target->get_global_position();
	} else if (Camera3D *camera = _get_camera()) {
		position = camera->get_global_position();
	}
	// A jump (a teleport, an elevator): the rain left behind is started again.
	const bool jumped = have_anchor && position.distance_to(anchor) > radius * 1.5;
	anchor = position;

	// The drops start upwind, so with the wind they still fall around the camera.
	const Vector3 upwind = -wind_velocity / MAX(fall_speed, 1.0f) * rain_height;
	drops->set_global_position(anchor + Vector3(0, rain_height, 0) + upwind);
	splashes->set_global_position(anchor);
	veil->set_global_position(anchor + Vector3(0, (rain_height - fall_below) * 0.5, 0));

	// The height field moves in whole metres, so it is not drawn again for
	// every step the camera takes.
	const Vector3 snapped(Math::round(anchor.x), Math::round(anchor.y * 0.5f) * 2.0f + (rain_height - fall_below) * 0.5f, Math::round(anchor.z));
	if (p_force || !height_field->get_global_position().is_equal_approx(snapped)) {
		height_field->set_global_transform(Transform3D(Basis(), snapped));
		RS::get_singleton()->rain_set_occlusion(rain, height_field->get_base(), height_field->get_global_transform());
		// The shaders' roof test follows the field. Asking the renderer for
		// the texture waits for it, so that only happens when forced (the
		// quality, and so the resolution, just changed) or while there is
		// no texture yet; a snap only moves the box.
		_update_occlusion_uniforms(p_force);
	}

	if (jumped || !have_anchor) {
		drops->restart();
		splashes->restart();
		splashes->set_emitting(false);
	}
	have_anchor = true;
}

void Rain3D::_update_occlusion_uniforms(bool p_fetch_texture) {
	if (!built) {
		return;
	}
	if (p_fetch_texture) {
		const RID texture = RS::get_singleton()->particles_collision_get_heightfield_texture(height_field->get_base());
		if (texture != occlusion_texture_rid) {
			occlusion_texture_rid = texture;
			// An invalid RID clears it: the old texture is gone (a new
			// resolution makes a new one) and must not be sampled. Clearing
			// frees the wrapper the materials were given, so they are handed
			// it again below and pick up a placeholder until the new field
			// is drawn. A valid texture replaces the placeholder's contents
			// in place, so the materials need no telling then.
			occlusion_texture->set_texture_rd_rid(texture);
			if (texture.is_null()) {
				ShaderMaterial *roof_tested[3] = { drop_material.ptr(), splash_material.ptr(), veil_material.ptr() };
				for (ShaderMaterial *material : roof_tested) {
					material->set_shader_parameter("occlusion_texture", occlusion_texture);
				}
			}
		}
	}
	// The field is never turned or scaled (see _update_anchor), so its box is
	// its size halved around where it sits, as the renderer works it out for
	// the wet surfaces.
	const Vector3 origin = height_field->get_global_position();
	const Vector3 extents = height_field->get_size() * 0.5;
	const Vector4 origin_uniform(origin.x, origin.y, origin.z, occlusion_texture_rid.is_valid() ? 1.0 : 0.0);
	ShaderMaterial *roof_tested[3] = { drop_material.ptr(), splash_material.ptr(), veil_material.ptr() };
	for (ShaderMaterial *material : roof_tested) {
		material->set_shader_parameter("occlusion_origin", origin_uniform);
		material->set_shader_parameter("occlusion_extents", extents);
	}
}

bool Rain3D::_editor_rain_hidden() const {
	return !editor_rain_shown && !_is_running_game();
}

void Rain3D::_update_weather(float p_delta) {
	if (fade_target >= 0.0) {
		intensity = Math::move_toward(intensity, fade_target, fade_speed * p_delta);
		if (Math::is_equal_approx(intensity, fade_target)) {
			intensity = fade_target;
			fade_target = -1.0;
		}
	}
	if (!wetness_follows_rain) {
		return;
	}
	const float rain_now = get_effective_intensity();
	// Even light rain soaks everything in the end; puddles need it to pour.
	const float wet_target = max_wetness * MIN(1.0f, rain_now * 2.0f);
	const float puddle_target = max_puddles * rain_now;
	if (!_is_running_game()) {
		// The editor shows how it looks once it has rained a while, in shadow
		// values: the exported wetness and puddles are the game's to set, and
		// looking at a scene must not change or dirty what is saved in it.
		editor_wetness = wet_target;
		editor_puddles = puddle_target;
		return;
	}
	if (wet_target > wetness) {
		wetness = MIN(wet_target, wetness + p_delta / MAX(wetting_time, 0.1f));
	} else {
		wetness = MAX(wet_target, wetness - p_delta / MAX(drying_time, 0.1f));
	}
	if (puddle_target > puddles) {
		puddles = MIN(puddle_target, puddles + p_delta / MAX(puddle_fill_time, 0.1f));
	} else {
		puddles = MAX(puddle_target, puddles - p_delta / MAX(drying_time * 1.5f, 0.1f));
	}
}

void Rain3D::_update_renderer() {
	if (!built) {
		return;
	}
	// View Rain off in the editor: no drops, splashes, veil, bolt or wet
	// surfaces there, however hard the scene says it is raining. The game
	// never reads that switch.
	const bool editor_hidden = _editor_rain_hidden();
	const bool shown = is_inside_tree() && is_visible_in_tree() && !editor_hidden;
	const float rain_now = shown ? get_effective_intensity() : 0.0;
	// In the editor the wetness preview is the shadow values (see
	// _update_weather), unless the game sets wetness itself.
	const bool preview = !_is_running_game() && wetness_follows_rain;
	RS::get_singleton()->rain_set_weather(rain, rain_now, shown ? (preview ? editor_wetness : wetness) : 0.0, shown ? (preview ? editor_puddles : puddles) : 0.0);
	RS::get_singleton()->rain_set_wind(rain, wind_velocity);
	RS::get_singleton()->rain_set_surface(rain, surface_darkening, surface_gloss, surface_ripples, surface_streaks, 1.0 / MAX(puddle_size, 0.1f));

	const bool active = rain_now > 0.004;
	if (active != applied_active || !Math::is_equal_approx(rain_now, applied_ratio)) {
		applied_active = active;
		applied_ratio = rain_now;
		drops->set_emitting(active);
		drops->set_amount_ratio(MAX(rain_now, 0.001f));
		splashes->set_amount_ratio(MAX(rain_now, 0.001f));
	}
	veil->set_visible(distant_rain && active);
	veil_material->set_shader_parameter("opacity", distant_rain_opacity * MIN(1.0f, rain_now * 1.5f));
	// Hiding the nodes as well as stopping them: drops already in the air
	// would otherwise finish falling after View Rain is switched off. The
	// bolt and the flash light are only ever hidden here; showing them is
	// the lightning's business.
	drops->set_visible(!editor_hidden);
	splashes->set_visible(!editor_hidden);
	if (editor_hidden) {
		bolt->set_visible(false);
		flash_light->set_visible(false);
	}
}

#ifndef PHYSICS_3D_DISABLED
static bool _rain_ray_up(Node3D *p_node, const Vector3 &p_from, uint32_t p_mask) {
	Ref<World3D> world = p_node->get_world_3d();
	if (world.is_null()) {
		return false;
	}
	PhysicsDirectSpaceState3D *space = world->get_direct_space_state();
	if (!space) {
		return false;
	}
	PhysicsDirectSpaceState3D::RayParameters ray;
	ray.from = p_from;
	ray.to = p_from + Vector3(0, 30.0, 0);
	ray.collision_mask = p_mask;
	PhysicsDirectSpaceState3D::RayResult result;
	return space->intersect_ray(ray, result);
}
#endif

void Rain3D::_update_shelter() {
#ifndef PHYSICS_3D_DISABLED
	if (!is_inside_tree()) {
		return;
	}
	// Five rays up around the camera: half of them blocked is "under a roof".
	const Vector3 offsets[5] = { Vector3(), Vector3(0.5, 0, 0), Vector3(-0.5, 0, 0), Vector3(0, 0, 0.5), Vector3(0, 0, -0.5) };
	int blocked = 0;
	for (const Vector3 &offset : offsets) {
		if (_rain_ray_up(this, anchor + offset, shelter_mask)) {
			blocked++;
		}
	}
	shelter_target = blocked / 5.0;
	const bool now_sheltered = shelter_target >= 0.5;
	if (now_sheltered != sheltered) {
		sheltered = now_sheltered;
		emit_signal(SNAME("sheltered_changed"), sheltered);
	}
#endif
}

bool Rain3D::is_point_sheltered(const Vector3 &p_point) const {
#ifndef PHYSICS_3D_DISABLED
	if (!is_inside_tree()) {
		return false;
	}
	return _rain_ray_up(const_cast<Rain3D *>(this), p_point, shelter_mask);
#else
	return false;
#endif
}

// Sound.

Ref<AudioStream> Rain3D::_loop_stream(int p_index) const {
	if (p_index == 3) {
		return sound_sheltered.is_valid() ? sound_sheltered : builtin_sounds[SOUND_WINDOW];
	}
	// Any of the game's own outside sounds replaces the built in ones; a slot
	// left empty uses the nearest one given.
	const Ref<AudioStream> own[3] = { sound_light, sound_medium, sound_heavy };
	if (own[0].is_valid() || own[1].is_valid() || own[2].is_valid()) {
		const int order[3][3] = { { 0, 1, 2 }, { 1, 0, 2 }, { 2, 1, 0 } };
		for (int i : order[p_index]) {
			if (own[i].is_valid()) {
				return own[i];
			}
		}
	}
	return builtin_sounds[SOUND_LIGHT + p_index];
}

void Rain3D::_update_audio() {
	if (!built) {
		return;
	}
	const float rain_now = get_effective_intensity();
	const bool play = sound_enabled && _is_running_game() && is_inside_tree() && is_visible_in_tree() && rain_now > 0.01;
	if (!play) {
		for (AudioStreamPlayer *player : loop_players) {
			if (player->is_playing()) {
				player->stop();
			}
		}
		return;
	}
	_load_builtin_sounds();
	// Light, medium and heavy rain crossfade with the intensity (equal power),
	// and the outside fades to the sheltered sound under a roof.
	const float w_light = 1.0 - smoothstepf(0.25, 0.55, rain_now);
	const float w_heavy = smoothstepf(0.55, 0.9, rain_now);
	const float w_medium = MAX(0.0f, 1.0f - w_light - w_heavy);
	const float weights[4] = { w_light, w_medium, w_heavy, 1.0 };
	const float level = Math::pow(rain_now, 0.6f);
	const float open = Math::cos(shelter * (float)Math::PI * 0.5f);
	const float closed = Math::sin(shelter * (float)Math::PI * 0.5f);
	for (int i = 0; i < 4; i++) {
		AudioStreamPlayer *player = loop_players[i];
		Ref<AudioStream> stream = _loop_stream(i);
		if (player->get_stream() != stream) {
			player->set_stream(stream);
		}
		if (stream.is_null()) {
			continue;
		}
		if (player->get_bus() != sound_bus) {
			player->set_bus(sound_bus);
		}
		const float gain = level * Math::sqrt(weights[i]) * (i == 3 ? closed : open);
		player->set_volume_db(sound_volume_db + Math::linear_to_db(MAX(gain, 0.0001f)));
		// A file that does not loop is started again when it ends.
		if (!player->is_playing()) {
			player->play();
		}
	}
}

// Lightning and thunder.

float Rain3D::_roll_interval() {
	const float a = MIN(lightning_min_interval, lightning_max_interval);
	const float b = MAX(lightning_min_interval, lightning_max_interval);
	return rng.random(MAX(a, 0.5f), MAX(b, 0.5f));
}

void Rain3D::strike_lightning(float p_distance, float p_strength) {
	if (!built || !is_inside_tree()) {
		return;
	}
	float distance = p_distance;
	if (distance < 0.0) {
		// Mostly far away, now and then right overhead.
		const float roll = rng.randf();
		distance = roll < 0.18 ? rng.random(60.0f, 400.0f) : (roll < 0.55 ? rng.random(400.0f, 1600.0f) : rng.random(1600.0f, 3400.0f));
	}
	const float closeness = 1.0 - smoothstepf(150.0, 3500.0, distance);
	flash_strength = p_strength * (0.35 + 0.65 * closeness) * lightning_strength;
	flash_time = 0.0;
	flashing = true;

	// One to four pulses, then the cloud glows on for a moment.
	pulses.clear();
	const int count = closeness > 0.5 ? 2 + rng.rand() % 3 : 1 + rng.rand() % 3;
	float start = 0.0;
	for (int i = 0; i < count; i++) {
		Pulse pulse;
		pulse.start = start;
		pulse.rise = rng.random(0.006f, 0.014f);
		pulse.hold = rng.random(0.01f, 0.035f);
		pulse.fall = rng.random(0.035f, 0.09f);
		pulse.peak = i == 0 ? 1.0f : rng.random(0.35f, 0.9f);
		pulses.push_back(pulse);
		start += rng.random(0.05f, 0.14f);
	}
	Pulse glow;
	glow.start = MAX(0.0f, start - 0.04f);
	glow.rise = 0.03;
	glow.hold = 0.02;
	glow.fall = rng.random(0.18f, 0.34f);
	glow.peak = rng.random(0.2f, 0.4f);
	pulses.push_back(glow);

	// Where: half the time in front of the camera, so it is seen.
	float azimuth = rng.random(0.0f, (float)Math::TAU);
	Camera3D *camera = _get_camera();
	if (camera && rng.randf() < 0.5f) {
		const Vector3 forward = -camera->get_global_basis().get_column(2);
		azimuth = Math::atan2(forward.x, forward.z) + rng.random(-0.9f, 0.9f);
	}
	const Vector3 direction(Math::sin(azimuth), 0.0, Math::cos(azimuth));
	const float elevation = Math::deg_to_rad(rng.random(18.0f, 62.0f));
	const Vector3 source = (direction * Math::cos(elevation) + Vector3(0, Math::sin(elevation), 0)).normalized();
	flash_light->set_global_transform(Transform3D(Basis::looking_at(-source, Vector3(0, 1, 0)), anchor));

	bolt->set_visible(false);
	if (lightning_bolts && distance < 3000.0) {
		_make_bolt(direction, distance);
	}

	PendingThunder thunder;
	thunder.time_left = distance / 343.0 * thunder_delay_scale;
	thunder.distance = distance;
	thunder.strength = p_strength;
	thunder.direction = direction;
	pending_thunder.push_back(thunder);

	emit_signal(SNAME("lightning_struck"), distance, flash_strength);
}

void Rain3D::_make_bolt(const Vector3 &p_direction, float p_distance) {
	// It is drawn where it would be, or nearer when that is past the camera's
	// far plane (it looks the same, just a little smaller).
	Camera3D *camera = _get_camera();
	const float far = camera ? (float)camera->get_far() : 4000.0f;
	const float shown_at = CLAMP(p_distance, 80.0f, MAX(far * 0.8f, 80.0f));
	const float height = CLAMP(shown_at * 0.75f, 60.0f, 1500.0f);
	const float width = MAX(shown_at * 0.004f, 0.6f);

	struct Line {
		LocalVector<Vector3> points;
		float brightness = 1.0;
		float width = 1.0;
	};
	LocalVector<Line> lines;

	// Midpoint displacement: split every segment, push the middle sideways.
	auto jag = [this](const Vector3 &p_from, const Vector3 &p_to, int p_steps, float p_roughness) {
		LocalVector<Vector3> points;
		points.push_back(p_from);
		points.push_back(p_to);
		for (int step = 0; step < p_steps; step++) {
			LocalVector<Vector3> next;
			for (uint32_t i = 0; i + 1 < points.size(); i++) {
				const Vector3 a = points[i];
				const Vector3 b = points[i + 1];
				const float length = a.distance_to(b);
				Vector3 middle = (a + b) * 0.5;
				middle += Vector3(rng.random(-1.0f, 1.0f), rng.random(-0.3f, 0.3f), rng.random(-1.0f, 1.0f)) * length * p_roughness;
				next.push_back(a);
				next.push_back(middle);
			}
			next.push_back(points[points.size() - 1]);
			points = next;
		}
		return points;
	};

	Line main;
	main.points = jag(Vector3(rng.random(-0.15f, 0.15f) * height, height, rng.random(-0.15f, 0.15f) * height), Vector3(), 7, 0.22);
	main.brightness = 1.0;
	main.width = width;
	const int branch_count = 3 + rng.rand() % 4;
	for (int i = 0; i < branch_count; i++) {
		const uint32_t from_index = (uint32_t)(rng.random(0.05f, 0.7f) * (main.points.size() - 1));
		const Vector3 from = main.points[from_index];
		const float length = height * rng.random(0.12f, 0.35f);
		const float angle = rng.random(0.0f, (float)Math::TAU);
		const Vector3 to = from + Vector3(Math::cos(angle) * length * 0.6f, -length, Math::sin(angle) * length * 0.6f);
		Line branch;
		branch.points = jag(from, to, 5, 0.25);
		branch.brightness = rng.random(0.3f, 0.6f);
		branch.width = width * 0.55f;
		lines.push_back(branch);
	}
	lines.push_back(main);

	PackedVector3Array vertices;
	PackedVector3Array normals;
	PackedVector2Array uvs;
	PackedColorArray colors;
	PackedInt32Array indices;
	for (const Line &line : lines) {
		for (uint32_t i = 0; i + 1 < line.points.size(); i++) {
			const Vector3 a = line.points[i];
			const Vector3 b = line.points[i + 1];
			const Vector3 along = (b - a).normalized();
			// Thinner towards the end of a branch.
			const float taper = 1.0f - 0.5f * (float)i / line.points.size();
			const int base = vertices.size();
			const Vector3 ends[2] = { a, b };
			for (const Vector3 &end : ends) {
				for (int side = -1; side <= 1; side += 2) {
					vertices.push_back(end);
					normals.push_back(along);
					uvs.push_back(Vector2(side, line.width * taper));
					colors.push_back(Color(1, 1, 1, line.brightness));
				}
			}
			const int quad[6] = { 0, 1, 2, 1, 3, 2 };
			for (int k : quad) {
				indices.push_back(base + k);
			}
		}
	}
	Array arrays;
	arrays.resize(Mesh::ARRAY_MAX);
	arrays[Mesh::ARRAY_VERTEX] = vertices;
	arrays[Mesh::ARRAY_NORMAL] = normals;
	arrays[Mesh::ARRAY_TEX_UV] = uvs;
	arrays[Mesh::ARRAY_COLOR] = colors;
	arrays[Mesh::ARRAY_INDEX] = indices;
	Ref<ArrayMesh> mesh;
	mesh.instantiate();
	mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, arrays);
	bolt->set_mesh(mesh);
	bolt->set_global_transform(Transform3D(Basis(), anchor + p_direction * shown_at + Vector3(0, -fall_below * 0.5f, 0)));
	bolt_material->set_shader_parameter("width", width);
	bolt->set_visible(true);
}

void Rain3D::_set_flash(float p_level) {
	// View Rain off in the editor: no flash either, even from the button.
	const float amount = _editor_rain_hidden() ? 0.0f : p_level * flash_strength;
	// Under a roof less of the sky's flash reaches the player.
	RS::get_singleton()->rain_set_flash(rain, amount * (1.0f - 0.5f * shelter), lightning_color);
	const bool use_light = lightning_light && applied_quality >= RSE::RAIN_QUALITY_MEDIUM && amount > 0.002f;
	if (light_warm_frames <= 0) {
		flash_light->set_visible(use_light);
	}
	flash_light->set_param(Light3D::PARAM_ENERGY, use_light ? amount * 4.0f : 0.0f);
	bolt_material->set_shader_parameter("energy", amount * 6.0f);
}

void Rain3D::_update_lightning(float p_delta) {
	if (light_warm_frames > 0) {
		light_warm_frames--;
		if (light_warm_frames == 0 && !flashing) {
			flash_light->set_visible(false);
			flash_light->set_param(Light3D::PARAM_ENERGY, 0.0);
		}
	}

	if (lightning_enabled && _is_running_game() && is_visible_in_tree() && get_effective_intensity() >= lightning_min_rain) {
		next_strike -= p_delta;
		if (next_strike <= 0.0) {
			next_strike = _roll_interval();
			strike_lightning();
		}
	}

	if (!flashing) {
		return;
	}
	flash_time += p_delta;
	float level = 0.0;
	float end = 0.0;
	for (const Pulse &pulse : pulses) {
		end = MAX(end, pulse.start + pulse.rise + pulse.hold + pulse.fall);
		const float u = flash_time - pulse.start;
		if (u < 0.0f) {
			continue;
		}
		float v = 0.0;
		if (u < pulse.rise) {
			v = u / pulse.rise;
		} else if (u < pulse.rise + pulse.hold) {
			v = 1.0;
		} else if (u < pulse.rise + pulse.hold + pulse.fall) {
			const float k = 1.0f - (u - pulse.rise - pulse.hold) / pulse.fall;
			v = k * k;
		}
		level = MAX(level, v * pulse.peak);
	}
	if (flash_time > end && level <= 0.001f) {
		flashing = false;
		_set_flash(0.0);
		bolt->set_visible(false);
		return;
	}
	_set_flash(level);
}

Ref<AudioStream> Rain3D::_pick_thunder(float p_distance) {
	const bool near = p_distance < 700.0f;
	const bool use_near = (near && !thunder_near_sounds.is_empty()) || thunder_far_sounds.is_empty();
	const TypedArray<AudioStream> &own = use_near ? thunder_near_sounds : thunder_far_sounds;
	if (!own.is_empty()) {
		return own[rng.rand() % own.size()];
	}
	_load_builtin_sounds();
	int choices[3];
	if (near) {
		choices[0] = SOUND_THUNDER_NEAR_1;
		choices[1] = SOUND_THUNDER_NEAR_2;
		choices[2] = SOUND_THUNDER_NEAR_1;
	} else if (p_distance < 1800.0f) {
		choices[0] = SOUND_THUNDER_FAR_1;
		choices[1] = SOUND_THUNDER_FAR_2;
		choices[2] = SOUND_THUNDER_ROLLING;
	} else {
		choices[0] = SOUND_THUNDER_FAR_3;
		choices[1] = SOUND_THUNDER_ROLLING;
		choices[2] = SOUND_THUNDER_FAR_2;
	}
	return builtin_sounds[choices[rng.rand() % 3]];
}

void Rain3D::_play_thunder(const PendingThunder &p_thunder) {
	if (!sound_enabled || !_is_running_game() || thunder_voices.size() >= 5) {
		return;
	}
	Ref<AudioStream> stream = _pick_thunder(p_thunder.distance);
	if (stream.is_null()) {
		return;
	}
	// Played in 3D from where it struck, so it pans. The farther (and the more
	// roof over the player), the quieter and the more muffled: the 3D player's
	// own distance filter does the muffling, with the distance attenuation
	// paid back in its volume.
	const float far = smoothstepf(150.0, 3500.0, p_thunder.distance);
	const float clear = CLAMP((1.0f - far * 0.85f) * (1.0f - 0.6f * shelter), 0.05f, 1.0f);
	const float place = 40.0;
	AudioStreamPlayer3D *player = memnew(AudioStreamPlayer3D);
	player->set_name("Thunder");
	player->set_as_top_level(true);
	player->set_stream(stream);
	player->set_bus(sound_bus);
	player->set_attenuation_model(AudioStreamPlayer3D::ATTENUATION_INVERSE_DISTANCE);
	player->set_unit_size(clear * place);
	player->set_attenuation_filter_cutoff_hz(Math::lerp(5000.0f, 900.0f, far));
	player->set_attenuation_filter_db(-30.0);
	player->set_max_db(6.0);
	player->set_panning_strength(0.6);
	player->set_pitch_scale(rng.random(0.92f, 1.06f) - 0.08f * smoothstepf(300.0, 3500.0, p_thunder.distance));
	player->set_volume_db(thunder_volume_db - 20.0f * far - 2.0f * shelter + Math::linear_to_db(CLAMP(p_thunder.strength, 0.2f, 1.5f)) - Math::linear_to_db(clear));
	add_child(player, false, INTERNAL_MODE_BACK);
	player->set_global_position(anchor + p_thunder.direction * place);
	player->play();
	ThunderVoice voice;
	voice.player = player;
	voice.direction = p_thunder.direction;
	thunder_voices.push_back(voice);
	emit_signal(SNAME("thunder"), p_thunder.distance);
}

void Rain3D::_update_thunder(float p_delta) {
	for (int i = (int)pending_thunder.size() - 1; i >= 0; i--) {
		pending_thunder[i].time_left -= p_delta;
		if (pending_thunder[i].time_left <= 0.0f) {
			const PendingThunder thunder = pending_thunder[i];
			pending_thunder.remove_at(i);
			_play_thunder(thunder);
		}
	}
	for (int i = (int)thunder_voices.size() - 1; i >= 0; i--) {
		ThunderVoice &voice = thunder_voices[i];
		if (!voice.player->is_playing()) {
			voice.player->queue_free();
			thunder_voices.remove_at(i);
			continue;
		}
		// Stays in the direction it came from as the player walks.
		voice.player->set_global_position(anchor + voice.direction * 40.0f);
	}
}

// Notifications.

void Rain3D::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE: {
			_build();
		} break;
		case NOTIFICATION_ENTER_WORLD: {
			// Node3D sends this from its own ENTER_TREE, before ours.
			_build();
			scenario = get_world_3d()->get_scenario();
			RS::get_singleton()->scenario_set_rain(scenario, rain);
			_apply_quality();
			// A light with shadows makes its shadow map the first time it is
			// shown: do that now, unseen, so the first flash does not hitch.
			light_warm_frames = 3;
			flash_light->set_param(Light3D::PARAM_ENERGY, 0.0001);
			flash_light->set_visible(true);
			set_process_internal(true);
			set_physics_process_internal(true);
			_update_renderer();
		} break;
		case NOTIFICATION_EXIT_WORLD: {
			if (scenario.is_valid()) {
				RS::get_singleton()->scenario_set_rain(scenario, RID());
				scenario = RID();
			}
			RS::get_singleton()->rain_set_flash(rain, 0.0, lightning_color);
			flashing = false;
			pending_thunder.clear();
			set_process_internal(false);
			set_physics_process_internal(false);
		} break;
		case NOTIFICATION_VISIBILITY_CHANGED: {
			_update_renderer();
			_update_audio();
		} break;
		case NOTIFICATION_INTERNAL_PROCESS: {
			const float delta = get_process_delta_time();
			time += delta;
#ifdef TOOLS_ENABLED
			// In the editor the project setting is the quality (a game sets it
			// from its own settings with RenderingServer.rain_set_quality()).
			if (Engine::get_singleton()->is_editor_hint()) {
				quality_poll -= delta;
				if (quality_poll <= 0.0f) {
					quality_poll = 0.5;
					const int setting = GLOBAL_GET("rendering/rain/quality");
					if (setting != (int)RS::get_singleton()->rain_get_quality()) {
						RS::get_singleton()->rain_set_quality((RSE::RainQuality)CLAMP(setting, 0, (int)RSE::RAIN_QUALITY_MAX - 1));
					}
					// View Rain in the 3D viewport's view menu.
					const bool show_rain = EDITOR_GET("editors/3d/show_rain");
					if (show_rain != editor_rain_shown) {
						editor_rain_shown = show_rain;
						_update_renderer();
						_update_audio();
					}
				}
			}
#endif
			// The height field has no texture until it is first drawn (and a
			// new resolution makes a new one): keep asking, a couple of times
			// a second, until the shaders have one to test roofs with.
			if (occlusion_texture_rid.is_null()) {
				occlusion_poll -= delta;
				if (occlusion_poll <= 0.0f) {
					occlusion_poll = 0.5;
					_update_occlusion_uniforms(true);
				}
			}
			if ((int)RS::get_singleton()->rain_get_quality() != applied_quality) {
				_apply_quality();
			}
			_update_weather(delta);

			// Wind and gusts, a few times a second (the drops in the air keep going).
			wind_timer -= delta;
			if (wind_timer <= 0.0f) {
				wind_timer = 0.1;
				const float t = time * wind_gust_speed;
				const float gust = (Math::sin(t * 1.7f) + 0.6f * Math::sin(t * 4.1f + 1.0f) + 0.8f * Math::sin(t * 0.63f)) / 2.4f * 0.5f + 0.5f;
				_apply_wind(gust);
			}
			_update_anchor(false);

			shelter = Math::move_toward(shelter, shelter_target, delta * 2.5f);
			if (refresh_frames > 0) {
				refresh_frames--;
				if (refresh_frames == 0) {
					_apply_quality();
				}
			}
			_update_lightning(delta);
			_update_thunder(delta);
			_update_renderer();
			_update_audio();
		} break;
		case NOTIFICATION_INTERNAL_PHYSICS_PROCESS: {
			if (!_is_running_game()) {
				break;
			}
			shelter_timer -= get_physics_process_delta_time();
			if (shelter_timer <= 0.0f) {
				shelter_timer = 0.2;
				_update_shelter();
			}
		} break;
	}
}

// Doing things.

void Rain3D::fade_to(float p_intensity, float p_seconds) {
	const float target = CLAMP(p_intensity, 0.0f, 1.0f);
	if (p_seconds <= 0.0f) {
		fade_target = -1.0;
		set_intensity(target);
		return;
	}
	fade_target = target;
	fade_speed = MAX(Math::abs(target - intensity), 0.001f) / p_seconds;
}

void Rain3D::apply_preset(Preset p_preset) {
	ERR_FAIL_INDEX(p_preset, PRESET_MAX);
	const PresetValues &p = PRESETS[p_preset];
	intensity = p.intensity;
	fall_speed = p.fall_speed;
	drop_length = p.drop_length;
	drop_width = p.drop_width;
	drop_opacity = p.drop_opacity;
	wind_strength = p.wind;
	wind_gusts = p.gusts;
	wind_gust_speed = p.gust_speed;
	splash_amount = p.splash_amount;
	splash_size = p.splash_size;
	splash_height = p.splash_height;
	splash_opacity = p.splash_opacity;
	lightning_enabled = p.lightning;
	lightning_min_interval = p.lightning_min;
	lightning_max_interval = p.lightning_max;
	lightning_strength = p.lightning_strength;
	max_wetness = p.max_wetness;
	max_puddles = p.max_puddles;
	wetting_time = p.wetting_time;
	drying_time = p.drying_time;
	sound_volume_db = p.sound_db;
	next_strike = MIN(next_strike, _roll_interval());
	_apply_quality();
	notify_property_list_changed();
}

void Rain3D::refresh_occlusion() {
	if (!built) {
		return;
	}
	// Drawn again for a few frames (a door that moved, a roof that fell).
	height_field->set_update_mode(GPUParticlesCollisionHeightField3D::UPDATE_MODE_ALWAYS);
	refresh_frames = 3;
}

float Rain3D::get_effective_intensity() const {
	return enabled ? intensity : 0.0f;
}

float Rain3D::get_shelter() const {
	return shelter;
}

bool Rain3D::is_sheltered() const {
	return sheltered;
}

RID Rain3D::get_rain() const {
	return rain;
}

void Rain3D::_strike_from_button() {
	strike_lightning(rng.random(150.0f, 900.0f), 1.0);
}

Callable Rain3D::get_strike_lightning_button() const {
	return callable_mp(const_cast<Rain3D *>(this), &Rain3D::_strike_from_button);
}

// Properties.

#define RAIN_PROPERTY(m_in, m_out, m_set, m_get, m_member, m_after) \
	void Rain3D::m_set(m_in p_value) { \
		m_member = p_value; \
		m_after; \
	} \
	m_out Rain3D::m_get() const { \
		return m_member; \
	}

void Rain3D::set_intensity(float p_intensity) {
	intensity = CLAMP(p_intensity, 0.0f, 1.0f);
	fade_target = -1.0;
}

float Rain3D::get_intensity() const {
	return intensity;
}

void Rain3D::set_rain_layer(int p_layer) {
	rain_layer = CLAMP(p_layer, 1, 20);
	_apply_quality();
}

int Rain3D::get_rain_layer() const {
	return rain_layer;
}

RAIN_PROPERTY(bool, bool, set_enabled, is_enabled, enabled, )

RAIN_PROPERTY(const Color &, Color, set_drop_color, get_drop_color, drop_color, _apply_looks())
RAIN_PROPERTY(float, float, set_drop_opacity, get_drop_opacity, drop_opacity, _apply_looks())
RAIN_PROPERTY(float, float, set_drop_length, get_drop_length, drop_length, _apply_looks())
RAIN_PROPERTY(float, float, set_drop_width, get_drop_width, drop_width, _apply_looks())
RAIN_PROPERTY(float, float, set_fall_speed, get_fall_speed, fall_speed, _apply_quality())
RAIN_PROPERTY(float, float, set_drop_glow, get_drop_glow, drop_glow, _apply_looks())
RAIN_PROPERTY(float, float, set_drop_light_scatter, get_drop_light_scatter, drop_light_scatter, _apply_looks())

RAIN_PROPERTY(float, float, set_splash_amount, get_splash_amount, splash_amount, _apply_looks())
RAIN_PROPERTY(float, float, set_splash_size, get_splash_size, splash_size, _apply_looks())
RAIN_PROPERTY(float, float, set_splash_height, get_splash_height, splash_height, _apply_looks())
RAIN_PROPERTY(float, float, set_splash_opacity, get_splash_opacity, splash_opacity, _apply_looks())

RAIN_PROPERTY(float, float, set_wind_direction, get_wind_direction, wind_direction, _apply_wind(0.5))
RAIN_PROPERTY(float, float, set_wind_strength, get_wind_strength, wind_strength, _apply_wind(0.5))
RAIN_PROPERTY(float, float, set_wind_gusts, get_wind_gusts, wind_gusts, _apply_wind(0.5))
RAIN_PROPERTY(float, float, set_wind_gust_speed, get_wind_gust_speed, wind_gust_speed, )

RAIN_PROPERTY(bool, bool, set_wetness_follows_rain, is_wetness_following_rain, wetness_follows_rain, notify_property_list_changed())
RAIN_PROPERTY(float, float, set_wetness, get_wetness, wetness, )
RAIN_PROPERTY(float, float, set_puddles, get_puddles, puddles, )
RAIN_PROPERTY(float, float, set_max_wetness, get_max_wetness, max_wetness, )
RAIN_PROPERTY(float, float, set_max_puddles, get_max_puddles, max_puddles, )
RAIN_PROPERTY(float, float, set_wetting_time, get_wetting_time, wetting_time, )
RAIN_PROPERTY(float, float, set_drying_time, get_drying_time, drying_time, )
RAIN_PROPERTY(float, float, set_puddle_fill_time, get_puddle_fill_time, puddle_fill_time, )
RAIN_PROPERTY(float, float, set_surface_darkening, get_surface_darkening, surface_darkening, )
RAIN_PROPERTY(float, float, set_surface_gloss, get_surface_gloss, surface_gloss, )
RAIN_PROPERTY(float, float, set_surface_ripples, get_surface_ripples, surface_ripples, )
RAIN_PROPERTY(float, float, set_surface_streaks, get_surface_streaks, surface_streaks, )
RAIN_PROPERTY(float, float, set_puddle_size, get_puddle_size, puddle_size, )
RAIN_PROPERTY(const Ref<Texture2DArray> &, Ref<Texture2DArray>, set_ripple_texture, get_ripple_texture, ripple_texture, _apply_looks())
RAIN_PROPERTY(float, float, set_ripple_fps, get_ripple_fps, ripple_fps, _apply_looks())
RAIN_PROPERTY(float, float, set_ripple_size, get_ripple_size, ripple_size, _apply_looks())

RAIN_PROPERTY(const NodePath &, NodePath, set_follow_target, get_follow_target, follow_target, )
RAIN_PROPERTY(float, float, set_rain_height, get_rain_height, rain_height, _apply_quality())
RAIN_PROPERTY(float, float, set_fall_below, get_fall_below, fall_below, _apply_quality())
RAIN_PROPERTY(uint32_t, uint32_t, set_collision_mask, get_collision_mask, collision_mask, _apply_quality())
RAIN_PROPERTY(bool, bool, set_always_update_occlusion, is_always_updating_occlusion, always_update_occlusion, _apply_quality())

RAIN_PROPERTY(bool, bool, set_distant_rain, has_distant_rain, distant_rain, )
RAIN_PROPERTY(float, float, set_distant_rain_opacity, get_distant_rain_opacity, distant_rain_opacity, )

RAIN_PROPERTY(bool, bool, set_lightning_enabled, is_lightning_enabled, lightning_enabled, )
RAIN_PROPERTY(float, float, set_lightning_min_interval, get_lightning_min_interval, lightning_min_interval, )
RAIN_PROPERTY(float, float, set_lightning_max_interval, get_lightning_max_interval, lightning_max_interval, )
RAIN_PROPERTY(float, float, set_lightning_min_rain, get_lightning_min_rain, lightning_min_rain, )
RAIN_PROPERTY(float, float, set_lightning_strength, get_lightning_strength, lightning_strength, )
RAIN_PROPERTY(const Color &, Color, set_lightning_color, get_lightning_color, lightning_color, _apply_looks())
RAIN_PROPERTY(bool, bool, set_lightning_light, has_lightning_light, lightning_light, )
RAIN_PROPERTY(bool, bool, set_lightning_bolts, has_lightning_bolts, lightning_bolts, )

RAIN_PROPERTY(bool, bool, set_sound_enabled, is_sound_enabled, sound_enabled, _update_audio())
RAIN_PROPERTY(const StringName &, StringName, set_sound_bus, get_sound_bus, sound_bus, )
RAIN_PROPERTY(float, float, set_sound_volume_db, get_sound_volume_db, sound_volume_db, )
RAIN_PROPERTY(const Ref<AudioStream> &, Ref<AudioStream>, set_sound_light, get_sound_light, sound_light, )
RAIN_PROPERTY(const Ref<AudioStream> &, Ref<AudioStream>, set_sound_medium, get_sound_medium, sound_medium, )
RAIN_PROPERTY(const Ref<AudioStream> &, Ref<AudioStream>, set_sound_heavy, get_sound_heavy, sound_heavy, )
RAIN_PROPERTY(const Ref<AudioStream> &, Ref<AudioStream>, set_sound_sheltered, get_sound_sheltered, sound_sheltered, )
RAIN_PROPERTY(uint32_t, uint32_t, set_shelter_mask, get_shelter_mask, shelter_mask, )
RAIN_PROPERTY(float, float, set_thunder_volume_db, get_thunder_volume_db, thunder_volume_db, )
RAIN_PROPERTY(float, float, set_thunder_delay_scale, get_thunder_delay_scale, thunder_delay_scale, )
RAIN_PROPERTY(const TypedArray<AudioStream> &, TypedArray<AudioStream>, set_thunder_near_sounds, get_thunder_near_sounds, thunder_near_sounds, )
RAIN_PROPERTY(const TypedArray<AudioStream> &, TypedArray<AudioStream>, set_thunder_far_sounds, get_thunder_far_sounds, thunder_far_sounds, )

#undef RAIN_PROPERTY

void Rain3D::_validate_property(PropertyInfo &p_property) const {
	// While the wetness follows the rain it is worked out, not set.
	if (wetness_follows_rain && (p_property.name == "wetness" || p_property.name == "puddles")) {
		p_property.usage |= PROPERTY_USAGE_READ_ONLY;
	}
	if (p_property.name == "sound_bus" && Engine::get_singleton()->is_editor_hint()) {
		String options;
		for (int i = 0; i < AudioServer::get_singleton()->get_bus_count(); i++) {
			options += (i > 0 ? "," : "") + String(AudioServer::get_singleton()->get_bus_name(i));
		}
		p_property.hint_string = options;
	}
}

void Rain3D::_bind_methods() {
#define BIND(m_set, m_get, m_arg) \
	ClassDB::bind_method(D_METHOD(#m_set, m_arg), &Rain3D::m_set); \
	ClassDB::bind_method(D_METHOD(#m_get), &Rain3D::m_get);

	BIND(set_enabled, is_enabled, "enabled")
	BIND(set_intensity, get_intensity, "intensity")
	BIND(set_drop_color, get_drop_color, "color")
	BIND(set_drop_opacity, get_drop_opacity, "opacity")
	BIND(set_drop_length, get_drop_length, "length")
	BIND(set_drop_width, get_drop_width, "width")
	BIND(set_fall_speed, get_fall_speed, "speed")
	BIND(set_drop_glow, get_drop_glow, "glow")
	BIND(set_drop_light_scatter, get_drop_light_scatter, "scatter")
	BIND(set_splash_amount, get_splash_amount, "amount")
	BIND(set_splash_size, get_splash_size, "size")
	BIND(set_splash_height, get_splash_height, "height")
	BIND(set_splash_opacity, get_splash_opacity, "opacity")
	BIND(set_wind_direction, get_wind_direction, "degrees")
	BIND(set_wind_strength, get_wind_strength, "strength")
	BIND(set_wind_gusts, get_wind_gusts, "gusts")
	BIND(set_wind_gust_speed, get_wind_gust_speed, "speed")
	BIND(set_wetness_follows_rain, is_wetness_following_rain, "follows")
	BIND(set_wetness, get_wetness, "wetness")
	BIND(set_puddles, get_puddles, "puddles")
	BIND(set_max_wetness, get_max_wetness, "max")
	BIND(set_max_puddles, get_max_puddles, "max")
	BIND(set_wetting_time, get_wetting_time, "seconds")
	BIND(set_drying_time, get_drying_time, "seconds")
	BIND(set_puddle_fill_time, get_puddle_fill_time, "seconds")
	BIND(set_surface_darkening, get_surface_darkening, "amount")
	BIND(set_surface_gloss, get_surface_gloss, "amount")
	BIND(set_surface_ripples, get_surface_ripples, "amount")
	BIND(set_surface_streaks, get_surface_streaks, "amount")
	BIND(set_puddle_size, get_puddle_size, "metres")
	BIND(set_ripple_texture, get_ripple_texture, "texture")
	BIND(set_ripple_fps, get_ripple_fps, "fps")
	BIND(set_ripple_size, get_ripple_size, "metres")
	BIND(set_follow_target, get_follow_target, "path")
	BIND(set_rain_height, get_rain_height, "height")
	BIND(set_fall_below, get_fall_below, "depth")
	BIND(set_collision_mask, get_collision_mask, "mask")
	BIND(set_rain_layer, get_rain_layer, "layer")
	BIND(set_always_update_occlusion, is_always_updating_occlusion, "always")
	BIND(set_distant_rain, has_distant_rain, "enabled")
	BIND(set_distant_rain_opacity, get_distant_rain_opacity, "opacity")
	BIND(set_lightning_enabled, is_lightning_enabled, "enabled")
	BIND(set_lightning_min_interval, get_lightning_min_interval, "seconds")
	BIND(set_lightning_max_interval, get_lightning_max_interval, "seconds")
	BIND(set_lightning_min_rain, get_lightning_min_rain, "intensity")
	BIND(set_lightning_strength, get_lightning_strength, "strength")
	BIND(set_lightning_color, get_lightning_color, "color")
	BIND(set_lightning_light, has_lightning_light, "enabled")
	BIND(set_lightning_bolts, has_lightning_bolts, "enabled")
	BIND(set_sound_enabled, is_sound_enabled, "enabled")
	BIND(set_sound_bus, get_sound_bus, "bus")
	BIND(set_sound_volume_db, get_sound_volume_db, "db")
	BIND(set_sound_light, get_sound_light, "stream")
	BIND(set_sound_medium, get_sound_medium, "stream")
	BIND(set_sound_heavy, get_sound_heavy, "stream")
	BIND(set_sound_sheltered, get_sound_sheltered, "stream")
	BIND(set_shelter_mask, get_shelter_mask, "mask")
	BIND(set_thunder_volume_db, get_thunder_volume_db, "db")
	BIND(set_thunder_delay_scale, get_thunder_delay_scale, "scale")
	BIND(set_thunder_near_sounds, get_thunder_near_sounds, "sounds")
	BIND(set_thunder_far_sounds, get_thunder_far_sounds, "sounds")
#undef BIND

	ClassDB::bind_method(D_METHOD("fade_to", "intensity", "seconds"), &Rain3D::fade_to, DEFVAL(6.0));
	ClassDB::bind_method(D_METHOD("apply_preset", "preset"), &Rain3D::apply_preset);
	ClassDB::bind_method(D_METHOD("strike_lightning", "distance", "strength"), &Rain3D::strike_lightning, DEFVAL(-1.0), DEFVAL(1.0));
	ClassDB::bind_method(D_METHOD("refresh_occlusion"), &Rain3D::refresh_occlusion);
	ClassDB::bind_method(D_METHOD("get_effective_intensity"), &Rain3D::get_effective_intensity);
	ClassDB::bind_method(D_METHOD("get_shelter"), &Rain3D::get_shelter);
	ClassDB::bind_method(D_METHOD("is_sheltered"), &Rain3D::is_sheltered);
	ClassDB::bind_method(D_METHOD("is_point_sheltered", "point"), &Rain3D::is_point_sheltered);
	ClassDB::bind_method(D_METHOD("get_rain"), &Rain3D::get_rain);
	ClassDB::bind_method(D_METHOD("get_strike_lightning_button"), &Rain3D::get_strike_lightning_button);

	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "enabled"), "set_enabled", "is_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "intensity", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_intensity", "get_intensity");

	ADD_GROUP("Drops", "");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "drop_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_drop_color", "get_drop_color");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "drop_opacity", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_drop_opacity", "get_drop_opacity");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "drop_length", PROPERTY_HINT_RANGE, "0.05,4,0.01,or_greater,suffix:m"), "set_drop_length", "get_drop_length");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "drop_width", PROPERTY_HINT_RANGE, "0.001,0.1,0.001,or_greater,suffix:m"), "set_drop_width", "get_drop_width");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "drop_glow", PROPERTY_HINT_RANGE, "0,1,0.01,or_greater"), "set_drop_glow", "get_drop_glow");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "drop_light_scatter", PROPERTY_HINT_RANGE, "0,4,0.01,or_greater"), "set_drop_light_scatter", "get_drop_light_scatter");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fall_speed", PROPERTY_HINT_RANGE, "1,40,0.1,or_greater,suffix:m/s"), "set_fall_speed", "get_fall_speed");

	ADD_GROUP("Splashes", "splash_");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "splash_amount", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_splash_amount", "get_splash_amount");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "splash_size", PROPERTY_HINT_RANGE, "0.01,0.5,0.005,or_greater,suffix:m"), "set_splash_size", "get_splash_size");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "splash_height", PROPERTY_HINT_RANGE, "0,0.5,0.01,or_greater,suffix:m"), "set_splash_height", "get_splash_height");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "splash_opacity", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_splash_opacity", "get_splash_opacity");

	ADD_GROUP("Wind", "wind_");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "wind_direction", PROPERTY_HINT_RANGE, "0,360,1,degrees"), "set_wind_direction", "get_wind_direction");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "wind_strength", PROPERTY_HINT_RANGE, "0,1,0.01,or_greater"), "set_wind_strength", "get_wind_strength");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "wind_gusts", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_wind_gusts", "get_wind_gusts");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "wind_gust_speed", PROPERTY_HINT_RANGE, "0,4,0.01,or_greater"), "set_wind_gust_speed", "get_wind_gust_speed");

	ADD_GROUP("Wet Surfaces", "");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "wetness_follows_rain"), "set_wetness_follows_rain", "is_wetness_following_rain");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "wetness", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_wetness", "get_wetness");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "puddles", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_puddles", "get_puddles");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "max_wetness", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_max_wetness", "get_max_wetness");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "max_puddles", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_max_puddles", "get_max_puddles");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "wetting_time", PROPERTY_HINT_RANGE, "0.1,600,0.1,or_greater,suffix:s"), "set_wetting_time", "get_wetting_time");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "drying_time", PROPERTY_HINT_RANGE, "0.1,1200,0.1,or_greater,suffix:s"), "set_drying_time", "get_drying_time");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "puddle_fill_time", PROPERTY_HINT_RANGE, "0.1,1200,0.1,or_greater,suffix:s"), "set_puddle_fill_time", "get_puddle_fill_time");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "puddle_size", PROPERTY_HINT_RANGE, "0.5,20,0.1,or_greater,suffix:m"), "set_puddle_size", "get_puddle_size");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "surface_darkening", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_surface_darkening", "get_surface_darkening");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "surface_gloss", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_surface_gloss", "get_surface_gloss");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "surface_ripples", PROPERTY_HINT_RANGE, "0,2,0.01"), "set_surface_ripples", "get_surface_ripples");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "surface_streaks", PROPERTY_HINT_RANGE, "0,2,0.01"), "set_surface_streaks", "get_surface_streaks");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "ripple_texture", PROPERTY_HINT_RESOURCE_TYPE, "Texture2DArray"), "set_ripple_texture", "get_ripple_texture");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "ripple_fps", PROPERTY_HINT_RANGE, "1,120,1"), "set_ripple_fps", "get_ripple_fps");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "ripple_size", PROPERTY_HINT_RANGE, "0.1,10,0.01,or_greater,suffix:m"), "set_ripple_size", "get_ripple_size");

	ADD_GROUP("Area", "");
	ADD_PROPERTY(PropertyInfo(Variant::NODE_PATH, "follow_target", PROPERTY_HINT_NODE_PATH_VALID_TYPES, "Node3D"), "set_follow_target", "get_follow_target");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rain_height", PROPERTY_HINT_RANGE, "2,100,0.1,or_greater,suffix:m"), "set_rain_height", "get_rain_height");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fall_below", PROPERTY_HINT_RANGE, "0,100,0.1,or_greater,suffix:m"), "set_fall_below", "get_fall_below");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "collision_mask", PROPERTY_HINT_LAYERS_3D_RENDER), "set_collision_mask", "get_collision_mask");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "rain_layer", PROPERTY_HINT_RANGE, "1,20,1"), "set_rain_layer", "get_rain_layer");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "always_update_occlusion"), "set_always_update_occlusion", "is_always_updating_occlusion");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "distant_rain"), "set_distant_rain", "has_distant_rain");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "distant_rain_opacity", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_distant_rain_opacity", "get_distant_rain_opacity");

	ADD_GROUP("Lightning", "lightning_");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lightning_enabled"), "set_lightning_enabled", "is_lightning_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lightning_min_interval", PROPERTY_HINT_RANGE, "0.5,300,0.1,or_greater,suffix:s"), "set_lightning_min_interval", "get_lightning_min_interval");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lightning_max_interval", PROPERTY_HINT_RANGE, "0.5,600,0.1,or_greater,suffix:s"), "set_lightning_max_interval", "get_lightning_max_interval");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lightning_min_rain", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_lightning_min_rain", "get_lightning_min_rain");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lightning_strength", PROPERTY_HINT_RANGE, "0,3,0.01,or_greater"), "set_lightning_strength", "get_lightning_strength");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "lightning_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_lightning_color", "get_lightning_color");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lightning_light"), "set_lightning_light", "has_lightning_light");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "lightning_bolts"), "set_lightning_bolts", "has_lightning_bolts");
	ADD_PROPERTY(PropertyInfo(Variant::CALLABLE, "lightning_strike_button", PROPERTY_HINT_TOOL_BUTTON, "Strike Lightning,Callable", PROPERTY_USAGE_EDITOR), "", "get_strike_lightning_button");

	ADD_GROUP("Sound", "");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "sound_enabled"), "set_sound_enabled", "is_sound_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::STRING_NAME, "sound_bus", PROPERTY_HINT_ENUM, ""), "set_sound_bus", "get_sound_bus");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "sound_volume_db", PROPERTY_HINT_RANGE, "-80,24,0.1,suffix:dB"), "set_sound_volume_db", "get_sound_volume_db");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "sound_light", PROPERTY_HINT_RESOURCE_TYPE, "AudioStream"), "set_sound_light", "get_sound_light");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "sound_medium", PROPERTY_HINT_RESOURCE_TYPE, "AudioStream"), "set_sound_medium", "get_sound_medium");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "sound_heavy", PROPERTY_HINT_RESOURCE_TYPE, "AudioStream"), "set_sound_heavy", "get_sound_heavy");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "sound_sheltered", PROPERTY_HINT_RESOURCE_TYPE, "AudioStream"), "set_sound_sheltered", "get_sound_sheltered");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "shelter_mask", PROPERTY_HINT_LAYERS_3D_PHYSICS), "set_shelter_mask", "get_shelter_mask");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "thunder_volume_db", PROPERTY_HINT_RANGE, "-80,24,0.1,suffix:dB"), "set_thunder_volume_db", "get_thunder_volume_db");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "thunder_delay_scale", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_thunder_delay_scale", "get_thunder_delay_scale");
	ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "thunder_near_sounds", PROPERTY_HINT_TYPE_STRING, MAKE_RESOURCE_TYPE_HINT("AudioStream")), "set_thunder_near_sounds", "get_thunder_near_sounds");
	ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "thunder_far_sounds", PROPERTY_HINT_TYPE_STRING, MAKE_RESOURCE_TYPE_HINT("AudioStream")), "set_thunder_far_sounds", "get_thunder_far_sounds");

	ADD_SIGNAL(MethodInfo("lightning_struck", PropertyInfo(Variant::FLOAT, "distance"), PropertyInfo(Variant::FLOAT, "strength")));
	ADD_SIGNAL(MethodInfo("thunder", PropertyInfo(Variant::FLOAT, "distance")));
	ADD_SIGNAL(MethodInfo("sheltered_changed", PropertyInfo(Variant::BOOL, "sheltered")));

	BIND_ENUM_CONSTANT(PRESET_DRIZZLE);
	BIND_ENUM_CONSTANT(PRESET_RAIN);
	BIND_ENUM_CONSTANT(PRESET_DOWNPOUR);
	BIND_ENUM_CONSTANT(PRESET_STORM);
	BIND_ENUM_CONSTANT(PRESET_MAX);
}

Rain3D::Rain3D() {
	rain = RS::get_singleton()->rain_create();
	rng.randomize();
}

Rain3D::~Rain3D() {
	if (rain.is_valid()) {
		RS::get_singleton()->free_rid(rain);
	}
}

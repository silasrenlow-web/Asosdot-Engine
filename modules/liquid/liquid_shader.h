/**************************************************************************/
/*  liquid_shader.h                                                       */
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

// The shaders of Liquid3D. Like those of Water3D they are ordinary spatial shaders, so nothing in
// the renderers had to change for them.
//
// One source for three things, chosen by a define:
//   LIQUID_POOL    What lies on the ground. The shape comes from a texture, one layer per tile.
//   LIQUID_STREAM  The surface around falling drops.
//   LIQUID_DROPS   Small drops, and what runs down walls (a MultiMesh).
// LIQUID_BLENDED is for Low quality: it never reads the screen.
static const char *LIQUID_SHADER = R"(
#ifndef LIQUID_BLENDED
uniform sampler2D screen_texture : hint_screen_texture, repeat_disable, filter_linear;
uniform sampler2D depth_texture : hint_depth_texture, repeat_disable, filter_nearest;
#endif
uniform sampler2D noise_texture : filter_linear_mipmap, repeat_enable; // Height, cells, slope x, slope z.
uniform sampler2D surface_texture : source_color, filter_linear_mipmap_anisotropic, repeat_enable, hint_default_white;
uniform sampler2D normal_texture : hint_normal, filter_linear_mipmap_anisotropic, repeat_enable;
uniform bool has_normal_texture = false;
uniform float texture_size = 1.0;

uniform float liquid_time = 0.0;
uniform float clarity = 1.0; // Meters until nothing behind it can be seen.
uniform float roughness = 0.05;
uniform float metallic = 0.0;
uniform float specular = 0.5;
uniform float refraction = 0.5;
uniform float detail = 0.4;
uniform float sheen = 0.0;
uniform float thickness = 0.004; // Of a puddle that has come to rest.
uniform float raggedness = 0.5;
uniform vec4 foam_color : source_color = vec4(0.9, 0.9, 0.9, 1.0);
uniform vec4 glow_color : source_color = vec4(1.0, 0.35, 0.05, 1.0);
uniform float glow = 0.0;
uniform bool cools = false;
uniform vec4 crust_color : source_color = vec4(0.03, 0.028, 0.027, 1.0);
uniform vec4 stain_color : source_color = vec4(0.0);
uniform float wetting = 0.3; // How much darker what is under it gets.
uniform vec4 fire_color : source_color = vec4(1.0, 0.45, 0.1, 1.0);
uniform int reflection_steps = 0;

#ifdef LIQUID_POOL
uniform sampler2DArray tiles : filter_linear, repeat_disable;
uniform float cell = 0.08;
instance uniform float tile_layer = 0.0;

// A smooth surface through the columns (cubic B-spline from four bilinear lookups). The texture
// holds three squares above each other: shape, color, extra.
vec4 smooth_tile(vec2 texel, float set) {
	const float SIDE = 20.0;
	texel -= 0.5;
	vec2 f = fract(texel);
	vec2 i = texel - f;
	vec2 f2 = f * f;
	vec2 f3 = f2 * f;
	vec2 w0 = (1.0 - f) * (1.0 - f) * (1.0 - f) / 6.0;
	vec2 w1 = (4.0 - 6.0 * f2 + 3.0 * f3) / 6.0;
	vec2 w3 = f3 / 6.0;
	vec2 w2 = 1.0 - w0 - w1 - w3;
	vec2 g0 = w0 + w1;
	vec2 g1 = w2 + w3;
	vec2 h0 = clamp(i - 0.5 + w1 / g0, vec2(0.5), vec2(SIDE - 0.5));
	vec2 h1 = clamp(i + 1.5 + w3 / g1, vec2(0.5), vec2(SIDE - 0.5));
	vec2 size = vec2(SIDE, SIDE * 3.0);
	float down = set * SIDE;
	return (textureLod(tiles, vec3(vec2(h0.x, h0.y + down) / size, tile_layer), 0.0) * g0.x
			+ textureLod(tiles, vec3(vec2(h1.x, h0.y + down) / size, tile_layer), 0.0) * g1.x) * g0.y
			+ (textureLod(tiles, vec3(vec2(h0.x, h1.y + down) / size, tile_layer), 0.0) * g0.x
			+ textureLod(tiles, vec3(vec2(h1.x, h1.y + down) / size, tile_layer), 0.0) * g1.x) * g1.y;
}

vec4 plain_tile(vec2 texel, float set) {
	return textureLod(tiles, vec3(texel.x / 20.0, (clamp(texel.y, 0.5, 19.5) + set * 20.0) / 60.0, tile_layer), 0.0);
}

varying vec2 texel;
varying float stepped;
#endif

varying vec3 world_position;
varying vec4 tint;
varying vec4 state; // Heat, foam, hardness, burning.

void vertex() {
#ifdef LIQUID_POOL
	texel = VERTEX.xz / cell + 2.0;
	vec4 shape = smooth_tile(texel, 0.0);
	// On a step the smooth surface would float over its edge. There it follows the columns.
	float here = plain_tile(floor(texel) + 0.5, 0.0).r;
	stepped = smoothstep(0.012, 0.03, abs(shape.r - here) - shape.g * 0.7);
	VERTEX.y = mix(shape.r, here, stepped);
	world_position = (MODEL_MATRIX * vec4(VERTEX, 1.0)).xyz;
	// Thin liquid lies so close to the floor that from far away the two would flicker.
	world_position.y += 0.0008;
	vec3 to_eye = CAMERA_POSITION_WORLD - world_position;
	VERTEX = world_position - MODEL_MATRIX[3].xyz + to_eye * 0.0022;
	NORMAL = vec3(0.0, 1.0, 0.0);
	tint = vec4(1.0);
	state = vec4(0.0);
#else
	world_position = (MODEL_MATRIX * vec4(VERTEX, 1.0)).xyz;
	tint = COLOR;
#ifdef LIQUID_DROPS
	state = vec4(INSTANCE_CUSTOM.r, INSTANCE_CUSTOM.g, INSTANCE_CUSTOM.b, 0.0);
#else
	state = vec4(UV.x, UV.y, 0.0, 0.0);
#endif
#endif
}

// How much of the light gets through. The liquid's own color survives longest.
vec3 transmission(vec3 color, float metres) {
	float most = max(max(color.r, color.g), max(color.b, 0.02));
	vec3 absorption = (vec3(1.12) - color / most) * 2.2 + mix(1.2, 0.25, most);
	return exp(-absorption * metres / max(clarity, 0.0001));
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

#if defined(LIQUID_POOL) && !defined(LIQUID_BLENDED)
// Follows a ray from the surface across the screen until it goes behind something.
vec4 trace(vec3 origin, vec3 ray, mat4 projection, mat4 inverse_projection) {
	float travelled = 0.0;
	float stride = 0.1;
	vec3 previous = origin;
	for (int i = 0; i < reflection_steps; i++) {
		travelled += stride;
		stride *= 1.24;
		vec3 point = origin + ray * travelled;
		vec4 clip = projection * vec4(point, 1.0);
		if (clip.w <= 0.0) {
			break;
		}
		vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
		if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
			break;
		}
		float behind_by = view_position(uv, textureLod(depth_texture, uv, 0.0).r, inverse_projection).z - point.z;
		if (behind_by > 0.0 && behind_by < stride * 2.0 + 0.3) {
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

vec2 slope_of(vec2 uv) {
	if (has_normal_texture) {
		vec2 n = texture(normal_texture, uv).xy * 2.0 - 1.0;
		return n / sqrt(max(1.0 - dot(n, n), 0.09));
	}
	return texture(noise_texture, uv).ba * 2.0 - 1.0;
}

void fragment() {
	vec4 holds = state;
	vec3 color = tint.rgb;
	float wet = 1.0;
	float film = 0.0;
	float deep;
	vec2 world_uv = world_position.xz;
	vec4 fine = texture(noise_texture, world_uv * 1.7);
	vec2 flowing = vec2(0.0);
	vec3 surface_pattern;
	float cosine;

#ifdef LIQUID_POOL
	vec4 shape = smooth_tile(texel, 0.0);
	vec4 shade = plain_tile(texel, 1.0);
	vec4 extra = plain_tile(texel, 2.0);
	color = shade.rgb;
	film = shade.a;
	holds = vec4(extra.g, extra.r, extra.b, extra.a);
	flowing = shape.ba;
	deep = shape.g;

	// The edge. Its noise makes the outline of a puddle natural at any distance.
	float cut = thickness * (0.42 + (texture(noise_texture, world_uv * 0.9 + 0.3).r - 0.5) * 0.7 * raggedness + (fine.r - 0.5) * 0.25 * raggedness);
	float across = max(fwidth(deep), thickness * 0.012);
	wet = smoothstep(cut - across * 0.5, cut + across * 0.5, deep);
	if (wet <= 0.0 && film <= 0.004) {
		discard;
	}
	// Surface tension rounds the edge off.
	vec2 around = vec2(smooth_tile(texel + vec2(0.35, 0.0), 0.0).g, smooth_tile(texel + vec2(0.0, 0.35), 0.0).g);
	vec2 rise = vec2(smooth_tile(texel + vec2(0.35, 0.0), 0.0).r, smooth_tile(texel + vec2(0.0, 0.35), 0.0).r);
	vec2 depth_slope = (around - vec2(deep)) / (0.35 * cell);
	vec2 slope = (rise - vec2(shape.r)) / (0.35 * cell);
	float inward = clamp((deep - cut) / (thickness * 0.22), 0.0, 1.0);
	float dome = sqrt(max(1.0 - (1.0 - inward) * (1.0 - inward), 0.0001));
	slope += depth_slope * min((1.0 - inward) / dome, 4.0) * 2.2 * wet;
	slope = clamp(slope, vec2(-3.0), vec2(3.0));
	// Puddles are about as deep near the edge as in the middle; the columns are too coarse for that.
	float visible_depth = max(deep, thickness * 0.75) * dome;

	// The pattern on it is carried along: two copies take turns, so it never stretches.
	float speed = length(flowing);
	vec2 carried = flowing / max(speed, 0.0001) * min(speed, 1.5);
	float a = fract(liquid_time * 0.7);
	float b = fract(liquid_time * 0.7 + 0.5);
	float turn = abs(1.0 - 2.0 * a);
	vec2 uv = world_uv / texture_size;
	vec2 run = carried / (0.7 * texture_size);
	surface_pattern = mix(texture(surface_texture, uv - run * a).rgb, texture(surface_texture, uv - run * b + 0.5).rgb, turn);
	if (detail > 0.0) {
		vec2 moving = mix(slope_of(uv * 1.3 - run * 1.3 * a), slope_of(uv * 1.3 - run * 1.3 * b + 0.37), turn);
		// Quick shallow liquid wrinkles, still liquid is a mirror.
		slope += moving * detail * (0.05 + min(speed * 1.6, 1.0)) * (1.0 - holds.b);
	}
	if (holds.b > 0.0) {
		slope += (texture(noise_texture, world_uv * 0.7).ba * 2.0 - 1.0) * holds.b * 1.1;
	}
	vec3 world_normal = normalize(vec3(-slope.x, 1.0, -slope.y));
	if (stepped > 0.01) {
		vec3 face = normalize(cross(dFdy(world_position), dFdx(world_position)));
		world_normal = normalize(mix(world_normal, face * (face.y < 0.0 ? -1.0 : 1.0), min(stepped * 2.0, 1.0)));
	}
	vec3 normal = normalize((VIEW_MATRIX * vec4(world_normal, 0.0)).xyz);
	cosine = clamp(dot(normal, VIEW), 0.0, 1.0);
	// The way through it, bent as it goes in.
	float path = visible_depth / sqrt(1.0 - (1.0 - pow(clamp((INV_VIEW_MATRIX * vec4(VIEW, 0.0)).y, 0.0, 1.0), 2.0)) * 0.56);
#else
	vec3 normal = normalize(NORMAL);
	surface_pattern = texture(surface_texture, world_uv / texture_size).rgb;
	cosine = clamp(dot(normal, VIEW), 0.0, 1.0);
#ifdef LIQUID_DROPS
	float path = 0.004 * cosine;
#else
	float path = 0.03 * cosine;
#endif
	deep = path;
	float visible_depth = path;
#endif
	NORMAL = normal;

	vec3 body = color * surface_pattern;
	vec3 through = transmission(body, path);

	// Bubbles.
	float foam = 0.0;
	if (holds.g > 0.002) {
		float cells = texture(noise_texture, world_uv * 3.1 - flowing * 0.02).g;
		foam = clamp(holds.g * 1.3, 0.0, 1.0) * smoothstep(0.15, 0.75, cells + holds.g * 0.4);
	}

	float hard = holds.b;
	float heat = cools ? clamp(holds.r, 0.0, 1.0) : 1.0;
	float crust = 0.0;
	if (cools) {
		// It turns dark where it cools first, and the cracks stay bright.
		float plates = texture(noise_texture, world_uv * 0.8 - flowing * 0.05).g;
		crust = smoothstep(plates * 0.8, plates * 0.8 + 0.25, 1.05 - heat);
	}
	crust = max(crust, hard);

	float rough = mix(mix(roughness, 0.75, foam), 0.85, crust);
	float metal = metallic * (1.0 - foam) * (1.0 - crust);
	vec3 surface = mix(body * (vec3(1.0) - through), foam_color.rgb, foam);
	surface = mix(surface, cools ? crust_color.rgb * (0.7 + 0.6 * fine.r) : body, crust);
	float cover = max(foam, crust);

	// Oil on a wet floor: colors that change with the angle and the thickness.
	if (sheen > 0.0) {
		float layer = texture(noise_texture, world_uv * 0.45 - flowing * 0.08 + liquid_time * 0.004).r * 2.6 + texture(noise_texture, world_uv * 1.1).r * 0.7 + (1.0 - cosine) * 1.4;
		vec3 rainbow = 0.5 + 0.32 * cos(6.2831853 * (vec3(layer) + vec3(0.0, 0.33, 0.67)));
		float amount = sheen * (1.0 - cover) * smoothstep(0.25, 0.75, texture(noise_texture, world_uv * 0.31 + 0.5).r) * (0.15 + 0.85 * pow(1.0 - cosine, 1.5));
		// It tints what is mirrored, and hardly has a color of its own.
		surface = mix(surface, rainbow * 0.6, amount * 0.4);
		metal = mix(metal, 1.0, amount * 0.5);
	}

	vec3 light = glow_color.rgb * glow * mix(vec3(1.0), vec3(1.0, 0.45, 0.25), 1.0 - heat) * heat * heat * (1.0 - crust) * mix(1.0, 0.75 + 0.5 * fine.r, 0.7);
	if (holds.a > 0.0) {
		light += fire_color.rgb * holds.a * 0.5 * smoothstep(0.35, 0.7, texture(noise_texture, world_uv * 1.3 + vec2(liquid_time * 0.21, -liquid_time * 0.17)).r);
	}

	ROUGHNESS = rough;
	METALLIC = metal;
	SPECULAR = specular;
#ifndef LIQUID_BLENDED
	vec3 behind = vec3(0.0);
	float seen = max(max(through.r, through.g), through.b) * (1.0 - cover);
	if (seen > 0.004) {
		vec2 flat_normal = normalize((VIEW_MATRIX * vec4(0.0, 1.0, 0.0, 0.0)).xyz).xy;
#ifndef LIQUID_POOL
		flat_normal = vec2(0.0);
#endif
		vec2 offset = (normal.xy - flat_normal) * refraction * clamp(0.02 + visible_depth * 0.6, 0.0, 0.12) / max(1.0, -VERTEX.z * 0.6);
		offset.y = -offset.y;
		vec2 uv_behind = clamp(SCREEN_UV + offset, vec2(0.001), vec2(0.999));
		if (view_position(uv_behind, textureLod(depth_texture, uv_behind, 0.0).r, INV_PROJECTION_MATRIX).z > VERTEX.z + 0.02) {
			uv_behind = SCREEN_UV; // Something in front of it must not smear into it.
		}
		behind = textureLod(screen_texture, uv_behind, 0.0).rgb * (1.0 - wetting);
	}
	light += behind * through * (1.0 - cover) * (1.0 - metal);
#ifdef LIQUID_POOL
	float mirror = 0.02 + 0.98 * pow(1.0 - cosine, 5.0);
	mirror = max(mirror, metal);
	if (reflection_steps > 0 && wet > 0.0 && rough < 0.4 && mirror > 0.024) {
		vec4 hit = trace(VERTEX, reflect(-VIEW, normal), PROJECTION_MATRIX, INV_PROJECTION_MATRIX);
		RADIANCE = vec4(hit.rgb, hit.a * smoothstep(0.024, 0.036, mirror) * (1.0 - smoothstep(0.15, 0.4, rough)));
	}
#endif
	float alpha = 1.0;
#else
	// What gets through is blended instead of read back; the rest covers what is behind.
	float alpha = clamp(1.0 - dot(through, vec3(0.3333)) * (1.0 - wetting), 0.0, 1.0);
	alpha = max(max(alpha, cover), max(pow(1.0 - cosine, 4.0) * 0.7, metal));
	surface /= max(alpha, 0.05);
	surface = min(surface, max(body, foam_color.rgb * foam) + metal);
#endif

#ifdef LIQUID_POOL
	// What stays when the liquid has gone.
	float mark = film * smoothstep(0.75 - film * 0.75, 1.15 - film * 0.75, fine.r * 0.5 + texture(noise_texture, world_uv * 0.6).r * 0.6 + 0.1);
	mark = clamp(mark, 0.0, 1.0) * (1.0 - wet);
	vec3 mark_color = mix(body * 0.45, stain_color.rgb, stain_color.a);
	float total = max(mix(mark, alpha, wet), 0.0001);
	ALBEDO = mix(mark_color, surface, clamp(wet * alpha / total, 0.0, 1.0));
	ROUGHNESS = mix(0.55, rough, wet);
	METALLIC = metal * wet;
	EMISSION = light * wet;
	ALPHA = total;
#else
	ALBEDO = surface;
	EMISSION = light;
	ALPHA = alpha;
#endif
}
)";

// Flames and smoke: cards that always face the camera, drawn with premultiplied alpha so that one
// draw can both add light and cover what is behind.
static const char *LIQUID_FIRE_SHADER = R"(shader_type spatial;
render_mode unshaded, blend_premul_alpha, cull_disabled, depth_draw_never, shadows_disabled;

uniform sampler2D noise_texture : filter_linear_mipmap, repeat_enable;
uniform sampler2D depth_texture : hint_depth_texture, repeat_disable, filter_nearest;
uniform vec4 fire_color : source_color = vec4(1.0, 0.45, 0.1, 1.0);
uniform float liquid_time = 0.0;

varying flat vec4 card; // Seed, strength, smoke.

void vertex() {
	card = INSTANCE_CUSTOM;
	vec3 middle = MODEL_MATRIX[3].xyz;
	float width = length(MODEL_MATRIX[0].xyz);
	float height = length(MODEL_MATRIX[1].xyz);
	vec3 to_eye = CAMERA_POSITION_WORLD - middle;
	vec3 side = normalize(cross(vec3(0.0, 1.0, 0.0), to_eye + vec3(0.0001, 0.0, 0.0)));
	vec3 up = vec3(0.0, 1.0, 0.0);
	if (card.z > 0.5) {
		up = normalize(mix(up, cross(to_eye, side) / max(length(to_eye), 0.001), 0.6));
		middle.y += fract(card.x * 7.0 + liquid_time * 0.16) * height * 2.2;
	}
	vec3 world = middle + side * (VERTEX.x * width) + up * (VERTEX.y * height);
	VERTEX = (inverse(MODEL_MATRIX) * vec4(world, 1.0)).xyz;
}

void fragment() {
	vec2 uv = vec2(UV.x, 1.0 - UV.y);
	float seed = card.x * 17.0;
	if (card.z > 0.5) {
		float age = fract(card.x * 7.0 + liquid_time * 0.16);
		vec2 off = (uv - 0.5) * 2.0;
		float puff = texture(noise_texture, uv * 0.5 + vec2(seed, seed * 0.7 - liquid_time * 0.05)).r;
		float body = smoothstep(1.0, 0.1, length(off) + (puff - 0.5) * 1.1);
		float alpha = body * card.y * sin(age * 3.14159) * 0.55;
		ALBEDO = vec3(0.012, 0.011, 0.01) * alpha + fire_color.rgb * alpha * (1.0 - smoothstep(0.0, 0.3, age)) * 0.06;
		ALPHA = alpha;
	} else {
		float rise = liquid_time * (0.9 + 0.3 * fract(seed));
		float sway = texture(noise_texture, vec2(seed, uv.y * 0.35 - rise * 0.45)).r - 0.5;
		float x = (uv.x - 0.5) * 2.0 + sway * uv.y * 1.5;
		float tongue = texture(noise_texture, vec2(x * 0.22 + seed, uv.y * 0.3 - rise * 0.6)).r;
		float shape = 1.0 - abs(x) / max(mix(0.85, 0.12, pow(uv.y, 0.8)), 0.01);
		float flame = clamp(shape, 0.0, 1.0) * smoothstep(0.0, 0.12, uv.y);
		flame *= smoothstep(uv.y * 0.95, uv.y * 0.95 + 0.3, tongue + 0.18);
		flame *= card.y;
		vec3 hot = mix(fire_color.rgb, vec3(1.0, 0.86, 0.55), smoothstep(0.35, 0.95, flame));
		ALBEDO = hot * flame * 0.85;
		ALPHA = flame * 0.45;
	}
#if CURRENT_RENDERER == RENDERER_COMPATIBILITY
	vec3 ndc = vec3(SCREEN_UV, textureLod(depth_texture, SCREEN_UV, 0.0).r) * 2.0 - 1.0;
#else
	vec3 ndc = vec3(SCREEN_UV * 2.0 - 1.0, textureLod(depth_texture, SCREEN_UV, 0.0).r);
#endif
	vec4 behind = INV_PROJECTION_MATRIX * vec4(ndc, 1.0);
	float fade = clamp((VERTEX.z - behind.z / behind.w) / 0.12, 0.0, 1.0);
	ALBEDO *= fade;
	ALPHA *= fade;
}
)";

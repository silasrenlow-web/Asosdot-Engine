// Asosdot rain: wet surfaces.
//
// Everything a Rain3D scene needs on the surfaces themselves, applied in the
// scene shader after the material (and decals) ran, so every material gets wet
// without being changed:
//
// - Shelter: a height field of the area around the camera, seen from above,
//   tells whether anything is over a point. Under a roof stays dry, a wall's
//   outer face gets wet and its inner face does not (the test steps out along
//   the surface normal before looking up).
// - Wet surfaces darken by their porosity (water fills the pores: soil and
//   fabric go much darker, metal and plastic hardly) and get glossy.
// - Puddles fill up flat ground in a world space pattern, low parts first.
// - Rain drops hitting puddles and wet ground make ripples: built in, rings
//   worked out from a map of drop spots (up to four layers, each spot firing
//   by chance, so they never loop); or a game's own animated height frames.
// - Water runs down walls in rivulets.
//
// The renderer binds rain_occlusion_texture and rain_ripple_texture and fills
// the rain_* members of SceneData. None of this runs unless
// SCENE_DATA_FLAGS_USE_RAIN is set.

float rain_hash12(vec2 p) {
	vec3 p3 = fract(vec3(p.xyx) * 0.1031);
	p3 += dot(p3, p3.yzx + 33.33);
	return fract((p3.x + p3.y) * p3.z);
}

float rain_value_noise(vec2 p) {
	vec2 i = floor(p);
	vec2 f = fract(p);
	vec2 u = f * f * (3.0 - 2.0 * f);
	float a = rain_hash12(i);
	float b = rain_hash12(i + vec2(1.0, 0.0));
	float c = rain_hash12(i + vec2(0.0, 1.0));
	float d = rain_hash12(i + vec2(1.0, 1.0));
	return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

// 0..1, roughly evenly spread, large shapes with ragged edges.
float rain_puddle_noise(vec2 p) {
	float n = rain_value_noise(p) * 0.55;
	n += rain_value_noise(p * 2.31 + vec2(17.3, 4.1)) * 0.28;
	n += rain_value_noise(p * 5.17 + vec2(3.7, 29.9)) * 0.17;
	return n;
}

// How open to the sky a point on a surface is: 1 in the open, 0 under a roof.
// p_rain_occlusion_origin.w is 0 when there is no height field (then
// everything is open). Points outside the box count as open as well.
// p_step_out is how far out from the surface to look (glass steps out past
// the wall it is set in).
float rain_exposure(vec3 p_world, vec3 p_world_normal, vec4 p_origin, vec4 p_extents, vec3 p_wind, float p_step_out) {
	if (p_origin.w < 0.5) {
		return 1.0;
	}
	// Step out from the surface: a wall looks at the ground in front of it, and
	// a floor a little above itself. Drops lean with the wind, so the windward
	// side under an eave gets wet too.
	vec3 p = p_world + vec3(p_world_normal.x, 0.0, p_world_normal.z) * p_step_out + vec3(0.0, 0.04, 0.0);
	p.xz -= p_wind.xz * 0.05;

	vec3 uvw = (p - p_origin.xyz) / (p_extents.xyz * 2.0) + 0.5;
	if (uvw.x <= 0.0 || uvw.x >= 1.0 || uvw.z <= 0.0 || uvw.z >= 1.0 || uvw.y >= 1.0 || uvw.y <= 0.0) {
		return 1.0;
	}

	// Four taps on a rotated grid soften the edge of a roof's shelter.
	vec2 texel = 1.0 / vec2(textureSize(sampler2D(rain_occlusion_texture, SAMPLER_LINEAR_CLAMP), 0));
	const vec2 taps[4] = vec2[](vec2(-0.6, -1.4), vec2(1.4, -0.6), vec2(0.6, 1.4), vec2(-1.4, 0.6));
	float open = 0.0;
	for (int i = 0; i < 4; i++) {
		// Reversed depth from above: 1 is the top of the box.
		float top = texture(sampler2D(rain_occlusion_texture, SAMPLER_LINEAR_CLAMP), uvw.xz + taps[i] * texel).r;
		float above_metres = (top - uvw.y) * p_extents.y * 2.0;
		open += 1.0 - smoothstep(0.06, 0.3, above_metres);
	}
	open *= 0.25;

	// Fade to "open" towards the sides of the box, so the edge never shows.
	float edge = min(min(uvw.x, 1.0 - uvw.x), min(uvw.z, 1.0 - uvw.z));
	return mix(1.0, open, smoothstep(0.0, 0.06, edge));
}

// Height of the ripples at a point and frame position (layer blend).
float rain_ripple_height(vec2 p_uv, float p_frame, float p_frames) {
	float f0 = mod(floor(p_frame), p_frames);
	float f1 = mod(f0 + 1.0, p_frames);
	float t = fract(p_frame);
	float h0 = texture(sampler2DArray(rain_ripple_texture, SAMPLER_LINEAR_WITH_MIPMAPS_REPEAT), vec3(p_uv, f0)).r;
	float h1 = texture(sampler2DArray(rain_ripple_texture, SAMPLER_LINEAR_WITH_MIPMAPS_REPEAT), vec3(p_uv, f1)).r;
	return mix(h0, h1, t);
}

// One ring of the built-in ripples, in units of the spot's radius: a crest
// that runs out from where the drop landed with weaker rings trailing inside
// it, spreading as it goes (dispersion) and dying away.
float rain_ripple_wave(float p_u, float p_tau) {
	float front = 0.05 + 0.8 * p_tau;
	float x = p_u - front;
	float width = (0.06 + 0.1 * p_tau) * (x < 0.0 ? 2.0 : 1.0);
	float envelope = exp(-x * x / (width * width));
	float wavelength = 0.14 + 0.08 * p_tau;
	float fade = 1.0 - p_tau;
	return envelope * cos(x / wavelength * 6.2832) * fade * fade;
}

// Slope (world xz, the negative height gradient) of the built-in ripples, from
// the map of drop spots (RendererRain::make_ripple_map). Up to four layers,
// turned, scaled and offset, more of them the harder it rains. A spot fires
// again only by chance, so nothing loops. Ripples too fine for the pixel fade
// out; how much was lost goes in z (the water gets rougher instead).
vec3 rain_builtin_ripple_slope(vec2 p_world_xz, float p_time, float p_density, float p_tile, float p_speed, float p_footprint) {
	const vec4 layers[4] = vec4[](vec4(1.0, 0.0, 0.0, 0.0), vec4(1.37, 0.63, 0.37, 0.71), vec4(0.81, 2.1, 0.13, 0.29), vec4(1.19, 4.0, 0.59, 0.43));
	const float spot_radius = 48.0 / 512.0; // Of the tile, see make_ripple_map().
	vec2 slope = vec2(0.0);
	float lost = 0.0;
	float weight_total = 0.0;
	for (int i = 0; i < 4; i++) {
		// Layer one always, the others join as the rain gets heavier.
		float weight = i == 0 ? 1.0 : smoothstep(float(i) * 0.22, float(i) * 0.22 + 0.15, p_density);
		if (weight <= 0.0) {
			break;
		}
		float scale = layers[i].x * p_tile;
		float c = cos(layers[i].y);
		float s = sin(layers[i].y);
		mat2 turn = mat2(vec2(c, s), vec2(-s, c));
		vec2 uv = turn * p_world_xz * scale + layers[i].zw;

		// How fine the rings are against the pixel.
		float wavelength_metres = 0.18 * spot_radius / scale;
		float sharp = 1.0 - smoothstep(0.35, 0.9, p_footprint / wavelength_metres);
		weight_total += weight;
		lost += weight * (1.0 - sharp);
		if (sharp <= 0.0) {
			continue;
		}

		vec4 spot = textureLod(sampler2DArray(rain_ripple_texture, SAMPLER_LINEAR_REPEAT), vec3(uv, 0.0), 0.0);
		if (spot.a <= 0.004) {
			continue;
		}
		vec2 to_centre = spot.rg * 2.0 - 1.0;
		float u = length(to_centre);

		// Each spot lands a drop once a cycle (0.9 s at speed 1), by chance:
		// more often in heavy rain.
		float phase = p_time * p_speed / 0.9 + spot.b + float(i) * 0.37;
		float cycle = floor(phase);
		float tau = fract(phase) / 0.8;
		float fires = step(rain_hash12(vec2(cycle, spot.b * 255.0 + float(i) * 17.0)), mix(0.45, 1.0, p_density));
		if (tau >= 1.0 || fires < 0.5) {
			continue;
		}
		float e = 0.012;
		float dh_du = (rain_ripple_wave(u + e, tau) - rain_ripple_wave(max(u - e, 0.0), tau)) / (2.0 * e);
		// About 1 at the steepest point of the first crest.
		dh_du *= 0.18 / 6.2832;
		vec2 s_uv = to_centre / max(u, 0.001) * dh_du * spot.a * sharp * weight;
		slope += transpose(turn) * s_uv; // Back to world xz.
	}
	return vec3(slope * 1.1, weight_total > 0.0 ? lost / weight_total : 0.0);
}

// Slope of the ripples (world xz), from the animated height frames of a
// texture of the game's own (or the built-in ripples, p_ripple.w = 1).
vec3 rain_ripple_slope(vec2 p_world_xz, float p_time, float p_density, vec4 p_ripple, float p_fps, float p_footprint) {
	if (p_ripple.w > 0.5) {
		return rain_builtin_ripple_slope(p_world_xz, p_time, p_density, p_ripple.x, p_fps / 30.0, p_footprint);
	}
	float frames = p_ripple.y;
	if (frames < 1.0) {
		return vec3(0.0);
	}
	vec2 texel = 1.0 / vec2(textureSize(sampler2DArray(rain_ripple_texture, SAMPLER_LINEAR_WITH_MIPMAPS_REPEAT), 0).xy);
	vec2 slope = vec2(0.0);

	// Layer one.
	{
		vec2 uv = p_world_xz * p_ripple.x;
		float frame = p_time * p_fps;
		float h = rain_ripple_height(uv, frame, frames);
		float hx = rain_ripple_height(uv + vec2(texel.x, 0.0), frame, frames);
		float hy = rain_ripple_height(uv + vec2(0.0, texel.y), frame, frames);
		slope += vec2(h - hx, h - hy);
	}
	// Layer two, turned and offset in place and time: more drops in heavy rain.
	if (p_density > 0.35) {
		vec2 uv = mat2(vec2(0.8, 0.6), vec2(-0.6, 0.8)) * p_world_xz * p_ripple.x * 1.31 + vec2(0.37, 0.71);
		float frame = p_time * p_fps * 0.93 + frames * 0.5;
		float h = rain_ripple_height(uv, frame, frames);
		float hx = rain_ripple_height(uv + vec2(texel.x, 0.0), frame, frames);
		float hy = rain_ripple_height(uv + vec2(0.0, texel.y), frame, frames);
		vec2 s = vec2(h - hx, h - hy);
		s = mat2(vec2(0.8, -0.6), vec2(0.6, 0.8)) * s; // Back to world xz.
		slope += s * smoothstep(0.35, 0.7, p_density);
	}
	return vec3(slope * 1.6, 0.0);
}

// Makes a surface wet. Everything in world space except what goes back to the
// caller. p_porosity < 0 picks one from the material (rough and non metallic
// soaks up more).
// p_footprint is how many metres one pixel covers (fwidth of the position,
// taken where control flow is uniform).
void rain_wet_surface(vec3 p_world, vec3 p_geo_normal_world, inout vec3 r_normal_world, inout vec3 r_albedo, inout float r_roughness, inout float r_metallic, float p_porosity, float p_exposure, float p_time,
		vec4 p_state, vec4 p_surface, vec4 p_wind, vec4 p_ripple, float p_ripple_fps, float p_footprint) {
	int quality = int(p_state.w + 0.5);
	float up = p_geo_normal_world.y;

	// Undersides hardly get any rain; overhangs drip, so a little.
	float facing = mix(0.2, 1.0, smoothstep(-0.6, 0.25, up));
	float rain = p_state.x * p_exposure;
	float wet = clamp(p_state.y * p_exposure * facing, 0.0, 1.0);
	if (wet <= 0.001 && rain <= 0.001) {
		return;
	}

	float porosity = p_porosity >= 0.0 ? clamp(p_porosity, 0.0, 1.0) : mix(0.15, 0.85, clamp(r_roughness, 0.0, 1.0)) * (1.0 - r_metallic);

	// Puddles: flat ground only, low (dark) parts of the texture first.
	float puddle = 0.0;
	if (up > 0.55 && p_state.z > 0.0) {
		float luminance = dot(r_albedo, vec3(0.299, 0.587, 0.114));
		float n = rain_puddle_noise(p_world.xz * p_wind.w) - luminance * 0.12;
		float level = p_state.z * p_exposure;
		float threshold = 1.0 - level * 0.75;
		puddle = smoothstep(threshold - 0.035, threshold + 0.035, n) * smoothstep(0.55, 0.9, up);
		// The ground around a puddle is soaked.
		wet = max(wet, smoothstep(threshold - 0.18, threshold, n) * p_state.y * p_exposure);
	}

	// 1. Darker: water fills the pores.
	float dark = clamp(wet * porosity * p_surface.x, 0.0, 1.0);
	r_albedo *= mix(1.0, 0.32, dark);

	// 2. Glossy: a film of water on top.
	float film = clamp(wet * p_surface.y * mix(1.0, 0.75, porosity), 0.0, 1.0);
	r_roughness = mix(r_roughness, min(r_roughness, 0.12), film * 0.9);

	// 3. Puddles: clear water over the darkened ground, flat and smooth.
	if (puddle > 0.0) {
		r_albedo *= mix(1.0, 0.82, puddle);
		r_roughness = mix(r_roughness, 0.015, puddle);
		r_metallic = mix(r_metallic, 0.0, puddle);
		r_normal_world = normalize(mix(r_normal_world, p_geo_normal_world, puddle));
	}

	// 4. Ripples where drops land on standing water (and faintly on wet ground).
	if (quality >= 1 && rain > 0.01 && up > 0.55 && p_surface.z > 0.0) {
		float water = max(puddle, smoothstep(0.55, 1.0, wet) * 0.3);
		vec3 slope = rain_ripple_slope(p_world.xz, p_time, rain, p_ripple, p_ripple_fps, p_footprint);
		float strength = water * p_surface.z * smoothstep(0.0, 0.25, rain);
		r_normal_world = normalize(r_normal_world + vec3(slope.x, 0.0, slope.y) * strength);
		// Far off the rings are too fine to see, but the water is no mirror.
		r_roughness = mix(r_roughness, max(r_roughness, 0.08), slope.z * strength * smoothstep(0.0, 0.6, rain));
	}

	// 5. Water running down walls.
	if (quality >= 2 && rain > 0.01 && abs(up) < 0.75 && p_surface.w > 0.0) {
		vec3 across = cross(vec3(0.0, 1.0, 0.0), p_geo_normal_world);
		float across_length = length(across);
		if (across_length > 0.01) {
			across /= across_length;
			float u = dot(p_world, across);
			float lanes = 14.0;
			float lane = floor(u * lanes);
			float lane_random = rain_hash12(vec2(lane, 7.31));
			float lane_x = fract(u * lanes) - 0.5;
			// A rivulet is a thin, wobbling line of water that runs down in pulses.
			float wobble = (rain_value_noise(vec2(lane * 3.7, p_world.y * 3.0)) - 0.5) * 0.5;
			float width = smoothstep(0.22, 0.04, abs(lane_x - wobble));
			float flow = fract(p_world.y * 0.35 + p_time * (0.35 + lane_random * 0.5) + lane_random * 11.0);
			float pulse = smoothstep(0.0, 0.08, flow) * smoothstep(0.75, 0.2, flow);
			float rivulet = width * pulse * step(0.45, lane_random);
			// And a sheet of water with a streaky look all over.
			float sheet = rain_value_noise(vec2(u * 9.0, p_world.y * 0.8 + p_time * 1.1));
			float strength = clamp(rain * p_surface.w * (1.0 - abs(up)), 0.0, 1.0);
			float water = max(rivulet, smoothstep(0.55, 0.9, sheet) * 0.35) * strength;
			r_roughness = mix(r_roughness, 0.05, water);
			r_albedo *= mix(1.0, 0.85, water * porosity);
			r_normal_world = normalize(r_normal_world + across * (lane_x - wobble) * rivulet * strength * 1.2);
		}
	}
}

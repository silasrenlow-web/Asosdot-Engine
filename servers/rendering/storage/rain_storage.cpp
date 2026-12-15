/**************************************************************************/
/*  rain_storage.cpp                                                      */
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

#include "rain_storage.h"

#include "core/config/project_settings.h"
#include "core/math/random_pcg.h"
#include "core/templates/local_vector.h"

RendererRain *RendererRain::singleton = nullptr;

RendererRain::RendererRain() {
	singleton = this;
	quality.store(int(RSE::RAIN_QUALITY_HIGH));
	if (ProjectSettings::get_singleton() && ProjectSettings::get_singleton()->has_setting("rendering/rain/quality")) {
		quality.store(CLAMP(int(GLOBAL_GET("rendering/rain/quality")), 0, int(RSE::RAIN_QUALITY_MAX) - 1));
	}
}

RendererRain::~RendererRain() {
	singleton = nullptr;
}

RID RendererRain::rain_allocate() {
	return rain_owner.allocate_rid();
}

void RendererRain::rain_initialize(RID p_rid) {
	rain_owner.initialize_rid(p_rid, Rain());
}

void RendererRain::rain_free(RID p_rid) {
	rain_owner.free(p_rid);
}

void RendererRain::rain_set_weather(RID p_rain, float p_intensity, float p_wetness, float p_puddles) {
	Rain *rain = rain_owner.get_or_null(p_rain);
	ERR_FAIL_NULL(rain);
	rain->intensity = CLAMP(p_intensity, 0.0f, 1.0f);
	rain->wetness = CLAMP(p_wetness, 0.0f, 1.0f);
	rain->puddles = CLAMP(p_puddles, 0.0f, 1.0f);
}

void RendererRain::rain_set_wind(RID p_rain, const Vector3 &p_wind) {
	Rain *rain = rain_owner.get_or_null(p_rain);
	ERR_FAIL_NULL(rain);
	rain->wind = p_wind;
}

void RendererRain::rain_set_surface(RID p_rain, float p_darkening, float p_gloss, float p_ripples, float p_streaks, float p_puddle_scale) {
	Rain *rain = rain_owner.get_or_null(p_rain);
	ERR_FAIL_NULL(rain);
	rain->darkening = MAX(p_darkening, 0.0f);
	rain->gloss = MAX(p_gloss, 0.0f);
	rain->ripples = MAX(p_ripples, 0.0f);
	rain->streaks = MAX(p_streaks, 0.0f);
	rain->puddle_scale = MAX(p_puddle_scale, 0.001f);
}

void RendererRain::rain_set_occlusion(RID p_rain, RID p_heightfield, const Transform3D &p_transform) {
	Rain *rain = rain_owner.get_or_null(p_rain);
	ERR_FAIL_NULL(rain);
	rain->occlusion = p_heightfield;
	rain->occlusion_transform = p_transform;
}

bool RendererRain::is_occlusion(RID p_heightfield) const {
	for (const RID &rid : rain_owner.get_owned_list()) {
		const Rain *rain = rain_owner.get_or_null(rid);
		if (rain && rain->occlusion == p_heightfield) {
			return true;
		}
	}
	return false;
}

void RendererRain::rain_set_ripple_texture(RID p_rain, RID p_texture_array, float p_fps, float p_size) {
	Rain *rain = rain_owner.get_or_null(p_rain);
	ERR_FAIL_NULL(rain);
	rain->ripple_texture = p_texture_array;
	rain->ripple_fps = MAX(p_fps, 0.0f);
	rain->ripple_size = MAX(p_size, 0.01f);
}

void RendererRain::rain_set_flash(RID p_rain, float p_energy, const Color &p_color) {
	Rain *rain = rain_owner.get_or_null(p_rain);
	ERR_FAIL_NULL(rain);
	rain->flash = MAX(p_energy, 0.0f);
	rain->flash_color = p_color;
}

// The built-in ripples are not frames of a film: every texel says where the
// drop spot it belongs to is and when that spot's drop lands, and the scene
// shader works out the rings from that (an expanding wave packet that decays),
// so they are smooth at any size and never play the same loop twice (each
// spot fires again only by chance). Spots are discs that do not overlap
// (dart throwing on a torus, so the tile repeats seamlessly).
//
// RGBA8: RG = vector from the texel to the spot centre in disc radii
// (x 0.5 + 0.5), B = the spot's time offset, A = the spot's strength, falling
// to 0 at its rim (so where two spots meet nothing shows).
Vector<uint8_t> RendererRain::make_ripple_map(int p_size, int p_radius) {
	struct Spot {
		float x, y, offset, strength;
	};
	LocalVector<Spot> spots;
	RandomPCG rng(0x5241494eu); // Same tile every run.
	const float size = float(p_size);
	const float min_distance = p_radius * 1.7f;
	for (int attempt = 0; attempt < 6000; attempt++) {
		Spot spot = { rng.randf() * size, rng.randf() * size, rng.randf(), 0.55f + rng.randf() * 0.45f };
		bool fits = true;
		for (const Spot &other : spots) {
			float dx = Math::abs(spot.x - other.x);
			float dy = Math::abs(spot.y - other.y);
			dx = MIN(dx, size - dx);
			dy = MIN(dy, size - dy);
			if (dx * dx + dy * dy < min_distance * min_distance) {
				fits = false;
				break;
			}
		}
		if (fits) {
			spots.push_back(spot);
		}
	}

	Vector<uint8_t> data;
	data.resize(p_size * p_size * 4);
	uint8_t *w = data.ptrw();
	for (int y = 0; y < p_size; y++) {
		for (int x = 0; x < p_size; x++) {
			const float px = x + 0.5f;
			const float py = y + 0.5f;
			const Spot *best = nullptr;
			float best_dx = 0.0f, best_dy = 0.0f, best_d2 = 1e20f;
			for (const Spot &spot : spots) {
				// Wrapped vector from the texel to the spot.
				float dx = spot.x - px;
				float dy = spot.y - py;
				dx -= size * Math::round(dx / size);
				dy -= size * Math::round(dy / size);
				const float d2 = dx * dx + dy * dy;
				if (d2 < best_d2) {
					best_d2 = d2;
					best = &spot;
					best_dx = dx;
					best_dy = dy;
				}
			}
			uint8_t *texel = w + (y * p_size + x) * 4;
			const float u = Math::sqrt(best_d2) / p_radius;
			if (best == nullptr || u >= 1.0f) {
				texel[0] = 128;
				texel[1] = 128;
				texel[2] = 0;
				texel[3] = 0;
				continue;
			}
			const float rim = CLAMP((1.0f - u) / 0.2f, 0.0f, 1.0f);
			texel[0] = uint8_t(CLAMP(Math::round((best_dx / p_radius * 0.5f + 0.5f) * 255.0f), 0.0f, 255.0f));
			texel[1] = uint8_t(CLAMP(Math::round((best_dy / p_radius * 0.5f + 0.5f) * 255.0f), 0.0f, 255.0f));
			texel[2] = uint8_t(CLAMP(Math::round(best->offset * 255.0f), 0.0f, 255.0f));
			texel[3] = uint8_t(CLAMP(Math::round(best->strength * rim * rim * (3.0f - 2.0f * rim) * 255.0f), 0.0f, 255.0f));
		}
	}
	return data;
}

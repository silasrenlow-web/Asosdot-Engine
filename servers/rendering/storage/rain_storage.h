/**************************************************************************/
/*  rain_storage.h                                                        */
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

#include "core/math/color.h"
#include "core/math/transform_3d.h"
#include "core/templates/rid_owner.h"
#include "core/templates/vector.h"
#include "servers/rendering/rendering_server_enums.h"

#include <atomic>

// Asosdot rain: the state a scene's rain hands to the renderers. Plain CPU data
// shared by every backend, like RendererLensFlare: how hard it rains, how wet
// and flooded surfaces have become, the wind, the look of wet surfaces, the
// height field that tells which surfaces are open to the sky, the animated
// ripple frames and a lightning flash. A scenario points at one rain
// (scenario_set_rain), and every view of that scenario shades with it.
class RendererRain {
public:
	struct Rain {
		// Weather, 0..1.
		float intensity = 0.0f; // How hard it rains right now.
		float wetness = 0.0f; // How wet open surfaces have become.
		float puddles = 0.0f; // How far puddles have filled.

		Vector3 wind; // m/s, world space.

		// Look of wet surfaces (multipliers, 1 = the built-in look).
		float darkening = 1.0f;
		float gloss = 1.0f;
		float ripples = 1.0f;
		float streaks = 1.0f;
		float puddle_scale = 0.25f; // Puddle pattern frequency, 1/m.

		// A GPUParticlesCollisionHeightField3D base (particles collision RID) of
		// the area around the camera, and where it is. Surfaces under something
		// in it stay dry. Invalid = everything is open to the sky.
		RID occlusion;
		Transform3D occlusion_transform;

		RID ripple_texture; // Texture2DArray of ripple height frames; invalid = the built-in ripples.
		float ripple_fps = 30.0f;
		float ripple_size = 1.2f; // Metres one frame covers.

		// Lightning: added light on the sky and background, 0 = none.
		float flash = 0.0f;
		Color flash_color = Color(0.8, 0.85, 1.0);
	};

private:
	static RendererRain *singleton;

	mutable RID_Owner<Rain, true> rain_owner;
	std::atomic<int> quality;

public:
	static RendererRain *get_singleton() { return singleton; }

	RendererRain();
	~RendererRain();

	RID rain_allocate();
	void rain_initialize(RID p_rid);
	void rain_free(RID p_rid);

	bool owns_rain(RID p_rid) const { return rain_owner.owns(p_rid); }

	void rain_set_weather(RID p_rain, float p_intensity, float p_wetness, float p_puddles);
	void rain_set_wind(RID p_rain, const Vector3 &p_wind);
	void rain_set_surface(RID p_rain, float p_darkening, float p_gloss, float p_ripples, float p_streaks, float p_puddle_scale);
	void rain_set_occlusion(RID p_rain, RID p_heightfield, const Transform3D &p_transform);
	void rain_set_ripple_texture(RID p_rain, RID p_texture_array, float p_fps, float p_size);
	void rain_set_flash(RID p_rain, float p_energy, const Color &p_color);

	// Global, read and written from any thread (games change it from their
	// settings menu, Rain3D nodes read it every frame).
	void set_quality(RSE::RainQuality p_quality) { quality.store(int(p_quality)); }
	RSE::RainQuality get_quality() const { return RSE::RainQuality(quality.load()); }

	// The built-in ripple map (see the .cpp), RGBA8, p_size square, spots of
	// p_radius texels. Renderers make a texture of it once.
	static Vector<uint8_t> make_ripple_map(int p_size = 512, int p_radius = 48);

	// Whether a particles collision height field is some rain's view of the roofs.
	bool is_occlusion(RID p_heightfield) const;

	// Renderer side. Null for an invalid or freed rain.
	const Rain *rain_get(RID p_rain) const { return rain_owner.get_or_null(p_rain); }
};

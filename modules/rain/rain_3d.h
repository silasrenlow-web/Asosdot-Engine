/**************************************************************************/
/*  rain_3d.h                                                             */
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

#include "core/math/random_pcg.h"
#include "core/variant/typed_array.h"
#include "scene/3d/node_3d.h"
#include "servers/audio/audio_stream.h"

class AudioStreamPlayer;
class AudioStreamPlayer3D;
class Camera3D;
class DirectionalLight3D;
class GPUParticles3D;
class GPUParticlesCollisionHeightField3D;
class MeshInstance3D;
class ParticleProcessMaterial;
class ShaderMaterial;
class Texture2DArray;
class Texture2DRD;

// Asosdot rain: rain for a whole scene from one node.
//
// - Falling drops (GPU particles, one streak each) around the camera, stopped
//   by roofs and anything else drawn: a height field of the scene, seen from
//   above, follows the camera. The drops, splashes and veil also read that
//   field in their shaders and fade out under a roof, so rain never falls
//   inside a room however it got there.
// - Splashes and ripple rings where the drops land, on the exact surface hit.
// - A veil of distant rain past the particles.
// - In the editor, View Rain in the 3D viewport's view menu hides all of it
//   (drops, splashes, veil, wet surfaces) while working on a scene.
// - Wet surfaces on every material (darker, glossy, puddles with ripples,
//   water running down walls), done by the renderer (RenderingServer rain).
//   Under a roof stays dry, from the same height field.
// - Lightning: flickering flashes that light the sky and the world (with
//   shadows), bolts, and thunder from where it struck, after the time the
//   sound needs to get there.
// - Rain and thunder sounds built in (CC0 / CC-BY, see assets/CREDITS.md),
//   muffled under a roof; every one can be replaced by the game's own.
// - Wind with gusts, wetness that builds up and dries, fade_to(), presets.
// - Quality (RenderingServer.rain_set_quality / the rendering/rain/quality
//   project setting) sets the drop count, splashes, height field and the wet
//   surface detail, so a settings menu can offer it.
class Rain3D : public Node3D {
	GDCLASS(Rain3D, Node3D);

public:
	enum Preset {
		PRESET_DRIZZLE,
		PRESET_RAIN,
		PRESET_DOWNPOUR,
		PRESET_STORM,
		PRESET_MAX,
	};

private:
	// Weather.
	bool enabled = true;
	float intensity = 0.7;

	// Drops.
	Color drop_color = Color(0.72, 0.78, 0.88);
	float drop_opacity = 0.7;
	float drop_length = 0.9;
	float drop_width = 0.011;
	float fall_speed = 13.0;
	float drop_glow = 0.06;
	float drop_light_scatter = 1.6;

	// Splashes.
	float splash_amount = 0.8;
	float splash_size = 0.07;
	float splash_height = 0.14;
	float splash_opacity = 0.7;

	// Wind.
	float wind_direction = 20.0;
	float wind_strength = 0.08;
	float wind_gusts = 0.3;
	float wind_gust_speed = 0.4;

	// Wet surfaces.
	bool wetness_follows_rain = true;
	float wetness = 0.0;
	float puddles = 0.0;
	float max_wetness = 1.0;
	float max_puddles = 0.6;
	float wetting_time = 30.0;
	float drying_time = 120.0;
	float puddle_fill_time = 90.0;
	float surface_darkening = 1.0;
	float surface_gloss = 1.0;
	float surface_ripples = 1.0;
	float surface_streaks = 1.0;
	float puddle_size = 4.0;
	Ref<Texture2DArray> ripple_texture;
	float ripple_fps = 30.0;
	float ripple_size = 1.2;

	// Area.
	NodePath follow_target;
	float rain_height = 18.0;
	float fall_below = 10.0;
	uint32_t collision_mask = (1 << 19) - 1; // Every layer but the rain's own (20).
	int rain_layer = 20;
	bool always_update_occlusion = false;

	// Distant rain.
	bool distant_rain = true;
	float distant_rain_opacity = 0.5;

	// Lightning.
	bool lightning_enabled = false;
	float lightning_min_interval = 25.0;
	float lightning_max_interval = 70.0;
	float lightning_min_rain = 0.3;
	float lightning_strength = 1.0;
	Color lightning_color = Color(0.78, 0.86, 1.0);
	bool lightning_light = true;
	bool lightning_bolts = true;

	// Sound.
	bool sound_enabled = true;
	StringName sound_bus = SNAME("Master");
	float sound_volume_db = -6.0;
	Ref<AudioStream> sound_light;
	Ref<AudioStream> sound_medium;
	Ref<AudioStream> sound_heavy;
	Ref<AudioStream> sound_sheltered;
	uint32_t shelter_mask = 1;
	float thunder_volume_db = 0.0;
	float thunder_delay_scale = 0.5;
	TypedArray<AudioStream> thunder_near_sounds;
	TypedArray<AudioStream> thunder_far_sounds;

	// The renderer's side.
	RID rain;
	RID scenario;

	// Made at run time, never saved.
	GPUParticles3D *drops = nullptr;
	GPUParticles3D *splashes = nullptr;
	GPUParticlesCollisionHeightField3D *height_field = nullptr;
	MeshInstance3D *veil = nullptr;
	MeshInstance3D *bolt = nullptr;
	DirectionalLight3D *flash_light = nullptr;
	AudioStreamPlayer *loop_players[4] = {}; // Light, medium, heavy, sheltered.
	Ref<ParticleProcessMaterial> drop_process;
	Ref<ParticleProcessMaterial> splash_process;
	Ref<ShaderMaterial> drop_material;
	Ref<ShaderMaterial> splash_material;
	Ref<ShaderMaterial> veil_material;
	Ref<ShaderMaterial> bolt_material;
	// The height field's texture, handed to the drop, splash and veil shaders
	// so they can fade out under a roof instead of only being stopped by it.
	Ref<Texture2DRD> occlusion_texture;
	RID occlusion_texture_rid;
	float occlusion_poll = 0.0;
	// The editor's preview of wetness/puddles once it has rained a while. Kept
	// apart from the exported properties, so looking at a scene in the editor
	// never changes (or dirties) what is saved in it.
	float editor_wetness = 0.0;
	float editor_puddles = 0.0;
	// View Rain in the 3D viewport's view menu (editors/3d/show_rain). Editor
	// only: the running game never reads it.
	bool editor_rain_shown = true;

	struct Pulse {
		float start = 0.0;
		float rise = 0.01;
		float hold = 0.02;
		float fall = 0.05;
		float peak = 1.0;
	};
	struct PendingThunder {
		float time_left = 0.0;
		float distance = 0.0;
		float strength = 1.0;
		Vector3 direction;
	};
	struct ThunderVoice {
		AudioStreamPlayer3D *player = nullptr;
		Vector3 direction;
	};
	LocalVector<Pulse> pulses;
	LocalVector<PendingThunder> pending_thunder;
	LocalVector<ThunderVoice> thunder_voices;
	float flash_time = 0.0;
	float flash_strength = 0.0;
	bool flashing = false;
	float bolt_time = -1.0;
	float next_strike = 30.0;
	int light_warm_frames = 0;

	bool built = false;
	int applied_quality = -1;
	float applied_ratio = -1.0;
	bool applied_active = false;
	float radius = 12.0;
	Vector3 anchor;
	bool have_anchor = false;
	Vector3 wind_velocity;
	float time = 0.0;
	float wind_timer = 0.0;
	float fade_target = -1.0;
	float fade_speed = 0.0;
	float shelter = 0.0;
	float shelter_target = 0.0;
	bool sheltered = false;
	float shelter_timer = 0.0;
	int refresh_frames = 0;
	float quality_poll = 0.0;
	RandomPCG rng;

	static Ref<Texture2DArray> builtin_streaks;
	static Ref<Texture2DArray> builtin_splash;
	static Ref<AudioStream> builtin_sounds[10];
	static bool builtin_sounds_loaded;

	void _build();
	void _clear();
	void _apply_quality();
	void _apply_looks();
	void _apply_wind(float p_gust);
	void _update_anchor(bool p_force);
	void _update_occlusion_uniforms(bool p_fetch_texture);
	bool _editor_rain_hidden() const;
	void _update_weather(float p_delta);
	void _update_renderer();
	void _update_audio();
	void _update_lightning(float p_delta);
	void _update_thunder(float p_delta);
	void _update_shelter();
	void _update_veil();
	void _set_flash(float p_level);
	void _make_bolt(const Vector3 &p_direction, float p_distance);
	void _play_thunder(const PendingThunder &p_thunder);
	Ref<AudioStream> _pick_thunder(float p_distance);
	Ref<AudioStream> _loop_stream(int p_index) const;
	float _roll_interval();
	Camera3D *_get_camera() const;
	bool _is_running_game() const;
	void _strike_from_button();

	static Ref<Texture2DArray> _get_builtin_streaks();
	static Ref<Texture2DArray> _get_builtin_splash();
	static void _load_builtin_sounds();

protected:
	void _notification(int p_what);
	static void _bind_methods();
	void _validate_property(PropertyInfo &p_property) const;

public:
	void set_enabled(bool p_enabled);
	bool is_enabled() const;
	void set_intensity(float p_intensity);
	float get_intensity() const;

	void set_drop_color(const Color &p_color);
	Color get_drop_color() const;
	void set_drop_opacity(float p_opacity);
	float get_drop_opacity() const;
	void set_drop_length(float p_length);
	float get_drop_length() const;
	void set_drop_width(float p_width);
	float get_drop_width() const;
	void set_fall_speed(float p_speed);
	float get_fall_speed() const;
	void set_drop_glow(float p_glow);
	float get_drop_glow() const;
	void set_drop_light_scatter(float p_scatter);
	float get_drop_light_scatter() const;

	void set_splash_amount(float p_amount);
	float get_splash_amount() const;
	void set_splash_size(float p_size);
	float get_splash_size() const;
	void set_splash_height(float p_height);
	float get_splash_height() const;
	void set_splash_opacity(float p_opacity);
	float get_splash_opacity() const;

	void set_wind_direction(float p_degrees);
	float get_wind_direction() const;
	void set_wind_strength(float p_strength);
	float get_wind_strength() const;
	void set_wind_gusts(float p_gusts);
	float get_wind_gusts() const;
	void set_wind_gust_speed(float p_speed);
	float get_wind_gust_speed() const;

	void set_wetness_follows_rain(bool p_follows);
	bool is_wetness_following_rain() const;
	void set_wetness(float p_wetness);
	float get_wetness() const;
	void set_puddles(float p_puddles);
	float get_puddles() const;
	void set_max_wetness(float p_max);
	float get_max_wetness() const;
	void set_max_puddles(float p_max);
	float get_max_puddles() const;
	void set_wetting_time(float p_seconds);
	float get_wetting_time() const;
	void set_drying_time(float p_seconds);
	float get_drying_time() const;
	void set_puddle_fill_time(float p_seconds);
	float get_puddle_fill_time() const;
	void set_surface_darkening(float p_amount);
	float get_surface_darkening() const;
	void set_surface_gloss(float p_amount);
	float get_surface_gloss() const;
	void set_surface_ripples(float p_amount);
	float get_surface_ripples() const;
	void set_surface_streaks(float p_amount);
	float get_surface_streaks() const;
	void set_puddle_size(float p_metres);
	float get_puddle_size() const;
	void set_ripple_texture(const Ref<Texture2DArray> &p_texture);
	Ref<Texture2DArray> get_ripple_texture() const;
	void set_ripple_fps(float p_fps);
	float get_ripple_fps() const;
	void set_ripple_size(float p_metres);
	float get_ripple_size() const;

	void set_follow_target(const NodePath &p_path);
	NodePath get_follow_target() const;
	void set_rain_height(float p_height);
	float get_rain_height() const;
	void set_fall_below(float p_depth);
	float get_fall_below() const;
	void set_collision_mask(uint32_t p_mask);
	uint32_t get_collision_mask() const;
	void set_rain_layer(int p_layer);
	int get_rain_layer() const;
	void set_always_update_occlusion(bool p_always);
	bool is_always_updating_occlusion() const;

	void set_distant_rain(bool p_enabled);
	bool has_distant_rain() const;
	void set_distant_rain_opacity(float p_opacity);
	float get_distant_rain_opacity() const;

	void set_lightning_enabled(bool p_enabled);
	bool is_lightning_enabled() const;
	void set_lightning_min_interval(float p_seconds);
	float get_lightning_min_interval() const;
	void set_lightning_max_interval(float p_seconds);
	float get_lightning_max_interval() const;
	void set_lightning_min_rain(float p_intensity);
	float get_lightning_min_rain() const;
	void set_lightning_strength(float p_strength);
	float get_lightning_strength() const;
	void set_lightning_color(const Color &p_color);
	Color get_lightning_color() const;
	void set_lightning_light(bool p_enabled);
	bool has_lightning_light() const;
	void set_lightning_bolts(bool p_enabled);
	bool has_lightning_bolts() const;

	void set_sound_enabled(bool p_enabled);
	bool is_sound_enabled() const;
	void set_sound_bus(const StringName &p_bus);
	StringName get_sound_bus() const;
	void set_sound_volume_db(float p_db);
	float get_sound_volume_db() const;
	void set_sound_light(const Ref<AudioStream> &p_stream);
	Ref<AudioStream> get_sound_light() const;
	void set_sound_medium(const Ref<AudioStream> &p_stream);
	Ref<AudioStream> get_sound_medium() const;
	void set_sound_heavy(const Ref<AudioStream> &p_stream);
	Ref<AudioStream> get_sound_heavy() const;
	void set_sound_sheltered(const Ref<AudioStream> &p_stream);
	Ref<AudioStream> get_sound_sheltered() const;
	void set_shelter_mask(uint32_t p_mask);
	uint32_t get_shelter_mask() const;
	void set_thunder_volume_db(float p_db);
	float get_thunder_volume_db() const;
	void set_thunder_delay_scale(float p_scale);
	float get_thunder_delay_scale() const;
	void set_thunder_near_sounds(const TypedArray<AudioStream> &p_sounds);
	TypedArray<AudioStream> get_thunder_near_sounds() const;
	void set_thunder_far_sounds(const TypedArray<AudioStream> &p_sounds);
	TypedArray<AudioStream> get_thunder_far_sounds() const;

	// Doing things.
	void fade_to(float p_intensity, float p_seconds = 6.0);
	void apply_preset(Preset p_preset);
	void strike_lightning(float p_distance = -1.0, float p_strength = 1.0);
	void refresh_occlusion();
	float get_effective_intensity() const;
	float get_shelter() const;
	bool is_sheltered() const;
	bool is_point_sheltered(const Vector3 &p_point) const;
	RID get_rain() const;
	Callable get_strike_lightning_button() const;

	static void free_static_resources();

	Rain3D();
	~Rain3D();
};

VARIANT_ENUM_CAST(Rain3D::Preset);

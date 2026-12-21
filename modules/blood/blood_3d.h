/**************************************************************************/
/*  blood_3d.h                                                            */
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

#include "scene/3d/node_3d.h"
#include "scene/resources/texture.h"

class BloodLayer3D;
struct BloodSettings;

// Squirts blood: drops that fly under gravity and leave stains on whatever they
// hit. The drops and stains belong to the scene, not to this node, so they stay
// when the thing that was bleeding is freed.
class Blood3D : public Node3D {
	GDCLASS(Blood3D, Node3D);

public:
	enum StainMode {
		STAIN_AUTO,
		STAIN_DECAL,
		STAIN_SURFACE,
	};

private:
	bool emitting = false;
	bool one_shot = true;
	bool preview_in_editor = false;
	int amount = 60;
	float burst_time = 0.2f;
	float rate = 40.0f;
	float pulse_rate = 0.0f;

	Vector3 direction = Vector3(0, 0.35, -1);
	float spread = 18.0f;
	float speed = 3.0f;
	float speed_randomness = 0.35f;
	float emission_radius = 0.02f;
	Vector3 gravity = Vector3(0, -9.8, 0);
	float drag = 0.3f;
	float lifetime = 3.0f;
	uint32_t collision_mask = 1;
	bool ignore_parent_bodies = true;

	float drop_size = 0.018f;
	float size_randomness = 0.6f;
	float streak = 0.022f;
	Color drop_color = Color(0.3f, 0.004f, 0.008f);
	float drop_roughness = 0.12f;

	TypedArray<Texture2D> stain_textures;
	Color stain_color = Color(0.55f, 0.32f, 0.32f);
	float stain_size = 0.16f;
	float stain_size_randomness = 0.5f;
	float stain_chance = 1.0f;
	float stain_wetness = 0.8f;
	float stain_bump = 1.0f;
	float stain_depth = 0.12f;
	float stain_pool_distance = 0.04f;
	float stain_lifetime = 0.0f;
	float stain_fade_time = 2.0f;
	int max_stains = 128;
	uint32_t stain_cull_mask = 0xfffff;
	StainMode stain_mode = STAIN_AUTO;

	// What is still to come out of the current squirt.
	int burst_left = 0;
	float burst_carry = 0.0f;
	float emit_carry = 0.0f;
	double pulse_time = 0.0;
	bool burst_running = false;

	Ref<BloodSettings> settings;
	Vector<RID> excluded;

	void _settings_changed();
	Ref<BloodSettings> _get_settings();
	void _collect_excluded();
	void _update_processing();
	void _emit(BloodLayer3D *p_layer, int p_count, float p_speed_scale);
	void _step(double p_delta);
	BloodLayer3D *_find_layer(bool p_create) const;
	Callable _get_squirt_button();
	Callable _get_clear_button();

protected:
	void _notification(int p_what);
	static void _bind_methods();

public:
	void set_emitting(bool p_emitting);
	bool is_emitting() const;
	void squirt();
	void restart();
	Dictionary add_stain(const Vector3 &p_position, const Vector3 &p_normal, float p_size = 0.0f, const Ref<Texture2D> &p_texture = Ref<Texture2D>());
	void clear_stains();
	static void clear_all_stains();
	int get_stain_count() const;
	int get_drop_count() const;
	TypedArray<Dictionary> get_stains() const;

	// The local direction drops leave in, without their spread.
	Vector3 get_emission_direction() const;

	void set_one_shot(bool p_one_shot);
	bool is_one_shot() const;
	void set_preview_in_editor(bool p_preview);
	bool is_preview_in_editor() const;
	void set_amount(int p_amount);
	int get_amount() const;
	void set_burst_time(float p_time);
	float get_burst_time() const;
	void set_rate(float p_rate);
	float get_rate() const;
	void set_pulse_rate(float p_rate);
	float get_pulse_rate() const;
	void set_direction(const Vector3 &p_direction);
	Vector3 get_direction() const;
	void set_spread(float p_degrees);
	float get_spread() const;
	void set_speed(float p_speed);
	float get_speed() const;
	void set_speed_randomness(float p_randomness);
	float get_speed_randomness() const;
	void set_emission_radius(float p_radius);
	float get_emission_radius() const;
	void set_gravity(const Vector3 &p_gravity);
	Vector3 get_gravity() const;
	void set_drag(float p_drag);
	float get_drag() const;
	void set_lifetime(float p_lifetime);
	float get_lifetime() const;
	void set_collision_mask(uint32_t p_mask);
	uint32_t get_collision_mask() const;
	void set_ignore_parent_bodies(bool p_ignore);
	bool is_ignoring_parent_bodies() const;
	void set_drop_size(float p_size);
	float get_drop_size() const;
	void set_size_randomness(float p_randomness);
	float get_size_randomness() const;
	void set_streak(float p_streak);
	float get_streak() const;
	void set_drop_color(const Color &p_color);
	Color get_drop_color() const;
	void set_drop_roughness(float p_roughness);
	float get_drop_roughness() const;
	void set_stain_textures(const TypedArray<Texture2D> &p_textures);
	TypedArray<Texture2D> get_stain_textures() const;
	void set_stain_color(const Color &p_color);
	Color get_stain_color() const;
	void set_stain_size(float p_size);
	float get_stain_size() const;
	void set_stain_size_randomness(float p_randomness);
	float get_stain_size_randomness() const;
	void set_stain_chance(float p_chance);
	float get_stain_chance() const;
	void set_stain_wetness(float p_wetness);
	float get_stain_wetness() const;
	void set_stain_bump(float p_bump);
	float get_stain_bump() const;
	void set_stain_depth(float p_depth);
	float get_stain_depth() const;
	void set_stain_pool_distance(float p_distance);
	float get_stain_pool_distance() const;
	void set_stain_lifetime(float p_lifetime);
	float get_stain_lifetime() const;
	void set_stain_fade_time(float p_time);
	float get_stain_fade_time() const;
	void set_max_stains(int p_max);
	int get_max_stains() const;
	void set_stain_cull_mask(uint32_t p_mask);
	uint32_t get_stain_cull_mask() const;
	void set_stain_mode(StainMode p_mode);
	StainMode get_stain_mode() const;

	PackedStringArray get_configuration_warnings() const override;

	Blood3D();
};

VARIANT_ENUM_CAST(Blood3D::StainMode);

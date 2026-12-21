/**************************************************************************/
/*  spinning_motion_3d.h                                                  */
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

#include "spinning_blades.h"

#include "scene/3d/node_3d.h"
#include "scene/resources/material.h"
#include "scene/resources/shader.h"

class CylinderMesh;
class MeshInstance3D;

// A rotor that spins too fast to draw: a translucent, motion blurred disc, for
// helicopter rotors, fans and turbines whose real blades are hidden. The disc
// lies in the node's XZ plane and turns around its Y axis.
class SpinningMotion3D : public Node3D {
	GDCLASS(SpinningMotion3D, Node3D);

public:
	// There is no slow: below about ten turns a second the eye follows single
	// blades, and a disc that only imitates them stops reading as a rotor.
	static constexpr int MIN_SPEED_RPM = 600;
	static constexpr int MAX_SPEED_RPM = 6000;

private:
	float radius = 3.0f;
	float depth = 0.15f;
	float hub_radius = 0.25f;
	float speed = 1500.0f;
	int blade_count = 4;
	float blade_width = 0.3f;
	float opacity = 0.45f;
	float streak_strength = 0.6f;
	Color blade_color = Color(0.13f, 0.13f, 0.14f);
	Color tip_color = Color(0.85f, 0.7f, 0.2f, 0.4f);
	bool clockwise = false;
	bool shaded = true;
	bool preview_in_editor = true;
	uint32_t layers = 1;

	NodePath blade_source;
	float blade_opacity = 0.6f;
	float blade_sharpness = 0.35f;
	float blade_smear = 1.0f;
	int blur_samples = 32;
	SpinningBlades blades;
	bool blades_queued = false;

	bool active = true;
	float spin_up_time = 3.0f;
	float spin_down_time = 5.0f;
	// 0 at rest, 1 at full speed.
	float spool = 1.0f;
	// The way down to rest, fixed when it starts so that it ends exactly there.
	bool winding_down = false;
	float wind_from_phase = 0.0f;
	float wind_to_phase = 0.0f;
	float wind_from_spool = 0.0f;
	float wind_duration = 0.0f;
	float wind_time = 0.0f;

	float phase = 0.0f;
	float ghost_phase = 0.0f;

	MeshInstance3D *disc = nullptr;
	Ref<CylinderMesh> mesh;
	Ref<ShaderMaterial> material;

	static Ref<Shader> shaders[2];

	void _update_shape();
	void _update_material();
	void _update_phase();
	void _update_processing();
	void _advance(double p_delta);
	float _speed_factor() const;
	float _full_rate() const;
	void _apply_spool();
	// Jumps to rest or to full speed, as active says.
	void _settle();
	void _queue_blades();
	void _build_blades();
	void _update_blades();
	Callable _get_refresh_button();

protected:
	void _notification(int p_what);
	static void _bind_methods();

public:
	static void free_shared();

	void set_radius(float p_radius);
	float get_radius() const;
	void set_depth(float p_depth);
	float get_depth() const;
	void set_hub_radius(float p_radius);
	float get_hub_radius() const;
	void set_speed(float p_rpm);
	float get_speed() const;
	void set_clockwise(bool p_clockwise);
	bool is_clockwise() const;
	void set_blade_count(int p_count);
	int get_blade_count() const;
	void set_blade_width(float p_width);
	float get_blade_width() const;
	void set_blade_color(const Color &p_color);
	Color get_blade_color() const;
	void set_tip_color(const Color &p_color);
	Color get_tip_color() const;
	void set_opacity(float p_opacity);
	float get_opacity() const;
	void set_streak_strength(float p_strength);
	float get_streak_strength() const;
	void set_shaded(bool p_shaded);
	bool is_shaded() const;
	void set_preview_in_editor(bool p_preview);
	bool is_preview_in_editor() const;
	void set_layers(uint32_t p_layers);
	uint32_t get_layers() const;

	void set_active(bool p_active);
	bool is_active() const;
	void set_spin_up_time(float p_time);
	float get_spin_up_time() const;
	void set_spin_down_time(float p_time);
	float get_spin_down_time() const;
	// 0 at rest, 1 at full speed.
	float get_spin_amount() const;

	// How far the pattern has turned, in radians. It is not the angle of a real
	// blade, which at these speeds would alias.
	float get_phase() const;

	void set_blade_source(const NodePath &p_path);
	NodePath get_blade_source() const;
	void set_blade_opacity(float p_opacity);
	float get_blade_opacity() const;
	void set_blade_sharpness(float p_sharpness);
	float get_blade_sharpness() const;
	void set_blade_smear(float p_smear);
	float get_blade_smear() const;
	void set_blur_samples(int p_samples);
	int get_blur_samples() const;
	// Looks for the blades again, after the model changed.
	void refresh_blades();
	int get_blade_triangle_count() const;

	PackedStringArray get_configuration_warnings() const override;
	// How much of the space between two blades the motion blur covers, 0 to 1.
	float get_blur_amount() const;

	AABB get_disc_aabb() const;

	SpinningMotion3D();
};

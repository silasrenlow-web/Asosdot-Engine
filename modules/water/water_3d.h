/**************************************************************************/
/*  water_3d.h                                                            */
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

#include "water_ripples.h"

#include "core/templates/hash_map.h"
#include "core/variant/typed_array.h"
#include "scene/3d/node_3d.h"
#include "scene/resources/material.h"
#include "servers/audio/audio_stream.h"

class Area3D;
class ArrayMesh;
class AudioStreamPlayer3D;
class BoxShape3D;
class CollisionShape3D;
class CPUParticles3D;
class MeshInstance3D;
class WaterDrain3D;

// A volume of water: a box filled from its bottom up to Water Level. It draws the
// surface (waves, ripples, refraction, reflection, depth colour, foam, caustics)
// and the view from inside it, tells which bodies are in it, floats them, and can
// be drained and filled.
class Water3D : public Node3D {
	GDCLASS(Water3D, Node3D);

public:
	enum Quality {
		QUALITY_LOW,
		QUALITY_MEDIUM,
		QUALITY_HIGH,
	};

private:
	static constexpr int MAX_DRAINS = 8;

	struct Occupant {
		AABB bounds; // In the body's own space.
		float submersion = 0.0f;
		Vector3 last_position;
		bool has_last_position = false;
		float ripple_wait = 0.0f;
	};

	// Shape.
	Vector3 size = Vector3(4, 2, 4);
	float water_level = 1.0;
	bool draw_sides = false;

	// Look.
	Color shallow_color = Color(0.34, 0.66, 0.6);
	Color deep_color = Color(0.025, 0.11, 0.13);
	float clarity = 3.0;
	float roughness = 0.04;
	float reflection_strength = 1.0;
	bool mirror_reflections = false;
	float refraction_strength = 0.35;
	float caustics_strength = 0.6;
	float foam_amount = 0.25;
	Color foam_color = Color(0.72, 0.76, 0.76);

	// Waves.
	float wave_height = 0.02;
	float wave_length = 1.6;
	float wave_speed = 1.0;
	float wave_direction = 30.0;
	float detail_strength = 0.5;
	float detail_scale = 1.6;

	// Textures of the user's own; empty uses the built-in ones.
	Ref<Texture2D> normal_texture;
	Ref<Texture2D> foam_texture;
	Ref<Texture2D> caustics_texture;

	bool underwater_view = true;

	// Touch and physics.
	uint32_t collision_mask = 0xFFFFFFFF;
	bool float_bodies = true;
	float buoyancy = 1.5;
	float water_drag = 2.5;
	float angular_drag = 1.5;
	bool ripples_enabled = true;
	bool splashes_enabled = true;
	Ref<AudioStream> splash_sound;

	// Draining and filling.
	float drain_duration = 6.0;
	float fill_duration = 6.0;
	float drain_pull = 1.0;
	Ref<AudioStream> flow_sound;

	// Running state.
	float flow_target_level = 0.0;
	float flow_speed = 0.0; // Levels per second.
	int flow_direction = 0; // -1 draining, 1 filling.
	float flow_amount = 0.0; // Eases in and out, for the look.
	float recede = 0.0;
	float time = 0.0;
	float quality_poll = 0.0;
	int applied_quality = -1;

	Vector<ObjectID> drains;
	HashMap<ObjectID, Occupant> occupants;
	Vector<ObjectID> visiting_areas;
	WaterRipples ripples;

	// Internal nodes and resources.
	MeshInstance3D *surface = nullptr;
	MeshInstance3D *underwater = nullptr;
	Area3D *area = nullptr;
	CollisionShape3D *area_shape = nullptr;
	Ref<BoxShape3D> box_shape;
	Ref<ArrayMesh> surface_mesh;
	Ref<ShaderMaterial> surface_material;
	Ref<ShaderMaterial> side_material;
	Ref<ShaderMaterial> underwater_material;
	static constexpr int SPLASH_EMITTERS = 4;
	CPUParticles3D *splash_emitters[SPLASH_EMITTERS] = {};
	int next_splash_emitter = 0;
	AudioStreamPlayer3D *splash_player = nullptr;
	AudioStreamPlayer3D *flow_player = nullptr;
	bool shape_dirty = true;
	bool mesh_dirty = true;
	bool material_dirty = true;

	static int quality;
	static Ref<Shader> surface_shader;
	static Ref<Shader> surface_medium_shader;
	static Ref<Shader> surface_low_shader;
	static Ref<Shader> mirror_shader;
	static Ref<Shader> underwater_shader;
	static Ref<Shader> underwater_low_shader;
	static Ref<Texture2D> builtin_normal;
	static Ref<Texture2D> builtin_foam;
	static Ref<Texture2D> builtin_caustics;

	static void _make_shared();

	void _build_mesh();
	void _update_material();
	void _update_level();
	void _update_shape();
	void _update_drains();
	void _set_shader_parameter(const StringName &p_name, const Variant &p_value);
	float _surface_local_y() const;
	float _get_wave_height(const Vector2 &p_world) const;
	float _get_float_height(const Vector3 &p_global_position) const;
	Vector3 _get_drain_flow(const Vector3 &p_local) const;

	void _body_entered(Node3D *p_body);
	void _body_exited(Node3D *p_body);
	void _area_entered(Area3D *p_area);
	void _area_exited(Area3D *p_area);
	static AABB _get_body_bounds(Node3D *p_body);
	static Vector3 _get_body_velocity(Node3D *p_body);
	void _physics_step(float p_delta);
	void _step_level(float p_delta);
	void _process_step(float p_delta);
	void _splash_at(const Vector3 &p_global, float p_speed, float p_size);
	void _start_flow(float p_level, float p_duration);

protected:
	void _notification(int p_what);
	static void _bind_methods();

public:
	static void set_quality(int p_quality);
	static int get_quality();
	static void free_shared();

	void set_size(const Vector3 &p_size);
	Vector3 get_size() const;
	void set_water_level(float p_level);
	float get_water_level() const;
	void set_draw_sides(bool p_enabled);
	bool is_drawing_sides() const;

	void set_shallow_color(const Color &p_color);
	Color get_shallow_color() const;
	void set_deep_color(const Color &p_color);
	Color get_deep_color() const;
	void set_clarity(float p_clarity);
	float get_clarity() const;
	void set_roughness(float p_roughness);
	float get_roughness() const;
	void set_reflection_strength(float p_strength);
	float get_reflection_strength() const;
	void set_mirror_reflections(bool p_enabled);
	bool has_mirror_reflections() const;
	void set_refraction_strength(float p_strength);
	float get_refraction_strength() const;
	void set_caustics_strength(float p_strength);
	float get_caustics_strength() const;
	void set_foam_amount(float p_amount);
	float get_foam_amount() const;
	void set_foam_color(const Color &p_color);
	Color get_foam_color() const;

	void set_wave_height(float p_height);
	float get_wave_height() const;
	void set_wave_length(float p_length);
	float get_wave_length() const;
	void set_wave_speed(float p_speed);
	float get_wave_speed() const;
	void set_wave_direction(float p_degrees);
	float get_wave_direction() const;
	void set_detail_strength(float p_strength);
	float get_detail_strength() const;
	void set_detail_scale(float p_scale);
	float get_detail_scale() const;

	void set_normal_texture(const Ref<Texture2D> &p_texture);
	Ref<Texture2D> get_normal_texture() const;
	void set_foam_texture(const Ref<Texture2D> &p_texture);
	Ref<Texture2D> get_foam_texture() const;
	void set_caustics_texture(const Ref<Texture2D> &p_texture);
	Ref<Texture2D> get_caustics_texture() const;
	void set_underwater_view(bool p_enabled);
	bool has_underwater_view() const;

	void set_collision_mask(uint32_t p_mask);
	uint32_t get_collision_mask() const;
	void set_float_bodies(bool p_enabled);
	bool is_floating_bodies() const;
	void set_buoyancy(float p_buoyancy);
	float get_buoyancy() const;
	void set_water_drag(float p_drag);
	float get_water_drag() const;
	void set_angular_drag(float p_drag);
	float get_angular_drag() const;
	void set_ripples_enabled(bool p_enabled);
	bool are_ripples_enabled() const;
	void set_splashes_enabled(bool p_enabled);
	bool are_splashes_enabled() const;
	void set_splash_sound(const Ref<AudioStream> &p_stream);
	Ref<AudioStream> get_splash_sound() const;

	void set_drain_duration(float p_seconds);
	float get_drain_duration() const;
	void set_fill_duration(float p_seconds);
	float get_fill_duration() const;
	void set_drain_pull(float p_pull);
	float get_drain_pull() const;
	void set_flow_sound(const Ref<AudioStream> &p_stream);
	Ref<AudioStream> get_flow_sound() const;

	// Draining and filling. A negative duration uses the node's own.
	void drain(float p_duration = -1.0, float p_to_level = 0.0);
	void fill(float p_duration = -1.0, float p_to_level = 1.0);
	void set_level_over_time(float p_level, float p_duration);
	void stop_flow();
	bool is_draining() const;
	bool is_filling() const;

	// Questions about the water.
	float get_surface_height(const Vector3 &p_global_position) const;
	bool is_point_underwater(const Vector3 &p_global_position) const;
	float get_submersion(Node3D *p_body) const;
	TypedArray<Node3D> get_bodies_in_water() const;
	TypedArray<Node3D> get_areas_in_water() const;
	bool is_in_water(Node3D *p_node) const;
	void add_ripple(const Vector3 &p_global_position, float p_strength = 0.04, float p_radius = 0.25);
	void splash(const Vector3 &p_global_position, float p_speed = 3.0, float p_size = 0.3);

	// Drains.
	void add_drain(WaterDrain3D *p_drain);
	void remove_drain(WaterDrain3D *p_drain);
	float get_drain_share(const WaterDrain3D *p_drain) const;
	// Where a point of the surface flows to: for the editor's arrows. Returns the drain or -1.
	int get_flow_at(const Vector2 &p_local, Vector2 &r_direction) const;

	PackedStringArray get_configuration_warnings() const override;

	Water3D();
};

VARIANT_ENUM_CAST(Water3D::Quality);

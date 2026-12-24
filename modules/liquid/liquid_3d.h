/**************************************************************************/
/*  liquid_3d.h                                                           */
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

#include "liquid_pool.h"
#include "liquid_spray.h"

#include "scene/3d/node_3d.h"
#include "scene/resources/material.h"
#include "scene/resources/texture.h"
#include "servers/audio/audio_stream.h"
#include "servers/physics_3d/physics_server_3d.h"

class AudioStreamPlayer3D;
class OmniLight3D;

// Any liquid: pours, splashes, runs down walls and stairs, spreads, collects, dries, hardens, burns.
class Liquid3D : public Node3D {
	GDCLASS(Liquid3D, Node3D);

public:
	enum LiquidType {
		TYPE_CUSTOM,
		TYPE_WATER,
		TYPE_OIL,
		TYPE_FUEL,
		TYPE_BLOOD,
		TYPE_MILK,
		TYPE_PAINT,
		TYPE_HONEY,
		TYPE_MUD,
		TYPE_SLIME,
		TYPE_ACID,
		TYPE_LAVA,
		TYPE_MERCURY,
		TYPE_MAX,
	};

	enum Quality {
		QUALITY_LOW,
		QUALITY_MEDIUM,
		QUALITY_HIGH,
	};

	// Everything the type decides. Changing one of them makes the type "Custom".
	struct Look {
		Color color = Color(0.72, 0.85, 0.88);
		float clarity = 3.0f;
		float viscosity = 1.0f; // Times that of water.
		float density = 1000.0f;
		float puddle_thickness = 0.004f;
		float stiffness = 0.0f; // Pa.
		float raggedness = 0.6f;
		float splashing = 1.0f;
		float clinging = 0.35f;
		float roughness = 0.04f;
		float metallic = 0.0f;
		float refraction = 0.6f;
		float sheen = 0.0f;
		float surface_detail = 0.5f;
		float foam_amount = 0.6f;
		Color foam_color = Color(0.9, 0.93, 0.95);
		float evaporation = 0.4f; // Millimeters per minute.
		float stain = 0.35f;
		float stain_time = 60.0f;
		float glow = 0.0f;
		Color glow_color = Color(1.0, 0.35, 0.05);
		float cooling_time = 0.0f;
		float cold_viscosity = 1.0f;
		float hardening_time = 0.0f;
		bool flammable = false;
		bool puts_out_fire = false;
		bool sets_fire = false;
		float slipperiness = 0.3f;

		bool is_same(const Look &p_other) const;
	};

private:
	class World : public LiquidWorld {
	public:
		PhysicsDirectSpaceState3D *space = nullptr;
		PhysicsDirectSpaceState3D::RayParameters ground;
		PhysicsDirectSpaceState3D::RayParameters air;
		int rays = 0;
		virtual bool ray(const Vector3 &p_from, const Vector3 &p_to, Vector3 &r_position, Vector3 &r_normal, bool *r_inside = nullptr) override;
		virtual bool hit(const Vector3 &p_from, const Vector3 &p_to, ObjectID p_ignore, Vector3 &r_position, Vector3 &r_normal, ObjectID &r_body) override;
	};

	struct Visitor {
		AABB bounds;
		Vector3 last_position;
		float depth = 0.0f; // How far it reaches into the liquid.
		float wetness = 0.0f; // Of its feet.
		float walked = 0.0f;
		float splash_wait = 0.0f;
		int missing = 0;
		bool inside = false;
		bool left_foot = false;
		bool mover = false;
	};

	struct TileInstance {
		RID instance;
		bool shown = false;
	};

	LiquidType liquid_type = TYPE_WATER;
	Look look;

	bool emitting = true;
	float flow_rate = 1.0f; // Liters per second.
	float amount = 0.0f; // Liters.
	float nozzle_radius = 0.03f;
	float pour_speed = 1.0f;
	float spread = 3.0f;
	float gurgle = 0.25f;
	float start_puddle = 0.0f;
	NodePath pour_into;

	Color stain_color = Color(0, 0, 0, 0);
	Color crust_color = Color(0.03, 0.028, 0.027);
	Ref<Texture2D> surface_texture;
	Ref<Texture2D> normal_texture;
	float texture_size = 1.0f;

	float burn_rate = 12.0f; // Millimeters per minute.
	float burn_spread = 0.6f;
	float flame_height = 0.7f;
	float smoke = 0.5f;
	Color fire_color = Color(1.0, 0.42, 0.1);
	bool fire_light = true;

	bool affect_bodies = true;
	float buoyancy = 1.0f;
	float drag = 1.0f;
	float footprints = 0.6f;

	Ref<AudioStream> pour_sound;
	Ref<AudioStream> splash_sound;

	float cell_size = 0.08f;
	int max_cells = 16000;
	int max_drops = 600;
	uint32_t collision_mask = 1;
	bool preview = false;

	LiquidPool pool;
	LiquidSpray spray;
	World world;
	LocalVector<LiquidPool::Spill> spills;
	HashMap<ObjectID, Visitor> visitors;
	double poured = 0.0; // m^3 since it started.
	double pending = 0.0;
	uint32_t poured_drops = 0;
	double time = 0.0;
	int ticks = 0;
	int waiting = 3; // Physics steps until the world can be asked for its ground.
	bool started = false;
	bool settings_dirty = true;
	bool material_dirty = true;
	bool was_burning = false;
	bool was_wet = false;
	Vector3 last_place;
	RID box_shape;
	float landing_rate = 0.0f;
	Vector3 landing_at;

	Ref<ShaderMaterial> pool_material;
	Ref<ShaderMaterial> stream_material;
	Ref<ShaderMaterial> drops_material;
	Ref<ShaderMaterial> fire_material;
	RID tile_mesh;
	int tile_mesh_steps = 0;
	RID tile_texture;
	int tile_layers = 0;
	Ref<Image> tile_image;
	LocalVector<TileInstance> tile_instances;
	int upload_cursor = 0;
	RID stream_mesh;
	RID stream_instance;
	RID drops_mesh;
	RID drops_multimesh;
	RID drops_instance;
	int drops_room = 0;
	RID fire_mesh;
	RID fire_multimesh;
	RID fire_instance;
	float fire_wait = 0.0f;
	int fire_count = 0;
	LiquidSpray::Surface stream_surface;
	double stream_time = 0.0;
	OmniLight3D *light = nullptr;
	AudioStreamPlayer3D *pour_player = nullptr;
	AudioStreamPlayer3D *splash_player = nullptr;
	int applied_quality = -1;

	static int quality;
	static Ref<Shader> shaders[6];
	static Ref<Shader> fire_shader;
	static Ref<Texture2D> noise;

	void _notification(int p_what);
	void _touched();
	void _dirty();
	bool _is_active() const;
	bool _find_world();
	void _apply_settings();
	void _fill_value(const Color &p_color, float *r_value) const;
	void _pour_step(float p_delta);
	void _physics_step(float p_delta);
	void _place_start_puddle();
	void _report_hits();
	void _update_visitors(float p_delta);
	void _find_visitors();
	void _step_visitor(Node3D *p_body, Visitor &r_visitor, float p_delta);
	void _meet_others();
	void _play_splash(const Vector3 &p_position, float p_strength);

	void _make_visuals();
	void _free_visuals();
	void _apply_material();
	void _draw_step(float p_delta);
	void _draw_tiles(bool p_visible);
	void _draw_spray(bool p_visible);
	void _draw_fire(bool p_visible, float p_delta);
	void _make_tile_mesh(int p_steps);
	static void _make_shared();
	static Ref<Shader> _get_shader(int p_kind, bool p_blended);

protected:
	static void _bind_methods();
	void _validate_property(PropertyInfo &p_property) const;

public:
	static Look get_type_look(LiquidType p_type);
	static void free_shared();
	static void set_quality(int p_quality);
	static int get_quality();

	void pour(const Vector3 &p_position, const Vector3 &p_velocity, float p_liters, const Color &p_color = Color(0, 0, 0, 0), float p_radius = 0.03f);
	float add_liquid(const Vector3 &p_position, float p_liters, float p_radius = 0.1f, const Color &p_color = Color(0, 0, 0, 0));
	float fill_box(const Transform3D &p_transform, const Vector3 &p_size, const Color &p_color = Color(0, 0, 0, 0));
	float absorb(const Vector3 &p_position, float p_radius, float p_liters);
	float drain(const Vector3 &p_position, float p_radius, float p_liters); // For LiquidDrain3D: also makes it run there.
	void splash(const Vector3 &p_position, float p_radius, float p_strength);
	void clear();
	void restart();
	void wake();

	float get_volume() const;
	float get_remaining() const;
	float get_wet_area() const;
	float get_depth_at(const Vector3 &p_position) const;
	float get_surface_height_at(const Vector3 &p_position) const;
	Vector3 get_velocity_at(const Vector3 &p_position) const;
	Color get_color_at(const Vector3 &p_position) const;
	float get_heat_at(const Vector3 &p_position) const;
	float get_slipperiness_at(const Vector3 &p_position) const;
	bool is_hard_at(const Vector3 &p_position) const;
	bool is_burning_at(const Vector3 &p_position) const;
	bool is_burning() const;
	bool is_moving() const;
	bool ignite(const Vector3 &p_position, float p_radius = 0.3f);
	void extinguish(const Vector3 &p_position = Vector3(), float p_radius = 0.0f);
	TypedArray<Node3D> get_bodies() const;
	Dictionary get_state() const;
	void set_state(const Dictionary &p_state);

	// Used by the gizmo: where the stream goes.
	void get_stream_path(Vector<Vector3> &r_points);

	void set_liquid_type(LiquidType p_type);
	LiquidType get_liquid_type() const { return liquid_type; }
	void set_pour_into(const NodePath &p_path);
	NodePath get_pour_into() const { return pour_into; }
	void set_surface_texture(const Ref<Texture2D> &p_texture);
	Ref<Texture2D> get_surface_texture() const { return surface_texture; }
	void set_normal_texture(const Ref<Texture2D> &p_texture);
	Ref<Texture2D> get_normal_texture() const { return normal_texture; }
	void set_pour_sound(const Ref<AudioStream> &p_sound) { pour_sound = p_sound; }
	Ref<AudioStream> get_pour_sound() const { return pour_sound; }
	void set_splash_sound(const Ref<AudioStream> &p_sound) { splash_sound = p_sound; }
	Ref<AudioStream> get_splash_sound() const { return splash_sound; }
	void set_cell_size(float p_size);
	float get_cell_size() const { return cell_size; }
	void set_preview(bool p_enabled);
	bool is_preview() const { return preview; }
	void set_emitting(bool p_enabled);
	bool is_emitting() const { return emitting; }

// The plain ones: what the type decides, and the rest.
#define LIQUID_LOOK(m_type, m_name) \
	void set_##m_name(m_type p_value); \
	m_type get_##m_name() const { return look.m_name; }
#define LIQUID_OWN(m_type, m_name) \
	void set_##m_name(m_type p_value); \
	m_type get_##m_name() const { return m_name; }

	LIQUID_LOOK(Color, color)
	LIQUID_LOOK(float, clarity)
	LIQUID_LOOK(float, viscosity)
	LIQUID_LOOK(float, density)
	LIQUID_LOOK(float, puddle_thickness)
	LIQUID_LOOK(float, stiffness)
	LIQUID_LOOK(float, raggedness)
	LIQUID_LOOK(float, splashing)
	LIQUID_LOOK(float, clinging)
	LIQUID_LOOK(float, roughness)
	LIQUID_LOOK(float, metallic)
	LIQUID_LOOK(float, refraction)
	LIQUID_LOOK(float, sheen)
	LIQUID_LOOK(float, surface_detail)
	LIQUID_LOOK(float, foam_amount)
	LIQUID_LOOK(Color, foam_color)
	LIQUID_LOOK(float, evaporation)
	LIQUID_LOOK(float, stain)
	LIQUID_LOOK(float, stain_time)
	LIQUID_LOOK(float, glow)
	LIQUID_LOOK(Color, glow_color)
	LIQUID_LOOK(float, cooling_time)
	LIQUID_LOOK(float, cold_viscosity)
	LIQUID_LOOK(float, hardening_time)
	LIQUID_LOOK(bool, flammable)
	LIQUID_LOOK(bool, puts_out_fire)
	LIQUID_LOOK(bool, sets_fire)
	LIQUID_LOOK(float, slipperiness)

	LIQUID_OWN(float, flow_rate)
	LIQUID_OWN(float, amount)
	LIQUID_OWN(float, nozzle_radius)
	LIQUID_OWN(float, pour_speed)
	LIQUID_OWN(float, spread)
	LIQUID_OWN(float, gurgle)
	LIQUID_OWN(float, start_puddle)
	LIQUID_OWN(Color, stain_color)
	LIQUID_OWN(Color, crust_color)
	LIQUID_OWN(float, texture_size)
	LIQUID_OWN(float, burn_rate)
	LIQUID_OWN(float, burn_spread)
	LIQUID_OWN(float, flame_height)
	LIQUID_OWN(float, smoke)
	LIQUID_OWN(Color, fire_color)
	LIQUID_OWN(bool, fire_light)
	LIQUID_OWN(bool, affect_bodies)
	LIQUID_OWN(float, buoyancy)
	LIQUID_OWN(float, drag)
	LIQUID_OWN(float, footprints)
	LIQUID_OWN(int, max_cells)
	LIQUID_OWN(int, max_drops)
	LIQUID_OWN(uint32_t, collision_mask)

#undef LIQUID_LOOK
#undef LIQUID_OWN

	Liquid3D();
	~Liquid3D();
};

VARIANT_ENUM_CAST(Liquid3D::LiquidType);
VARIANT_ENUM_CAST(Liquid3D::Quality);

/**************************************************************************/
/*  liquid_3d.cpp                                                         */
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

#include "liquid_3d.h"

#include "liquid_shader.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/object/class_db.h"
#include "core/os/os.h"
#include "scene/3d/audio_stream_player_3d.h"
#include "scene/3d/camera_3d.h"
#include "scene/3d/light_3d.h"
#include "scene/3d/physics/character_body_3d.h"
#include "scene/3d/physics/collision_object_3d.h"
#include "scene/3d/physics/physical_bone_3d.h"
#include "scene/3d/physics/rigid_body_3d.h"
#include "scene/main/scene_tree.h"
#include "scene/main/viewport.h"
#include "scene/resources/3d/primitive_meshes.h"
#include "scene/resources/3d/world_3d.h"
#include "scene/resources/image_texture.h"
#include "scene/resources/texture.h"
#include "servers/rendering/rendering_server.h"

#ifdef TOOLS_ENABLED
#include "editor/scene/3d/node_3d_editor_plugin.h"
#endif

int Liquid3D::quality = -1;
Ref<Shader> Liquid3D::shaders[6];
Ref<Shader> Liquid3D::fire_shader;
Ref<Texture2D> Liquid3D::noise;

static constexpr double LITER = 0.001; // m^3.
static constexpr int MAX_LAYERS = 1024;
static constexpr int UPLOADS_PER_FRAME = 72;
static constexpr int MAX_FLAMES = 150;
static constexpr int MAX_PUFFS = 40;

enum {
	KIND_POOL,
	KIND_STREAM,
	KIND_DROPS,
};

static bool _is_editing() {
	return Engine::get_singleton()->is_editor_hint();
}

// Things that move by themselves are not ground: liquid goes round them, or carries them.
static bool _is_mover(Object *p_object) {
	if (!p_object) {
		return false;
	}
	if (const RigidBody3D *rigid = Object::cast_to<RigidBody3D>(p_object)) {
		return !rigid->is_freeze_enabled();
	}
	return Object::cast_to<CharacterBody3D>(p_object) || Object::cast_to<PhysicalBone3D>(p_object);
}

static Vector3 _get_body_velocity(Node3D *p_body) {
	if (const RigidBody3D *rigid = Object::cast_to<RigidBody3D>(p_body)) {
		return rigid->get_linear_velocity();
	}
	if (const CharacterBody3D *character = Object::cast_to<CharacterBody3D>(p_body)) {
		return character->get_velocity();
	}
	if (const PhysicalBone3D *bone = Object::cast_to<PhysicalBone3D>(p_body)) {
		return bone->get_linear_velocity();
	}
	return Vector3();
}

static AABB _get_body_bounds(Node3D *p_body) {
	AABB bounds;
	bool any = false;
	CollisionObject3D *object = Object::cast_to<CollisionObject3D>(p_body);
	if (object) {
		List<uint32_t> owners;
		object->get_shape_owners(&owners);
		for (const uint32_t &owner : owners) {
			if (object->is_shape_owner_disabled(owner)) {
				continue;
			}
			const Transform3D transform = object->shape_owner_get_transform(owner);
			for (int i = 0; i < object->shape_owner_get_shape_count(owner); i++) {
				const Ref<Shape3D> shape = object->shape_owner_get_shape(owner, i);
				if (shape.is_null()) {
					continue;
				}
				for (const Vector3 &point : shape->get_debug_mesh_lines()) {
					const Vector3 p = transform.xform(point);
					if (!any) {
						bounds = AABB(p, Vector3());
						any = true;
					} else {
						bounds.expand_to(p);
					}
				}
			}
		}
	}
	return any ? bounds : AABB(Vector3(-0.15, -0.15, -0.15), Vector3(0.3, 0.3, 0.3));
}

// ---------------------------------------------------------------------------
// Types
// ---------------------------------------------------------------------------

bool Liquid3D::Look::is_same(const Look &p_other) const {
#define SAME(m_name) Math::is_equal_approx(m_name, p_other.m_name)
	return color.is_equal_approx(p_other.color) && SAME(clarity) && SAME(viscosity) && SAME(density) && SAME(puddle_thickness) && SAME(stiffness) && SAME(raggedness) && SAME(splashing) && SAME(clinging) && SAME(roughness) && SAME(metallic) && SAME(refraction) && SAME(sheen) && SAME(surface_detail) && SAME(foam_amount) && foam_color.is_equal_approx(p_other.foam_color) && SAME(evaporation) && SAME(stain) && SAME(stain_time) && SAME(glow) && glow_color.is_equal_approx(p_other.glow_color) && SAME(cooling_time) && SAME(cold_viscosity) && SAME(hardening_time) && flammable == p_other.flammable && puts_out_fire == p_other.puts_out_fire && sets_fire == p_other.sets_fire && SAME(slipperiness);
#undef SAME
}

Liquid3D::Look Liquid3D::get_type_look(LiquidType p_type) {
	Look l; // Starts out as water.
	switch (p_type) {
		case TYPE_CUSTOM:
		case TYPE_MAX:
		case TYPE_WATER: {
			l.puts_out_fire = true;
		} break;
		case TYPE_OIL: {
			l.color = Color(0.105, 0.075, 0.045);
			l.clarity = 0.0014f;
			l.viscosity = 90.0f;
			l.density = 880.0f;
			l.puddle_thickness = 0.003f;
			l.raggedness = 0.2f;
			l.splashing = 0.7f;
			l.clinging = 0.8f;
			l.roughness = 0.03f;
			l.sheen = 0.22f;
			l.surface_detail = 0.25f;
			l.foam_amount = 0.05f;
			l.foam_color = Color(0.3, 0.25, 0.18);
			l.evaporation = 0.0f;
			l.stain = 0.9f;
			l.stain_time = 0.0f;
			l.flammable = true;
			l.slipperiness = 0.95f;
		} break;
		case TYPE_FUEL: {
			l.color = Color(0.86, 0.72, 0.38);
			l.clarity = 0.6f;
			l.viscosity = 0.8f;
			l.density = 740.0f;
			l.puddle_thickness = 0.002f;
			l.sheen = 0.8f;
			l.foam_amount = 0.2f;
			l.evaporation = 2.0f;
			l.stain = 0.2f;
			l.stain_time = 30.0f;
			l.flammable = true;
			l.slipperiness = 0.5f;
		} break;
		case TYPE_BLOOD: {
			l.color = Color(0.42, 0.012, 0.012);
			l.clarity = 0.004f;
			l.viscosity = 4.0f;
			l.density = 1060.0f;
			l.puddle_thickness = 0.003f;
			l.clinging = 0.7f;
			l.roughness = 0.08f;
			l.surface_detail = 0.2f;
			l.foam_amount = 0.05f;
			l.foam_color = Color(0.6, 0.1, 0.1);
			l.evaporation = 0.3f;
			l.stain = 0.95f;
			l.stain_time = 0.0f;
			l.hardening_time = 240.0f;
			l.slipperiness = 0.5f;
		} break;
		case TYPE_MILK: {
			l.color = Color(0.93, 0.92, 0.88);
			l.clarity = 0.003f;
			l.viscosity = 2.0f;
			l.density = 1030.0f;
			l.roughness = 0.1f;
			l.surface_detail = 0.3f;
			l.stain = 0.4f;
		} break;
		case TYPE_PAINT: {
			l.color = Color(0.1, 0.3, 0.75);
			l.clarity = 0.0015f;
			l.viscosity = 900.0f;
			l.density = 1300.0f;
			l.puddle_thickness = 0.004f;
			l.stiffness = 3.0f;
			l.raggedness = 0.35f;
			l.splashing = 0.8f;
			l.clinging = 0.9f;
			l.roughness = 0.16f;
			l.surface_detail = 0.0f;
			l.foam_amount = 0.0f;
			l.evaporation = 0.0f;
			l.stain = 1.0f;
			l.stain_time = 0.0f;
			l.hardening_time = 180.0f;
			l.slipperiness = 0.4f;
		} break;
		case TYPE_HONEY: {
			l.color = Color(0.95, 0.5, 0.05);
			l.clarity = 0.05f;
			l.viscosity = 7000.0f;
			l.density = 1420.0f;
			l.puddle_thickness = 0.007f;
			l.raggedness = 0.15f;
			l.clinging = 1.0f;
			l.refraction = 0.9f;
			l.surface_detail = 0.0f;
			l.foam_amount = 0.0f;
			l.evaporation = 0.0f;
			l.stain = 0.4f;
			l.stain_time = 0.0f;
			l.slipperiness = 0.0f;
		} break;
		case TYPE_MUD: {
			l.color = Color(0.2, 0.13, 0.075);
			l.clarity = 0.001f;
			l.viscosity = 2500.0f;
			l.density = 1600.0f;
			l.puddle_thickness = 0.012f;
			l.stiffness = 25.0f;
			l.raggedness = 1.0f;
			l.splashing = 1.2f;
			l.clinging = 0.9f;
			l.roughness = 0.35f;
			l.surface_detail = 0.5f;
			l.foam_amount = 0.0f;
			l.evaporation = 0.0f;
			l.stain = 1.0f;
			l.stain_time = 0.0f;
			l.hardening_time = 600.0f;
			l.slipperiness = 0.6f;
		} break;
		case TYPE_SLIME: {
			l.color = Color(0.25, 0.8, 0.12);
			l.clarity = 0.08f;
			l.viscosity = 14000.0f;
			l.density = 1050.0f;
			l.puddle_thickness = 0.014f;
			l.stiffness = 8.0f;
			l.raggedness = 0.2f;
			l.clinging = 1.0f;
			l.refraction = 1.0f;
			l.surface_detail = 0.0f;
			l.foam_amount = 0.0f;
			l.evaporation = 0.0f;
			l.stain = 0.4f;
			l.stain_time = 0.0f;
			l.slipperiness = 0.7f;
		} break;
		case TYPE_ACID: {
			l.color = Color(0.55, 0.95, 0.1);
			l.clarity = 0.12f;
			l.viscosity = 2.5f;
			l.density = 1400.0f;
			l.foam_amount = 1.0f;
			l.foam_color = Color(0.8, 1.0, 0.45);
			l.stain = 0.8f;
			l.stain_time = 0.0f;
			l.glow = 0.25f;
			l.glow_color = Color(0.45, 1.0, 0.1);
		} break;
		case TYPE_LAVA: {
			l.color = Color(0.5, 0.12, 0.02);
			l.clarity = 0.001f;
			l.viscosity = 40000.0f;
			l.density = 2700.0f;
			l.puddle_thickness = 0.03f;
			l.stiffness = 20.0f;
			l.raggedness = 0.8f;
			l.splashing = 1.5f;
			l.clinging = 0.8f;
			l.roughness = 0.6f;
			l.surface_detail = 0.4f;
			l.foam_amount = 0.0f;
			l.evaporation = 0.0f;
			l.stain = 1.0f;
			l.stain_time = 0.0f;
			l.glow = 6.0f;
			l.cooling_time = 60.0f;
			l.cold_viscosity = 60.0f;
			l.hardening_time = 25.0f;
			l.sets_fire = true;
			l.slipperiness = 0.0f;
		} break;
		case TYPE_MERCURY: {
			l.color = Color(0.86, 0.87, 0.89);
			l.clarity = 0.0002f;
			l.viscosity = 0.12f;
			l.density = 13534.0f;
			l.puddle_thickness = 0.006f;
			l.raggedness = 0.25f;
			l.splashing = 1.6f;
			l.clinging = 0.0f;
			l.roughness = 0.03f;
			l.metallic = 1.0f;
			l.surface_detail = 0.25f;
			l.foam_amount = 0.0f;
			l.evaporation = 0.0f;
			l.stain = 0.0f;
			l.slipperiness = 0.6f;
		} break;
	}
	return l;
}

void Liquid3D::set_liquid_type(LiquidType p_type) {
	ERR_FAIL_INDEX(p_type, TYPE_MAX);
	liquid_type = p_type;
	if (p_type != TYPE_CUSTOM) {
		look = get_type_look(p_type);
		_dirty();
		notify_property_list_changed();
	}
}

// A value was changed by hand. If the type would have another one there, it is no longer that type.
void Liquid3D::_touched() {
	if (liquid_type != TYPE_CUSTOM && !look.is_same(get_type_look(liquid_type))) {
		liquid_type = TYPE_CUSTOM;
		notify_property_list_changed();
	}
	_dirty();
}

void Liquid3D::_dirty() {
	settings_dirty = true;
	material_dirty = true;
	update_gizmos();
}

// ---------------------------------------------------------------------------
// Asking the world
// ---------------------------------------------------------------------------

bool Liquid3D::World::ray(const Vector3 &p_from, const Vector3 &p_to, Vector3 &r_position, Vector3 &r_normal, bool *r_inside) {
	ground.hit_from_inside = r_inside != nullptr;
	PhysicsDirectSpaceState3D::RayResult result;
	ground.from = p_from;
	ground.to = p_to;
	for (int i = 0; i < 12; i++) {
		rays++;
		if (!space->intersect_ray(ground, result)) {
			return false;
		}
		if (!_is_mover(result.collider)) {
			r_position = result.position;
			r_normal = result.normal;
			if (r_inside) {
				*r_inside = result.normal.is_zero_approx();
			}
			return true;
		}
		ground.exclude.insert(result.rid); // It stays out of the way for a while.
	}
	return false;
}

bool Liquid3D::World::hit(const Vector3 &p_from, const Vector3 &p_to, ObjectID p_ignore, Vector3 &r_position, Vector3 &r_normal, ObjectID &r_body) {
	PhysicsDirectSpaceState3D::RayResult result;
	air.from = p_from;
	air.to = p_to;
	bool found = false;
	for (int i = 0; i < 3; i++) {
		rays++;
		if (!space->intersect_ray(air, result)) {
			break;
		}
		if (p_ignore.is_valid() && result.collider_id == p_ignore) {
			air.exclude.insert(result.rid);
			continue;
		}
		found = true;
		break;
	}
	air.exclude.clear();
	if (!found) {
		return false;
	}
	r_position = result.position;
	r_normal = result.normal;
	r_body = _is_mover(result.collider) ? result.collider_id : ObjectID();
	return true;
}

bool Liquid3D::_find_world() {
	if (!is_inside_tree() || get_world_3d().is_null()) {
		return false;
	}
	world.space = PhysicsServer3D::get_singleton()->space_get_direct_state(get_world_3d()->get_space());
	world.ground.collision_mask = collision_mask;
	world.air.collision_mask = collision_mask;
	return world.space != nullptr;
}

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------

void Liquid3D::_fill_value(const Color &p_color, float *r_value) const {
	const Color linear = (p_color.a > 0.0f ? p_color : look.color).srgb_to_linear();
	r_value[0] = linear.r;
	r_value[1] = linear.g;
	r_value[2] = linear.b;
	r_value[LiquidPool::HEAT] = 1.0f;
	r_value[LiquidPool::FOAM] = 0.0f;
	r_value[LiquidPool::HARD] = 0.0f;
}

void Liquid3D::_apply_settings() {
	settings_dirty = false;
	const float gravity = Math::abs(float(GLOBAL_GET("physics/3d/default_gravity")));
	LiquidFlow &flow = pool.flow;
	const float old_thickness = flow.thickness;
	const float old_ragged = flow.raggedness;
	flow.cell = cell_size;
	flow.gravity = gravity;
	flow.viscosity = look.viscosity * 1e-6f;
	flow.yield = look.stiffness / MAX(look.density, 1.0f);
	flow.thickness = look.puddle_thickness;
	flow.raggedness = look.raggedness;
	flow.evaporation = look.evaporation * 0.001f / 60.0f;
	flow.soaking = 0.0f;
	flow.stain = look.stain;
	flow.stain_time = look.stain_time;
	flow.cooling = look.cooling_time > 0.0f ? 1.0f / look.cooling_time : 0.0f;
	flow.cold_viscosity = MAX(look.cold_viscosity, 1.0f);
	flow.hardening = look.hardening_time > 0.0f ? 1.0f / look.hardening_time : 0.0f;
	flow.burn_rate = look.flammable ? MAX(burn_rate, 0.01f) * 0.001f / 60.0f : 0.0f;
	flow.burn_spread = burn_spread;
	flow.max_cells = max_cells;
	spray.gravity = gravity;
	spray.viscosity = flow.viscosity;
	spray.splash = look.splashing;
	spray.cling = look.clinging;
	spray.foam = look.foam_amount;
	spray.max_drops = max_drops;
	spray.bead_time = look.stain_time > 0.0f ? CLAMP(look.stain_time, 4.0f, 90.0f) : 90.0f;
	if (old_thickness != flow.thickness || old_ragged != flow.raggedness) {
		pool.refresh();
	}
}

// ---------------------------------------------------------------------------
// Pouring
// ---------------------------------------------------------------------------

void Liquid3D::pour(const Vector3 &p_position, const Vector3 &p_velocity, float p_liters, const Color &p_color, float p_radius) {
	ERR_FAIL_COND(!is_inside_tree());
	ERR_FAIL_COND(!p_position.is_finite() || !p_velocity.is_finite() || !Math::is_finite(p_liters));
	if (p_liters <= 0.0f) {
		return;
	}
	if (settings_dirty) {
		_apply_settings();
	}
	float value[6];
	_fill_value(p_color, value);
	const double volume = p_liters * LITER;
	// Much at once comes in bigger lumps, not only in more of them.
	const int count = CLAMP(int(Math::pow(volume / 3e-5, 0.62)) + 1, 1, 60);
	for (int i = 0; i < count; i++) {
		const Vector3 off(Math::random(-1.0, 1.0), Math::random(-1.0, 1.0), Math::random(-1.0, 1.0));
		spray.add(p_position + off * p_radius, p_velocity * (1.0f + Math::random(-0.06f, 0.06f)) + off * (p_velocity.length() * 0.05f), volume / count, value);
	}
	was_wet = true;
}

float Liquid3D::add_liquid(const Vector3 &p_position, float p_liters, float p_radius, const Color &p_color) {
	ERR_FAIL_COND_V(!is_inside_tree(), 0.0f);
	ERR_FAIL_COND_V(!p_position.is_finite() || !Math::is_finite(p_liters), 0.0f);
	if (p_liters <= 0.0f || !_find_world()) {
		return 0.0f;
	}
	if (settings_dirty) {
		_apply_settings();
	}
	Vector3 position;
	Vector3 normal;
	if (!world.ray(p_position + Vector3(0, 0.1, 0), p_position - Vector3(0, 4, 0), position, normal)) {
		return 0.0f;
	}
	const int cell = pool.reach(position, &world);
	if (cell < 0) {
		return 0.0f;
	}
	float value[6];
	_fill_value(p_color, value);
	pool.add(cell, position, MAX(p_radius, cell_size), p_liters * LITER, value, Vector3(), &world);
	was_wet = true;
	return p_liters;
}

float Liquid3D::fill_box(const Transform3D &p_transform, const Vector3 &p_size, const Color &p_color) {
	ERR_FAIL_COND_V(!is_inside_tree(), 0.0f);
	ERR_FAIL_COND_V(!p_transform.is_finite() || !p_size.is_finite() || Math::is_zero_approx(p_transform.basis.determinant()), 0.0f);
	if (!_find_world()) {
		return 0.0f;
	}
	if (settings_dirty) {
		_apply_settings();
	}
	const Vector3 half = p_size.abs() * 0.5f;
	const AABB bounds = p_transform.xform(AABB(-half, half * 2.0f));
	const Transform3D to_box = p_transform.affine_inverse();
	float value[6];
	_fill_value(p_color, value);
	const float area = cell_size * cell_size;
	double filled = 0.0;
	const int x0 = int(Math::floor(bounds.position.x / cell_size));
	const int x1 = int(Math::floor(bounds.get_end().x / cell_size));
	const int z0 = int(Math::floor(bounds.position.z / cell_size));
	const int z1 = int(Math::floor(bounds.get_end().z / cell_size));
	for (int z = z0; z <= z1; z++) {
		for (int x = x0; x <= x1; x++) {
			if (pool.is_full()) {
				return filled / LITER;
			}
			// How much of the box is above this place: it may be turned or tilted.
			const Vector3 at((x + 0.5f) * cell_size, bounds.position.y, (z + 0.5f) * cell_size);
			const Vector3 from = to_box.xform(at);
			const Vector3 way = to_box.basis.xform(Vector3(0, bounds.size.y, 0));
			float enter = 0.0f;
			float leave = 1.0f;
			for (int axis = 0; axis < 3; axis++) {
				if (Math::abs(way[axis]) < 1e-6f) {
					if (Math::abs(from[axis]) > half[axis]) {
						leave = -1.0f;
					}
					continue;
				}
				const float a = (-half[axis] - from[axis]) / way[axis];
				const float b = (half[axis] - from[axis]) / way[axis];
				enter = MAX(enter, MIN(a, b));
				leave = MIN(leave, MAX(a, b));
			}
			const float height = (leave - enter) * bounds.size.y;
			if (height < 0.001f) {
				continue;
			}
			const Vector3 bottom = at + Vector3(0, enter * bounds.size.y, 0);
			Vector3 ground;
			Vector3 normal;
			if (!world.ray(bottom + Vector3(0, MIN(height, 0.1f), 0), bottom - Vector3(0, 4, 0), ground, normal)) {
				continue;
			}
			const int cell = pool.reach(ground, &world);
			if (cell < 0) {
				continue;
			}
			pool.raise(cell, height, value);
			filled += height * area;
		}
	}
	was_wet = was_wet || filled > 0.0;
	return filled / LITER;
}

float Liquid3D::absorb(const Vector3 &p_position, float p_radius, float p_liters) {
	ERR_FAIL_COND_V(!p_position.is_finite() || !Math::is_finite(p_liters), 0.0f);
	return pool.take(p_position, p_radius, MAX(p_liters, 0.0f) * LITER) / LITER;
}

float Liquid3D::drain(const Vector3 &p_position, float p_radius, float p_liters) {
	const float got = absorb(p_position, p_radius, p_liters);
	if (got > 0.0f || pool.get_wet_count() > 0) {
		pool.pull(p_position, p_radius * 3.0f + cell_size * 3.0f, 0.03f);
	}
	return got;
}

void Liquid3D::splash(const Vector3 &p_position, float p_radius, float p_strength) {
	ERR_FAIL_COND(!is_inside_tree());
	ERR_FAIL_COND(!p_position.is_finite());
	// Pushes the liquid away from there, and throws some of it into the air.
	const float cell = cell_size;
	const int reach = MIN(int(Math::ceil(p_radius / cell)), 24);
	LocalVector<int> near;
	for (int z = -reach; z <= reach; z++) {
		for (int x = -reach; x <= reach; x++) {
			const Vector3 at = p_position + Vector3(x * cell, 0, z * cell);
			const int i = pool.find(at, 0.4f, MAX(p_radius, 0.4f));
			if (i >= 0 && pool.cells[i].depth > LiquidPool::EMPTY && Vector2(x, z).length() * cell <= p_radius) {
				near.push_back(i);
			}
		}
	}
	if (near.is_empty()) {
		return;
	}
	const float area = cell * cell;
	const float thin = 1.0f / (1.0f + look.viscosity * 0.002f);
	const int most = MAX(1, int(near.size()) / 90);
	for (uint32_t n = 0; n < near.size(); n++) {
		const int i = near[n];
		const Vector2 middle = pool.center(i);
		const Vector2 away = middle - Vector2(p_position.x, p_position.z);
		const float falloff = 1.0f - away.length() / (p_radius + cell);
		const Vector3 at(middle.x, pool.cells[i].ground, middle.y);
		const Vector2 out = away.normalized() * (p_strength * falloff);
		pool.push(at, cell * 1.1f, out * 0.5f, 0.8f);
		if (int(n % most) == 0) {
			const float volume = pool.take(at, cell * 0.4f, pool.cells[i].depth * area * 0.5f * thin * MIN(falloff * p_strength * 0.4f, 1.0f));
			if (volume > 1e-9f) {
				spray.scatter(Vector3(at.x, pool.surface(i) + 0.01f, at.z), Vector3(out.x * 0.6f, p_strength * falloff * 0.7f, out.y * 0.6f), volume, look.splashing > 0.0f ? 3 : 1, p_strength * 0.15f, pool.loads[i].value);
			}
		}
	}
	_play_splash(p_position, p_strength * 0.25f);
}

void Liquid3D::_pour_step(float p_delta) {
	const Vector3 place = get_global_position();
	const Vector3 moving = ticks > 1 ? ((place - last_place) / MAX(p_delta, 0.0001f)).limit_length(6.0f) : Vector3();
	last_place = place;
	if (!emitting || flow_rate <= 0.0f) {
		return;
	}
	double rate = flow_rate * LITER;
	if (amount > 0.0f) {
		const double left = MAX(1.0 - poured / (amount * LITER), 0.0);
		// The less is in it, the less it pushes. It takes a bit longer than amount / flow_rate.
		rate *= CLAMP(Math::sqrt(left) * 1.25, 0.12, 1.0);
	}
	if (gurgle > 0.0f) {
		const float t = time;
		rate *= MAX(1.0f + gurgle * (0.55f * Math::sin(t * 9.1f) + 0.4f * Math::sin(t * 23.7f + 1.3f) + 0.35f * Math::sin(t * 3.7f)), 0.0f);
	}
	double now = rate * p_delta;
	if (amount > 0.0f) {
		now = MIN(now, amount * LITER - poured);
	}
	poured += now;
	pending += now;

	Liquid3D *target = this;
	if (!pour_into.is_empty()) {
		Liquid3D *other = Object::cast_to<Liquid3D>(get_node_or_null(pour_into));
		if (other && other->is_inside_tree()) {
			target = other;
		}
	}
	const double drop_volume = MAX(flow_rate * LITER / 230.0, 2.7e-7);
	const bool last = amount > 0.0f && poured >= amount * LITER * 0.99999;
	const Basis basis = get_global_basis().orthonormalized();
	const Vector3 forward = -basis.get_column(2);
	float value[6];
	_fill_value(look.color, value);
	// Liquid does not fill a wide opening when little comes out of it.
	const float opening = MIN(nozzle_radius, Math::sqrt(flow_rate * LITER / (Math::PI * MAX(pour_speed, 0.5f))) * 1.25f);
	const float uneven = 1.0f / (1.0f + look.viscosity * 0.01f);
	const int count = MIN(int(pending / drop_volume) + (last && pending > 0.0 ? 1 : 0), 14);
	for (int i = 0; i < count; i++) {
		const double volume = i == 13 ? pending : MIN(drop_volume, pending);
		if (volume <= 0.0) {
			break;
		}
		pending -= volume;
		// Evenly over the opening, one after the other: a steady stream, not a shower.
		const float angle = Math::fmod(poured_drops * 2.39996323, Math::TAU);
		const float from_middle = Math::sqrt(Math::fmod(poured_drops * 0.61803399 + 0.31, 1.0)) * opening;
		poured_drops++;
		const Vector3 across = basis.get_column(0) * Math::cos(angle) + basis.get_column(1) * Math::sin(angle);
		const float tilt = Math::tan(Math::deg_to_rad(spread)) * (from_middle / MAX(opening, 0.0001f));
		const Vector3 velocity = (forward + across * tilt).normalized() * (pour_speed * (1.0f + (Math::randf() - 0.5f) * 0.12f * uneven)) + moving;
		const float early = (i + 0.5f) / count * p_delta;
		target->spray.add(place + across * from_middle + velocity * early, velocity, volume, value);
	}
	target->was_wet = true;
	if (last) {
		emitting = false;
		pending = 0.0;
		emit_signal(SNAME("emptied"));
	}
}

void Liquid3D::_place_start_puddle() {
	if (start_puddle <= 0.0f) {
		return;
	}
	add_liquid(get_global_position(), start_puddle, MAX(nozzle_radius, 0.3f));
	// It has been there for a while: let it come to rest before anyone sees it.
	for (int i = 0; i < 90; i++) {
		pool.step(1.0f / 60.0f, &world, 1.0f, spills);
		spills.clear();
	}
}

void Liquid3D::set_emitting(bool p_enabled) {
	if (p_enabled && !emitting && amount > 0.0f && poured >= amount * LITER * 0.99999) {
		poured = 0.0; // Full again.
	}
	emitting = p_enabled;
}

void Liquid3D::restart() {
	poured = 0.0;
	pending = 0.0;
	emitting = true;
}

void Liquid3D::clear() {
	pool.clear();
	spray.clear();
	visitors.clear();
	spills.clear();
	pending = 0.0;
	was_burning = false;
	was_wet = false;
}

void Liquid3D::wake() {
	pool.wake_all();
}

// ---------------------------------------------------------------------------
// Every physics step
// ---------------------------------------------------------------------------

bool Liquid3D::_is_active() const {
	return !_is_editing() || preview;
}

void Liquid3D::_physics_step(float p_delta) {
	if (!_is_active() || p_delta <= 0.0f) {
		return;
	}
	if (settings_dirty) {
		_apply_settings();
	}
	if (waiting > 0) {
		// Bodies are only found once they have been through a physics step.
		waiting--;
		last_place = get_global_position();
		return;
	}
	if (!_find_world()) {
		return;
	}
	world.rays = 0;
	ticks++;
	if (ticks % 90 == 0) {
		world.ground.exclude.clear();
	}
	if (!started) {
		started = true;
		_place_start_puddle();
	}
	_pour_step(p_delta);
	if (pool.get_cell_count() == 0 && spray.drops.is_empty()) {
		return;
	}

	spray.step(p_delta, pool, &world);
	_report_hits();
	landing_rate = Math::lerp(landing_rate, float(spray.landed / LITER / p_delta), 0.12f);
	if (spray.landed > 0.0) {
		landing_at = landing_at == Vector3() || landing_at.distance_squared_to(spray.landed_at) > 4.0f ? spray.landed_at : landing_at.lerp(spray.landed_at, 0.1f);
	}

	spills.clear();
	const float drop_volume = MAX(3e-6f, cell_size * cell_size * look.puddle_thickness * 0.25f);
	pool.step(p_delta, &world, drop_volume, spills);
	pool.look_again(CLAMP(pool.get_cell_count() / 240, 3, 60), &world, spills);
	for (const LiquidPool::Spill &spill : spills) {
		spray.add(spill.position, spill.velocity, spill.volume, spill.value);
	}

	_update_visitors(p_delta);
	if ((look.puts_out_fire || look.sets_fire) && ticks % 12 == 0) {
		_meet_others();
	}

	const bool burning = pool.get_burning_count() > 0;
	if (burning != was_burning) {
		was_burning = burning;
		emit_signal(burning ? SNAME("ignited") : SNAME("burned_out"));
	}
	if (was_wet && ticks % 15 == 0 && pool.get_wet_count() == 0 && spray.drops.is_empty() && (!emitting || flow_rate <= 0.0f)) {
		was_wet = false;
		emit_signal(SNAME("dried_up"));
	}
}

void Liquid3D::_report_hits() {
	if (spray.hits.is_empty()) {
		return;
	}
	struct Sum {
		Vector3 position;
		Vector3 push;
		float volume = 0.0f;
	};
	HashMap<ObjectID, Sum> sums;
	for (const LiquidSpray::Hit &hit : spray.hits) {
		Sum &sum = sums[hit.body];
		sum.position += hit.position * hit.volume;
		sum.push += hit.velocity * hit.volume;
		sum.volume += hit.volume;
	}
	for (const KeyValue<ObjectID, Sum> &E : sums) {
		Node3D *body = ObjectDB::get_instance<Node3D>(E.key);
		if (!body || E.value.volume <= 0.0f) {
			continue;
		}
		const Vector3 position = E.value.position / E.value.volume;
		if (affect_bodies && !_is_editing()) {
			if (RigidBody3D *rigid = Object::cast_to<RigidBody3D>(body)) {
				rigid->apply_impulse(E.value.push * (look.density * 0.7f), position - rigid->get_global_position());
			}
		}
		emit_signal(SNAME("body_hit"), body, position, float(E.value.volume / LITER));
	}
}

// Water puts out what burns, lava sets it on fire.
void Liquid3D::_meet_others() {
	const Vector<Node *> liquids = get_tree()->get_nodes_in_group(SNAME("_liquid3d"));
	if (liquids.size() < 2) {
		return;
	}
	for (Node *node : liquids) {
		Liquid3D *other = Object::cast_to<Liquid3D>(node);
		if (!other || other == this || !other->look.flammable || (look.puts_out_fire && !look.sets_fire && !other->is_burning())) {
			continue;
		}
		for (int i = 0; i < 24; i++) {
			Vector3 at;
			if (i == 0) {
				if (spray.landed <= 0.0) {
					continue;
				}
				at = spray.landed_at;
			} else {
				if (pool.cells.is_empty()) {
					break;
				}
				const int cell = Math::rand() % pool.cells.size();
				if (!pool.loads[cell].alive || pool.cells[cell].depth <= LiquidPool::EMPTY * 10.0f || (look.sets_fire && look.cooling_time > 0.0f && pool.loads[cell].value[LiquidPool::HEAT] < 0.4f)) {
					continue;
				}
				const Vector2 middle = pool.center(cell);
				at = Vector3(middle.x, pool.cells[cell].ground, middle.y);
			}
			if (look.sets_fire) {
				other->ignite(at, cell_size * 1.5f);
			} else {
				other->extinguish(at, cell_size * 4.0f);
			}
		}
	}
}

// ---------------------------------------------------------------------------
// Bodies in it
// ---------------------------------------------------------------------------

void Liquid3D::_find_visitors() {
	PhysicsServer3D *physics = PhysicsServer3D::get_singleton();
	if (!box_shape.is_valid()) {
		box_shape = physics->box_shape_create();
	}
	const float side = cell_size * LiquidPool::TILE;
	PhysicsDirectSpaceState3D::ShapeParameters query;
	query.shape_rid = box_shape;
	query.collision_mask = UINT32_MAX;
	for (KeyValue<ObjectID, Visitor> &E : visitors) {
		E.value.missing++;
	}
	PhysicsDirectSpaceState3D::ShapeResult found[24];
	for (const LiquidPool::Tile &tile : pool.tiles) {
		if (!tile.alive || !tile.wet) {
			continue;
		}
		const float high = tile.highest + 0.06f;
		const float low = tile.lowest - 0.01f;
		physics->shape_set_data(box_shape, Vector3(side, high - low, side) * 0.5f);
		query.transform.origin = Vector3((tile.x + 0.5f) * side, (high + low) * 0.5f, (tile.z + 0.5f) * side);
		const int count = world.space->intersect_shape(query, found, 24);
		for (int i = 0; i < count; i++) {
			if (!_is_mover(found[i].collider)) {
				continue;
			}
			Visitor *known = visitors.getptr(found[i].collider_id);
			if (known) {
				known->missing = 0;
				continue;
			}
			Node3D *body = Object::cast_to<Node3D>(found[i].collider);
			if (!body) {
				continue;
			}
			Visitor visitor;
			visitor.bounds = _get_body_bounds(body);
			visitor.last_position = body->get_global_position();
			visitors.insert(found[i].collider_id, visitor);
		}
	}
}

void Liquid3D::_update_visitors(float p_delta) {
	for (LiquidPool::Cell &cell : pool.cells) {
		if (cell.raised != 0.0f) {
			cell.raised = Math::move_toward(cell.raised, 0.0f, p_delta * 1.5f);
		}
	}
	if (_is_editing()) {
		return;
	}
	if (ticks % 4 == 0) {
		_find_visitors();
	}
	if (visitors.is_empty()) {
		return;
	}
	LocalVector<ObjectID> ids;
	for (const KeyValue<ObjectID, Visitor> &E : visitors) {
		ids.push_back(E.key);
	}
	for (const ObjectID &id : ids) {
		Visitor *visitor = visitors.getptr(id);
		if (!visitor) {
			continue; // A signal handler cleared the liquid.
		}
		Node3D *body = ObjectDB::get_instance<Node3D>(id);
		if (!body || !body->is_inside_tree()) {
			visitors.erase(id);
			continue;
		}
		_step_visitor(body, *visitor, p_delta);
		visitor = visitors.getptr(id);
		if (visitor && visitor->missing > 2 && !visitor->inside && visitor->wetness <= 0.0f) {
			visitors.erase(id);
		}
	}
}

void Liquid3D::_step_visitor(Node3D *p_body, Visitor &r_visitor, float p_delta) {
	const Transform3D transform = p_body->get_global_transform();
	const AABB box = transform.xform(r_visitor.bounds);
	const Vector3 feet(box.get_center().x, box.position.y, box.get_center().z);
	const Vector3 position = transform.origin;
	const Vector3 moved = (position - r_visitor.last_position) / MAX(p_delta, 0.0001f);
	r_visitor.last_position = position;

	// The columns under it.
	const float cell = cell_size;
	const float half_x = MIN(box.size.x * 0.5f, cell * 8.0f);
	const float half_z = MIN(box.size.z * 0.5f, cell * 8.0f);
	const int x0 = int(Math::floor((feet.x - half_x * 0.8f) / cell));
	const int x1 = int(Math::floor((feet.x + half_x * 0.8f) / cell));
	const int z0 = int(Math::floor((feet.z - half_z * 0.8f) / cell));
	const int z1 = int(Math::floor((feet.z + half_z * 0.8f) / cell));
	float deepest = 0.0f;
	float level = -1e9f;
	int wettest = -1;
	LocalVector<int> under;
	for (int z = z0; z <= z1; z++) {
		for (int x = x0; x <= x1; x++) {
			const int i = pool.find(Vector3((x + 0.5f) * cell, feet.y, (z + 0.5f) * cell), 0.12f, 1.5f);
			if (i < 0 || pool.cells[i].depth <= pool.cells[i].hold * 0.3f) {
				continue;
			}
			under.push_back(i);
			const float into = pool.surface(i) + pool.cells[i].raised - feet.y;
			if (wettest < 0 || into > deepest) {
				deepest = into;
				level = pool.surface(i) + pool.cells[i].raised;
				wettest = i;
			}
		}
	}
	// Feet stand a little above or in the floor, thin liquid has to count all the same.
	const bool inside = wettest >= 0 && deepest > -0.025f;
	r_visitor.depth = inside ? MAX(deepest, 0.0f) : 0.0f;
	const ObjectID id = p_body->get_instance_id();

	const float thin = 1.0f / (1.0f + look.viscosity * 0.004f);
	const float speed = Vector2(moved.x, moved.z).length();
	r_visitor.splash_wait -= p_delta;
	if (inside) {
		const float liquid_depth = pool.cells[wettest].depth;
		const bool entering = !r_visitor.inside;
		if (affect_bodies) {
			const Vector2 along(moved.x, moved.z);
			if (speed > 0.15f) {
				for (int i : under) {
					const Vector2 middle = pool.center(i);
					pool.push(Vector3(middle.x, pool.cells[i].ground, middle.y), cell * 1.2f, along * 0.7f, MIN(p_delta * 9.0f, 0.5f));
				}
			}
			if (liquid_depth > 0.02f) {
				// It takes up room: the liquid rises around it.
				for (int i : under) {
					LiquidPool::Cell &c = pool.cells[i];
					const float wanted = CLAMP(pool.surface(i) - feet.y, 0.0f, c.depth) * 0.35f;
					c.raised = Math::move_toward(c.raised, wanted, p_delta * 2.0f);
					if (wanted > 0.004f) {
						pool.wake_around(Vector3(pool.center(i).x, c.ground, pool.center(i).y), 0.01f);
					}
				}
			}
			const float hit_speed = entering ? MAX(MAX(-moved.y, -_get_body_velocity(p_body).y), 0.0f) : 0.0f;
			const float stamp = MAX(hit_speed, speed > 1.4f ? speed * 0.45f : 0.0f);
			if (stamp > 0.7f && r_visitor.splash_wait <= 0.0f && look.splashing > 0.0f && thin > 0.03f && !pool.is_full()) {
				r_visitor.splash_wait = hit_speed > 0.7f ? 0.12f : 0.3f; // About a step.
				const float width = MIN(MAX(half_x, half_z), 0.6f);
				const float wanted = MIN(liquid_depth, 0.05f) * width * width * MIN(stamp * 0.25f, 1.0f) * thin * look.splashing;
				float value[6];
				for (int k = 0; k < 6; k++) {
					value[k] = pool.loads[wettest].value[k];
				}
				const float got = pool.take(feet, width, wanted);
				if (got > 1e-8f) {
					const int pieces = CLAMP(int(6 + stamp * 5.0f * (0.4f + width)), 5, 36);
					for (int n = 0; n < pieces; n++) {
						const float angle = Math::randf() * Math::TAU;
						const Vector3 out(Math::cos(angle), 0, Math::sin(angle));
						spray.add(Vector3(feet.x, level + 0.01f, feet.z) + out * width * 0.8f, out * stamp * (0.25f + 0.35f * Math::randf()) + Vector3(moved.x * 0.25f, stamp * (0.25f + 0.4f * Math::randf()), moved.z * 0.25f), got / pieces, value, true);
					}
				}
				_play_splash(Vector3(feet.x, level, feet.z), stamp * 0.3f);
				if (hit_speed > 0.7f) {
					emit_signal(SNAME("body_splashed"), p_body, Vector3(feet.x, level, feet.z), hit_speed);
				}
			}
		}
	}
	// The signals above may have led to anything.
	Visitor *visitor = visitors.getptr(id);
	if (!visitor || !is_inside_tree()) {
		return;
	}
	if (inside) {
		visitor->wetness = 1.0f;
		visitor->walked = 0.0f;
	} else if (visitor->wetness > 0.0f) {
		// Wet feet leave prints, one foot after the other, until they are dry.
		const bool walks = Object::cast_to<CharacterBody3D>(p_body) != nullptr;
		visitor->walked += speed * p_delta;
		if (!walks || footprints <= 0.0f || look.stain <= 0.0f) {
			visitor->wetness = 0.0f;
		} else if (visitor->walked > 0.38f) {
			visitor->walked = 0.0f;
			visitor->left_foot = !visitor->left_foot;
			const Vector3 ahead = Vector3(moved.x, 0, moved.z).normalized();
			const Vector3 aside = ahead.cross(Vector3(0, 1, 0)) * (visitor->left_foot ? -0.1f : 0.1f);
			Vector3 ground;
			Vector3 normal;
			if (world.ray(feet + aside + Vector3(0, 0.15, 0), feet + aside - Vector3(0, 0.25, 0), ground, normal)) {
				float value[6];
				_fill_value(look.color, value);
				const int first = pool.reach(ground, &world);
				if (first >= 0) {
					pool.mark(first, visitor->wetness * footprints * look.stain, value);
					const int second = pool.reach(ground + ahead * cell, &world);
					if (second >= 0) {
						pool.mark(second, visitor->wetness * footprints * look.stain * 0.8f, value);
					}
				}
			}
			visitor->wetness = MAX(visitor->wetness - 0.09f, 0.0f);
		}
	}

	if (affect_bodies && inside) {
		RigidBody3D *rigid = Object::cast_to<RigidBody3D>(p_body);
		PhysicalBone3D *bone = Object::cast_to<PhysicalBone3D>(p_body);
		if ((rigid || bone) && visitor->depth > 0.015f) {
			const float mass = rigid ? rigid->get_mass() : bone->get_mass();
			const float height = MAX(box.size.y, 0.02f);
			const float part = CLAMP(visitor->depth / height, 0.0f, 1.0f);
			// Boxes around things are bigger than the things.
			const float volume = MAX(box.size.x * box.size.y * box.size.z * 0.55f, 1e-5f);
			const float lift = MIN(look.density * volume / MAX(mass, 0.001f), 3.0f) * buoyancy * float(p_body->get_meta(SNAME("liquid_buoyancy"), 1.0f));
			const Vector2 flowing = pool.velocity(wettest);
			const Vector3 linear = _get_body_velocity(p_body);
			const float thick = drag * (1.6f + MIN(Math::sqrt(look.viscosity) * 0.12f, 14.0f));
			Vector3 push = Vector3(0, pool.flow.gravity * mass * lift * part, 0);
			Vector3 slowing = (Vector3(flowing.x, 0, flowing.y) - linear) * (mass * MIN(thick * part, 0.5f / MAX(p_delta, 0.001f)));
			// Making waves costs it most of its bobbing.
			slowing.y = -linear.y * (mass * MIN(thick * part * 5.0f, 0.7f / MAX(p_delta, 0.001f)));
			push += slowing;
			if (rigid) {
				if (rigid->is_sleeping() && (lift * part > 1.05f || pool.velocity(wettest).length() > 0.3f)) {
					rigid->set_sleeping(false);
				}
				if (!rigid->is_sleeping()) {
					// Pushed up at the middle of what is under water: that keeps it upright.
					const Vector3 middle(box.get_center().x, box.position.y + visitor->depth * 0.5f, box.get_center().z);
					rigid->apply_force(push, (middle - position) * 0.5f);
					rigid->set_angular_velocity(rigid->get_angular_velocity() * MAX(0.0f, 1.0f - thick * part * p_delta));
				}
			} else {
				bone->apply_central_impulse(push * p_delta);
			}
		}
	}
	if (inside != visitor->inside) {
		visitor->inside = inside;
		emit_signal(inside ? SNAME("body_entered") : SNAME("body_exited"), p_body);
	}
}

TypedArray<Node3D> Liquid3D::get_bodies() const {
	TypedArray<Node3D> bodies;
	for (const KeyValue<ObjectID, Visitor> &E : visitors) {
		Node3D *body = E.value.inside ? ObjectDB::get_instance<Node3D>(E.key) : nullptr;
		if (body) {
			bodies.push_back(body);
		}
	}
	return bodies;
}

void Liquid3D::_play_splash(const Vector3 &p_position, float p_strength) {
	if (splash_sound.is_null() || _is_editing()) {
		return;
	}
	if (!splash_player) {
		splash_player = memnew(AudioStreamPlayer3D);
		splash_player->set_as_top_level(true);
		add_child(splash_player, false, INTERNAL_MODE_BACK);
	}
	if (splash_player->get_stream() != splash_sound) {
		splash_player->set_stream(splash_sound);
	}
	splash_player->set_global_position(p_position);
	splash_player->set_volume_db(Math::linear_to_db(CLAMP(p_strength, 0.1f, 1.0f)));
	splash_player->set_pitch_scale(0.92f + Math::randf() * 0.16f);
	splash_player->play();
}

// ---------------------------------------------------------------------------
// Questions
// ---------------------------------------------------------------------------

float Liquid3D::get_volume() const {
	return (pool.get_volume() + spray.get_volume()) / LITER;
}

float Liquid3D::get_remaining() const {
	return amount > 0.0f ? MAX(amount - poured / LITER, 0.0) : 0.0f;
}

float Liquid3D::get_wet_area() const {
	return pool.get_wet_count() * cell_size * cell_size;
}

float Liquid3D::get_depth_at(const Vector3 &p_position) const {
	const int i = pool.find(p_position, 0.25f, 2.0f);
	return i >= 0 ? pool.cells[i].depth : 0.0f;
}

float Liquid3D::get_surface_height_at(const Vector3 &p_position) const {
	const int i = pool.find(p_position, 0.25f, 2.0f);
	return i >= 0 ? pool.surface(i) : p_position.y;
}

Vector3 Liquid3D::get_velocity_at(const Vector3 &p_position) const {
	const int i = pool.find(p_position, 0.25f, 2.0f);
	if (i < 0 || pool.cells[i].depth <= LiquidPool::EMPTY) {
		return Vector3();
	}
	const Vector2 v = pool.velocity(i);
	return Vector3(v.x, 0, v.y);
}

Color Liquid3D::get_color_at(const Vector3 &p_position) const {
	const int i = pool.find(p_position, 0.25f, 2.0f);
	if (i < 0 || pool.cells[i].depth <= LiquidPool::EMPTY) {
		return Color(0, 0, 0, 0);
	}
	const float *v = pool.loads[i].value;
	return Color(v[0], v[1], v[2]).linear_to_srgb();
}

float Liquid3D::get_heat_at(const Vector3 &p_position) const {
	const int i = pool.find(p_position, 0.25f, 2.0f);
	return i >= 0 && pool.cells[i].depth > LiquidPool::EMPTY ? pool.loads[i].value[LiquidPool::HEAT] : 0.0f;
}

float Liquid3D::get_slipperiness_at(const Vector3 &p_position) const {
	const int i = pool.find(p_position, 0.12f, 0.3f);
	if (i < 0) {
		return 0.0f;
	}
	// A film is as slippery as a puddle; what has set is not.
	return look.slipperiness * CLAMP(pool.cells[i].depth / (pool.cells[i].hold * 0.4f), 0.0f, 1.0f) * (1.0f - pool.loads[i].value[LiquidPool::HARD]);
}

bool Liquid3D::is_hard_at(const Vector3 &p_position) const {
	const int i = pool.find(p_position, 0.25f, 2.0f);
	return i >= 0 && pool.cells[i].depth > LiquidPool::EMPTY && pool.loads[i].value[LiquidPool::HARD] > 0.97f;
}

bool Liquid3D::is_burning_at(const Vector3 &p_position) const {
	const int i = pool.find(p_position, 0.25f, 1.0f);
	return i >= 0 && pool.loads[i].burning > 0.1f;
}

bool Liquid3D::is_burning() const {
	return pool.get_burning_count() > 0;
}

bool Liquid3D::is_moving() const {
	if (spray.has_stream()) {
		return true;
	}
	for (const LiquidPool::Tile &tile : pool.tiles) {
		if (tile.alive && tile.awake > 0) {
			return true;
		}
	}
	return false;
}

bool Liquid3D::ignite(const Vector3 &p_position, float p_radius) {
	if (settings_dirty) {
		_apply_settings();
	}
	return look.flammable && pool.ignite(p_position, p_radius);
}

void Liquid3D::extinguish(const Vector3 &p_position, float p_radius) {
	pool.extinguish(p_position, p_radius);
}

Dictionary Liquid3D::get_state() const {
	Dictionary state;
	PackedFloat32Array numbers;
	pool.save(numbers);
	state["cells"] = numbers;
	state["emitting"] = emitting;
	state["poured"] = poured / LITER;
	return state;
}

void Liquid3D::set_state(const Dictionary &p_state) {
	clear();
	_apply_settings();
	if (!pool.restore(p_state.get("cells", PackedFloat32Array()))) {
		return;
	}
	emitting = p_state.get("emitting", emitting);
	poured = MAX(double(p_state.get("poured", 0.0)), 0.0) * LITER;
	started = true;
	was_wet = pool.get_cell_count() > 0;
	was_burning = pool.get_burning_count() > 0;
}

void Liquid3D::get_stream_path(Vector<Vector3> &r_points) {
	if (!_find_world()) {
		return;
	}
	const float gravity = Math::abs(float(GLOBAL_GET("physics/3d/default_gravity")));
	Vector3 position = get_global_position();
	Vector3 velocity = -get_global_basis().orthonormalized().get_column(2) * pour_speed;
	const float step = 0.04f;
	r_points.push_back(position);
	for (int i = 0; i < 60; i++) {
		velocity.y -= gravity * step;
		const Vector3 next = position + velocity * step;
		Vector3 at;
		Vector3 normal;
		if (world.ray(position, next, at, normal)) {
			r_points.push_back(at);
			return;
		}
		r_points.push_back(next);
		position = next;
	}
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

void Liquid3D::set_quality(int p_quality) {
	quality = CLAMP(p_quality, (int)QUALITY_LOW, (int)QUALITY_HIGH);
}

int Liquid3D::get_quality() {
	if (quality >= 0) {
		return quality;
	}
	return CLAMP(int(GLOBAL_GET("rendering/liquid/quality")), (int)QUALITY_LOW, (int)QUALITY_HIGH);
}

void Liquid3D::_make_shared() {
	if (noise.is_valid()) {
		return;
	}
	// Soft noise, cells for bubbles and crust, and the slope of the noise. It repeats without a seam.
	const int size = 128;
	auto hash = [](int x, int y, int seed) {
		uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u + uint32_t(seed) * 2246822519u;
		h = (h ^ (h >> 13)) * 1274126177u;
		return float((h ^ (h >> 16)) & 0xffff) / 65535.0f;
	};
	LocalVector<float> height;
	LocalVector<float> cells;
	height.resize(size * size);
	cells.resize(size * size);
	for (int y = 0; y < size; y++) {
		for (int x = 0; x < size; x++) {
			float sum = 0.0f;
			float weight = 0.5f;
			for (int octave = 0; octave < 4; octave++) {
				const int period = 5 << octave;
				const float fx = float(x) * period / size;
				const float fy = float(y) * period / size;
				const int ix = int(fx);
				const int iy = int(fy);
				float tx = fx - ix;
				float ty = fy - iy;
				tx = tx * tx * (3.0f - 2.0f * tx);
				ty = ty * ty * (3.0f - 2.0f * ty);
				const float a = Math::lerp(hash(ix % period, iy % period, octave), hash((ix + 1) % period, iy % period, octave), tx);
				const float b = Math::lerp(hash(ix % period, (iy + 1) % period, octave), hash((ix + 1) % period, (iy + 1) % period, octave), tx);
				sum += Math::lerp(a, b, ty) * weight;
				weight *= 0.5f;
			}
			height[y * size + x] = CLAMP((sum / 0.9375f - 0.5f) * 1.7f + 0.5f, 0.0f, 1.0f);
			// Distance to the border between two cells.
			const int period = 9;
			const float fx = float(x) * period / size;
			const float fy = float(y) * period / size;
			float first = 9.0f;
			float second = 9.0f;
			for (int dy = -1; dy <= 1; dy++) {
				for (int dx = -1; dx <= 1; dx++) {
					const int cx = int(fx) + dx;
					const int cy = int(fy) + dy;
					const int wx = Math::posmod(cx, period);
					const int wy = Math::posmod(cy, period);
					const float d = Vector2(cx + hash(wx, wy, 11) - fx, cy + hash(wx, wy, 12) - fy).length();
					if (d < first) {
						second = first;
						first = d;
					} else if (d < second) {
						second = d;
					}
				}
			}
			cells[y * size + x] = 1.0f - CLAMP((second - first) * 1.7f, 0.0f, 1.0f);
		}
	}
	Vector<uint8_t> data;
	data.resize(size * size * 4);
	uint8_t *w = data.ptrw();
	for (int y = 0; y < size; y++) {
		for (int x = 0; x < size; x++) {
			const float dx = height[y * size + (x + 1) % size] - height[y * size + (x + size - 1) % size];
			const float dy = height[((y + 1) % size) * size + x] - height[((y + size - 1) % size) * size + x];
			uint8_t *p = w + (y * size + x) * 4;
			p[0] = uint8_t(height[y * size + x] * 255.0f);
			p[1] = uint8_t(cells[y * size + x] * 255.0f);
			p[2] = uint8_t(CLAMP(dx * 3.5f * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f);
			p[3] = uint8_t(CLAMP(dy * 3.5f * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f);
		}
	}
	Ref<Image> image = Image::create_from_data(size, size, false, Image::FORMAT_RGBA8, data);
	image->generate_mipmaps();
	noise = ImageTexture::create_from_image(image);
}

Ref<Shader> Liquid3D::_get_shader(int p_kind, bool p_blended) {
	Ref<Shader> &shader = shaders[p_kind * 2 + int(p_blended)];
	if (shader.is_null()) {
		static const char *DEFINES[3] = { "#define LIQUID_POOL\n", "#define LIQUID_STREAM\n", "#define LIQUID_DROPS\n" };
		String code = "shader_type spatial;\nrender_mode depth_draw_always, decals_disabled";
		if (p_blended) {
			code += ", shadows_disabled";
		}
		code += ";\n" + String(DEFINES[p_kind]);
		if (p_blended) {
			code += "#define LIQUID_BLENDED\n";
		}
		shader.instantiate();
		shader->set_code(code + String(LIQUID_SHADER));
	}
	return shader;
}

void Liquid3D::free_shared() {
	for (Ref<Shader> &shader : shaders) {
		shader.unref();
	}
	fire_shader.unref();
	noise.unref();
}

void Liquid3D::_make_tile_mesh(int p_steps) {
	if (tile_mesh_steps == p_steps) {
		return;
	}
	tile_mesh_steps = p_steps;
	PackedVector3Array vertices;
	PackedVector3Array normals;
	PackedInt32Array indices;
	const float side = cell_size * LiquidPool::TILE;
	for (int z = 0; z <= p_steps; z++) {
		for (int x = 0; x <= p_steps; x++) {
			vertices.push_back(Vector3(x * side / p_steps, 0, z * side / p_steps));
			normals.push_back(Vector3(0, 1, 0));
		}
	}
	for (int z = 0; z < p_steps; z++) {
		for (int x = 0; x < p_steps; x++) {
			const int i = z * (p_steps + 1) + x;
			for (int n : { i, i + 1, i + p_steps + 1, i + 1, i + p_steps + 2, i + p_steps + 1 }) {
				indices.push_back(n);
			}
		}
	}
	Array arrays;
	arrays.resize(Mesh::ARRAY_MAX);
	arrays[Mesh::ARRAY_VERTEX] = vertices;
	arrays[Mesh::ARRAY_NORMAL] = normals;
	arrays[Mesh::ARRAY_INDEX] = indices;
	RenderingServer *rs = RenderingServer::get_singleton();
	rs->mesh_clear(tile_mesh);
	rs->mesh_add_surface_from_arrays(tile_mesh, RSE::PRIMITIVE_TRIANGLES, arrays);
	rs->mesh_surface_set_material(tile_mesh, 0, pool_material->get_rid());
}

void Liquid3D::_make_visuals() {
	if (tile_mesh.is_valid()) {
		return;
	}
	_make_shared();
	RenderingServer *rs = RenderingServer::get_singleton();
	const RID scenario = get_world_3d()->get_scenario();
	pool_material.instantiate();
	stream_material.instantiate();
	drops_material.instantiate();
	pool_material->set_render_priority(-1); // It copies what is behind it: other transparent things come after.
	stream_material->set_render_priority(-1);
	drops_material->set_render_priority(-1);
	tile_mesh = rs->mesh_create();

	auto make_instance = [&](const RID &p_base) {
		const RID instance = rs->instance_create2(p_base, scenario);
		rs->instance_geometry_set_cast_shadows_setting(instance, RSE::SHADOW_CASTING_SETTING_OFF);
		rs->instance_set_visible(instance, false);
		rs->instance_attach_object_instance_id(instance, get_instance_id());
		return instance;
	};

	stream_mesh = rs->mesh_create();
	stream_instance = make_instance(stream_mesh);

	// A small ball for the small drops.
	drops_mesh = rs->mesh_create();
	{
		Array arrays;
		arrays.resize(RSE::ARRAY_MAX);
		SphereMesh::create_mesh_array(arrays, 1.0f, 2.0f, 8, 4);
		rs->mesh_add_surface_from_arrays(drops_mesh, RSE::PRIMITIVE_TRIANGLES, arrays);
	}
	drops_multimesh = rs->multimesh_create();
	rs->multimesh_set_mesh(drops_multimesh, drops_mesh);
	drops_instance = make_instance(drops_multimesh);
	material_dirty = true;
}

void Liquid3D::_free_visuals() {
	RenderingServer *rs = RenderingServer::get_singleton();
	for (TileInstance &tile : tile_instances) {
		if (tile.instance.is_valid()) {
			rs->free_rid(tile.instance);
		}
	}
	tile_instances.clear();
	for (RID *rid : { &stream_instance, &drops_instance, &fire_instance, &tile_mesh, &stream_mesh, &drops_multimesh, &drops_mesh, &fire_multimesh, &fire_mesh, &tile_texture }) {
		if (rid->is_valid()) {
			rs->free_rid(*rid);
			*rid = RID();
		}
	}
	tile_layers = 0;
	tile_mesh_steps = 0;
	drops_room = 0;
	fire_count = 0;
	pool_material.unref();
	stream_material.unref();
	drops_material.unref();
	fire_material.unref();
	applied_quality = -1;
	for (LiquidPool::Tile &tile : pool.tiles) {
		tile.changed = true;
	}
}

void Liquid3D::_apply_material() {
	material_dirty = false;
	RenderingServer *rs = RenderingServer::get_singleton();
	applied_quality = get_quality();
	const bool low = applied_quality == QUALITY_LOW;
	_make_tile_mesh(low ? 16 : 32);
	const Ref<ShaderMaterial> materials[3] = { pool_material, stream_material, drops_material };
	for (int i = 0; i < 3; i++) {
		const Ref<ShaderMaterial> &m = materials[i];
		// Small drops are always blended: they are seen in front of the puddle, and what they would
		// read back from the screen is without it.
		m->set_shader(_get_shader(i, low || i == KIND_DROPS));
		m->set_shader_parameter("noise_texture", noise);
		m->set_shader_parameter("surface_texture", surface_texture);
		m->set_shader_parameter("normal_texture", normal_texture);
		m->set_shader_parameter("has_normal_texture", normal_texture.is_valid());
		m->set_shader_parameter("texture_size", texture_size);
		m->set_shader_parameter("clarity", look.clarity);
		m->set_shader_parameter("roughness", look.roughness);
		m->set_shader_parameter("metallic", look.metallic);
		m->set_shader_parameter("refraction", look.refraction);
		m->set_shader_parameter("detail", look.surface_detail);
		m->set_shader_parameter("sheen", look.sheen);
		m->set_shader_parameter("thickness", look.puddle_thickness);
		m->set_shader_parameter("raggedness", look.raggedness);
		m->set_shader_parameter("foam_color", look.foam_color);
		m->set_shader_parameter("glow_color", look.glow_color);
		m->set_shader_parameter("glow", look.glow);
		m->set_shader_parameter("cools", look.cooling_time > 0.0f);
		m->set_shader_parameter("crust_color", crust_color);
		m->set_shader_parameter("stain_color", stain_color);
		m->set_shader_parameter("fire_color", fire_color);
		m->set_shader_parameter("cell", cell_size);
		m->set_shader_parameter("reflection_steps", applied_quality == QUALITY_HIGH ? 16 : 0);
	}
	rs->mesh_surface_set_material(tile_mesh, 0, pool_material->get_rid());
	rs->instance_geometry_set_material_override(stream_instance, stream_material->get_rid());
	rs->mesh_surface_set_material(drops_mesh, 0, drops_material->get_rid());
	if (fire_material.is_valid()) {
		fire_material->set_shader_parameter("fire_color", fire_color);
	}
}

void Liquid3D::_draw_tiles(bool p_visible) {
	RenderingServer *rs = RenderingServer::get_singleton();
	const int count = MIN(int(pool.tiles.size()), MAX_LAYERS);
	if (count > tile_layers) {
		// More tiles than the texture has room for: a bigger one, filled again from the start.
		const int layers = CLAMP(tile_layers * 2, MAX(16, count), MAX_LAYERS);
		if (tile_image.is_null()) {
			tile_image = Image::create_empty(LiquidPool::TEXELS, LiquidPool::TEXELS * 3, false, Image::FORMAT_RGBAH);
		}
		tile_image->fill(Color(0, 0, 0, 0));
		Vector<Ref<Image>> images;
		for (int i = 0; i < layers; i++) {
			images.push_back(tile_image);
		}
		const RID bigger = rs->texture_2d_layered_create(images, RSE::TEXTURE_LAYERED_2D_ARRAY);
		rs->material_set_param(pool_material->get_rid(), SNAME("tiles"), bigger);
		if (tile_texture.is_valid()) {
			rs->free_rid(tile_texture);
		}
		tile_texture = bigger;
		tile_layers = layers;
		for (LiquidPool::Tile &tile : pool.tiles) {
			tile.changed = true;
		}
	}
	while (int(tile_instances.size()) < count) {
		TileInstance tile;
		tile.instance = rs->instance_create2(tile_mesh, get_world_3d()->get_scenario());
		rs->instance_geometry_set_cast_shadows_setting(tile.instance, RSE::SHADOW_CASTING_SETTING_OFF);
		rs->instance_geometry_set_shader_parameter(tile.instance, SNAME("tile_layer"), float(tile_instances.size()));
		rs->instance_set_visible(tile.instance, false);
		rs->instance_attach_object_instance_id(tile.instance, get_instance_id());
		tile_instances.push_back(tile);
	}

	constexpr int HALF_FLOATS = LiquidPool::TEXELS * LiquidPool::TEXELS * 4;
	const float side = cell_size * LiquidPool::TILE;
	int uploads = 0;
	const int shown_count = tile_instances.size();
	upload_cursor = shown_count > 0 ? upload_cursor % shown_count : 0;
	for (int n = 0; n < shown_count; n++) {
		const int t = (upload_cursor + n) % shown_count;
		TileInstance &shown = tile_instances[t];
		const bool alive = t < count && pool.tiles[t].alive && p_visible;
		if (!alive) {
			if (shown.shown) {
				rs->instance_set_visible(shown.instance, false);
				shown.shown = false;
			}
			continue;
		}
		LiquidPool::Tile &tile = pool.tiles[t];
		if (!tile.changed && shown.shown) {
			continue;
		}
		if (uploads >= UPLOADS_PER_FRAME) {
			upload_cursor = t; // The rest gets its turn in the next frame.
			break;
		}
		uploads++;
		tile.changed = false;
		tile.unseen = 0.0f;
		uint16_t *w = reinterpret_cast<uint16_t *>(tile_image->ptrw());
		pool.fill_texels(t, w, w + HALF_FLOATS, w + HALF_FLOATS * 2);
		rs->texture_2d_update(tile_texture, tile_image, t);
		rs->instance_set_transform(shown.instance, Transform3D(Basis(), Vector3(tile.x * side, tile.base, tile.z * side)));
		rs->instance_set_custom_aabb(shown.instance, AABB(Vector3(-0.02, -0.05, -0.02), Vector3(side + 0.04f, tile.highest - tile.base + 0.15f, side + 0.04f)));
		if (!shown.shown) {
			rs->instance_set_visible(shown.instance, true);
			shown.shown = true;
		}
	}
}

void Liquid3D::_draw_spray(bool p_visible) {
	RenderingServer *rs = RenderingServer::get_singleton();
	const float ahead = Engine::get_singleton()->get_physics_interpolation_fraction() * get_physics_process_delta_time();
	const bool stream = p_visible && spray.has_stream();
	// At very high frame rates nobody sees that the stream moves only every other frame.
	const bool rebuild = !stream || time - stream_time > 1.0 / 80.0 || time < stream_time;
	if (stream && rebuild) {
		stream_time = time;
		Camera3D *camera = nullptr;
#ifdef TOOLS_ENABLED
		if (_is_editing() && Node3DEditor::get_singleton()) {
			camera = Node3DEditor::get_singleton()->get_editor_viewport(0)->get_camera_3d();
		}
#endif
		if (!camera) {
			camera = get_viewport()->get_camera_3d();
		}
		spray.build_surface(ahead, camera ? camera->get_global_position() : get_global_position(), stream_surface);
	}
	if (rebuild) {
		rs->mesh_clear(stream_mesh);
	}
	if (!rebuild) {
		// Stays as it is.
	} else if (stream && !stream_surface.indices.is_empty()) {
		Array arrays;
		arrays.resize(Mesh::ARRAY_MAX);
		arrays[Mesh::ARRAY_VERTEX] = stream_surface.vertices;
		arrays[Mesh::ARRAY_NORMAL] = stream_surface.normals;
		arrays[Mesh::ARRAY_COLOR] = stream_surface.colors;
		arrays[Mesh::ARRAY_TEX_UV] = stream_surface.uvs;
		arrays[Mesh::ARRAY_INDEX] = stream_surface.indices;
		rs->mesh_add_surface_from_arrays(stream_mesh, RSE::PRIMITIVE_TRIANGLES, arrays);
		rs->instance_set_visible(stream_instance, true);
	} else {
		rs->instance_set_visible(stream_instance, false);
	}

	const int small = p_visible ? spray.get_small_count() : 0;
	if (small > 0) {
		if (small > drops_room) {
			drops_room = MIN(MAX(small, drops_room * 2), MAX(max_drops * 2, small));
			drops_room = MAX(drops_room, 64);
			rs->multimesh_allocate_data(drops_multimesh, drops_room, RSE::MULTIMESH_TRANSFORM_3D, true, true);
		}
		Vector<float> buffer;
		AABB bounds;
		const int count = spray.fill_small(ahead, buffer, bounds);
		buffer.resize_initialized(drops_room * 20);
		rs->multimesh_set_buffer(drops_multimesh, buffer);
		rs->multimesh_set_visible_instances(drops_multimesh, count);
		rs->multimesh_set_custom_aabb(drops_multimesh, bounds);
	}
	rs->instance_set_visible(drops_instance, small > 0);
}

void Liquid3D::_draw_fire(bool p_visible, float p_delta) {
	RenderingServer *rs = RenderingServer::get_singleton();
	const bool burning = p_visible && pool.get_burning_count() > 0 && flame_height > 0.0f;
	if (!burning) {
		if (fire_instance.is_valid()) {
			rs->instance_set_visible(fire_instance, false);
		}
		if (light) {
			light->set_visible(false);
		}
		return;
	}
	if (!fire_instance.is_valid()) {
		if (fire_shader.is_null()) {
			fire_shader.instantiate();
			fire_shader->set_code(LIQUID_FIRE_SHADER);
		}
		fire_material.instantiate();
		fire_material->set_shader(fire_shader);
		fire_material->set_shader_parameter("noise_texture", noise);
		fire_material->set_shader_parameter("fire_color", fire_color);
		fire_mesh = rs->mesh_create();
		Array arrays;
		arrays.resize(Mesh::ARRAY_MAX);
		arrays[Mesh::ARRAY_VERTEX] = PackedVector3Array({ Vector3(-0.5, 0, 0), Vector3(0.5, 0, 0), Vector3(0.5, 1, 0), Vector3(-0.5, 1, 0) });
		arrays[Mesh::ARRAY_NORMAL] = PackedVector3Array({ Vector3(0, 0, 1), Vector3(0, 0, 1), Vector3(0, 0, 1), Vector3(0, 0, 1) });
		arrays[Mesh::ARRAY_TEX_UV] = PackedVector2Array({ Vector2(0, 1), Vector2(1, 1), Vector2(1, 0), Vector2(0, 0) });
		arrays[Mesh::ARRAY_INDEX] = PackedInt32Array({ 0, 2, 1, 0, 3, 2 });
		rs->mesh_add_surface_from_arrays(fire_mesh, RSE::PRIMITIVE_TRIANGLES, arrays);
		rs->mesh_surface_set_material(fire_mesh, 0, fire_material->get_rid());
		fire_multimesh = rs->multimesh_create();
		rs->multimesh_allocate_data(fire_multimesh, MAX_FLAMES + MAX_PUFFS, RSE::MULTIMESH_TRANSFORM_3D, false, true);
		rs->multimesh_set_mesh(fire_multimesh, fire_mesh);
		fire_instance = rs->instance_create2(fire_multimesh, get_world_3d()->get_scenario());
		rs->instance_geometry_set_cast_shadows_setting(fire_instance, RSE::SHADOW_CASTING_SETTING_OFF);
		fire_wait = 0.0f;
	}
	fire_material->set_shader_parameter("liquid_time", float(Math::fmod(time, 1000.0)));
	fire_wait -= p_delta;
	if (fire_wait <= 0.0f) {
		fire_wait = 0.1f;
		Vector<float> buffer;
		buffer.resize_initialized((MAX_FLAMES + MAX_PUFFS) * 16);
		float *w = buffer.ptrw();
		// Always the same columns, so flames stay where they are.
		const int burning_count = MAX(pool.get_burning_count(), 1);
		const float per_flame = MAX(burning_count * cell_size * cell_size / MAX_FLAMES, 0.02f); // m^2.
		const float chance = MIN(cell_size * cell_size / per_flame, 1.0f);
		const float width = CLAMP(Math::sqrt(per_flame) * 2.6f, 0.22f, 1.2f);
		int flames = 0;
		int puffs = 0;
		Vector3 middle;
		float heat = 0.0f;
		AABB bounds;
		for (uint32_t i = 0; i < pool.cells.size(); i++) {
			const LiquidPool::Load &load = pool.loads[i];
			if (!load.alive || load.burning <= 0.0f) {
				continue;
			}
			const Vector2 c = pool.center(i);
			const Vector3 at(c.x, pool.surface(i), c.y);
			middle += at * load.burning;
			heat += load.burning;
			uint32_t h = uint32_t(load.x) * 374761393u + uint32_t(load.z) * 668265263u;
			h = (h ^ (h >> 13)) * 1274126177u;
			h ^= h >> 16;
			const float seed = float(h & 0xffff) / 65535.0f;
			const float pick = float((h >> 16) & 0xffff) / 65535.0f;
			const bool flame = pick < chance && flames < MAX_FLAMES;
			const bool puff = smoke > 0.0f && pick > 1.0f - chance * 0.3f && puffs < MAX_PUFFS;
			if (!flame && !puff) {
				continue;
			}
			const float size = flame_height * (0.6f + 0.8f * seed) * load.burning;
			const float wide = puff ? width * 2.4f : width * (0.8f + 0.5f * seed);
			const float high = puff ? flame_height * 1.5f + 0.3f : size;
			const Vector3 base = at + Vector3((seed - 0.5f) * cell_size, puff ? flame_height * 0.5f : -0.02f, (pick / MAX(chance, 0.001f) - 0.5f) * (puff ? 0.0f : cell_size));
			const float row[16] = { wide, 0, 0, float(base.x), 0, high, 0, float(base.y), 0, 0, 1, float(base.z), seed, puff ? smoke * load.burning : load.burning, puff ? 1.0f : 0.0f, 0 };
			memcpy(w + (flames + puffs) * 16, row, sizeof(row));
			if (flames + puffs == 0) {
				bounds = AABB(base, Vector3());
			}
			bounds.expand_to(base);
			if (puff) {
				puffs++;
			} else {
				flames++;
			}
		}
		fire_count = flames + puffs;
		rs->multimesh_set_buffer(fire_multimesh, buffer);
		rs->multimesh_set_visible_instances(fire_multimesh, fire_count);
		bounds.grow_by(flame_height * 5.0f + 1.0f);
		rs->multimesh_set_custom_aabb(fire_multimesh, bounds);
		if (fire_light && heat > 0.0f) {
			if (!light) {
				light = memnew(OmniLight3D);
				light->set_as_top_level(true);
				light->set_param(Light3D::PARAM_ATTENUATION, 1.2f);
				add_child(light, false, INTERNAL_MODE_BACK);
				light->set_global_position(middle / heat + Vector3(0, flame_height * 0.7f + 0.3f, 0));
			}
			light->set_visible(true);
			light->set_color(fire_color.lerp(Color(1.0, 0.8, 0.5), 0.35f));
			light->set_global_position(light->get_global_position().lerp(middle / heat + Vector3(0, flame_height * 0.7f + 0.3f, 0), 0.25f));
			const float area = heat * cell_size * cell_size;
			light->set_param(Light3D::PARAM_RANGE, CLAMP(3.0f + Math::sqrt(area) * 3.5f, 3.0f, 18.0f));
			light->set_param(Light3D::PARAM_ENERGY, CLAMP(Math::sqrt(area) * 2.2f, 0.4f, 7.0f));
		} else if (light) {
			light->set_visible(false);
		}
	}
	rs->instance_set_visible(fire_instance, fire_count > 0);
	if (light && light->is_visible()) {
		const float t = time;
		const float flicker = 1.0f + 0.12f * Math::sin(t * 13.0f) + 0.09f * Math::sin(t * 29.3f + 1.0f) + 0.07f * Math::sin(t * 7.1f + 2.0f);
		light->set_param(Light3D::PARAM_INDIRECT_ENERGY, flicker);
		light->set_param(Light3D::PARAM_SPECULAR, 0.5f * flicker);
	}
}

void Liquid3D::_draw_step(float p_delta) {
	time += p_delta;
	if (!is_inside_tree() || !tile_mesh.is_valid()) {
		return;
	}
	if (material_dirty || applied_quality != get_quality()) {
		_apply_material();
	}
	const bool visible = is_visible_in_tree() && _is_active();
	if (pool.get_cell_count() > 0 || !tile_instances.is_empty()) {
		pool_material->set_shader_parameter("liquid_time", float(Math::fmod(time, 1000.0)));
		_draw_tiles(visible);
	}
	_draw_spray(visible);
	_draw_fire(visible, p_delta);

	if (pour_sound.is_valid() && !_is_editing()) {
		const float loudness = CLAMP(Math::sqrt(landing_rate / 4.0f), 0.0f, 1.0f);
		if (loudness > 0.03f) {
			if (!pour_player) {
				pour_player = memnew(AudioStreamPlayer3D);
				pour_player->set_as_top_level(true);
				add_child(pour_player, false, INTERNAL_MODE_BACK);
			}
			if (pour_player->get_stream() != pour_sound) {
				pour_player->set_stream(pour_sound);
			}
			pour_player->set_global_position(landing_at);
			pour_player->set_volume_db(Math::linear_to_db(loudness));
			if (!pour_player->is_playing()) {
				pour_player->play();
			}
		} else if (pour_player && pour_player->is_playing()) {
			pour_player->stop();
		}
		landing_rate = MAX(landing_rate - p_delta * landing_rate * 1.5f, 0.0f);
	}
}

void Liquid3D::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE: {
			add_to_group(SNAME("_liquid3d"));
			waiting = 3;
			set_physics_process_internal(true);
			set_process_internal(true);
		} break;
		case NOTIFICATION_ENTER_WORLD: {
			_make_visuals();
			_apply_material();
		} break;
		case NOTIFICATION_EXIT_WORLD: {
			_free_visuals();
		} break;
		case NOTIFICATION_EXIT_TREE: {
			visitors.clear();
			world.space = nullptr;
			remove_from_group(SNAME("_liquid3d"));
		} break;
		case NOTIFICATION_INTERNAL_PHYSICS_PROCESS: {
			_physics_step(get_physics_process_delta_time());
		} break;
		case NOTIFICATION_INTERNAL_PROCESS: {
			_draw_step(get_process_delta_time());
		} break;
	}
}

// ---------------------------------------------------------------------------
// Properties
// ---------------------------------------------------------------------------

#define LIQUID_SET_LOOK(m_type, m_name, m_value) \
	void Liquid3D::set_##m_name(m_type p_value) { \
		look.m_name = m_value; \
		_touched(); \
	}
#define LIQUID_SET_OWN(m_type, m_name, m_value) \
	void Liquid3D::set_##m_name(m_type p_value) { \
		m_name = m_value; \
		_dirty(); \
	}

LIQUID_SET_LOOK(Color, color, p_value)
LIQUID_SET_LOOK(float, clarity, MAX(p_value, 0.0001f))
LIQUID_SET_LOOK(float, viscosity, CLAMP(p_value, 0.01f, 1e8f))
LIQUID_SET_LOOK(float, density, MAX(p_value, 1.0f))
LIQUID_SET_LOOK(float, puddle_thickness, CLAMP(p_value, 0.0005f, 0.5f))
LIQUID_SET_LOOK(float, stiffness, MAX(p_value, 0.0f))
LIQUID_SET_LOOK(float, raggedness, CLAMP(p_value, 0.0f, 1.0f))
LIQUID_SET_LOOK(float, splashing, MAX(p_value, 0.0f))
LIQUID_SET_LOOK(float, clinging, CLAMP(p_value, 0.0f, 1.0f))
LIQUID_SET_LOOK(float, roughness, CLAMP(p_value, 0.0f, 1.0f))
LIQUID_SET_LOOK(float, metallic, CLAMP(p_value, 0.0f, 1.0f))
LIQUID_SET_LOOK(float, refraction, MAX(p_value, 0.0f))
LIQUID_SET_LOOK(float, sheen, CLAMP(p_value, 0.0f, 1.0f))
LIQUID_SET_LOOK(float, surface_detail, MAX(p_value, 0.0f))
LIQUID_SET_LOOK(float, foam_amount, CLAMP(p_value, 0.0f, 1.0f))
LIQUID_SET_LOOK(Color, foam_color, p_value)
LIQUID_SET_LOOK(float, evaporation, MAX(p_value, 0.0f))
LIQUID_SET_LOOK(float, stain, CLAMP(p_value, 0.0f, 1.0f))
LIQUID_SET_LOOK(float, stain_time, MAX(p_value, 0.0f))
LIQUID_SET_LOOK(float, glow, MAX(p_value, 0.0f))
LIQUID_SET_LOOK(Color, glow_color, p_value)
LIQUID_SET_LOOK(float, cooling_time, MAX(p_value, 0.0f))
LIQUID_SET_LOOK(float, cold_viscosity, MAX(p_value, 1.0f))
LIQUID_SET_LOOK(float, hardening_time, MAX(p_value, 0.0f))
LIQUID_SET_LOOK(bool, flammable, p_value)
LIQUID_SET_LOOK(bool, puts_out_fire, p_value)
LIQUID_SET_LOOK(bool, sets_fire, p_value)
LIQUID_SET_LOOK(float, slipperiness, CLAMP(p_value, 0.0f, 1.0f))

LIQUID_SET_OWN(float, flow_rate, MAX(p_value, 0.0f))
LIQUID_SET_OWN(float, amount, MAX(p_value, 0.0f))
LIQUID_SET_OWN(float, nozzle_radius, MAX(p_value, 0.001f))
LIQUID_SET_OWN(float, pour_speed, MAX(p_value, 0.0f))
LIQUID_SET_OWN(float, spread, CLAMP(p_value, 0.0f, 80.0f))
LIQUID_SET_OWN(float, gurgle, CLAMP(p_value, 0.0f, 1.0f))
LIQUID_SET_OWN(float, start_puddle, MAX(p_value, 0.0f))
LIQUID_SET_OWN(Color, stain_color, p_value)
LIQUID_SET_OWN(Color, crust_color, p_value)
LIQUID_SET_OWN(float, texture_size, MAX(p_value, 0.01f))
LIQUID_SET_OWN(float, burn_rate, MAX(p_value, 0.01f))
LIQUID_SET_OWN(float, burn_spread, MAX(p_value, 0.0f))
LIQUID_SET_OWN(float, flame_height, MAX(p_value, 0.0f))
LIQUID_SET_OWN(float, smoke, CLAMP(p_value, 0.0f, 1.0f))
LIQUID_SET_OWN(Color, fire_color, p_value)
LIQUID_SET_OWN(bool, fire_light, p_value)
LIQUID_SET_OWN(bool, affect_bodies, p_value)
LIQUID_SET_OWN(float, buoyancy, MAX(p_value, 0.0f))
LIQUID_SET_OWN(float, drag, MAX(p_value, 0.0f))
LIQUID_SET_OWN(float, footprints, CLAMP(p_value, 0.0f, 1.0f))
LIQUID_SET_OWN(int, max_cells, CLAMP(p_value, 64, 200000))
LIQUID_SET_OWN(int, max_drops, CLAMP(p_value, 16, 4000))
LIQUID_SET_OWN(uint32_t, collision_mask, p_value)

void Liquid3D::set_pour_into(const NodePath &p_path) {
	pour_into = p_path;
}

void Liquid3D::set_surface_texture(const Ref<Texture2D> &p_texture) {
	surface_texture = p_texture;
	material_dirty = true;
}

void Liquid3D::set_normal_texture(const Ref<Texture2D> &p_texture) {
	normal_texture = p_texture;
	material_dirty = true;
}

void Liquid3D::set_cell_size(float p_size) {
	const float size = CLAMP(p_size, 0.02f, 1.0f);
	if (size == cell_size) {
		return;
	}
	// The columns there are do not fit the new grid.
	clear();
	cell_size = size;
	tile_mesh_steps = 0;
	_dirty();
}

void Liquid3D::set_preview(bool p_enabled) {
	if (preview == p_enabled) {
		return;
	}
	preview = p_enabled;
	if (_is_editing()) {
		clear();
		poured = 0.0;
		started = false;
		waiting = 1;
	}
}

void Liquid3D::_validate_property(PropertyInfo &p_property) const {
	if (p_property.name == "stain_time" || p_property.name == "stain_color") {
		if (look.stain <= 0.0f && _is_editing()) {
			p_property.usage |= PROPERTY_USAGE_READ_ONLY;
		}
	}
}

void Liquid3D::_bind_methods() {
	ClassDB::bind_static_method("Liquid3D", D_METHOD("set_quality", "quality"), &Liquid3D::set_quality);
	ClassDB::bind_static_method("Liquid3D", D_METHOD("get_quality"), &Liquid3D::get_quality);
	ClassDB::bind_method(D_METHOD("pour", "position", "velocity", "liters", "color", "radius"), &Liquid3D::pour, DEFVAL(Color(0, 0, 0, 0)), DEFVAL(0.03));
	ClassDB::bind_method(D_METHOD("add_liquid", "position", "liters", "radius", "color"), &Liquid3D::add_liquid, DEFVAL(0.1), DEFVAL(Color(0, 0, 0, 0)));
	ClassDB::bind_method(D_METHOD("fill_box", "transform", "size", "color"), &Liquid3D::fill_box, DEFVAL(Color(0, 0, 0, 0)));
	ClassDB::bind_method(D_METHOD("absorb", "position", "radius", "liters"), &Liquid3D::absorb);
	ClassDB::bind_method(D_METHOD("splash", "position", "radius", "strength"), &Liquid3D::splash);
	ClassDB::bind_method(D_METHOD("clear"), &Liquid3D::clear);
	ClassDB::bind_method(D_METHOD("restart"), &Liquid3D::restart);
	ClassDB::bind_method(D_METHOD("wake"), &Liquid3D::wake);
	ClassDB::bind_method(D_METHOD("get_volume"), &Liquid3D::get_volume);
	ClassDB::bind_method(D_METHOD("get_remaining"), &Liquid3D::get_remaining);
	ClassDB::bind_method(D_METHOD("get_wet_area"), &Liquid3D::get_wet_area);
	ClassDB::bind_method(D_METHOD("get_depth_at", "position"), &Liquid3D::get_depth_at);
	ClassDB::bind_method(D_METHOD("get_surface_height_at", "position"), &Liquid3D::get_surface_height_at);
	ClassDB::bind_method(D_METHOD("get_velocity_at", "position"), &Liquid3D::get_velocity_at);
	ClassDB::bind_method(D_METHOD("get_color_at", "position"), &Liquid3D::get_color_at);
	ClassDB::bind_method(D_METHOD("get_heat_at", "position"), &Liquid3D::get_heat_at);
	ClassDB::bind_method(D_METHOD("get_slipperiness_at", "position"), &Liquid3D::get_slipperiness_at);
	ClassDB::bind_method(D_METHOD("is_hard_at", "position"), &Liquid3D::is_hard_at);
	ClassDB::bind_method(D_METHOD("is_burning_at", "position"), &Liquid3D::is_burning_at);
	ClassDB::bind_method(D_METHOD("is_burning"), &Liquid3D::is_burning);
	ClassDB::bind_method(D_METHOD("is_moving"), &Liquid3D::is_moving);
	ClassDB::bind_method(D_METHOD("ignite", "position", "radius"), &Liquid3D::ignite, DEFVAL(0.3));
	ClassDB::bind_method(D_METHOD("extinguish", "position", "radius"), &Liquid3D::extinguish, DEFVAL(Vector3()), DEFVAL(0.0));
	ClassDB::bind_method(D_METHOD("get_bodies"), &Liquid3D::get_bodies);
	ClassDB::bind_method(D_METHOD("get_state"), &Liquid3D::get_state);
	ClassDB::bind_method(D_METHOD("set_state", "state"), &Liquid3D::set_state);

#define BIND(m_name) \
	ClassDB::bind_method(D_METHOD("set_" #m_name, #m_name), &Liquid3D::set_##m_name); \
	ClassDB::bind_method(D_METHOD("get_" #m_name), &Liquid3D::get_##m_name);
#define NUMBER(m_name, m_range) \
	BIND(m_name) \
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, #m_name, PROPERTY_HINT_RANGE, m_range), "set_" #m_name, "get_" #m_name);
#define COLOR(m_name, m_hint) \
	BIND(m_name) \
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, #m_name, m_hint), "set_" #m_name, "get_" #m_name);
#define FLAG(m_name) \
	BIND(m_name) \
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, #m_name), "set_" #m_name, "get_" #m_name);
#define RESOURCE(m_name, m_class) \
	BIND(m_name) \
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, #m_name, PROPERTY_HINT_RESOURCE_TYPE, m_class), "set_" #m_name, "get_" #m_name);

	BIND(liquid_type)
	ADD_PROPERTY(PropertyInfo(Variant::INT, "liquid_type", PROPERTY_HINT_ENUM, "Custom,Water,Oil,Fuel,Blood,Milk,Paint,Honey,Mud,Slime,Acid,Lava,Mercury"), "set_liquid_type", "get_liquid_type");
	ClassDB::bind_method(D_METHOD("set_preview", "enabled"), &Liquid3D::set_preview);
	ClassDB::bind_method(D_METHOD("is_preview"), &Liquid3D::is_preview);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "preview", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_EDITOR), "set_preview", "is_preview");

	ADD_GROUP("Pour", "");
	ClassDB::bind_method(D_METHOD("set_emitting", "enabled"), &Liquid3D::set_emitting);
	ClassDB::bind_method(D_METHOD("is_emitting"), &Liquid3D::is_emitting);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "emitting"), "set_emitting", "is_emitting");
	NUMBER(flow_rate, "0,50,0.001,or_greater,exp,suffix:L/s")
	NUMBER(amount, "0,1000,0.01,or_greater,suffix:L")
	NUMBER(nozzle_radius, "0.001,1,0.001,or_greater,suffix:m")
	NUMBER(pour_speed, "0,15,0.01,or_greater,suffix:m/s")
	NUMBER(spread, "0,80,0.1,degrees")
	NUMBER(gurgle, "0,1,0.01")
	NUMBER(start_puddle, "0,100,0.01,or_greater,suffix:L")
	BIND(pour_into)
	ADD_PROPERTY(PropertyInfo(Variant::NODE_PATH, "pour_into", PROPERTY_HINT_NODE_PATH_VALID_TYPES, "Liquid3D"), "set_pour_into", "get_pour_into");

	ADD_GROUP("Liquid", "");
	COLOR(color, PROPERTY_HINT_COLOR_NO_ALPHA)
	NUMBER(clarity, "0.0001,10,0.0001,or_greater,exp,suffix:m")
	NUMBER(viscosity, "0.1,100000,0.01,or_greater,exp")
	NUMBER(density, "100,14000,1,or_greater,suffix:kg/m^3")
	NUMBER(puddle_thickness, "0.0005,0.1,0.0001,or_greater,suffix:m")
	NUMBER(stiffness, "0,200,0.1,or_greater,suffix:Pa")
	NUMBER(raggedness, "0,1,0.01")
	NUMBER(splashing, "0,3,0.01,or_greater")
	NUMBER(clinging, "0,1,0.01")
	NUMBER(slipperiness, "0,1,0.01")

	ADD_GROUP("Surface", "");
	NUMBER(roughness, "0,1,0.01")
	NUMBER(metallic, "0,1,0.01")
	NUMBER(refraction, "0,2,0.01,or_greater")
	NUMBER(sheen, "0,1,0.01")
	NUMBER(surface_detail, "0,2,0.01,or_greater")
	NUMBER(foam_amount, "0,1,0.01")
	COLOR(foam_color, PROPERTY_HINT_COLOR_NO_ALPHA)
	RESOURCE(surface_texture, "Texture2D")
	RESOURCE(normal_texture, "Texture2D")
	NUMBER(texture_size, "0.05,10,0.01,or_greater,suffix:m")

	ADD_GROUP("Drying", "");
	NUMBER(evaporation, "0,60,0.01,or_greater,suffix:mm/min")
	NUMBER(stain, "0,1,0.01")
	NUMBER(stain_time, "0,600,0.1,or_greater,suffix:s")
	COLOR(stain_color, PROPERTY_HINT_NONE)

	ADD_GROUP("Heat", "");
	NUMBER(glow, "0,16,0.01,or_greater")
	COLOR(glow_color, PROPERTY_HINT_COLOR_NO_ALPHA)
	NUMBER(cooling_time, "0,600,0.1,or_greater,suffix:s")
	NUMBER(cold_viscosity, "1,1000,0.1,or_greater,exp")
	NUMBER(hardening_time, "0,600,0.1,or_greater,suffix:s")
	COLOR(crust_color, PROPERTY_HINT_COLOR_NO_ALPHA)

	ADD_GROUP("Fire", "");
	FLAG(flammable)
	FLAG(puts_out_fire)
	FLAG(sets_fire)
	NUMBER(burn_rate, "0.1,120,0.1,or_greater,suffix:mm/min")
	NUMBER(burn_spread, "0,5,0.01,or_greater,suffix:m/s")
	NUMBER(flame_height, "0,3,0.01,or_greater,suffix:m")
	NUMBER(smoke, "0,1,0.01")
	COLOR(fire_color, PROPERTY_HINT_COLOR_NO_ALPHA)
	FLAG(fire_light)

	ADD_GROUP("Bodies", "");
	FLAG(affect_bodies)
	NUMBER(buoyancy, "0,3,0.01,or_greater")
	NUMBER(drag, "0,5,0.01,or_greater")
	NUMBER(footprints, "0,1,0.01")

	ADD_GROUP("Sound", "");
	RESOURCE(pour_sound, "AudioStream")
	RESOURCE(splash_sound, "AudioStream")

	ADD_GROUP("Simulation", "");
	NUMBER(cell_size, "0.02,0.5,0.001,or_greater,suffix:m")
	BIND(max_cells)
	ADD_PROPERTY(PropertyInfo(Variant::INT, "max_cells", PROPERTY_HINT_RANGE, "256,60000,1,or_greater"), "set_max_cells", "get_max_cells");
	BIND(max_drops)
	ADD_PROPERTY(PropertyInfo(Variant::INT, "max_drops", PROPERTY_HINT_RANGE, "16,2000,1,or_greater"), "set_max_drops", "get_max_drops");
	BIND(collision_mask)
	ADD_PROPERTY(PropertyInfo(Variant::INT, "collision_mask", PROPERTY_HINT_LAYERS_3D_PHYSICS), "set_collision_mask", "get_collision_mask");

#undef BIND
#undef NUMBER
#undef COLOR
#undef FLAG
#undef RESOURCE

	ADD_SIGNAL(MethodInfo("body_entered", PropertyInfo(Variant::OBJECT, "body", PROPERTY_HINT_RESOURCE_TYPE, "Node3D")));
	ADD_SIGNAL(MethodInfo("body_exited", PropertyInfo(Variant::OBJECT, "body", PROPERTY_HINT_RESOURCE_TYPE, "Node3D")));
	ADD_SIGNAL(MethodInfo("body_splashed", PropertyInfo(Variant::OBJECT, "body", PROPERTY_HINT_RESOURCE_TYPE, "Node3D"), PropertyInfo(Variant::VECTOR3, "position"), PropertyInfo(Variant::FLOAT, "speed")));
	ADD_SIGNAL(MethodInfo("body_hit", PropertyInfo(Variant::OBJECT, "body", PROPERTY_HINT_RESOURCE_TYPE, "Node3D"), PropertyInfo(Variant::VECTOR3, "position"), PropertyInfo(Variant::FLOAT, "liters")));
	ADD_SIGNAL(MethodInfo("emptied"));
	ADD_SIGNAL(MethodInfo("dried_up"));
	ADD_SIGNAL(MethodInfo("ignited"));
	ADD_SIGNAL(MethodInfo("burned_out"));

	BIND_ENUM_CONSTANT(TYPE_CUSTOM);
	BIND_ENUM_CONSTANT(TYPE_WATER);
	BIND_ENUM_CONSTANT(TYPE_OIL);
	BIND_ENUM_CONSTANT(TYPE_FUEL);
	BIND_ENUM_CONSTANT(TYPE_BLOOD);
	BIND_ENUM_CONSTANT(TYPE_MILK);
	BIND_ENUM_CONSTANT(TYPE_PAINT);
	BIND_ENUM_CONSTANT(TYPE_HONEY);
	BIND_ENUM_CONSTANT(TYPE_MUD);
	BIND_ENUM_CONSTANT(TYPE_SLIME);
	BIND_ENUM_CONSTANT(TYPE_ACID);
	BIND_ENUM_CONSTANT(TYPE_LAVA);
	BIND_ENUM_CONSTANT(TYPE_MERCURY);

	BIND_ENUM_CONSTANT(QUALITY_LOW);
	BIND_ENUM_CONSTANT(QUALITY_MEDIUM);
	BIND_ENUM_CONSTANT(QUALITY_HIGH);
}

Liquid3D::Liquid3D() {
	look = get_type_look(TYPE_WATER);
}

Liquid3D::~Liquid3D() {
	if (box_shape.is_valid() && PhysicsServer3D::get_singleton()) {
		PhysicsServer3D::get_singleton()->free_rid(box_shape);
	}
}

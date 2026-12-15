/**************************************************************************/
/*  water_3d.cpp                                                          */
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

#include "water_3d.h"

#include "water_drain_3d.h"
#include "water_shader.h"
#include "water_textures.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "scene/3d/audio_stream_player_3d.h"
#include "scene/3d/cpu_particles_3d.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/3d/physics/area_3d.h"
#include "scene/3d/physics/character_body_3d.h"
#include "scene/3d/physics/collision_shape_3d.h"
#include "scene/3d/physics/physical_bone_3d.h"
#include "scene/3d/physics/rigid_body_3d.h"
#include "scene/3d/physics/static_body_3d.h"
#include "scene/main/scene_tree.h"
#include "scene/resources/3d/box_shape_3d.h"
#include "scene/resources/3d/primitive_meshes.h"
#include "scene/resources/material.h"
#include "scene/resources/mesh.h"
#include "scene/resources/shader.h"
#include "servers/physics_3d/physics_server_3d.h"

int Water3D::quality = -1;
Ref<Shader> Water3D::surface_shader;
Ref<Shader> Water3D::surface_medium_shader;
Ref<Shader> Water3D::surface_low_shader;
Ref<Shader> Water3D::mirror_shader;
Ref<Shader> Water3D::underwater_shader;
Ref<Shader> Water3D::underwater_low_shader;
Ref<Texture2D> Water3D::builtin_normal;
Ref<Texture2D> Water3D::builtin_foam;
Ref<Texture2D> Water3D::builtin_caustics;

// The same four waves as wave_sum() in the shader.
static const float WAVE_LENGTHS[4] = { 1.0f, 0.61f, 0.37f, 0.23f };
static const float WAVE_HEIGHTS[4] = { 0.46f, 0.28f, 0.16f, 0.10f };
static const float WAVE_TURNS[4] = { 0.0f, 0.65f, -0.90f, 1.62f };

// Below this the water counts as gone.
static constexpr float EMPTY_LEVEL = 0.0005f;

void Water3D::set_quality(int p_quality) {
	quality = CLAMP(p_quality, (int)QUALITY_LOW, (int)QUALITY_HIGH);
}

int Water3D::get_quality() {
	if (quality >= 0) {
		return quality;
	}
	return CLAMP(int(GLOBAL_GET("rendering/water/quality")), (int)QUALITY_LOW, (int)QUALITY_HIGH);
}

void Water3D::_make_shared() {
	if (surface_shader.is_valid()) {
		return;
	}
	const String common = String(WATER_SHADER_COMMON);
	const String surface_head = "shader_type spatial;\nrender_mode cull_disabled, depth_draw_always;\n";
	const String underwater_head = "shader_type spatial;\nrender_mode unshaded, cull_disabled, depth_test_disabled, depth_draw_never, fog_disabled;\n";
	const String low = "#define WATER_LOW\n";
	surface_shader.instantiate();
	surface_shader->set_code(surface_head + common + String(WATER_SURFACE_SHADER));
	// Medium and Low leave shadows off the water: among many lamps they cost the most.
	surface_medium_shader.instantiate();
	surface_medium_shader->set_code("shader_type spatial;\nrender_mode cull_disabled, depth_draw_always, shadows_disabled;\n" + common + String(WATER_SURFACE_SHADER));
	surface_low_shader.instantiate();
	surface_low_shader->set_code("shader_type spatial;\nrender_mode cull_disabled, depth_draw_always, shadows_disabled, diffuse_lambert;\n" + low + common + String(WATER_SURFACE_SHADER));
	underwater_shader.instantiate();
	underwater_shader->set_code(underwater_head + common + String(WATER_UNDERWATER_SHADER));
	underwater_low_shader.instantiate();
	underwater_low_shader->set_code(underwater_head + low + common + String(WATER_UNDERWATER_SHADER));
	builtin_normal = WaterTextures::make_normal_map();
	builtin_foam = WaterTextures::make_foam();
	builtin_caustics = WaterTextures::make_caustics();
}

void Water3D::free_shared() {
	surface_shader.unref();
	surface_medium_shader.unref();
	surface_low_shader.unref();
	mirror_shader.unref();
	underwater_shader.unref();
	underwater_low_shader.unref();
	builtin_normal.unref();
	builtin_foam.unref();
	builtin_caustics.unref();
}

/* Building. */

float Water3D::_surface_local_y() const {
	return -size.y * 0.5f + size.y * water_level;
}

void Water3D::_build_mesh() {
	mesh_dirty = false;
	const float cell = 0.14f;
	const int nx = CLAMP(int(Math::ceil(size.x / cell)), 4, 180);
	const int nz = CLAMP(int(Math::ceil(size.z / cell)), 4, 180);
	const float hx = size.x * 0.5f;
	const float hz = size.z * 0.5f;

	surface_mesh->clear_surfaces();
	{
		PackedVector3Array vertices;
		PackedVector3Array normals;
		PackedVector2Array uv2;
		PackedInt32Array indices;
		for (int z = 0; z <= nz; z++) {
			for (int x = 0; x <= nx; x++) {
				vertices.push_back(Vector3(-hx + size.x * x / nx, 0, -hz + size.z * z / nz));
				normals.push_back(Vector3(0, 1, 0));
				uv2.push_back(Vector2(0, 0));
			}
		}
		for (int z = 0; z < nz; z++) {
			for (int x = 0; x < nx; x++) {
				const int i = z * (nx + 1) + x;
				indices.push_back(i);
				indices.push_back(i + 1);
				indices.push_back(i + nx + 1);
				indices.push_back(i + 1);
				indices.push_back(i + nx + 2);
				indices.push_back(i + nx + 1);
			}
		}
		Array arrays;
		arrays.resize(Mesh::ARRAY_MAX);
		arrays[Mesh::ARRAY_VERTEX] = vertices;
		arrays[Mesh::ARRAY_NORMAL] = normals;
		arrays[Mesh::ARRAY_TEX_UV2] = uv2;
		arrays[Mesh::ARRAY_INDEX] = indices;
		surface_mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, arrays);
		surface_mesh->surface_set_material(0, surface_material);
	}

	if (draw_sides) {
		PackedVector3Array vertices;
		PackedVector3Array normals;
		PackedVector2Array uv2;
		PackedInt32Array indices;
		// Corners of each side, left to right as seen from outside.
		const Vector3 corners[4][2] = {
			{ Vector3(-hx, 0, hz), Vector3(hx, 0, hz) },
			{ Vector3(hx, 0, hz), Vector3(hx, 0, -hz) },
			{ Vector3(hx, 0, -hz), Vector3(-hx, 0, -hz) },
			{ Vector3(-hx, 0, -hz), Vector3(-hx, 0, hz) },
		};
		const Vector3 out[4] = { Vector3(0, 0, 1), Vector3(1, 0, 0), Vector3(0, 0, -1), Vector3(-1, 0, 0) };
		for (int side = 0; side < 4; side++) {
			// The same spacing as the surface, so the waves meet without gaps.
			const int steps = (side % 2 == 0) ? nx : nz;
			const int first = vertices.size();
			for (int i = 0; i <= steps; i++) {
				const Vector3 top = corners[side][0].lerp(corners[side][1], float(i) / steps);
				vertices.push_back(top);
				vertices.push_back(top + Vector3(0, -1, 0));
				normals.push_back(out[side]);
				normals.push_back(out[side]);
				uv2.push_back(Vector2(1, 1));
				uv2.push_back(Vector2(1, 0));
			}
			for (int i = 0; i < steps; i++) {
				const int top_left = first + i * 2;
				const int bottom_left = top_left + 1;
				const int top_right = top_left + 2;
				const int bottom_right = top_left + 3;
				indices.push_back(top_left);
				indices.push_back(top_right);
				indices.push_back(bottom_left);
				indices.push_back(top_right);
				indices.push_back(bottom_right);
				indices.push_back(bottom_left);
			}
		}
		Array arrays;
		arrays.resize(Mesh::ARRAY_MAX);
		arrays[Mesh::ARRAY_VERTEX] = vertices;
		arrays[Mesh::ARRAY_NORMAL] = normals;
		arrays[Mesh::ARRAY_TEX_UV2] = uv2;
		arrays[Mesh::ARRAY_INDEX] = indices;
		surface_mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, arrays);
		surface_mesh->surface_set_material(1, side_material);
	}
	shape_dirty = true;
}

void Water3D::_set_shader_parameter(const StringName &p_name, const Variant &p_value) {
	surface_material->set_shader_parameter(p_name, p_value);
	side_material->set_shader_parameter(p_name, p_value);
	underwater_material->set_shader_parameter(p_name, p_value);
}

void Water3D::_update_material() {
	material_dirty = false;
	applied_quality = get_quality();

	const bool low = applied_quality == QUALITY_LOW;
	const Ref<Shader> plain = low ? surface_low_shader : (applied_quality == QUALITY_MEDIUM ? surface_medium_shader : surface_shader);
	side_material->set_shader(plain);
	underwater_material->set_shader(low ? underwater_low_shader : underwater_shader);
	if (mirror_reflections && !low) {
		if (mirror_shader.is_null()) {
			// Asosdot's True Reflection: a second, mirrored render of the scene.
			mirror_shader.instantiate();
			mirror_shader->set_code(String("shader_type spatial;\nrender_mode cull_disabled, depth_draw_always, true_reflection;\n") + String(WATER_SHADER_COMMON) + String(WATER_SURFACE_SHADER));
		}
		surface_material->set_shader(mirror_shader);
	} else {
		surface_material->set_shader(plain);
	}

	_set_shader_parameter("wave_height", wave_height);
	_set_shader_parameter("wave_length", wave_length);
	_set_shader_parameter("wave_speed", wave_speed);
	_set_shader_parameter("wave_angle", Math::deg_to_rad(wave_direction));
	_set_shader_parameter("shallow_color", shallow_color);
	_set_shader_parameter("deep_color", deep_color);
	_set_shader_parameter("clarity", clarity);
	_set_shader_parameter("caustics_strength", applied_quality > QUALITY_LOW ? caustics_strength : 0.0f);
	_set_shader_parameter("caustics_texture", caustics_texture.is_valid() ? caustics_texture : builtin_caustics);
	_set_shader_parameter("normal_texture", normal_texture.is_valid() ? normal_texture : builtin_normal);
	_set_shader_parameter("foam_texture", foam_texture.is_valid() ? foam_texture : builtin_foam);
	_set_shader_parameter("detail_strength", detail_strength);
	_set_shader_parameter("detail_scale", detail_scale);
	_set_shader_parameter("roughness", roughness);
	_set_shader_parameter("reflection_strength", reflection_strength);
	_set_shader_parameter("refraction_strength", refraction_strength);
	_set_shader_parameter("foam_amount", foam_amount);
	_set_shader_parameter("foam_color", foam_color);
	// Medium reaches about 10 m, High about 22 m.
	const int steps[3] = { 0, 10, 20 };
	_set_shader_parameter("reflection_steps", steps[applied_quality]);
	_set_shader_parameter("reflection_stride", applied_quality == QUALITY_HIGH ? 0.12 : 0.25);
	_set_shader_parameter("reflection_growth", applied_quality == QUALITY_HIGH ? 1.2 : 1.28);
	_set_shader_parameter("water_size", Vector2(size.x, size.z));
	underwater->set_visible(underwater_view && water_level > EMPTY_LEVEL);
}

void Water3D::_update_level() {
	const float y = _surface_local_y();
	surface->set_position(Vector3(0, y, 0));
	const bool full = water_level > EMPTY_LEVEL;
	surface->set_visible(full);
	underwater->set_visible(underwater_view && full);
	const AABB bounds(Vector3(-size.x * 0.5f, -size.y * water_level - wave_height - 0.3f, -size.z * 0.5f), Vector3(size.x, size.y * water_level + wave_height * 2.0f + 0.6f, size.z));
	surface->set_custom_aabb(bounds);
	underwater->set_custom_aabb(AABB(bounds.position + Vector3(0, y, 0), bounds.size));
	_set_shader_parameter("side_depth", size.y * water_level);
	_set_shader_parameter("box_extents", size * 0.5f);
	shape_dirty = true;
}

// The touch volume follows the level. Only from the physics step: shapes may not
// change while the physics server is reporting contacts.
void Water3D::_update_shape() {
	shape_dirty = false;
	const bool full = water_level > EMPTY_LEVEL;
	const float depth = MAX(size.y * water_level, 0.001f);
	// A little above the surface: a body bobbing on it must not come and go.
	const float over = wave_height + 0.03f;
	box_shape->set_size(Vector3(size.x, depth + over, size.z));
	area_shape->set_position(Vector3(0, -size.y * 0.5f + (depth + over) * 0.5f, 0));
	area_shape->set_disabled(!full);
}

/* Drains. */

void Water3D::add_drain(WaterDrain3D *p_drain) {
	ERR_FAIL_NULL(p_drain);
	if (!drains.has(p_drain->get_instance_id())) {
		drains.push_back(p_drain->get_instance_id());
	}
	update_gizmos();
}

void Water3D::remove_drain(WaterDrain3D *p_drain) {
	ERR_FAIL_NULL(p_drain);
	drains.erase(p_drain->get_instance_id());
	update_gizmos();
}

void Water3D::_update_drains() {
	Vector<Vector4> packed;
	packed.resize(MAX_DRAINS);
	packed.fill(Vector4());
	int count = 0;
	if (is_inside_tree()) {
		const Vector3 scale = get_global_transform().basis.get_scale().abs();
		for (const ObjectID &id : drains) {
			const WaterDrain3D *drain_node = ObjectDB::get_instance<WaterDrain3D>(id);
			if (!drain_node || !drain_node->is_inside_tree() || count >= MAX_DRAINS) {
				continue;
			}
			const Vector3 local = to_local(drain_node->get_global_position()) * scale;
			packed.write[count++] = Vector4(local.x, local.z, drain_node->get_radius(), drain_node->get_strength());
		}
	}
	surface_material->set_shader_parameter("drains", packed);
	surface_material->set_shader_parameter("drain_count", count);
	side_material->set_shader_parameter("drains", packed);
	side_material->set_shader_parameter("drain_count", count);
}

int Water3D::get_flow_at(const Vector2 &p_local, Vector2 &r_direction) const {
	r_direction = Vector2();
	if (!is_inside_tree()) {
		return -1;
	}
	float best = 0.0f;
	int chosen = -1;
	float total = 0.0f;
	for (int i = 0; i < drains.size(); i++) {
		const WaterDrain3D *drain_node = ObjectDB::get_instance<WaterDrain3D>(drains[i]);
		if (!drain_node || !drain_node->is_inside_tree()) {
			continue;
		}
		const Vector3 local = to_local(drain_node->get_global_position());
		const Vector2 to = Vector2(local.x, local.z) - p_local;
		const float d = to.length();
		const float weight = drain_node->get_strength() / (d * d + 0.05f);
		if (weight <= 0.0f) {
			continue;
		}
		r_direction += to / MAX(d, 0.001f) * MIN(d / drain_node->get_radius(), 1.0f) * weight;
		total += weight;
		if (weight > best) {
			best = weight;
			chosen = i;
		}
	}
	if (total > 0.0f) {
		r_direction /= total;
	}
	return chosen;
}

float Water3D::get_drain_share(const WaterDrain3D *p_drain) const {
	ERR_FAIL_NULL_V(p_drain, 0.0f);
	if (!is_inside_tree()) {
		return 0.0f;
	}
	LocalVector<Vector3> at; // Local x, z, strength.
	int wanted = -1;
	for (const ObjectID &id : drains) {
		const WaterDrain3D *drain_node = ObjectDB::get_instance<WaterDrain3D>(id);
		if (!drain_node || !drain_node->is_inside_tree()) {
			continue;
		}
		if (drain_node == p_drain) {
			wanted = at.size();
		}
		const Vector3 local = to_local(drain_node->get_global_position());
		at.push_back(Vector3(local.x, local.z, drain_node->get_strength()));
	}
	if (wanted < 0) {
		return 0.0f;
	}
	// The part of the surface that runs into this drain.
	float share = 0.0f;
	const int samples = 32;
	for (int z = 0; z < samples; z++) {
		for (int x = 0; x < samples; x++) {
			const Vector2 p((float(x + 0.5f) / samples - 0.5f) * size.x, (float(z + 0.5f) / samples - 0.5f) * size.z);
			float total = 0.0f;
			float own = 0.0f;
			for (uint32_t i = 0; i < at.size(); i++) {
				const float weight = at[i].z / (p.distance_squared_to(Vector2(at[i].x, at[i].y)) + 0.05f);
				total += weight;
				if (int(i) == wanted) {
					own = weight;
				}
			}
			share += total > 0.0f ? own / total : 0.0f;
		}
	}
	return share / (samples * samples);
}

// Metres per second the water runs at a point (local space), towards the drains.
Vector3 Water3D::_get_drain_flow(const Vector3 &p_local) const {
	if (flow_amount <= 0.0f || drain_pull <= 0.0f) {
		return Vector3();
	}
	Vector2 direction;
	if (get_flow_at(Vector2(p_local.x, p_local.z), direction) < 0) {
		return Vector3();
	}
	const float way = flow_direction > 0 ? -1.0f : 1.0f;
	const Vector3 world = get_global_transform().basis.xform(Vector3(direction.x, 0, direction.y)).normalized();
	return world * direction.length() * flow_amount * drain_pull * way;
}

/* Asking about the water. */

float Water3D::_get_wave_height(const Vector2 &p_world) const {
	float h = 0.0f;
	const float angle = Math::deg_to_rad(wave_direction);
	for (int i = 0; i < 4; i++) {
		const float k = (float)Math::TAU / (wave_length * WAVE_LENGTHS[i]);
		const float a = angle + WAVE_TURNS[i];
		const float phase = Vector2(Math::cos(a), Math::sin(a)).dot(p_world) * k - Math::sqrt(9.81f * k) * wave_speed * time + i * 1.7f;
		h += wave_height * WAVE_HEIGHTS[i] * Math::sin(phase);
	}
	return h;
}

// What bodies float on: the waves, without the ripples. A floating body that made
// its own rings and then rode them would pull itself under.
float Water3D::_get_float_height(const Vector3 &p_global_position) const {
	return to_global(Vector3(0, _surface_local_y(), 0)).y + _get_wave_height(Vector2(p_global_position.x, p_global_position.z));
}

float Water3D::get_surface_height(const Vector3 &p_global_position) const {
	ERR_FAIL_COND_V(!is_inside_tree(), 0.0f);
	const float flat = to_global(Vector3(0, _surface_local_y(), 0)).y;
	const Vector3 local = to_local(p_global_position) * get_global_transform().basis.get_scale().abs();
	return flat + _get_wave_height(Vector2(p_global_position.x, p_global_position.z)) + ripples.get_height(Vector2(local.x, local.z));
}

bool Water3D::is_point_underwater(const Vector3 &p_global_position) const {
	if (!is_inside_tree() || water_level <= EMPTY_LEVEL) {
		return false;
	}
	const Vector3 local = to_local(p_global_position);
	if (Math::abs(local.x) > size.x * 0.5f || Math::abs(local.z) > size.z * 0.5f || local.y < -size.y * 0.5f - 0.01f) {
		return false;
	}
	return p_global_position.y < get_surface_height(p_global_position);
}

float Water3D::get_submersion(Node3D *p_body) const {
	ERR_FAIL_NULL_V(p_body, 0.0f);
	const Occupant *occupant = occupants.getptr(p_body->get_instance_id());
	return occupant ? occupant->submersion : 0.0f;
}

TypedArray<Node3D> Water3D::get_bodies_in_water() const {
	TypedArray<Node3D> result;
	for (const KeyValue<ObjectID, Occupant> &E : occupants) {
		Node3D *body = ObjectDB::get_instance<Node3D>(E.key);
		if (body) {
			result.push_back(body);
		}
	}
	return result;
}

TypedArray<Node3D> Water3D::get_areas_in_water() const {
	TypedArray<Node3D> result;
	for (const ObjectID &id : visiting_areas) {
		Node3D *node = ObjectDB::get_instance<Node3D>(id);
		if (node) {
			result.push_back(node);
		}
	}
	return result;
}

bool Water3D::is_in_water(Node3D *p_node) const {
	ERR_FAIL_NULL_V(p_node, false);
	return occupants.has(p_node->get_instance_id()) || visiting_areas.has(p_node->get_instance_id());
}

/* Touching. */

AABB Water3D::_get_body_bounds(Node3D *p_body) {
	AABB bounds;
	bool any = false;
	CollisionObject3D *object = Object::cast_to<CollisionObject3D>(p_body);
	if (object) {
		List<uint32_t> owners;
		object->get_shape_owners(&owners);
		for (const uint32_t &owner : owners) {
			const Transform3D transform = object->shape_owner_get_transform(owner);
			for (int i = 0; i < object->shape_owner_get_shape_count(owner); i++) {
				const Ref<Shape3D> shape = object->shape_owner_get_shape(owner, i);
				if (shape.is_null()) {
					continue;
				}
				const Vector<Vector3> points = shape->get_debug_mesh_lines();
				for (const Vector3 &point : points) {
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
	if (!any) {
		bounds = AABB(Vector3(-0.15, -0.15, -0.15), Vector3(0.3, 0.3, 0.3));
	}
	return bounds;
}

Vector3 Water3D::_get_body_velocity(Node3D *p_body) {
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

void Water3D::_body_entered(Node3D *p_body) {
	// Floors and walls always reach into the water; they are not news.
	if (Object::cast_to<StaticBody3D>(p_body) && !p_body->is_class("AnimatableBody3D")) {
		return;
	}
	if (!Object::cast_to<CollisionObject3D>(p_body)) {
		return; // A GridMap.
	}
	Occupant occupant;
	occupant.bounds = _get_body_bounds(p_body);
	occupant.last_position = p_body->get_global_position();
	occupant.has_last_position = true;
	occupants.insert(p_body->get_instance_id(), occupant);

	const Vector3 velocity = _get_body_velocity(p_body);
	if (-velocity.y > 1.0f) {
		const AABB world = p_body->get_global_transform().xform(occupant.bounds);
		const Vector3 at(world.get_center().x, to_global(Vector3(0, _surface_local_y(), 0)).y, world.get_center().z);
		const float width = MAX(world.size.x, world.size.z);
		_splash_at(at, -velocity.y, width);
		emit_signal(SNAME("body_splashed"), p_body, at, -velocity.y);
	}
	emit_signal(SNAME("body_entered"), p_body);
}

void Water3D::_body_exited(Node3D *p_body) {
	if (!occupants.erase(p_body->get_instance_id())) {
		return;
	}
	// A body that was asleep on water that is gone has to fall.
	RigidBody3D *rigid = Object::cast_to<RigidBody3D>(p_body);
	if (rigid && rigid->is_inside_tree()) {
		rigid->set_sleeping(false);
	}
	emit_signal(SNAME("body_exited"), p_body);
}

void Water3D::_area_entered(Area3D *p_area) {
	visiting_areas.push_back(p_area->get_instance_id());
	emit_signal(SNAME("area_entered"), p_area);
}

void Water3D::_area_exited(Area3D *p_area) {
	if (visiting_areas.erase(p_area->get_instance_id())) {
		emit_signal(SNAME("area_exited"), p_area);
	}
}

/* Splashes and ripples. */

void Water3D::add_ripple(const Vector3 &p_global_position, float p_strength, float p_radius) {
	ERR_FAIL_COND(!is_inside_tree());
	if (!ripples_enabled || water_level <= EMPTY_LEVEL) {
		return;
	}
	const Vector3 local = to_local(p_global_position) * get_global_transform().basis.get_scale().abs();
	ripples.add_impulse(Vector2(local.x, local.z), p_strength, p_radius);
}

void Water3D::_splash_at(const Vector3 &p_global, float p_speed, float p_size) {
	if (water_level <= EMPTY_LEVEL) {
		return;
	}
	const float width = CLAMP(p_size, 0.1f, 1.5f);
	add_ripple(p_global, CLAMP(p_speed * 0.012f * (0.5f + width), 0.008f, 0.075f), width * 0.55f);
	if (ripples_enabled) {
		const Vector3 local = to_local(p_global) * get_global_transform().basis.get_scale().abs();
		ripples.add_foam(Vector2(local.x, local.z), CLAMP(p_speed * 0.08f, 0.0f, 0.6f), width * 0.8f);
	}
	if (splashes_enabled) {
		CPUParticles3D *emitter = splash_emitters[next_splash_emitter];
		next_splash_emitter = (next_splash_emitter + 1) % SPLASH_EMITTERS;
		emitter->set_amount(CLAMP(int(width * p_speed * 26.0f), 8, 90));
		emitter->set_emission_sphere_radius(width * 0.35f);
		const float speed = CLAMP(p_speed * 0.45f, 0.6f, 3.5f);
		emitter->set_param_min(CPUParticles3D::PARAM_INITIAL_LINEAR_VELOCITY, speed * 0.45f);
		emitter->set_param_max(CPUParticles3D::PARAM_INITIAL_LINEAR_VELOCITY, speed);
		emitter->set_global_position(p_global);
		emitter->restart();
	}
	if (splash_sound.is_valid() && !Engine::get_singleton()->is_editor_hint()) {
		splash_player->set_stream(splash_sound);
		splash_player->set_global_position(p_global);
		splash_player->set_volume_db(Math::linear_to_db(CLAMP(p_speed * width * 0.6f, 0.1f, 1.0f)));
		splash_player->play();
	}
}

void Water3D::splash(const Vector3 &p_global_position, float p_speed, float p_size) {
	ERR_FAIL_COND(!is_inside_tree());
	_splash_at(p_global_position, p_speed, p_size);
}

/* Draining and filling. */

void Water3D::_start_flow(float p_level, float p_duration) {
	const float target = CLAMP(p_level, 0.0f, 1.0f);
	const int direction = target < water_level ? -1 : (target > water_level ? 1 : 0);
	flow_target_level = target;
	if (direction == 0) {
		flow_direction = 0;
		return;
	}
	if (p_duration <= 0.0f) {
		flow_direction = direction;
		set_water_level(target);
		flow_direction = 0;
		emit_signal(direction < 0 ? SNAME("drain_started") : SNAME("fill_started"));
		emit_signal(direction < 0 ? SNAME("drain_finished") : SNAME("fill_finished"));
		return;
	}
	flow_speed = Math::abs(target - water_level) / p_duration;
	flow_direction = direction;
	emit_signal(direction < 0 ? SNAME("drain_started") : SNAME("fill_started"));
}

void Water3D::drain(float p_duration, float p_to_level) {
	if (p_to_level >= water_level) {
		return;
	}
	_start_flow(p_to_level, p_duration < 0.0f ? drain_duration : p_duration);
}

void Water3D::fill(float p_duration, float p_to_level) {
	if (p_to_level <= water_level) {
		return;
	}
	_start_flow(p_to_level, p_duration < 0.0f ? fill_duration : p_duration);
}

void Water3D::set_level_over_time(float p_level, float p_duration) {
	_start_flow(p_level, p_duration);
}

void Water3D::stop_flow() {
	flow_direction = 0;
}

bool Water3D::is_draining() const {
	return flow_direction < 0;
}

bool Water3D::is_filling() const {
	return flow_direction > 0;
}

void Water3D::_step_level(float p_delta) {
	if (flow_direction == 0) {
		return;
	}
	const int direction = flow_direction;
	const float next = Math::move_toward(water_level, flow_target_level, flow_speed * p_delta);
	water_level = next;
	_update_level();
	emit_signal(SNAME("level_changed"), water_level);
	// A signal handler may have started something else.
	if (flow_direction != direction || water_level != next) {
		return;
	}
	if (next == flow_target_level) {
		flow_direction = 0;
		if (next <= EMPTY_LEVEL) {
			ripples.clear();
			emit_signal(SNAME("emptied"));
		}
		emit_signal(direction < 0 ? SNAME("drain_finished") : SNAME("fill_finished"));
	}
}

/* Every step. */

void Water3D::_physics_step(float p_delta) {
	_step_level(p_delta);
	if (shape_dirty) {
		_update_shape();
	}
	if (occupants.is_empty()) {
		return;
	}

	const Vector3 scale = get_global_transform().basis.get_scale().abs();
	LocalVector<ObjectID> ids;
	for (const KeyValue<ObjectID, Occupant> &E : occupants) {
		ids.push_back(E.key);
	}
	for (const ObjectID &id : ids) {
		Node3D *body = ObjectDB::get_instance<Node3D>(id);
		Occupant *occupant = occupants.getptr(id);
		if (!occupant) {
			continue;
		}
		if (!body || !body->is_inside_tree()) {
			occupants.erase(id);
			continue;
		}
		const Transform3D transform = body->get_global_transform();
		const AABB world = transform.xform(occupant->bounds);
		// Each of eight points stands for an eighth of the body.
		const float cell_height = MAX(world.size.y * 0.5f, 0.02f);
		Vector3 points[8];
		float wet[8];
		float total = 0.0f;
		for (int i = 0; i < 8; i++) {
			const Vector3 corner((i & 1) ? 0.75f : 0.25f, (i & 2) ? 0.75f : 0.25f, (i & 4) ? 0.75f : 0.25f);
			points[i] = transform.xform(occupant->bounds.position + occupant->bounds.size * corner);
			const Vector3 local = to_local(points[i]);
			wet[i] = 0.0f;
			if (Math::abs(local.x) <= size.x * 0.5f && Math::abs(local.z) <= size.z * 0.5f && local.y > -size.y * 0.5f - 0.3f && water_level > EMPTY_LEVEL) {
				wet[i] = CLAMP((_get_float_height(points[i]) - (points[i].y - cell_height * 0.5f)) / cell_height, 0.0f, 1.0f);
			}
			total += wet[i];
		}
		occupant->submersion = total / 8.0f;

		// Rings from whatever moves about at the surface.
		const Vector3 position = body->get_global_position();
		if (ripples_enabled && occupant->has_last_position && occupant->submersion > 0.0f && occupant->submersion < 0.97f) {
			occupant->ripple_wait -= p_delta;
			const Vector3 moved = (position - occupant->last_position) / MAX(p_delta, 0.001f);
			// Bobbing in place is quiet; moving along or dropping is not.
			const float speed = MAX(Vector2(moved.x, moved.z).length() - 0.25f, 0.0f) + MAX(Math::abs(moved.y) - 0.4f, 0.0f);
			if (occupant->ripple_wait <= 0.0f && speed > 0.0f) {
				occupant->ripple_wait = 0.09f;
				const Vector3 local = to_local(world.get_center()) * scale;
				ripples.add_impulse(Vector2(local.x, local.z), MIN(speed, 3.0f) * 0.006f, CLAMP(MAX(world.size.x, world.size.z) * 0.45f, 0.12f, 0.45f));
			}
		}
		occupant->last_position = position;
		occupant->has_last_position = true;

		if (!float_bodies || total <= 0.0f || Engine::get_singleton()->is_editor_hint()) {
			continue;
		}
		RigidBody3D *rigid = Object::cast_to<RigidBody3D>(body);
		PhysicalBone3D *bone = Object::cast_to<PhysicalBone3D>(body);
		if (!rigid && !bone) {
			continue; // Characters move themselves; they can ask get_submersion().
		}
		if (rigid && rigid->is_freeze_enabled()) {
			continue;
		}
		const float lift = MAX(float(body->get_meta(SNAME("water_buoyancy"), buoyancy)), 0.0f);
		if (rigid && lift < 1.0f && rigid->is_sleeping()) {
			continue; // It has sunk and come to rest.
		}
		Vector3 gravity(0, -9.8, 0);
		const RID rid = Object::cast_to<PhysicsBody3D>(body)->get_rid();
		if (PhysicsDirectBodyState3D *state = PhysicsServer3D::get_singleton()->body_get_direct_state(rid)) {
			gravity = state->get_total_gravity();
		}
		const float mass = rigid ? rigid->get_mass() : bone->get_mass();
		const Vector3 linear = _get_body_velocity(body);
		const Vector3 angular = rigid ? rigid->get_angular_velocity() : Vector3();
		const Vector3 flowing = _get_drain_flow(to_local(world.get_center()));
		Vector3 force;
		for (int i = 0; i < 8; i++) {
			if (wet[i] <= 0.0f) {
				continue;
			}
			const Vector3 offset = points[i] - position;
			const Vector3 point_velocity = linear + angular.cross(offset);
			Vector3 push = -gravity * mass * lift * wet[i] / 8.0f;
			Vector3 slowing = (flowing - point_velocity) * mass * water_drag * wet[i] / 8.0f;
			slowing.y *= 1.8f; // Settles the bobbing.
			push += slowing;
			force += push;
			if (rigid) {
				rigid->apply_force(push, offset);
			}
		}
		if (rigid) {
			rigid->set_angular_velocity(angular * MAX(0.0f, 1.0f - angular_drag * occupant->submersion * p_delta));
		} else {
			bone->apply_central_impulse(force * p_delta);
		}
	}
}

void Water3D::_process_step(float p_delta) {
	time += p_delta;
#ifdef TOOLS_ENABLED
	if (Engine::get_singleton()->is_editor_hint()) {
		quality_poll -= p_delta;
		if (quality_poll <= 0.0f) {
			quality_poll = 0.5;
			if (get_quality() != applied_quality) {
				material_dirty = true;
			}
		}
	} else
#endif
			if (get_quality() != applied_quality) {
		material_dirty = true;
	}
	if (mesh_dirty) {
		_build_mesh();
		_update_level();
	}
	if (material_dirty) {
		_update_material();
	}

	flow_amount = Math::move_toward(flow_amount, flow_direction != 0 ? 1.0f : 0.0f, p_delta * 1.4f);
	const bool emptying = flow_direction < 0 && flow_target_level < 0.01f;
	recede = Math::move_toward(recede, emptying ? CLAMP(1.0f - water_level / 0.24f, 0.0f, 1.0f) : 0.0f, p_delta * 1.5f);

	const bool new_texture = ripples.get_texture().is_null();
	if (ripples.update(p_delta) && new_texture) {
		// Only when the texture object is new: setting a texture refreshes every
		// instance that uses the material.
		surface_material->set_shader_parameter("ripple_texture", ripples.get_texture());
		surface_material->set_shader_parameter("ripples_on", true);
		side_material->set_shader_parameter("ripple_texture", ripples.get_texture());
		side_material->set_shader_parameter("ripples_on", true);
	}

	if (water_level <= EMPTY_LEVEL) {
		if (flow_player->is_playing() && flow_amount <= 0.0f) {
			flow_player->stop();
		}
		if (flow_sound.is_null() || flow_amount <= 0.0f) {
			return;
		}
	}
	_set_shader_parameter("water_time", time);
	_set_shader_parameter("surface_y", to_global(Vector3(0, _surface_local_y(), 0)).y);
	underwater_material->set_shader_parameter("to_box", get_global_transform().affine_inverse());
	surface_material->set_shader_parameter("flow", flow_amount);
	surface_material->set_shader_parameter("flow_direction", flow_direction > 0 ? -1.0f : 1.0f);
	surface_material->set_shader_parameter("recede", recede);
	side_material->set_shader_parameter("flow", flow_amount);
	_update_drains();

	if (flow_sound.is_valid() && !Engine::get_singleton()->is_editor_hint()) {
		if (flow_amount > 0.0f) {
			flow_player->set_volume_db(Math::linear_to_db(MAX(flow_amount, 0.01f)));
			flow_player->set_position(Vector3(0, _surface_local_y(), 0));
			if (!flow_player->is_playing()) {
				flow_player->set_stream(flow_sound);
				flow_player->play();
			}
		} else if (flow_player->is_playing()) {
			flow_player->stop();
		}
	}
}

void Water3D::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE: {
			_make_shared();
			surface_material->set_shader(surface_shader);
			side_material->set_shader(surface_shader);
			underwater_material->set_shader(underwater_shader);
			material_dirty = true;
			mesh_dirty = true;
			ripples.configure(Vector2(size.x, size.z));
			add_to_group(SNAME("_water3d"));
			set_process_internal(true);
			set_physics_process_internal(true);
		} break;
		case NOTIFICATION_READY: {
			_build_mesh();
			_update_material();
			_update_level();
			_update_shape();
			_process_step(0.0f);
		} break;
		case NOTIFICATION_EXIT_TREE: {
			occupants.clear();
			visiting_areas.clear();
		} break;
		case NOTIFICATION_INTERNAL_PROCESS: {
			_process_step(get_process_delta_time());
		} break;
		case NOTIFICATION_INTERNAL_PHYSICS_PROCESS: {
			_physics_step(get_physics_process_delta_time());
		} break;
	}
}

/* Properties. */

void Water3D::set_size(const Vector3 &p_size) {
	size = p_size.maxf(0.05f);
	mesh_dirty = true;
	material_dirty = true;
	ripples.configure(Vector2(size.x, size.z));
	update_gizmos();
}

Vector3 Water3D::get_size() const {
	return size;
}

void Water3D::set_water_level(float p_level) {
	const float level = CLAMP(p_level, 0.0f, 1.0f);
	if (level == water_level) {
		return;
	}
	water_level = level;
	// Setting the level by hand ends any draining or filling.
	flow_direction = 0;
	if (is_inside_tree()) {
		_update_level();
		if (level <= EMPTY_LEVEL) {
			ripples.clear();
		}
		emit_signal(SNAME("level_changed"), water_level);
	}
	update_gizmos();
}

float Water3D::get_water_level() const {
	return water_level;
}

void Water3D::set_draw_sides(bool p_enabled) {
	draw_sides = p_enabled;
	mesh_dirty = true;
}

bool Water3D::is_drawing_sides() const {
	return draw_sides;
}

#define WATER_LOOK_PROPERTY(m_type, m_name, m_setter, m_getter, m_value) \
	void Water3D::m_setter(m_type p_value) { \
		m_name = m_value; \
		material_dirty = true; \
	} \
	m_type Water3D::m_getter() const { \
		return m_name; \
	}

void Water3D::set_shallow_color(const Color &p_color) {
	shallow_color = p_color;
	material_dirty = true;
}

Color Water3D::get_shallow_color() const {
	return shallow_color;
}

void Water3D::set_deep_color(const Color &p_color) {
	deep_color = p_color;
	material_dirty = true;
}

Color Water3D::get_deep_color() const {
	return deep_color;
}

void Water3D::set_foam_color(const Color &p_color) {
	foam_color = p_color;
	material_dirty = true;
}

Color Water3D::get_foam_color() const {
	return foam_color;
}

WATER_LOOK_PROPERTY(float, clarity, set_clarity, get_clarity, MAX(p_value, 0.05f))
WATER_LOOK_PROPERTY(float, roughness, set_roughness, get_roughness, CLAMP(p_value, 0.0f, 1.0f))
WATER_LOOK_PROPERTY(float, reflection_strength, set_reflection_strength, get_reflection_strength, MAX(p_value, 0.0f))
WATER_LOOK_PROPERTY(float, refraction_strength, set_refraction_strength, get_refraction_strength, MAX(p_value, 0.0f))
WATER_LOOK_PROPERTY(float, caustics_strength, set_caustics_strength, get_caustics_strength, MAX(p_value, 0.0f))
WATER_LOOK_PROPERTY(float, foam_amount, set_foam_amount, get_foam_amount, CLAMP(p_value, 0.0f, 1.0f))
WATER_LOOK_PROPERTY(float, wave_height, set_wave_height, get_wave_height, MAX(p_value, 0.0f))
WATER_LOOK_PROPERTY(float, wave_length, set_wave_length, get_wave_length, MAX(p_value, 0.05f))
WATER_LOOK_PROPERTY(float, wave_speed, set_wave_speed, get_wave_speed, p_value)
WATER_LOOK_PROPERTY(float, wave_direction, set_wave_direction, get_wave_direction, p_value)
WATER_LOOK_PROPERTY(float, detail_strength, set_detail_strength, get_detail_strength, MAX(p_value, 0.0f))
WATER_LOOK_PROPERTY(float, detail_scale, set_detail_scale, get_detail_scale, MAX(p_value, 0.05f))

#undef WATER_LOOK_PROPERTY

void Water3D::set_mirror_reflections(bool p_enabled) {
	mirror_reflections = p_enabled;
	material_dirty = true;
}

bool Water3D::has_mirror_reflections() const {
	return mirror_reflections;
}

void Water3D::set_normal_texture(const Ref<Texture2D> &p_texture) {
	normal_texture = p_texture;
	material_dirty = true;
}

Ref<Texture2D> Water3D::get_normal_texture() const {
	return normal_texture;
}

void Water3D::set_foam_texture(const Ref<Texture2D> &p_texture) {
	foam_texture = p_texture;
	material_dirty = true;
}

Ref<Texture2D> Water3D::get_foam_texture() const {
	return foam_texture;
}

void Water3D::set_caustics_texture(const Ref<Texture2D> &p_texture) {
	caustics_texture = p_texture;
	material_dirty = true;
}

Ref<Texture2D> Water3D::get_caustics_texture() const {
	return caustics_texture;
}

void Water3D::set_underwater_view(bool p_enabled) {
	underwater_view = p_enabled;
	material_dirty = true;
}

bool Water3D::has_underwater_view() const {
	return underwater_view;
}

void Water3D::set_collision_mask(uint32_t p_mask) {
	collision_mask = p_mask;
	area->set_collision_mask(p_mask);
}

uint32_t Water3D::get_collision_mask() const {
	return collision_mask;
}

void Water3D::set_float_bodies(bool p_enabled) {
	float_bodies = p_enabled;
}

bool Water3D::is_floating_bodies() const {
	return float_bodies;
}

void Water3D::set_buoyancy(float p_buoyancy) {
	buoyancy = MAX(p_buoyancy, 0.0f);
}

float Water3D::get_buoyancy() const {
	return buoyancy;
}

void Water3D::set_water_drag(float p_drag) {
	water_drag = MAX(p_drag, 0.0f);
}

float Water3D::get_water_drag() const {
	return water_drag;
}

void Water3D::set_angular_drag(float p_drag) {
	angular_drag = MAX(p_drag, 0.0f);
}

float Water3D::get_angular_drag() const {
	return angular_drag;
}

void Water3D::set_ripples_enabled(bool p_enabled) {
	ripples_enabled = p_enabled;
	if (!p_enabled) {
		ripples.clear();
	}
}

bool Water3D::are_ripples_enabled() const {
	return ripples_enabled;
}

void Water3D::set_splashes_enabled(bool p_enabled) {
	splashes_enabled = p_enabled;
}

bool Water3D::are_splashes_enabled() const {
	return splashes_enabled;
}

void Water3D::set_splash_sound(const Ref<AudioStream> &p_stream) {
	splash_sound = p_stream;
}

Ref<AudioStream> Water3D::get_splash_sound() const {
	return splash_sound;
}

void Water3D::set_drain_duration(float p_seconds) {
	drain_duration = MAX(p_seconds, 0.0f);
}

float Water3D::get_drain_duration() const {
	return drain_duration;
}

void Water3D::set_fill_duration(float p_seconds) {
	fill_duration = MAX(p_seconds, 0.0f);
}

float Water3D::get_fill_duration() const {
	return fill_duration;
}

void Water3D::set_drain_pull(float p_pull) {
	drain_pull = MAX(p_pull, 0.0f);
}

float Water3D::get_drain_pull() const {
	return drain_pull;
}

void Water3D::set_flow_sound(const Ref<AudioStream> &p_stream) {
	flow_sound = p_stream;
}

Ref<AudioStream> Water3D::get_flow_sound() const {
	return flow_sound;
}

PackedStringArray Water3D::get_configuration_warnings() const {
	PackedStringArray warnings = Node3D::get_configuration_warnings();
	if (is_inside_tree()) {
		const Basis basis = get_global_transform().basis;
		if (basis.get_column(1).normalized().y < 0.99f) {
			warnings.push_back(RTR("Water3D is tilted. Water lies level: rotate it around Y only."));
		}
	}
	return warnings;
}

void Water3D::_bind_methods() {
	ClassDB::bind_static_method("Water3D", D_METHOD("set_quality", "quality"), &Water3D::set_quality);
	ClassDB::bind_static_method("Water3D", D_METHOD("get_quality"), &Water3D::get_quality);

	ClassDB::bind_method(D_METHOD("set_size", "size"), &Water3D::set_size);
	ClassDB::bind_method(D_METHOD("get_size"), &Water3D::get_size);
	ClassDB::bind_method(D_METHOD("set_water_level", "level"), &Water3D::set_water_level);
	ClassDB::bind_method(D_METHOD("get_water_level"), &Water3D::get_water_level);
	ClassDB::bind_method(D_METHOD("set_draw_sides", "enabled"), &Water3D::set_draw_sides);
	ClassDB::bind_method(D_METHOD("is_drawing_sides"), &Water3D::is_drawing_sides);

#define WATER_BIND(m_setter, m_getter, m_argument) \
	ClassDB::bind_method(D_METHOD(#m_setter, m_argument), &Water3D::m_setter); \
	ClassDB::bind_method(D_METHOD(#m_getter), &Water3D::m_getter);

	WATER_BIND(set_shallow_color, get_shallow_color, "color")
	WATER_BIND(set_deep_color, get_deep_color, "color")
	WATER_BIND(set_clarity, get_clarity, "metres")
	WATER_BIND(set_roughness, get_roughness, "roughness")
	WATER_BIND(set_reflection_strength, get_reflection_strength, "strength")
	WATER_BIND(set_mirror_reflections, has_mirror_reflections, "enabled")
	WATER_BIND(set_refraction_strength, get_refraction_strength, "strength")
	WATER_BIND(set_caustics_strength, get_caustics_strength, "strength")
	WATER_BIND(set_foam_amount, get_foam_amount, "amount")
	WATER_BIND(set_foam_color, get_foam_color, "color")
	WATER_BIND(set_wave_height, get_wave_height, "height")
	WATER_BIND(set_wave_length, get_wave_length, "length")
	WATER_BIND(set_wave_speed, get_wave_speed, "speed")
	WATER_BIND(set_wave_direction, get_wave_direction, "degrees")
	WATER_BIND(set_detail_strength, get_detail_strength, "strength")
	WATER_BIND(set_detail_scale, get_detail_scale, "metres")
	WATER_BIND(set_normal_texture, get_normal_texture, "texture")
	WATER_BIND(set_foam_texture, get_foam_texture, "texture")
	WATER_BIND(set_caustics_texture, get_caustics_texture, "texture")
	WATER_BIND(set_underwater_view, has_underwater_view, "enabled")
	WATER_BIND(set_collision_mask, get_collision_mask, "mask")
	WATER_BIND(set_float_bodies, is_floating_bodies, "enabled")
	WATER_BIND(set_buoyancy, get_buoyancy, "buoyancy")
	WATER_BIND(set_water_drag, get_water_drag, "drag")
	WATER_BIND(set_angular_drag, get_angular_drag, "drag")
	WATER_BIND(set_ripples_enabled, are_ripples_enabled, "enabled")
	WATER_BIND(set_splashes_enabled, are_splashes_enabled, "enabled")
	WATER_BIND(set_splash_sound, get_splash_sound, "stream")
	WATER_BIND(set_drain_duration, get_drain_duration, "seconds")
	WATER_BIND(set_fill_duration, get_fill_duration, "seconds")
	WATER_BIND(set_drain_pull, get_drain_pull, "pull")
	WATER_BIND(set_flow_sound, get_flow_sound, "stream")

#undef WATER_BIND

	ClassDB::bind_method(D_METHOD("drain", "duration", "to_level"), &Water3D::drain, DEFVAL(-1.0), DEFVAL(0.0));
	ClassDB::bind_method(D_METHOD("fill", "duration", "to_level"), &Water3D::fill, DEFVAL(-1.0), DEFVAL(1.0));
	ClassDB::bind_method(D_METHOD("set_level_over_time", "level", "duration"), &Water3D::set_level_over_time);
	ClassDB::bind_method(D_METHOD("stop_flow"), &Water3D::stop_flow);
	ClassDB::bind_method(D_METHOD("is_draining"), &Water3D::is_draining);
	ClassDB::bind_method(D_METHOD("is_filling"), &Water3D::is_filling);
	ClassDB::bind_method(D_METHOD("get_surface_height", "global_position"), &Water3D::get_surface_height);
	ClassDB::bind_method(D_METHOD("is_point_underwater", "global_position"), &Water3D::is_point_underwater);
	ClassDB::bind_method(D_METHOD("get_submersion", "body"), &Water3D::get_submersion);
	ClassDB::bind_method(D_METHOD("get_bodies_in_water"), &Water3D::get_bodies_in_water);
	ClassDB::bind_method(D_METHOD("get_areas_in_water"), &Water3D::get_areas_in_water);
	ClassDB::bind_method(D_METHOD("is_in_water", "node"), &Water3D::is_in_water);
	ClassDB::bind_method(D_METHOD("add_ripple", "global_position", "strength", "radius"), &Water3D::add_ripple, DEFVAL(0.04), DEFVAL(0.25));
	ClassDB::bind_method(D_METHOD("splash", "global_position", "speed", "size"), &Water3D::splash, DEFVAL(3.0), DEFVAL(0.3));

	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "size", PROPERTY_HINT_RANGE, "0.1,100,0.01,or_greater,suffix:m"), "set_size", "get_size");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "water_level", PROPERTY_HINT_RANGE, "0,1,0.001"), "set_water_level", "get_water_level");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "draw_sides"), "set_draw_sides", "is_drawing_sides");

#define WATER_ADD(m_type, m_name, m_setter, m_getter) \
	ADD_PROPERTY(PropertyInfo(Variant::m_type, m_name), #m_setter, #m_getter);
#define WATER_ADD_RANGE(m_name, m_range, m_setter, m_getter) \
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, m_name, PROPERTY_HINT_RANGE, m_range), #m_setter, #m_getter);
#define WATER_ADD_RESOURCE(m_name, m_class, m_setter, m_getter) \
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, m_name, PROPERTY_HINT_RESOURCE_TYPE, m_class), #m_setter, #m_getter);

	ADD_GROUP("Look", "");
	WATER_ADD(COLOR, "shallow_color", set_shallow_color, get_shallow_color)
	WATER_ADD(COLOR, "deep_color", set_deep_color, get_deep_color)
	WATER_ADD_RANGE("clarity", "0.1,30,0.05,or_greater,suffix:m", set_clarity, get_clarity)
	WATER_ADD_RANGE("roughness", "0,1,0.005", set_roughness, get_roughness)
	WATER_ADD_RANGE("reflection_strength", "0,2,0.01,or_greater", set_reflection_strength, get_reflection_strength)
	WATER_ADD(BOOL, "mirror_reflections", set_mirror_reflections, has_mirror_reflections)
	WATER_ADD_RANGE("refraction_strength", "0,2,0.01,or_greater", set_refraction_strength, get_refraction_strength)
	WATER_ADD_RANGE("caustics_strength", "0,3,0.01,or_greater", set_caustics_strength, get_caustics_strength)
	WATER_ADD_RANGE("foam_amount", "0,1,0.01", set_foam_amount, get_foam_amount)
	WATER_ADD(COLOR, "foam_color", set_foam_color, get_foam_color)
	WATER_ADD(BOOL, "underwater_view", set_underwater_view, has_underwater_view)

	ADD_GROUP("Waves", "");
	WATER_ADD_RANGE("wave_height", "0,1,0.001,or_greater,suffix:m", set_wave_height, get_wave_height)
	WATER_ADD_RANGE("wave_length", "0.1,30,0.01,or_greater,suffix:m", set_wave_length, get_wave_length)
	WATER_ADD_RANGE("wave_speed", "0,4,0.01,or_greater", set_wave_speed, get_wave_speed)
	WATER_ADD_RANGE("wave_direction", "-180,180,0.1,suffix:°", set_wave_direction, get_wave_direction)
	WATER_ADD_RANGE("detail_strength", "0,2,0.01,or_greater", set_detail_strength, get_detail_strength)
	WATER_ADD_RANGE("detail_scale", "0.1,10,0.01,or_greater,suffix:m", set_detail_scale, get_detail_scale)

	ADD_GROUP("Textures", "");
	WATER_ADD_RESOURCE("normal_texture", "Texture2D", set_normal_texture, get_normal_texture)
	WATER_ADD_RESOURCE("foam_texture", "Texture2D", set_foam_texture, get_foam_texture)
	WATER_ADD_RESOURCE("caustics_texture", "Texture2D", set_caustics_texture, get_caustics_texture)

	ADD_GROUP("Touch and Physics", "");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "collision_mask", PROPERTY_HINT_LAYERS_3D_PHYSICS), "set_collision_mask", "get_collision_mask");
	WATER_ADD(BOOL, "float_bodies", set_float_bodies, is_floating_bodies)
	WATER_ADD_RANGE("buoyancy", "0,4,0.01,or_greater", set_buoyancy, get_buoyancy)
	WATER_ADD_RANGE("water_drag", "0,10,0.01,or_greater", set_water_drag, get_water_drag)
	WATER_ADD_RANGE("angular_drag", "0,10,0.01,or_greater", set_angular_drag, get_angular_drag)
	WATER_ADD(BOOL, "ripples_enabled", set_ripples_enabled, are_ripples_enabled)
	WATER_ADD(BOOL, "splashes_enabled", set_splashes_enabled, are_splashes_enabled)
	WATER_ADD_RESOURCE("splash_sound", "AudioStream", set_splash_sound, get_splash_sound)

	ADD_GROUP("Drain and Fill", "");
	WATER_ADD_RANGE("drain_duration", "0,60,0.1,or_greater,suffix:s", set_drain_duration, get_drain_duration)
	WATER_ADD_RANGE("fill_duration", "0,60,0.1,or_greater,suffix:s", set_fill_duration, get_fill_duration)
	WATER_ADD_RANGE("drain_pull", "0,5,0.01,or_greater", set_drain_pull, get_drain_pull)
	WATER_ADD_RESOURCE("flow_sound", "AudioStream", set_flow_sound, get_flow_sound)

#undef WATER_ADD
#undef WATER_ADD_RANGE
#undef WATER_ADD_RESOURCE

	ADD_SIGNAL(MethodInfo("body_entered", PropertyInfo(Variant::OBJECT, "body", PROPERTY_HINT_RESOURCE_TYPE, "Node3D")));
	ADD_SIGNAL(MethodInfo("body_exited", PropertyInfo(Variant::OBJECT, "body", PROPERTY_HINT_RESOURCE_TYPE, "Node3D")));
	ADD_SIGNAL(MethodInfo("body_splashed", PropertyInfo(Variant::OBJECT, "body", PROPERTY_HINT_RESOURCE_TYPE, "Node3D"), PropertyInfo(Variant::VECTOR3, "position"), PropertyInfo(Variant::FLOAT, "speed")));
	ADD_SIGNAL(MethodInfo("area_entered", PropertyInfo(Variant::OBJECT, "area", PROPERTY_HINT_RESOURCE_TYPE, "Area3D")));
	ADD_SIGNAL(MethodInfo("area_exited", PropertyInfo(Variant::OBJECT, "area", PROPERTY_HINT_RESOURCE_TYPE, "Area3D")));
	ADD_SIGNAL(MethodInfo("drain_started"));
	ADD_SIGNAL(MethodInfo("drain_finished"));
	ADD_SIGNAL(MethodInfo("fill_started"));
	ADD_SIGNAL(MethodInfo("fill_finished"));
	ADD_SIGNAL(MethodInfo("level_changed", PropertyInfo(Variant::FLOAT, "level")));
	ADD_SIGNAL(MethodInfo("emptied"));

	BIND_ENUM_CONSTANT(QUALITY_LOW);
	BIND_ENUM_CONSTANT(QUALITY_MEDIUM);
	BIND_ENUM_CONSTANT(QUALITY_HIGH);
}

Water3D::Water3D() {
	surface_material.instantiate();
	side_material.instantiate();
	underwater_material.instantiate();
	// Before every other transparent thing, so that they draw on top of the fog.
	underwater_material->set_render_priority(Material::RENDER_PRIORITY_MIN);
	// The water replaces what is behind it with its own picture of the opaque
	// scene, so it goes first: smoke, rain and glass in front of it stay.
	surface_material->set_render_priority(-1);
	side_material->set_render_priority(-1);
	surface_mesh.instantiate();

	surface = memnew(MeshInstance3D);
	surface->set_mesh(surface_mesh);
	surface->set_cast_shadows_setting(GeometryInstance3D::SHADOW_CASTING_SETTING_OFF);
	surface->set_gi_mode(GeometryInstance3D::GI_MODE_DISABLED);
	add_child(surface, false, INTERNAL_MODE_FRONT);

	Ref<QuadMesh> quad;
	quad.instantiate();
	quad->set_size(Vector2(2, 2));
	underwater = memnew(MeshInstance3D);
	underwater->set_mesh(quad);
	underwater->set_material_override(underwater_material);
	underwater->set_cast_shadows_setting(GeometryInstance3D::SHADOW_CASTING_SETTING_OFF);
	underwater->set_gi_mode(GeometryInstance3D::GI_MODE_DISABLED);
	underwater->set_ignore_occlusion_culling(true);
	add_child(underwater, false, INTERNAL_MODE_FRONT);

	box_shape.instantiate();
	area = memnew(Area3D);
	// The water sees things; nothing needs to see the water (no ray hits it).
	area->set_collision_layer(0);
	area->set_collision_mask(collision_mask);
	area_shape = memnew(CollisionShape3D);
	area_shape->set_shape(box_shape);
	area->add_child(area_shape);
	add_child(area, false, INTERNAL_MODE_FRONT);
	area->connect("body_entered", callable_mp(this, &Water3D::_body_entered));
	area->connect("body_exited", callable_mp(this, &Water3D::_body_exited));
	area->connect("area_entered", callable_mp(this, &Water3D::_area_entered));
	area->connect("area_exited", callable_mp(this, &Water3D::_area_exited));

	Ref<SphereMesh> drop;
	drop.instantiate();
	drop->set_radius(0.011);
	drop->set_height(0.03);
	drop->set_radial_segments(6);
	drop->set_rings(3);
	Ref<StandardMaterial3D> drop_material;
	drop_material.instantiate();
	drop_material->set_transparency(BaseMaterial3D::TRANSPARENCY_ALPHA);
	drop_material->set_albedo(Color(0.75, 0.85, 0.87, 0.6));
	drop_material->set_roughness(0.1);
	drop->set_material(drop_material);
	for (int i = 0; i < SPLASH_EMITTERS; i++) {
		CPUParticles3D *emitter = memnew(CPUParticles3D);
		emitter->set_as_top_level(true);
		emitter->set_emitting(false);
		emitter->set_one_shot(true);
		emitter->set_amount(24);
		emitter->set_lifetime(0.8);
		emitter->set_explosiveness_ratio(0.92);
		emitter->set_emission_shape(CPUParticles3D::EMISSION_SHAPE_SPHERE);
		emitter->set_direction(Vector3(0, 1, 0));
		emitter->set_spread(38.0);
		emitter->set_gravity(Vector3(0, -9.8, 0));
		emitter->set_param_min(CPUParticles3D::PARAM_SCALE, 0.5);
		emitter->set_param_max(CPUParticles3D::PARAM_SCALE, 1.3);
		emitter->set_mesh(drop);
		emitter->set_cast_shadows_setting(GeometryInstance3D::SHADOW_CASTING_SETTING_OFF);
		add_child(emitter, false, INTERNAL_MODE_BACK);
		splash_emitters[i] = emitter;
	}

	splash_player = memnew(AudioStreamPlayer3D);
	splash_player->set_as_top_level(true);
	add_child(splash_player, false, INTERNAL_MODE_BACK);
	flow_player = memnew(AudioStreamPlayer3D);
	add_child(flow_player, false, INTERNAL_MODE_BACK);
}

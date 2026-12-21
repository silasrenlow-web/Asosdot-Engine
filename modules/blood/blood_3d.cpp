/**************************************************************************/
/*  blood_3d.cpp                                                          */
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

#include "blood_3d.h"

#include "blood_layer_3d.h"
#include "blood_textures.h"

#include "core/config/engine.h"
#include "core/math/random_pcg.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "scene/3d/physics/collision_object_3d.h"
#include "scene/main/scene_tree.h"
#include "servers/rendering/rendering_server.h"

static RandomPCG &_random() {
	static RandomPCG random(0xb100d);
	return random;
}

void Blood3D::_settings_changed() {
	settings.unref();
	update_gizmos();
}

Ref<BloodSettings> Blood3D::_get_settings() {
	if (settings.is_valid()) {
		return settings;
	}
	settings.instantiate();
	settings->emitter = get_instance_id();
	settings->gravity = gravity;
	settings->drag = drag;
	settings->lifetime = lifetime;
	settings->streak = streak;
	settings->collision_mask = collision_mask;
	for (const RID &rid : excluded) {
		settings->excluded.insert(rid);
	}
	settings->drop_color = drop_color;
	settings->drop_roughness = drop_roughness;
	settings->drop_size = drop_size;
	for (int i = 0; i < stain_textures.size(); i++) {
		const Ref<Texture2D> texture = stain_textures[i];
		if (texture.is_valid()) {
			settings->textures.push_back(texture);
		}
	}
	settings->stain_color = stain_color;
	settings->stain_size = stain_size;
	settings->stain_size_randomness = stain_size_randomness;
	settings->stain_chance = stain_chance;
	settings->stain_wetness = stain_wetness;
	settings->stain_bump = stain_bump;
	settings->stain_depth = stain_depth;
	settings->pool_distance = stain_pool_distance;
	settings->stain_lifetime = stain_lifetime;
	settings->fade_time = MAX(stain_fade_time, 0.01f);
	settings->max_stains = max_stains;
	settings->cull_mask = stain_cull_mask;
	// Mobile draws at most 8 decals on a mesh and Compatibility none, so there
	// the stains are flat pieces laid on the surface.
	settings->use_decals = stain_mode == STAIN_DECAL || (stain_mode == STAIN_AUTO && RenderingServer::get_singleton()->get_current_rendering_method() == "forward_plus");
	return settings;
}

// Drops leave from inside whatever is bleeding, so they ignore it.
void Blood3D::_collect_excluded() {
	Vector<RID> found;
	if (ignore_parent_bodies) {
		for (Node *node = get_parent(); node; node = node->get_parent()) {
			if (const CollisionObject3D *body = Object::cast_to<CollisionObject3D>(node)) {
				found.push_back(body->get_rid());
			}
		}
	}
	if (found != excluded) {
		excluded = found;
		settings.unref();
	}
}

void Blood3D::_update_processing() {
	const bool preview = preview_in_editor || !Engine::get_singleton()->is_editor_hint();
	set_physics_process_internal(is_inside_tree() && (burst_running || (emitting && !one_shot && preview)));
}

BloodLayer3D *Blood3D::_find_layer(bool p_create) const {
	return BloodLayer3D::find(this, p_create);
}

void Blood3D::_emit(BloodLayer3D *p_layer, int p_count, float p_speed_scale) {
	const Ref<BloodSettings> current = _get_settings();
	const Transform3D transform = get_global_transform();
	const Basis basis = transform.basis.orthonormalized();
	const Vector3 forward = basis.xform(get_emission_direction()).normalized();
	const Vector3 side = Math::abs(forward.y) < 0.99f ? forward.cross(Vector3(0, 1, 0)).normalized() : forward.cross(Vector3(1, 0, 0)).normalized();
	const Vector3 up = side.cross(forward);
	const float cos_spread = Math::cos(Math::deg_to_rad(spread));
	for (int i = 0; i < p_count; i++) {
		// Evenly over the cone, then drawn towards its middle.
		const float c = Math::lerp(1.0f, cos_spread, float(_random().randf()));
		const float s = Math::sqrt(MAX(0.0f, 1.0f - c * c));
		const float around = float(_random().randf() * Math::TAU);
		const Vector3 way = forward * c + (side * Math::cos(around) + up * Math::sin(around)) * s;
		const float velocity = speed * p_speed_scale * (1.0f - speed_randomness * float(_random().randf()));
		// Mostly small drops with a few fat ones.
		const float r = float(_random().randf());
		const float size = drop_size * MAX(0.15f, 1.0f + size_randomness * (r * r * 2.2f - 0.8f));
		const Vector3 jitter = Vector3(float(_random().random(-1.0, 1.0)), float(_random().random(-1.0, 1.0)), float(_random().random(-1.0, 1.0))) * emission_radius;
		p_layer->add_drop(current, transform.origin + jitter, way * velocity, size);
	}
}

void Blood3D::_step(double p_delta) {
	BloodLayer3D *layer = _find_layer(true);
	if (!layer) {
		return;
	}
	const float delta = float(p_delta);
	if (burst_running) {
		int count = burst_left;
		if (burst_time > 0.0f) {
			burst_carry += amount * delta / burst_time;
			count = MIN(burst_left, int(burst_carry));
			burst_carry -= count;
		}
		// The pressure drops as the squirt ends.
		const float left = amount > 0 ? float(burst_left) / amount : 0.0f;
		_emit(layer, count, Math::lerp(0.65f, 1.0f, left));
		burst_left -= count;
		if (burst_left <= 0) {
			burst_running = false;
			emit_signal(SNAME("squirt_finished"));
			if (one_shot && emitting) {
				emitting = false;
				notify_property_list_changed();
			}
		}
	} else if (emitting && !one_shot) {
		float pressure = 1.0f;
		if (pulse_rate > 0.0f) {
			// A heartbeat: a hard push, then nearly nothing.
			pulse_time = Math::fmod(pulse_time + p_delta * pulse_rate, 1.0);
			const float beat = MAX(0.0f, Math::sin(float(pulse_time * Math::PI * 2.0)));
			pressure = 0.08f + beat * beat * 1.6f;
		}
		emit_carry += rate * pressure * delta;
		const int count = int(emit_carry);
		emit_carry -= count;
		if (count > 0) {
			_emit(layer, count, pulse_rate > 0.0f ? Math::lerp(0.4f, 1.0f, MIN(pressure, 1.0f)) : 1.0f);
		}
	}
	_update_processing();
}

void Blood3D::squirt() {
	_collect_excluded();
	settings.unref();
	burst_left = amount;
	// At least one drop leaves in the first step, however long the burst is.
	burst_carry = 1.0f;
	burst_running = amount > 0;
	_update_processing();
	// Send the first drops now, so a squirt still happens if this node is freed
	// in the same frame.
	if (burst_running && is_inside_tree() && _find_layer(true)) {
		_step(1.0 / Engine::get_singleton()->get_physics_ticks_per_second());
	}
}

void Blood3D::restart() {
	clear_stains();
	pulse_time = 0.0;
	emit_carry = 0.0f;
	squirt();
}

void Blood3D::set_emitting(bool p_emitting) {
	if (emitting == p_emitting) {
		return;
	}
	emitting = p_emitting;
	pulse_time = 0.0;
	emit_carry = 0.0f;
	if (!emitting) {
		burst_running = false;
	} else if (is_inside_tree()) {
		_collect_excluded();
		settings.unref();
		if (one_shot && (preview_in_editor || !Engine::get_singleton()->is_editor_hint())) {
			squirt();
		}
	}
	_update_processing();
}

bool Blood3D::is_emitting() const {
	return emitting;
}

Dictionary Blood3D::add_stain(const Vector3 &p_position, const Vector3 &p_normal, float p_size, const Ref<Texture2D> &p_texture) {
	BloodLayer3D *layer = _find_layer(true);
	ERR_FAIL_NULL_V_MSG(layer, Dictionary(), "Blood3D.add_stain() needs the scene to be ready. Call it deferred from _ready().");
	_collect_excluded();
	return layer->add_stain(_get_settings(), p_position, p_normal, p_size, p_texture, Vector3(), nullptr);
}

void Blood3D::clear_stains() {
	burst_running = false;
	if (BloodLayer3D *layer = _find_layer(false)) {
		layer->clear(get_instance_id());
	}
	_update_processing();
}

void Blood3D::clear_all_stains() {
	SceneTree *tree = SceneTree::get_singleton();
	ERR_FAIL_NULL(tree);
	for (Node *node : tree->get_nodes_in_group(SNAME("_blood_layers"))) {
		if (BloodLayer3D *layer = Object::cast_to<BloodLayer3D>(node)) {
			layer->clear_all();
		}
	}
}

int Blood3D::get_stain_count() const {
	const BloodLayer3D *layer = _find_layer(false);
	return layer ? layer->get_stain_count(get_instance_id()) : 0;
}

int Blood3D::get_drop_count() const {
	const BloodLayer3D *layer = _find_layer(false);
	return layer ? layer->get_drop_count(get_instance_id()) : 0;
}

TypedArray<Dictionary> Blood3D::get_stains() const {
	const BloodLayer3D *layer = _find_layer(false);
	return layer ? layer->get_stains(get_instance_id()) : TypedArray<Dictionary>();
}

Vector3 Blood3D::get_emission_direction() const {
	return direction.is_zero_approx() ? Vector3(0, 0, -1) : direction.normalized();
}

void Blood3D::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_READY: {
			_collect_excluded();
			// Made now so that the first impact does not hitch.
			for (int i = 0; i < stain_textures.size(); i++) {
				blood_get_maps(stain_textures[i], stain_wetness, stain_bump);
			}
			if (emitting && one_shot && !Engine::get_singleton()->is_editor_hint()) {
				squirt();
			}
			_update_processing();
		} break;
		case NOTIFICATION_ENTER_TREE: {
			_collect_excluded();
			_update_processing();
		} break;
		case NOTIFICATION_EXIT_TREE: {
			set_physics_process_internal(false);
		} break;
		case NOTIFICATION_INTERNAL_PHYSICS_PROCESS: {
			_step(get_physics_process_delta_time());
		} break;
	}
}

PackedStringArray Blood3D::get_configuration_warnings() const {
	PackedStringArray warnings = Node3D::get_configuration_warnings();
	bool any = false;
	for (int i = 0; i < stain_textures.size(); i++) {
		any = any || Ref<Texture2D>(stain_textures[i]).is_valid();
	}
	if (!any) {
		warnings.push_back(RTR("No stain textures: drops fly but leave nothing behind. Add splatter images to Stain Textures."));
	}
	return warnings;
}

#define BLOOD_SETTER(m_name, m_type, m_member, m_value) \
	void Blood3D::m_name(m_type p_value) { \
		m_member = m_value; \
		_settings_changed(); \
	}
#define BLOOD_GETTER(m_name, m_type, m_member) \
	m_type Blood3D::m_name() const { \
		return m_member; \
	}

BLOOD_SETTER(set_one_shot, bool, one_shot, p_value)
BLOOD_GETTER(is_one_shot, bool, one_shot)
BLOOD_GETTER(is_preview_in_editor, bool, preview_in_editor)
BLOOD_SETTER(set_amount, int, amount, MAX(p_value, 0))
BLOOD_GETTER(get_amount, int, amount)
BLOOD_SETTER(set_burst_time, float, burst_time, MAX(p_value, 0.0f))
BLOOD_GETTER(get_burst_time, float, burst_time)
BLOOD_SETTER(set_rate, float, rate, MAX(p_value, 0.0f))
BLOOD_GETTER(get_rate, float, rate)
BLOOD_SETTER(set_pulse_rate, float, pulse_rate, MAX(p_value, 0.0f))
BLOOD_GETTER(get_pulse_rate, float, pulse_rate)
BLOOD_SETTER(set_direction, const Vector3 &, direction, p_value)
BLOOD_GETTER(get_direction, Vector3, direction)
BLOOD_SETTER(set_spread, float, spread, CLAMP(p_value, 0.0f, 180.0f))
BLOOD_GETTER(get_spread, float, spread)
BLOOD_SETTER(set_speed, float, speed, MAX(p_value, 0.0f))
BLOOD_GETTER(get_speed, float, speed)
BLOOD_SETTER(set_speed_randomness, float, speed_randomness, CLAMP(p_value, 0.0f, 1.0f))
BLOOD_GETTER(get_speed_randomness, float, speed_randomness)
BLOOD_SETTER(set_emission_radius, float, emission_radius, MAX(p_value, 0.0f))
BLOOD_GETTER(get_emission_radius, float, emission_radius)
BLOOD_SETTER(set_gravity, const Vector3 &, gravity, p_value)
BLOOD_GETTER(get_gravity, Vector3, gravity)
BLOOD_SETTER(set_drag, float, drag, MAX(p_value, 0.0f))
BLOOD_GETTER(get_drag, float, drag)
BLOOD_SETTER(set_lifetime, float, lifetime, MAX(p_value, 0.05f))
BLOOD_GETTER(get_lifetime, float, lifetime)
BLOOD_SETTER(set_collision_mask, uint32_t, collision_mask, p_value)
BLOOD_GETTER(get_collision_mask, uint32_t, collision_mask)
BLOOD_GETTER(is_ignoring_parent_bodies, bool, ignore_parent_bodies)
BLOOD_SETTER(set_drop_size, float, drop_size, MAX(p_value, 0.001f))
BLOOD_GETTER(get_drop_size, float, drop_size)
BLOOD_SETTER(set_size_randomness, float, size_randomness, CLAMP(p_value, 0.0f, 1.0f))
BLOOD_GETTER(get_size_randomness, float, size_randomness)
BLOOD_SETTER(set_streak, float, streak, MAX(p_value, 0.0f))
BLOOD_GETTER(get_streak, float, streak)
BLOOD_SETTER(set_drop_color, const Color &, drop_color, p_value)
BLOOD_GETTER(get_drop_color, Color, drop_color)
BLOOD_SETTER(set_drop_roughness, float, drop_roughness, CLAMP(p_value, 0.0f, 1.0f))
BLOOD_GETTER(get_drop_roughness, float, drop_roughness)
BLOOD_GETTER(get_stain_textures, TypedArray<Texture2D>, stain_textures)
BLOOD_SETTER(set_stain_color, const Color &, stain_color, p_value)
BLOOD_GETTER(get_stain_color, Color, stain_color)
BLOOD_SETTER(set_stain_size, float, stain_size, MAX(p_value, 0.01f))
BLOOD_GETTER(get_stain_size, float, stain_size)
BLOOD_SETTER(set_stain_size_randomness, float, stain_size_randomness, CLAMP(p_value, 0.0f, 1.0f))
BLOOD_GETTER(get_stain_size_randomness, float, stain_size_randomness)
BLOOD_SETTER(set_stain_chance, float, stain_chance, CLAMP(p_value, 0.0f, 1.0f))
BLOOD_GETTER(get_stain_chance, float, stain_chance)
BLOOD_SETTER(set_stain_wetness, float, stain_wetness, CLAMP(p_value, 0.0f, 1.0f))
BLOOD_GETTER(get_stain_wetness, float, stain_wetness)
BLOOD_SETTER(set_stain_bump, float, stain_bump, MAX(p_value, 0.0f))
BLOOD_GETTER(get_stain_bump, float, stain_bump)
BLOOD_SETTER(set_stain_depth, float, stain_depth, MAX(p_value, 0.01f))
BLOOD_GETTER(get_stain_depth, float, stain_depth)
BLOOD_SETTER(set_stain_pool_distance, float, stain_pool_distance, MAX(p_value, 0.0f))
BLOOD_GETTER(get_stain_pool_distance, float, stain_pool_distance)
BLOOD_SETTER(set_stain_lifetime, float, stain_lifetime, MAX(p_value, 0.0f))
BLOOD_GETTER(get_stain_lifetime, float, stain_lifetime)
BLOOD_SETTER(set_stain_fade_time, float, stain_fade_time, MAX(p_value, 0.0f))
BLOOD_GETTER(get_stain_fade_time, float, stain_fade_time)
BLOOD_SETTER(set_max_stains, int, max_stains, MAX(p_value, 0))
BLOOD_GETTER(get_max_stains, int, max_stains)
BLOOD_SETTER(set_stain_cull_mask, uint32_t, stain_cull_mask, p_value)
BLOOD_GETTER(get_stain_cull_mask, uint32_t, stain_cull_mask)
BLOOD_SETTER(set_stain_mode, StainMode, stain_mode, p_value)
BLOOD_GETTER(get_stain_mode, Blood3D::StainMode, stain_mode)

void Blood3D::set_preview_in_editor(bool p_preview) {
	preview_in_editor = p_preview;
	_update_processing();
}

void Blood3D::set_ignore_parent_bodies(bool p_ignore) {
	ignore_parent_bodies = p_ignore;
	_collect_excluded();
}

void Blood3D::set_stain_textures(const TypedArray<Texture2D> &p_textures) {
	stain_textures = p_textures;
	_settings_changed();
	update_configuration_warnings();
}

Callable Blood3D::_get_squirt_button() {
	return callable_mp(this, &Blood3D::squirt);
}

Callable Blood3D::_get_clear_button() {
	return callable_mp(this, &Blood3D::clear_stains);
}

void Blood3D::_bind_methods() {
	ClassDB::bind_method(D_METHOD("squirt"), &Blood3D::squirt);
	ClassDB::bind_method(D_METHOD("restart"), &Blood3D::restart);
	ClassDB::bind_method(D_METHOD("add_stain", "position", "normal", "size", "texture"), &Blood3D::add_stain, DEFVAL(0.0), DEFVAL(Ref<Texture2D>()));
	ClassDB::bind_method(D_METHOD("clear_stains"), &Blood3D::clear_stains);
	ClassDB::bind_static_method("Blood3D", D_METHOD("clear_all_stains"), &Blood3D::clear_all_stains);
	ClassDB::bind_method(D_METHOD("get_stain_count"), &Blood3D::get_stain_count);
	ClassDB::bind_method(D_METHOD("get_drop_count"), &Blood3D::get_drop_count);
	ClassDB::bind_method(D_METHOD("get_stains"), &Blood3D::get_stains);

#define BLOOD_BIND(m_setter, m_getter, m_argument) \
	ClassDB::bind_method(D_METHOD(#m_setter, m_argument), &Blood3D::m_setter); \
	ClassDB::bind_method(D_METHOD(#m_getter), &Blood3D::m_getter);
#define BLOOD_PROPERTY(m_type, m_name, m_hint, m_hint_string, m_setter, m_getter) \
	BLOOD_BIND(m_setter, m_getter, m_name) \
	ADD_PROPERTY(PropertyInfo(Variant::m_type, m_name, m_hint, m_hint_string), #m_setter, #m_getter);

	BLOOD_PROPERTY(BOOL, "emitting", PROPERTY_HINT_NONE, "", set_emitting, is_emitting);
	BLOOD_PROPERTY(BOOL, "one_shot", PROPERTY_HINT_NONE, "", set_one_shot, is_one_shot);
	BLOOD_PROPERTY(BOOL, "preview_in_editor", PROPERTY_HINT_NONE, "", set_preview_in_editor, is_preview_in_editor);
	BLOOD_PROPERTY(INT, "amount", PROPERTY_HINT_RANGE, "0,500,1,or_greater", set_amount, get_amount);
	BLOOD_PROPERTY(FLOAT, "burst_time", PROPERTY_HINT_RANGE, "0,3,0.01,or_greater,suffix:s", set_burst_time, get_burst_time);
	BLOOD_PROPERTY(FLOAT, "rate", PROPERTY_HINT_RANGE, "0,500,1,or_greater,suffix:/s", set_rate, get_rate);
	BLOOD_PROPERTY(FLOAT, "pulse_rate", PROPERTY_HINT_RANGE, "0,4,0.05,or_greater,suffix:Hz", set_pulse_rate, get_pulse_rate);

	ADD_GROUP("Spray", "");
	BLOOD_PROPERTY(VECTOR3, "direction", PROPERTY_HINT_NONE, "", set_direction, get_direction);
	BLOOD_PROPERTY(FLOAT, "spread", PROPERTY_HINT_RANGE, "0,180,0.1,degrees", set_spread, get_spread);
	BLOOD_PROPERTY(FLOAT, "speed", PROPERTY_HINT_RANGE, "0,20,0.05,or_greater,suffix:m/s", set_speed, get_speed);
	BLOOD_PROPERTY(FLOAT, "speed_randomness", PROPERTY_HINT_RANGE, "0,1,0.01", set_speed_randomness, get_speed_randomness);
	BLOOD_PROPERTY(FLOAT, "emission_radius", PROPERTY_HINT_RANGE, "0,1,0.001,or_greater,suffix:m", set_emission_radius, get_emission_radius);
	BLOOD_PROPERTY(VECTOR3, "gravity", PROPERTY_HINT_NONE, "suffix:m/s\u00b2", set_gravity, get_gravity);
	BLOOD_PROPERTY(FLOAT, "drag", PROPERTY_HINT_RANGE, "0,10,0.05,or_greater", set_drag, get_drag);
	BLOOD_PROPERTY(FLOAT, "lifetime", PROPERTY_HINT_RANGE, "0.05,10,0.05,or_greater,suffix:s", set_lifetime, get_lifetime);
	BLOOD_PROPERTY(INT, "collision_mask", PROPERTY_HINT_LAYERS_3D_PHYSICS, "", set_collision_mask, get_collision_mask);
	BLOOD_PROPERTY(BOOL, "ignore_parent_bodies", PROPERTY_HINT_NONE, "", set_ignore_parent_bodies, is_ignoring_parent_bodies);

	ADD_GROUP("Drops", "");
	BLOOD_PROPERTY(FLOAT, "drop_size", PROPERTY_HINT_RANGE, "0.001,0.2,0.001,or_greater,suffix:m", set_drop_size, get_drop_size);
	BLOOD_PROPERTY(FLOAT, "size_randomness", PROPERTY_HINT_RANGE, "0,1,0.01", set_size_randomness, get_size_randomness);
	BLOOD_PROPERTY(FLOAT, "streak", PROPERTY_HINT_RANGE, "0,0.2,0.001,or_greater,suffix:s", set_streak, get_streak);
	BLOOD_PROPERTY(COLOR, "drop_color", PROPERTY_HINT_COLOR_NO_ALPHA, "", set_drop_color, get_drop_color);
	BLOOD_PROPERTY(FLOAT, "drop_roughness", PROPERTY_HINT_RANGE, "0,1,0.01", set_drop_roughness, get_drop_roughness);

	ADD_GROUP("Stains", "");
	BLOOD_PROPERTY(ARRAY, "stain_textures", PROPERTY_HINT_ARRAY_TYPE, MAKE_RESOURCE_TYPE_HINT("Texture2D"), set_stain_textures, get_stain_textures);
	BLOOD_PROPERTY(COLOR, "stain_color", PROPERTY_HINT_NONE, "", set_stain_color, get_stain_color);
	BLOOD_PROPERTY(FLOAT, "stain_size", PROPERTY_HINT_RANGE, "0.01,3,0.01,or_greater,suffix:m", set_stain_size, get_stain_size);
	BLOOD_PROPERTY(FLOAT, "stain_size_randomness", PROPERTY_HINT_RANGE, "0,1,0.01", set_stain_size_randomness, get_stain_size_randomness);
	BLOOD_PROPERTY(FLOAT, "stain_chance", PROPERTY_HINT_RANGE, "0,1,0.01", set_stain_chance, get_stain_chance);
	BLOOD_PROPERTY(FLOAT, "stain_wetness", PROPERTY_HINT_RANGE, "0,1,0.01", set_stain_wetness, get_stain_wetness);
	BLOOD_PROPERTY(FLOAT, "stain_bump", PROPERTY_HINT_RANGE, "0,3,0.05", set_stain_bump, get_stain_bump);
	BLOOD_PROPERTY(FLOAT, "stain_depth", PROPERTY_HINT_RANGE, "0.01,1,0.01,or_greater,suffix:m", set_stain_depth, get_stain_depth);
	BLOOD_PROPERTY(FLOAT, "stain_pool_distance", PROPERTY_HINT_RANGE, "0,0.5,0.005,or_greater,suffix:m", set_stain_pool_distance, get_stain_pool_distance);
	BLOOD_PROPERTY(FLOAT, "stain_lifetime", PROPERTY_HINT_RANGE, "0,120,0.1,or_greater,suffix:s", set_stain_lifetime, get_stain_lifetime);
	BLOOD_PROPERTY(FLOAT, "stain_fade_time", PROPERTY_HINT_RANGE, "0,30,0.1,or_greater,suffix:s", set_stain_fade_time, get_stain_fade_time);
	BLOOD_PROPERTY(INT, "max_stains", PROPERTY_HINT_RANGE, "0,500,1,or_greater", set_max_stains, get_max_stains);
	BLOOD_PROPERTY(INT, "stain_cull_mask", PROPERTY_HINT_LAYERS_3D_RENDER, "", set_stain_cull_mask, get_stain_cull_mask);
	BLOOD_PROPERTY(INT, "stain_mode", PROPERTY_HINT_ENUM, "Automatic,Decal,Surface", set_stain_mode, get_stain_mode);

	// Try it without running the game. Editor stains are never saved.
	ClassDB::bind_method(D_METHOD("_get_squirt_button"), &Blood3D::_get_squirt_button);
	ClassDB::bind_method(D_METHOD("_get_clear_button"), &Blood3D::_get_clear_button);
	ADD_GROUP("Preview", "");
	ADD_PROPERTY(PropertyInfo(Variant::CALLABLE, "squirt_button", PROPERTY_HINT_TOOL_BUTTON, "Squirt,Play", PROPERTY_USAGE_EDITOR), "", "_get_squirt_button");
	ADD_PROPERTY(PropertyInfo(Variant::CALLABLE, "clear_button", PROPERTY_HINT_TOOL_BUTTON, "Clear Stains,Remove", PROPERTY_USAGE_EDITOR), "", "_get_clear_button");

#undef BLOOD_PROPERTY
#undef BLOOD_BIND

	ADD_SIGNAL(MethodInfo("drop_landed", PropertyInfo(Variant::VECTOR3, "position"), PropertyInfo(Variant::VECTOR3, "normal"), PropertyInfo(Variant::OBJECT, "collider")));
	ADD_SIGNAL(MethodInfo("squirt_finished"));

	BIND_ENUM_CONSTANT(STAIN_AUTO);
	BIND_ENUM_CONSTANT(STAIN_DECAL);
	BIND_ENUM_CONSTANT(STAIN_SURFACE);
}

Blood3D::Blood3D() {
}

/**************************************************************************/
/*  spinning_motion_3d.cpp                                                */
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

#include "spinning_motion_3d.h"

#include "spinning_motion_shader.h"

#include "core/config/engine.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/resources/3d/primitive_meshes.h"

static constexpr int SEGMENTS = 48;

Ref<Shader> SpinningMotion3D::shaders[2];

void SpinningMotion3D::free_shared() {
	shaders[0] = Ref<Shader>();
	shaders[1] = Ref<Shader>();
	SpinningBlades::free_shared();
}

float SpinningMotion3D::_speed_factor() const {
	return (speed - MIN_SPEED_RPM) / (MAX_SPEED_RPM - MIN_SPEED_RPM);
}

float SpinningMotion3D::get_blur_amount() const {
	return Math::lerp(0.35f, 0.95f, Math::sqrt(_speed_factor()));
}

void SpinningMotion3D::_update_shape() {
	// Around the circle, not inside it, so the polygon does not cut the rim.
	const float outer = radius / Math::cos(float(Math::PI) / SEGMENTS);
	mesh->set_top_radius(outer);
	mesh->set_bottom_radius(outer);
	mesh->set_height(depth);
	material->set_shader_parameter("disc_radius", radius);
	material->set_shader_parameter("half_depth", depth * 0.5f);
	material->set_shader_parameter("hub_radius", hub_radius);
	_queue_blades();
	update_gizmos();
}

void SpinningMotion3D::_update_material() {
	const int variant = shaded ? 1 : 0;
	if (shaders[variant].is_null()) {
		String code = "shader_type spatial;\nrender_mode blend_mix, cull_front, depth_draw_never, specular_disabled";
		code += shaded ? ";\n" : ", unshaded;\n";
		code += SPINNING_MOTION_SHADER;
		shaders[variant].instantiate();
		shaders[variant]->set_code(code);
	}
	material->set_shader(shaders[variant]);
	material->set_shader_parameter("blade_color", blade_color);
	material->set_shader_parameter("tip_color", tip_color);
	material->set_shader_parameter("blade_width", blade_width);
	material->set_shader_parameter("blade_count", blade_count);
	material->set_shader_parameter("opacity", opacity);
	material->set_shader_parameter("contrast", streak_strength * Math::lerp(1.0f, 0.3f, _speed_factor()));
	material->set_shader_parameter("blur_amount", get_blur_amount());
	material->set_shader_parameter("spin_direction", clockwise ? 1.0f : -1.0f);
	_update_blades();
	_update_phase();
}

void SpinningMotion3D::_update_phase() {
	material->set_shader_parameter("phase", phase);
	material->set_shader_parameter("ghost_phase", ghost_phase);
	// Turning the node the other way to the angles the shader measures.
	blades.set_turn(clockwise ? -phase : phase);
}

void SpinningMotion3D::_update_processing() {
	const bool preview = preview_in_editor || !Engine::get_singleton()->is_editor_hint();
	set_process_internal(preview && is_inside_tree() && is_visible_in_tree() && (active || spool > 0.0f));
}

void SpinningMotion3D::_apply_spool() {
	material->set_shader_parameter("presence", Math::smoothstep(0.15f, 1.0f, spool));
	disc->set_visible(spool > 0.0f);
	_update_blades();
	_update_phase();
}

void SpinningMotion3D::_settle() {
	winding_down = false;
	spool = active ? 1.0f : 0.0f;
	if (!active) {
		phase = 0.0f;
	}
	_apply_spool();
}

// Radians a second the pattern turns at full speed: counted in blades passing a
// second, so it always reads as fast and never seems to run backwards.
float SpinningMotion3D::_full_rate() const {
	return float(Math::TAU) / blade_count * Math::lerp(9.0f, 17.0f, _speed_factor());
}

void SpinningMotion3D::_queue_blades() {
	// Cutting is work, and a handle drag asks many times a frame.
	if (blades_queued || !is_inside_tree() || (blade_source.is_empty() && !blades.has_blades())) {
		return;
	}
	blades_queued = true;
	callable_mp(this, &SpinningMotion3D::_build_blades).call_deferred();
}

void SpinningMotion3D::_build_blades() {
	blades_queued = false;
	if (!is_inside_tree()) {
		return;
	}
	Node *source = blade_source.is_empty() || !is_visible() ? nullptr : get_node_or_null(blade_source);
	blades.build(this, source, radius, depth, hub_radius);
	material->set_shader_parameter("disc_blades", blades.has_blades() ? 0.0f : 1.0f);
	_apply_spool();
	update_configuration_warnings();
}

void SpinningMotion3D::_update_blades() {
	SpinningBlades::Look look;
	look.blade_count = blade_count;
	look.samples = blur_samples;
	// The smear is as long as the way covered during the exposure.
	look.sweep = get_blur_amount() * blade_smear * float(Math::TAU) / blade_count * spool * spool;
	look.spool = spool;
	look.opacity = blade_opacity;
	look.sharpness = blade_sharpness;
	// The trail lies behind the way it turns.
	look.direction = clockwise ? 1.0f : -1.0f;
	look.shaded = shaded;
	look.layers = layers;
	blades.set_look(look);
}

void SpinningMotion3D::_advance(double p_delta) {
	const float delta = float(p_delta);
	const float spacing = float(Math::TAU) / blade_count;
	const float before = spool;
	float step = 0.0f;
	if (active) {
		winding_down = false;
		spool = MIN(1.0f, spool + delta / MAX(spin_up_time, 0.001f));
		// More than 0.4 of a blade's spacing in one frame would seem to run backwards.
		step = MIN(_full_rate() * spool * delta, spacing * 0.4f);
		phase = Math::fposmod(phase + step, float(Math::TAU));
	} else if (winding_down) {
		// Slowing evenly: it covers the planned way and stops exactly at rest.
		wind_time += delta;
		const float u = MIN(wind_time / wind_duration, 1.0f);
		const float next = Math::fposmod(Math::lerp(wind_from_phase, wind_to_phase, u * (2.0f - u)), float(Math::TAU));
		step = Math::fposmod(next - phase, float(Math::TAU));
		phase = next;
		spool = wind_from_spool * (1.0f - u);
		if (u >= 1.0f) {
			spool = 0.0f;
			phase = 0.0f;
			winding_down = false;
		}
	}
	ghost_phase = Math::fposmod(ghost_phase - step * 0.23f, float(Math::TAU));

	if (spool != before) {
		_apply_spool();
		_update_processing();
		if (spool >= 1.0f) {
			emit_signal(SNAME("spun_up"));
		} else if (spool <= 0.0f) {
			emit_signal(SNAME("stopped"));
		}
	} else {
		_update_phase();
	}
}

void SpinningMotion3D::set_active(bool p_active) {
	if (active == p_active) {
		return;
	}
	active = p_active;
	// Nothing to watch: in a scene being loaded, or in the editor without preview.
	const bool shown = is_inside_tree() && (preview_in_editor || !Engine::get_singleton()->is_editor_hint());
	const float time = active ? spin_up_time : spin_down_time;
	if (!shown || time <= 0.0f || (!active && spool < 0.02f)) {
		_settle();
		_update_processing();
		if (is_inside_tree()) {
			emit_signal(active ? SNAME("spun_up") : SNAME("stopped"));
		}
		return;
	}
	winding_down = !active;
	if (winding_down) {
		const float rate = _full_rate() * spool;
		const float way = rate * spin_down_time * spool * 0.5f;
		// On to the next full turn, where the blades are as the model has them.
		wind_from_phase = phase;
		wind_to_phase = Math::ceil((phase + way) / float(Math::TAU)) * float(Math::TAU);
		if (wind_to_phase - wind_from_phase < 0.001f) {
			wind_to_phase += float(Math::TAU);
		}
		wind_from_spool = spool;
		wind_duration = 2.0f * (wind_to_phase - wind_from_phase) / rate;
		wind_time = 0.0f;
	}
	_update_processing();
}

bool SpinningMotion3D::is_active() const {
	return active;
}

void SpinningMotion3D::set_spin_up_time(float p_time) {
	spin_up_time = MAX(p_time, 0.0f);
}

float SpinningMotion3D::get_spin_up_time() const {
	return spin_up_time;
}

void SpinningMotion3D::set_spin_down_time(float p_time) {
	spin_down_time = MAX(p_time, 0.0f);
}

float SpinningMotion3D::get_spin_down_time() const {
	return spin_down_time;
}

float SpinningMotion3D::get_spin_amount() const {
	return spool;
}

void SpinningMotion3D::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE: {
			if (!active) {
				_settle();
			}
			_update_processing();
			// The model may be added after this node; look once all are in.
			_queue_blades();
		} break;
		case NOTIFICATION_VISIBILITY_CHANGED: {
			_update_processing();
			// Hiding this node gives the model its own blades back.
			if (is_visible() != blades.has_blades()) {
				_queue_blades();
			}
		} break;
		case NOTIFICATION_LOCAL_TRANSFORM_CHANGED: {
			_queue_blades();
		} break;
		case NOTIFICATION_EXIT_TREE: {
			set_process_internal(false);
			blades.clear();
			material->set_shader_parameter("disc_blades", 1.0f);
		} break;
		case NOTIFICATION_INTERNAL_PROCESS: {
			_advance(get_process_delta_time());
		} break;
	}
}

void SpinningMotion3D::set_radius(float p_radius) {
	radius = MAX(p_radius, 0.02f);
	_update_shape();
}

float SpinningMotion3D::get_radius() const {
	return radius;
}

void SpinningMotion3D::set_depth(float p_depth) {
	depth = MAX(p_depth, 0.005f);
	_update_shape();
}

float SpinningMotion3D::get_depth() const {
	return depth;
}

void SpinningMotion3D::set_hub_radius(float p_radius) {
	hub_radius = MAX(p_radius, 0.0f);
	_update_shape();
}

float SpinningMotion3D::get_hub_radius() const {
	return hub_radius;
}

void SpinningMotion3D::set_speed(float p_rpm) {
	speed = CLAMP(p_rpm, float(MIN_SPEED_RPM), float(MAX_SPEED_RPM));
	_update_material();
}

float SpinningMotion3D::get_speed() const {
	return speed;
}

void SpinningMotion3D::set_clockwise(bool p_clockwise) {
	clockwise = p_clockwise;
	_update_material();
}

bool SpinningMotion3D::is_clockwise() const {
	return clockwise;
}

void SpinningMotion3D::set_blade_count(int p_count) {
	blade_count = CLAMP(p_count, 2, 16);
	_update_material();
}

int SpinningMotion3D::get_blade_count() const {
	return blade_count;
}

void SpinningMotion3D::set_blade_width(float p_width) {
	blade_width = MAX(p_width, 0.005f);
	_update_material();
}

float SpinningMotion3D::get_blade_width() const {
	return blade_width;
}

void SpinningMotion3D::set_blade_color(const Color &p_color) {
	blade_color = p_color;
	_update_material();
}

Color SpinningMotion3D::get_blade_color() const {
	return blade_color;
}

void SpinningMotion3D::set_tip_color(const Color &p_color) {
	tip_color = p_color;
	_update_material();
}

Color SpinningMotion3D::get_tip_color() const {
	return tip_color;
}

void SpinningMotion3D::set_opacity(float p_opacity) {
	opacity = CLAMP(p_opacity, 0.0f, 1.0f);
	_update_material();
}

float SpinningMotion3D::get_opacity() const {
	return opacity;
}

void SpinningMotion3D::set_streak_strength(float p_strength) {
	streak_strength = CLAMP(p_strength, 0.0f, 1.0f);
	_update_material();
}

float SpinningMotion3D::get_streak_strength() const {
	return streak_strength;
}

void SpinningMotion3D::set_shaded(bool p_shaded) {
	shaded = p_shaded;
	_update_material();
}

bool SpinningMotion3D::is_shaded() const {
	return shaded;
}

void SpinningMotion3D::set_preview_in_editor(bool p_preview) {
	preview_in_editor = p_preview;
	_update_processing();
}

bool SpinningMotion3D::is_preview_in_editor() const {
	return preview_in_editor;
}

void SpinningMotion3D::set_layers(uint32_t p_layers) {
	layers = p_layers;
	disc->set_layer_mask(layers);
	_update_blades();
}

uint32_t SpinningMotion3D::get_layers() const {
	return layers;
}

float SpinningMotion3D::get_phase() const {
	return phase;
}

AABB SpinningMotion3D::get_disc_aabb() const {
	return AABB(Vector3(-radius, -depth * 0.5f, -radius), Vector3(radius * 2.0f, depth, radius * 2.0f));
}

void SpinningMotion3D::set_blade_source(const NodePath &p_path) {
	blade_source = p_path;
	if (is_inside_tree()) {
		blades_queued = true;
		callable_mp(this, &SpinningMotion3D::_build_blades).call_deferred();
	}
}

NodePath SpinningMotion3D::get_blade_source() const {
	return blade_source;
}

void SpinningMotion3D::set_blade_opacity(float p_opacity) {
	blade_opacity = CLAMP(p_opacity, 0.0f, 1.0f);
	_update_blades();
}

float SpinningMotion3D::get_blade_opacity() const {
	return blade_opacity;
}

void SpinningMotion3D::set_blade_sharpness(float p_sharpness) {
	blade_sharpness = CLAMP(p_sharpness, 0.0f, 1.0f);
	_update_blades();
}

float SpinningMotion3D::get_blade_sharpness() const {
	return blade_sharpness;
}

void SpinningMotion3D::set_blade_smear(float p_smear) {
	blade_smear = CLAMP(p_smear, 0.0f, 2.0f);
	_update_blades();
}

float SpinningMotion3D::get_blade_smear() const {
	return blade_smear;
}

void SpinningMotion3D::set_blur_samples(int p_samples) {
	blur_samples = CLAMP(p_samples, 4, 128);
	_update_blades();
}

int SpinningMotion3D::get_blur_samples() const {
	return blur_samples;
}

void SpinningMotion3D::refresh_blades() {
	_queue_blades();
}

int SpinningMotion3D::get_blade_triangle_count() const {
	return blades.get_triangle_count();
}

Callable SpinningMotion3D::_get_refresh_button() {
	return callable_mp(this, &SpinningMotion3D::refresh_blades);
}

PackedStringArray SpinningMotion3D::get_configuration_warnings() const {
	PackedStringArray warnings = Node3D::get_configuration_warnings();
	if (!blade_source.is_empty() && !blades.has_blades() && !blades_queued && is_inside_tree() && is_visible()) {
		warnings.push_back(RTR("No blades found in Blade Source. A blade has to lie wholly inside the spinning volume and reach from its inner half to its outer half: check Radius, Depth and where this node sits."));
	}
	return warnings;
}

void SpinningMotion3D::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_radius", "radius"), &SpinningMotion3D::set_radius);
	ClassDB::bind_method(D_METHOD("get_radius"), &SpinningMotion3D::get_radius);
	ClassDB::bind_method(D_METHOD("set_depth", "depth"), &SpinningMotion3D::set_depth);
	ClassDB::bind_method(D_METHOD("get_depth"), &SpinningMotion3D::get_depth);
	ClassDB::bind_method(D_METHOD("set_hub_radius", "hub_radius"), &SpinningMotion3D::set_hub_radius);
	ClassDB::bind_method(D_METHOD("get_hub_radius"), &SpinningMotion3D::get_hub_radius);
	ClassDB::bind_method(D_METHOD("set_speed", "rpm"), &SpinningMotion3D::set_speed);
	ClassDB::bind_method(D_METHOD("get_speed"), &SpinningMotion3D::get_speed);
	ClassDB::bind_method(D_METHOD("set_clockwise", "clockwise"), &SpinningMotion3D::set_clockwise);
	ClassDB::bind_method(D_METHOD("is_clockwise"), &SpinningMotion3D::is_clockwise);
	ClassDB::bind_method(D_METHOD("set_blade_count", "count"), &SpinningMotion3D::set_blade_count);
	ClassDB::bind_method(D_METHOD("get_blade_count"), &SpinningMotion3D::get_blade_count);
	ClassDB::bind_method(D_METHOD("set_blade_width", "width"), &SpinningMotion3D::set_blade_width);
	ClassDB::bind_method(D_METHOD("get_blade_width"), &SpinningMotion3D::get_blade_width);
	ClassDB::bind_method(D_METHOD("set_blade_color", "color"), &SpinningMotion3D::set_blade_color);
	ClassDB::bind_method(D_METHOD("get_blade_color"), &SpinningMotion3D::get_blade_color);
	ClassDB::bind_method(D_METHOD("set_tip_color", "color"), &SpinningMotion3D::set_tip_color);
	ClassDB::bind_method(D_METHOD("get_tip_color"), &SpinningMotion3D::get_tip_color);
	ClassDB::bind_method(D_METHOD("set_opacity", "opacity"), &SpinningMotion3D::set_opacity);
	ClassDB::bind_method(D_METHOD("get_opacity"), &SpinningMotion3D::get_opacity);
	ClassDB::bind_method(D_METHOD("set_streak_strength", "strength"), &SpinningMotion3D::set_streak_strength);
	ClassDB::bind_method(D_METHOD("get_streak_strength"), &SpinningMotion3D::get_streak_strength);
	ClassDB::bind_method(D_METHOD("set_shaded", "shaded"), &SpinningMotion3D::set_shaded);
	ClassDB::bind_method(D_METHOD("is_shaded"), &SpinningMotion3D::is_shaded);
	ClassDB::bind_method(D_METHOD("set_preview_in_editor", "preview"), &SpinningMotion3D::set_preview_in_editor);
	ClassDB::bind_method(D_METHOD("is_preview_in_editor"), &SpinningMotion3D::is_preview_in_editor);
	ClassDB::bind_method(D_METHOD("set_layers", "mask"), &SpinningMotion3D::set_layers);
	ClassDB::bind_method(D_METHOD("get_layers"), &SpinningMotion3D::get_layers);
	ClassDB::bind_method(D_METHOD("get_phase"), &SpinningMotion3D::get_phase);
	ClassDB::bind_method(D_METHOD("get_blur_amount"), &SpinningMotion3D::get_blur_amount);

	ClassDB::bind_method(D_METHOD("set_active", "active"), &SpinningMotion3D::set_active);
	ClassDB::bind_method(D_METHOD("is_active"), &SpinningMotion3D::is_active);
	ClassDB::bind_method(D_METHOD("set_spin_up_time", "time"), &SpinningMotion3D::set_spin_up_time);
	ClassDB::bind_method(D_METHOD("get_spin_up_time"), &SpinningMotion3D::get_spin_up_time);
	ClassDB::bind_method(D_METHOD("set_spin_down_time", "time"), &SpinningMotion3D::set_spin_down_time);
	ClassDB::bind_method(D_METHOD("get_spin_down_time"), &SpinningMotion3D::get_spin_down_time);
	ClassDB::bind_method(D_METHOD("get_spin_amount"), &SpinningMotion3D::get_spin_amount);
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "active"), "set_active", "is_active");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "speed", PROPERTY_HINT_RANGE, "600,6000,10,suffix:RPM"), "set_speed", "get_speed");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "spin_up_time", PROPERTY_HINT_RANGE, "0,20,0.1,or_greater,suffix:s"), "set_spin_up_time", "get_spin_up_time");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "spin_down_time", PROPERTY_HINT_RANGE, "0,30,0.1,or_greater,suffix:s"), "set_spin_down_time", "get_spin_down_time");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "clockwise"), "set_clockwise", "is_clockwise");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "preview_in_editor"), "set_preview_in_editor", "is_preview_in_editor");

	ADD_GROUP("Real Blades", "");
	ClassDB::bind_method(D_METHOD("set_blade_source", "path"), &SpinningMotion3D::set_blade_source);
	ClassDB::bind_method(D_METHOD("get_blade_source"), &SpinningMotion3D::get_blade_source);
	ClassDB::bind_method(D_METHOD("set_blade_opacity", "opacity"), &SpinningMotion3D::set_blade_opacity);
	ClassDB::bind_method(D_METHOD("get_blade_opacity"), &SpinningMotion3D::get_blade_opacity);
	ClassDB::bind_method(D_METHOD("set_blade_sharpness", "sharpness"), &SpinningMotion3D::set_blade_sharpness);
	ClassDB::bind_method(D_METHOD("get_blade_sharpness"), &SpinningMotion3D::get_blade_sharpness);
	ClassDB::bind_method(D_METHOD("set_blade_smear", "smear"), &SpinningMotion3D::set_blade_smear);
	ClassDB::bind_method(D_METHOD("get_blade_smear"), &SpinningMotion3D::get_blade_smear);
	ClassDB::bind_method(D_METHOD("set_blur_samples", "samples"), &SpinningMotion3D::set_blur_samples);
	ClassDB::bind_method(D_METHOD("get_blur_samples"), &SpinningMotion3D::get_blur_samples);
	ClassDB::bind_method(D_METHOD("refresh_blades"), &SpinningMotion3D::refresh_blades);
	ClassDB::bind_method(D_METHOD("get_blade_triangle_count"), &SpinningMotion3D::get_blade_triangle_count);
	ClassDB::bind_method(D_METHOD("_get_refresh_button"), &SpinningMotion3D::_get_refresh_button);
	ADD_PROPERTY(PropertyInfo(Variant::NODE_PATH, "blade_source", PROPERTY_HINT_NODE_PATH_VALID_TYPES, "Node3D"), "set_blade_source", "get_blade_source");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "blade_opacity", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_blade_opacity", "get_blade_opacity");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "blade_sharpness", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_blade_sharpness", "get_blade_sharpness");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "blade_smear", PROPERTY_HINT_RANGE, "0,2,0.01"), "set_blade_smear", "get_blade_smear");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "blur_samples", PROPERTY_HINT_RANGE, "4,128,1"), "set_blur_samples", "get_blur_samples");
	ADD_PROPERTY(PropertyInfo(Variant::CALLABLE, "refresh_button", PROPERTY_HINT_TOOL_BUTTON, "Find Blades Again,Reload", PROPERTY_USAGE_EDITOR), "", "_get_refresh_button");

	ADD_GROUP("Shape", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "radius", PROPERTY_HINT_RANGE, "0.05,20,0.01,or_greater,suffix:m"), "set_radius", "get_radius");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "depth", PROPERTY_HINT_RANGE, "0.005,2,0.005,or_greater,suffix:m"), "set_depth", "get_depth");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "hub_radius", PROPERTY_HINT_RANGE, "0,5,0.01,or_greater,suffix:m"), "set_hub_radius", "get_hub_radius");

	ADD_GROUP("Blades", "");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "blade_count", PROPERTY_HINT_RANGE, "2,16,1"), "set_blade_count", "get_blade_count");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "blade_width", PROPERTY_HINT_RANGE, "0.01,2,0.01,or_greater,suffix:m"), "set_blade_width", "get_blade_width");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "streak_strength", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_streak_strength", "get_streak_strength");

	ADD_GROUP("Look", "");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "blade_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_blade_color", "get_blade_color");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "tip_color"), "set_tip_color", "get_tip_color");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "opacity", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_opacity", "get_opacity");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "shaded"), "set_shaded", "is_shaded");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "layers", PROPERTY_HINT_LAYERS_3D_RENDER), "set_layers", "get_layers");

	ADD_SIGNAL(MethodInfo("spun_up"));
	ADD_SIGNAL(MethodInfo("stopped"));

	BIND_CONSTANT(MIN_SPEED_RPM);
	BIND_CONSTANT(MAX_SPEED_RPM);
}

SpinningMotion3D::SpinningMotion3D() {
	mesh.instantiate();
	mesh->set_radial_segments(SEGMENTS);
	mesh->set_rings(0);
	material.instantiate();
	mesh->set_material(material);

	disc = memnew(MeshInstance3D);
	disc->set_mesh(mesh);
	disc->set_cast_shadows_setting(GeometryInstance3D::SHADOW_CASTING_SETTING_OFF);
	disc->set_gi_mode(GeometryInstance3D::GI_MODE_DISABLED);
	add_child(disc, false, INTERNAL_MODE_BACK);
	material->set_shader_parameter("disc_blades", 1.0f);
	material->set_shader_parameter("presence", 1.0f);
	set_notify_local_transform(true);

	_update_material();
	_update_shape();
}

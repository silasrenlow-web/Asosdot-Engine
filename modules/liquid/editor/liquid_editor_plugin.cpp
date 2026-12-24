/**************************************************************************/
/*  liquid_editor_plugin.cpp                                              */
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

#include "liquid_editor_plugin.h"

#include "../liquid_3d.h"
#include "../liquid_drain_3d.h"

#include "core/math/geometry_3d.h"
#include "core/object/callable_mp.h"
#include "core/string/translation_server.h"
#include "editor/editor_undo_redo_manager.h"
#include "scene/3d/camera_3d.h"

bool Liquid3DGizmoPlugin::has_gizmo(Node3D *p_spatial) {
	return Object::cast_to<Liquid3D>(p_spatial) || Object::cast_to<LiquidDrain3D>(p_spatial);
}

String Liquid3DGizmoPlugin::get_gizmo_name() const {
	return "Liquid3D";
}

int Liquid3DGizmoPlugin::get_priority() const {
	return -1;
}

void Liquid3DGizmoPlugin::redraw(EditorNode3DGizmo *p_gizmo) {
	p_gizmo->clear();
	const LiquidDrain3D *drain = Object::cast_to<LiquidDrain3D>(p_gizmo->get_node_3d());
	Liquid3D *liquid = Object::cast_to<Liquid3D>(p_gizmo->get_node_3d());
	const float radius = drain ? drain->get_radius() : liquid->get_nozzle_radius();
	const int steps = 32;
	Vector<Vector3> lines;
	for (int ring = 0; ring < (drain ? 2 : 1); ring++) {
		const float r = radius * (ring == 0 ? 1.0f : 0.5f);
		for (int i = 0; i < steps; i++) {
			for (int n = i; n <= i + 1; n++) {
				const float a = Math::TAU * n / steps;
				lines.push_back(drain ? Vector3(Math::cos(a) * r, 0, Math::sin(a) * r) : Vector3(Math::cos(a) * r, Math::sin(a) * r, 0));
			}
		}
	}
	if (drain) {
		const float head = radius * 0.45f;
		lines.push_back(Vector3(0, radius * 1.8f, 0));
		lines.push_back(Vector3());
		for (const Vector3 &side : { Vector3(head, head, 0), Vector3(-head, head, 0), Vector3(0, head, head), Vector3(0, head, -head) }) {
			lines.push_back(Vector3());
			lines.push_back(side);
		}
		p_gizmo->add_lines(lines, get_material("liquid_drain", p_gizmo));
	} else {
		// The way it will fall, to the first thing in its way.
		Vector<Vector3> path;
		liquid->get_stream_path(path);
		const Transform3D to_local = liquid->get_global_transform().affine_inverse();
		for (int i = 1; i < path.size(); i++) {
			lines.push_back(to_local.xform(path[i - 1]));
			lines.push_back(to_local.xform(path[i]));
		}
		p_gizmo->add_lines(lines, get_material("liquid", p_gizmo));
	}
	p_gizmo->add_collision_segments(lines);
	p_gizmo->add_handles({ Vector3(radius, 0, 0) }, get_material("handles"));
}

String Liquid3DGizmoPlugin::get_handle_name(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary) const {
	return "Radius";
}

static StringName _radius_property(const EditorNode3DGizmo *p_gizmo) {
	return Object::cast_to<LiquidDrain3D>(p_gizmo->get_node_3d()) ? SNAME("radius") : SNAME("nozzle_radius");
}

Variant Liquid3DGizmoPlugin::get_handle_value(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary) const {
	return p_gizmo->get_node_3d()->get(_radius_property(p_gizmo));
}

void Liquid3DGizmoPlugin::set_handle(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary, Camera3D *p_camera, const Point2 &p_point) {
	Node3D *node = p_gizmo->get_node_3d();
	const Transform3D to_local = node->get_global_transform().affine_inverse();
	const Vector3 from = p_camera->project_ray_origin(p_point);
	const Vector3 to = from + p_camera->project_ray_normal(p_point) * 4096.0f;
	Vector3 on_axis;
	Vector3 on_ray;
	Geometry3D::get_closest_points_between_segments(Vector3(), Vector3(4096, 0, 0), to_local.xform(from), to_local.xform(to), on_axis, on_ray);
	node->set(_radius_property(p_gizmo), MAX(on_axis.x, 0.002f));
}

void Liquid3DGizmoPlugin::commit_handle(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary, const Variant &p_restore, bool p_cancel) {
	Node3D *node = p_gizmo->get_node_3d();
	const StringName property = _radius_property(p_gizmo);
	if (p_cancel) {
		node->set(property, p_restore);
		return;
	}
	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	undo_redo->create_action(TTR("Change Radius"));
	undo_redo->add_do_property(node, property, node->get(property));
	undo_redo->add_undo_property(node, property, p_restore);
	undo_redo->commit_action();
}

Liquid3DGizmoPlugin::Liquid3DGizmoPlugin() {
	create_material("liquid", Color(0.35, 0.8, 0.95));
	create_material("liquid_drain", Color(1.0, 0.65, 0.2), false, true);
	for (const char *kind : { "liquid", "liquid_drain" }) {
		// The liquid copies what is behind it, so lines have to be drawn after it.
		for (const Ref<StandardMaterial3D> &material : materials[kind]) {
			material->set_render_priority(0);
		}
	}
	create_handle_material("handles");
}

// Picking a type fills in many values. Undo has to bring all of them back, not only the type.
void LiquidEditorPlugin::_property_changing(Object *p_undo_redo, Object *p_object, const String &p_property, const Variant &p_value) {
	EditorUndoRedoManager *undo_redo = Object::cast_to<EditorUndoRedoManager>(p_undo_redo);
	Liquid3D *liquid = Object::cast_to<Liquid3D>(p_object);
	if (!undo_redo || !liquid) {
		return;
	}
	List<PropertyInfo> properties;
	if (p_property == "liquid_type") {
		liquid->get_property_list(&properties);
		bool inside = false;
		for (const PropertyInfo &property : properties) {
			if (property.name == "liquid_type") {
				inside = true;
				continue;
			}
			if (inside && (property.usage & PROPERTY_USAGE_STORAGE)) {
				undo_redo->add_undo_property(liquid, property.name, liquid->get(property.name));
			}
			if (property.name == "collision_mask") {
				break;
			}
		}
	}
	// The type changes to "Custom" by itself when a value is changed.
	undo_redo->add_undo_property(liquid, "liquid_type", liquid->get_liquid_type());
}

LiquidEditorPlugin::LiquidEditorPlugin() {
	Ref<Liquid3DGizmoPlugin> gizmo;
	gizmo.instantiate();
	add_node_3d_gizmo_plugin(gizmo);
	add_undo_redo_inspector_hook_callback(callable_mp(this, &LiquidEditorPlugin::_property_changing));
}

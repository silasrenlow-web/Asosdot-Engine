/**************************************************************************/
/*  spinning_motion_editor_plugin.cpp                                     */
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

#include "spinning_motion_editor_plugin.h"

#include "../spinning_motion_3d.h"

#include "core/math/geometry_3d.h"
#include "core/string/translation_server.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/scene/3d/node_3d_editor_plugin.h"
#include "scene/3d/camera_3d.h"

static const char *HANDLE_PROPERTIES[3] = { "radius", "depth", "hub_radius" };

bool SpinningMotion3DGizmoPlugin::has_gizmo(Node3D *p_spatial) {
	return Object::cast_to<SpinningMotion3D>(p_spatial) != nullptr;
}

String SpinningMotion3DGizmoPlugin::get_gizmo_name() const {
	return "SpinningMotion3D";
}

int SpinningMotion3DGizmoPlugin::get_priority() const {
	return -1;
}

String SpinningMotion3DGizmoPlugin::get_handle_name(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary) const {
	return p_id == 0 ? "Radius" : (p_id == 1 ? "Depth" : "Hub Radius");
}

Variant SpinningMotion3DGizmoPlugin::get_handle_value(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary) const {
	return p_gizmo->get_node_3d()->get(HANDLE_PROPERTIES[p_id]);
}

void SpinningMotion3DGizmoPlugin::set_handle(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary, Camera3D *p_camera, const Point2 &p_point) {
	Node3D *node = p_gizmo->get_node_3d();
	const Transform3D to_local = node->get_global_transform().affine_inverse();
	const Vector3 from = p_camera->project_ray_origin(p_point);
	const Vector3 to = from + p_camera->project_ray_normal(p_point) * 4096.0;

	// The handle moves along its own axis: +X, +Y or -X.
	const Vector3 axis = p_id == 1 ? Vector3(0, 1, 0) : Vector3(p_id == 2 ? -1 : 1, 0, 0);
	Vector3 on_axis, on_ray;
	Geometry3D::get_closest_points_between_segments(Vector3(), axis * 4096.0, to_local.xform(from), to_local.xform(to), on_axis, on_ray);
	float value = on_axis.length();
	if (p_id == 1) {
		value *= 2.0f;
	}
	if (Node3DEditor::get_singleton()->is_snap_enabled()) {
		value = Math::snapped(value, float(Node3DEditor::get_singleton()->get_translate_snap()));
	}
	node->set(HANDLE_PROPERTIES[p_id], value);
}

void SpinningMotion3DGizmoPlugin::commit_handle(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary, const Variant &p_restore, bool p_cancel) {
	Node3D *node = p_gizmo->get_node_3d();
	if (p_cancel) {
		node->set(HANDLE_PROPERTIES[p_id], p_restore);
		return;
	}
	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	undo_redo->create_action(TTR("Change SpinningMotion3D Shape"));
	undo_redo->add_do_property(node, HANDLE_PROPERTIES[p_id], node->get(HANDLE_PROPERTIES[p_id]));
	undo_redo->add_undo_property(node, HANDLE_PROPERTIES[p_id], p_restore);
	undo_redo->commit_action();
}

static void _add_circle(Vector<Vector3> &r_lines, float p_radius, float p_y) {
	const int steps = 64;
	for (int i = 0; i < steps; i++) {
		const float a = Math::TAU * i / steps;
		const float b = Math::TAU * (i + 1) / steps;
		r_lines.push_back(Vector3(Math::cos(a) * p_radius, p_y, Math::sin(a) * p_radius));
		r_lines.push_back(Vector3(Math::cos(b) * p_radius, p_y, Math::sin(b) * p_radius));
	}
}

void SpinningMotion3DGizmoPlugin::redraw(EditorNode3DGizmo *p_gizmo) {
	p_gizmo->clear();
	const SpinningMotion3D *spin = Object::cast_to<SpinningMotion3D>(p_gizmo->get_node_3d());
	const float radius = spin->get_radius();
	const float half = spin->get_depth() * 0.5f;
	const float hub = spin->get_hub_radius();

	Vector<Vector3> lines;
	_add_circle(lines, radius, half);
	_add_circle(lines, radius, -half);
	for (int i = 0; i < 4; i++) {
		const float a = Math::TAU * i / 4;
		const Vector3 rim(Math::cos(a) * radius, 0, Math::sin(a) * radius);
		lines.push_back(rim + Vector3(0, half, 0));
		lines.push_back(rim - Vector3(0, half, 0));
	}
	// The axis it turns around, and an arrow on the rim that shows which way.
	lines.push_back(Vector3(0, -half - radius * 0.1f, 0));
	lines.push_back(Vector3(0, half + radius * 0.1f, 0));
	const float way = spin->is_clockwise() ? 1.0f : -1.0f;
	const float head = radius * 0.08f;
	const Vector3 tip(0, half, radius);
	lines.push_back(tip);
	lines.push_back(tip + Vector3(head * way, 0, head * 0.6f));
	lines.push_back(tip);
	lines.push_back(tip + Vector3(head * way, 0, -head * 0.6f));
	p_gizmo->add_lines(lines, get_material("spin", p_gizmo));
	p_gizmo->add_collision_segments(lines);

	if (hub > 0.0f) {
		Vector<Vector3> hub_lines;
		_add_circle(hub_lines, hub, 0.0f);
		p_gizmo->add_lines(hub_lines, get_material("spin_hub", p_gizmo));
		p_gizmo->add_collision_segments(hub_lines);
	}

	const Vector<Vector3> handles = { Vector3(radius, 0, 0), Vector3(0, half, 0), Vector3(-hub, 0, 0) };
	p_gizmo->add_handles(handles, get_material("handles"));
}

SpinningMotion3DGizmoPlugin::SpinningMotion3DGizmoPlugin() {
	create_material("spin", Color(0.55, 0.85, 1.0));
	create_material("spin_hub", Color(0.55, 0.85, 1.0, 0.45));
	create_handle_material("handles");
}

SpinningMotionEditorPlugin::SpinningMotionEditorPlugin() {
	Ref<SpinningMotion3DGizmoPlugin> gizmo;
	gizmo.instantiate();
	add_node_3d_gizmo_plugin(gizmo);
}

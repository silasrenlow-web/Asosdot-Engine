/**************************************************************************/
/*  water_editor_plugin.cpp                                               */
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

#include "water_editor_plugin.h"

#include "../water_3d.h"
#include "../water_drain_3d.h"

#include "core/string/translation_server.h"
#include "editor/scene/3d/gizmos/gizmo_3d_helper.h"

bool Water3DGizmoPlugin::has_gizmo(Node3D *p_spatial) {
	return Object::cast_to<Water3D>(p_spatial) != nullptr;
}

String Water3DGizmoPlugin::get_gizmo_name() const {
	return "Water3D";
}

int Water3DGizmoPlugin::get_priority() const {
	return -1;
}

String Water3DGizmoPlugin::get_handle_name(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary) const {
	return helper->box_get_handle_name(p_id);
}

Variant Water3DGizmoPlugin::get_handle_value(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary) const {
	return Object::cast_to<Water3D>(p_gizmo->get_node_3d())->get_size();
}

void Water3DGizmoPlugin::begin_handle_action(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary) {
	helper->initialize_handle_action(get_handle_value(p_gizmo, p_id, p_secondary), p_gizmo->get_node_3d()->get_global_transform());
}

void Water3DGizmoPlugin::set_handle(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary, Camera3D *p_camera, const Point2 &p_point) {
	Water3D *water = Object::cast_to<Water3D>(p_gizmo->get_node_3d());
	Vector3 size = water->get_size();
	Vector3 segment[2];
	helper->get_segment(p_camera, p_point, segment);
	Vector3 position;
	helper->box_set_handle(segment, p_id, size, position);
	water->set_size(size);
	water->set_global_position(position);
}

void Water3DGizmoPlugin::commit_handle(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary, const Variant &p_restore, bool p_cancel) {
	helper->box_commit_handle(TTR("Change Water3D Size"), p_cancel, p_gizmo->get_node_3d());
}

void Water3DGizmoPlugin::redraw(EditorNode3DGizmo *p_gizmo) {
	p_gizmo->clear();
	Water3D *water = Object::cast_to<Water3D>(p_gizmo->get_node_3d());
	const Vector3 size = water->get_size();
	const float hx = size.x * 0.5f;
	const float hz = size.z * 0.5f;
	const float y = -size.y * 0.5f + size.y * water->get_water_level();

	Vector<Vector3> lines;
	AABB box(size * -0.5f, size);
	for (int i = 0; i < 12; i++) {
		Vector3 a, b;
		box.get_edge(i, a, b);
		lines.push_back(a);
		lines.push_back(b);
	}
	const Vector3 corners[4] = { Vector3(-hx, y, -hz), Vector3(hx, y, -hz), Vector3(hx, y, hz), Vector3(-hx, y, hz) };
	for (int i = 0; i < 4; i++) {
		lines.push_back(corners[i]);
		lines.push_back(corners[(i + 1) % 4]);
	}
	p_gizmo->add_lines(lines, get_material("water", p_gizmo));
	p_gizmo->add_collision_segments(lines);

	// Clicking the surface selects the water.
	Vector<Vector3> faces = { corners[0], corners[1], corners[2], corners[0], corners[2], corners[3] };
	Ref<ArrayMesh> mesh;
	mesh.instantiate();
	Array arrays;
	arrays.resize(Mesh::ARRAY_MAX);
	arrays[Mesh::ARRAY_VERTEX] = PackedVector3Array(faces);
	mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, arrays);
	p_gizmo->add_collision_triangles(mesh->generate_triangle_mesh());

	// Arrows over the surface, colored by the drain that part runs to. Above the
	// crests of the waves, or the water would hide them.
	const float arrow_y = y + water->get_wave_height() + 0.03f;
	Vector<Vector3> arrows[DRAIN_COLORS];
	const int nx = CLAMP(int(size.x / 0.8f), 3, 24);
	const int nz = CLAMP(int(size.z / 0.8f), 3, 24);
	const float length = MIN(size.x / nx, size.z / nz) * 0.6f;
	for (int iz = 0; iz < nz; iz++) {
		for (int ix = 0; ix < nx; ix++) {
			const Vector2 p((float(ix + 0.5f) / nx - 0.5f) * size.x, (float(iz + 0.5f) / nz - 0.5f) * size.z);
			Vector2 direction;
			const int drain = water->get_flow_at(p, direction);
			if (drain < 0 || direction.length() < 0.05f) {
				continue;
			}
			const Vector2 d = direction.normalized() * length;
			const Vector2 side = Vector2(-d.y, d.x) * 0.28f;
			const Vector2 tip = p + d * 0.5f;
			const Vector2 ends[3] = { p - d * 0.5f, tip - d * 0.35f + side, tip - d * 0.35f - side };
			for (const Vector2 &end : ends) {
				arrows[drain % DRAIN_COLORS].push_back(Vector3(tip.x, arrow_y, tip.y));
				arrows[drain % DRAIN_COLORS].push_back(Vector3(end.x, arrow_y, end.y));
			}
		}
	}
	for (int i = 0; i < DRAIN_COLORS; i++) {
		if (!arrows[i].is_empty()) {
			p_gizmo->add_lines(arrows[i], get_material("water_drain_" + itos(i), p_gizmo));
		}
	}

	p_gizmo->add_handles(helper->box_get_handles(size), get_material("handles"));
}

// Gizmo lines are drawn before everything else, and water is drawn over what is
// behind it, so these would disappear into it. Draw them after the water instead.
static void _draw_after_water(const Vector<Ref<StandardMaterial3D>> &p_materials) {
	for (const Ref<StandardMaterial3D> &material : p_materials) {
		material->set_render_priority(0);
	}
}

Water3DGizmoPlugin::Water3DGizmoPlugin() {
	helper.instantiate();
	create_material("water", Color(0.3, 0.75, 0.95));
	for (int i = 0; i < DRAIN_COLORS; i++) {
		create_material("water_drain_" + itos(i), Color::from_hsv(Math::fract(0.09f + i * 0.381966f), 0.8, 1.0));
		_draw_after_water(materials["water_drain_" + itos(i)]);
	}
	_draw_after_water(materials["water"]);
	create_handle_material("handles");
}

bool WaterDrain3DGizmoPlugin::has_gizmo(Node3D *p_spatial) {
	return Object::cast_to<WaterDrain3D>(p_spatial) != nullptr;
}

String WaterDrain3DGizmoPlugin::get_gizmo_name() const {
	return "WaterDrain3D";
}

int WaterDrain3DGizmoPlugin::get_priority() const {
	return -1;
}

void WaterDrain3DGizmoPlugin::redraw(EditorNode3DGizmo *p_gizmo) {
	p_gizmo->clear();
	const WaterDrain3D *drain = Object::cast_to<WaterDrain3D>(p_gizmo->get_node_3d());
	const float radius = drain->get_radius();
	Vector<Vector3> lines;
	const int steps = 32;
	for (int ring = 0; ring < 2; ring++) {
		const float r = radius * (ring == 0 ? 1.0f : 0.5f);
		for (int i = 0; i < steps; i++) {
			const float a = Math::TAU * i / steps;
			const float b = Math::TAU * (i + 1) / steps;
			lines.push_back(Vector3(Math::cos(a) * r, 0, Math::sin(a) * r));
			lines.push_back(Vector3(Math::cos(b) * r, 0, Math::sin(b) * r));
		}
	}
	// An arrow down into it.
	lines.push_back(Vector3(0, radius * 1.8f, 0));
	lines.push_back(Vector3(0, 0, 0));
	const float head = radius * 0.45f;
	for (const Vector3 &side : { Vector3(head, head, 0), Vector3(-head, head, 0), Vector3(0, head, head), Vector3(0, head, -head) }) {
		lines.push_back(Vector3(0, 0, 0));
		lines.push_back(side);
	}
	p_gizmo->add_lines(lines, get_material("water_drain", p_gizmo));
	p_gizmo->add_collision_segments(lines);
}

WaterDrain3DGizmoPlugin::WaterDrain3DGizmoPlugin() {
	// Drawn over everything: a drain lies at the bottom, under the water.
	create_material("water_drain", Color(1.0, 0.65, 0.2), false, true);
	_draw_after_water(materials["water_drain"]);
}

WaterEditorPlugin::WaterEditorPlugin() {
	Ref<Water3DGizmoPlugin> water_gizmo;
	water_gizmo.instantiate();
	add_node_3d_gizmo_plugin(water_gizmo);
	Ref<WaterDrain3DGizmoPlugin> drain_gizmo;
	drain_gizmo.instantiate();
	add_node_3d_gizmo_plugin(drain_gizmo);
}

/**************************************************************************/
/*  blood_editor_plugin.cpp                                               */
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

#include "blood_editor_plugin.h"

#include "../blood_3d.h"

bool Blood3DGizmoPlugin::has_gizmo(Node3D *p_spatial) {
	return Object::cast_to<Blood3D>(p_spatial) != nullptr;
}

String Blood3DGizmoPlugin::get_gizmo_name() const {
	return "Blood3D";
}

int Blood3DGizmoPlugin::get_priority() const {
	return -1;
}

void Blood3DGizmoPlugin::redraw(EditorNode3DGizmo *p_gizmo) {
	p_gizmo->clear();
	const Blood3D *blood = Object::cast_to<Blood3D>(p_gizmo->get_node_3d());

	const Vector3 forward = blood->get_emission_direction();
	const Vector3 side = Math::abs(forward.y) < 0.99f ? forward.cross(Vector3(0, 1, 0)).normalized() : forward.cross(Vector3(1, 0, 0)).normalized();
	const Vector3 up = side.cross(forward);
	const float spread = Math::deg_to_rad(blood->get_spread());
	const float length = 0.3f;

	// The cone the drops leave in.
	Vector<Vector3> lines;
	const int steps = 24;
	for (int i = 0; i < steps; i++) {
		const float a = Math::TAU * i / steps;
		const float b = Math::TAU * (i + 1) / steps;
		const Vector3 rim_a = (forward * Math::cos(spread) + (side * Math::cos(a) + up * Math::sin(a)) * Math::sin(spread)) * length;
		const Vector3 rim_b = (forward * Math::cos(spread) + (side * Math::cos(b) + up * Math::sin(b)) * Math::sin(spread)) * length;
		lines.push_back(rim_a);
		lines.push_back(rim_b);
		if (i % 6 == 0) {
			lines.push_back(Vector3());
			lines.push_back(rim_a);
		}
	}
	p_gizmo->add_lines(lines, get_material("blood", p_gizmo));
	p_gizmo->add_collision_segments(lines);

	// Where a drop would fly: straight down the middle at full and least speed.
	// Gravity is in world space, so bring it into the node's.
	const Basis to_local = blood->get_global_basis().orthonormalized().inverse();
	const Vector3 gravity = to_local.xform(blood->get_gravity());
	Vector<Vector3> arcs;
	for (int arc = 0; arc < 2; arc++) {
		Vector3 position;
		Vector3 velocity = forward * blood->get_speed() * (arc == 0 ? 1.0f : 1.0f - blood->get_speed_randomness());
		const float dt = 1.0f / 30.0f;
		const float time = MIN(blood->get_lifetime(), 1.0f);
		for (float t = 0.0f; t < time; t += dt) {
			velocity += gravity * dt;
			velocity *= Math::exp(-blood->get_drag() * dt);
			arcs.push_back(position);
			position += velocity * dt;
			arcs.push_back(position);
		}
	}
	p_gizmo->add_lines(arcs, get_material("blood_arc", p_gizmo));
}

Blood3DGizmoPlugin::Blood3DGizmoPlugin() {
	create_material("blood", Color(1.0, 0.25, 0.25));
	create_material("blood_arc", Color(1.0, 0.25, 0.25, 0.45));
}

BloodEditorPlugin::BloodEditorPlugin() {
	Ref<Blood3DGizmoPlugin> gizmo;
	gizmo.instantiate();
	add_node_3d_gizmo_plugin(gizmo);
}

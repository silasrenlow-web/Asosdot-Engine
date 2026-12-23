/**************************************************************************/
/*  fracture_editor_plugin.cpp                                            */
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

#include "fracture_editor_plugin.h"

#include "../fracture_3d.h"

bool Fracture3DGizmoPlugin::has_gizmo(Node3D *p_spatial) {
	return Object::cast_to<Fracture3D>(p_spatial) != nullptr;
}

String Fracture3DGizmoPlugin::get_gizmo_name() const {
	return "Fracture3D";
}

int Fracture3DGizmoPlugin::get_priority() const {
	return -1;
}

void Fracture3DGizmoPlugin::redraw(EditorNode3DGizmo *p_gizmo) {
	p_gizmo->clear();
	const Fracture3D *fracture = Object::cast_to<Fracture3D>(p_gizmo->get_node_3d());
	const Ref<Mesh> mesh = fracture->get_mesh();
	if (mesh.is_valid()) {
		const Ref<TriangleMesh> triangles = mesh->generate_triangle_mesh();
		if (triangles.is_valid()) {
			p_gizmo->add_collision_triangles(triangles);
		}
	}
	const Ref<FractureData3D> data = fracture->get_data();
	if (data.is_null() || !p_gizmo->is_selected() || fracture->get_preview_spread() > 0.0f) {
		return;
	}

	const PackedInt32Array anchored = fracture->get_anchored_pieces();
	const Vector<Vector3> &lines = data->get_crack_lines();
	const Vector<int> &pieces = data->get_crack_line_pieces();
	Vector<Vector3> free_lines;
	Vector<Vector3> anchored_lines;
	for (int i = 0; i < pieces.size(); i++) {
		Vector<Vector3> &target = anchored.has(pieces[i]) ? anchored_lines : free_lines;
		target.push_back(lines[i * 2]);
		target.push_back(lines[i * 2 + 1]);
	}
	if (!free_lines.is_empty()) {
		p_gizmo->add_lines(free_lines, get_material("fracture_cracks", p_gizmo));
	}
	if (!anchored_lines.is_empty()) {
		p_gizmo->add_lines(anchored_lines, get_material("fracture_anchored", p_gizmo));
	}
}

Fracture3DGizmoPlugin::Fracture3DGizmoPlugin() {
	create_material("fracture_cracks", Color(1.0, 0.62, 0.2));
	create_material("fracture_anchored", Color(0.35, 0.85, 1.0));
}

FractureEditorPlugin::FractureEditorPlugin() {
	Ref<Fracture3DGizmoPlugin> gizmo;
	gizmo.instantiate();
	add_node_3d_gizmo_plugin(gizmo);
}

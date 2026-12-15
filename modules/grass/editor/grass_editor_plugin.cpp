/**************************************************************************/
/*  grass_editor_plugin.cpp                                               */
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

#include "grass_editor_plugin.h"

#include "../grass_3d.h"
#include "../grass_interactor_3d.h"

#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/editor_string_names.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/scene/3d/node_3d_editor_plugin.h"
#include "editor/themes/editor_scale.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/tree.h"

bool GrassInteractor3DGizmoPlugin::has_gizmo(Node3D *p_spatial) {
	return Object::cast_to<GrassInteractor3D>(p_spatial) != nullptr;
}

String GrassInteractor3DGizmoPlugin::get_gizmo_name() const {
	return "GrassInteractor3D";
}

int GrassInteractor3DGizmoPlugin::get_priority() const {
	return -1;
}

void GrassInteractor3DGizmoPlugin::redraw(EditorNode3DGizmo *p_gizmo) {
	p_gizmo->clear();
	const GrassInteractor3D *interactor = Object::cast_to<GrassInteractor3D>(p_gizmo->get_node_3d());
	if (!interactor) {
		return;
	}
	const float radius = interactor->get_radius();
	Vector<Vector3> lines;
	const int steps = 48;
	for (int i = 0; i < steps; i++) {
		const float a = Math::TAU * i / steps;
		const float b = Math::TAU * (i + 1) / steps;
		const Vector2 p = Vector2(Math::cos(a), Math::sin(a)) * radius;
		const Vector2 q = Vector2(Math::cos(b), Math::sin(b)) * radius;
		lines.push_back(Vector3(p.x, 0, p.y));
		lines.push_back(Vector3(q.x, 0, q.y));
		lines.push_back(Vector3(p.x, p.y, 0));
		lines.push_back(Vector3(q.x, q.y, 0));
		lines.push_back(Vector3(0, p.x, p.y));
		lines.push_back(Vector3(0, q.x, q.y));
	}
	p_gizmo->add_lines(lines, get_material("grass_interactor", p_gizmo));
	p_gizmo->add_collision_segments(lines);
}

GrassInteractor3DGizmoPlugin::GrassInteractor3DGizmoPlugin() {
	create_material("grass_interactor", Color(0.45, 0.85, 0.3));
}

// Adds a row for p_node if it is, or holds, a mesh that matches the filter.
bool GrassExcludeDialog::_add_node(Node *p_node, TreeItem *p_parent) {
	const Grass3D *grass = ObjectDB::get_instance<Grass3D>(grass_id);
	const MeshInstance3D *mesh_instance = Object::cast_to<MeshInstance3D>(p_node);
	const bool is_ground = p_node == grass->get_parent();

	TreeItem *item = tree->create_item(p_parent);
	bool keep = false;
	for (int i = 0; i < p_node->get_child_count(false); i++) {
		keep = _add_node(p_node->get_child(i, false), item) || keep;
	}
	const String wanted = filter->get_text().strip_edges();
	const bool matches = wanted.is_empty() || String(p_node->get_name()).containsn(wanted);
	const bool has_mesh = mesh_instance && !is_ground && mesh_instance->get_mesh().is_valid();
	const bool holds_meshes = item->get_child_count() > 0;
	if (!keep && !(has_mesh && matches)) {
		memdelete(item);
		return false;
	}

	const NodePath path = grass->get_path_to(p_node);
	const bool tickable = !is_ground && (has_mesh || holds_meshes);
	// The mode first: setting it clears the cell.
	if (tickable) {
		item->set_cell_mode(0, TreeItem::CELL_MODE_CHECK);
		item->set_editable(0, true);
		item->set_checked(0, picked.has(path));
		if (holds_meshes) {
			item->set_tooltip_text(0, TTR("Ticking this takes every mesh under it too."));
		}
	}
	item->set_text(0, is_ground ? vformat(TTR("%s (the ground)"), p_node->get_name()) : String(p_node->get_name()));
	item->set_icon(0, EditorNode::get_singleton()->get_object_icon(p_node));
	item->set_metadata(0, path);
	return true;
}

void GrassExcludeDialog::_fill(const String &p_filter) {
	tree->clear();
	Node *root = EditorInterface::get_singleton()->get_edited_scene_root();
	if (root && ObjectDB::get_instance<Grass3D>(grass_id)) {
		_add_node(root, nullptr);
	}
}

void GrassExcludeDialog::_item_edited() {
	const TreeItem *item = tree->get_edited();
	if (!item) {
		return;
	}
	const NodePath path = item->get_metadata(0);
	if (item->is_checked(0)) {
		picked.insert(path);
	} else {
		picked.erase(path);
	}
}

void GrassExcludeDialog::_apply() {
	Grass3D *grass = ObjectDB::get_instance<Grass3D>(grass_id);
	if (!grass) {
		return;
	}
	const TypedArray<NodePath> before = grass->get_exclude_meshes();
	TypedArray<NodePath> after;
	// The ones already listed stay in their order.
	HashSet<NodePath> left;
	for (const NodePath &path : picked) {
		left.insert(path);
	}
	for (int i = 0; i < before.size(); i++) {
		const NodePath path = before[i];
		if (left.has(path)) {
			after.push_back(path);
			left.erase(path);
		}
	}
	for (const NodePath &path : left) {
		after.push_back(path);
	}
	if (after == before) {
		return;
	}
	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	undo_redo->create_action(TTR("Exclude Meshes from Grass"));
	undo_redo->add_do_property(grass, "exclude_meshes", after);
	undo_redo->add_do_method(grass, "notify_property_list_changed");
	undo_redo->add_undo_property(grass, "exclude_meshes", before);
	undo_redo->add_undo_method(grass, "notify_property_list_changed");
	undo_redo->commit_action();
}

void GrassExcludeDialog::ok_pressed() {
	_apply();
}

void GrassExcludeDialog::open(Grass3D *p_grass) {
	grass_id = p_grass->get_instance_id();
	picked.clear();
	const TypedArray<NodePath> paths = p_grass->get_exclude_meshes();
	for (int i = 0; i < paths.size(); i++) {
		picked.insert(paths[i]);
	}
	filter->clear();
	_fill(String());
	popup_centered_clamped(Size2(420, 560) * EDSCALE, 0.8);
}

GrassExcludeDialog::GrassExcludeDialog() {
	set_title(TTRC("Pick Meshes to Exclude from Grass"));
	VBoxContainer *content = memnew(VBoxContainer);
	add_child(content);

	filter = memnew(LineEdit);
	filter->set_placeholder(TTRC("Filter by name"));
	filter->set_clear_button_enabled(true);
	filter->connect(SceneStringName(text_changed), callable_mp(this, &GrassExcludeDialog::_fill));
	content->add_child(filter);

	tree = memnew(Tree);
	tree->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	tree->connect("item_edited", callable_mp(this, &GrassExcludeDialog::_item_edited));
	content->add_child(tree);
}

bool GrassInspectorPlugin::can_handle(Object *p_object) {
	return Object::cast_to<Grass3D>(p_object) != nullptr;
}

void GrassInspectorPlugin::_pick(ObjectID p_grass) {
	Grass3D *grass = ObjectDB::get_instance<Grass3D>(p_grass);
	if (grass && dialog) {
		dialog->open(grass);
	}
}

bool GrassInspectorPlugin::parse_property(Object *p_object, const Variant::Type p_type, const String &p_path, const PropertyHint p_hint, const String &p_hint_text, const BitField<PropertyUsageFlags> p_usage, const bool p_wide) {
	if (p_path == "exclude_meshes") {
		Button *button = memnew(Button);
		button->set_text(TTRC("Pick Meshes to Exclude..."));
		button->connect(SceneStringName(pressed), callable_mp(this, &GrassInspectorPlugin::_pick).bind(p_object->get_instance_id()));
		add_custom_control(button);
	}
	// The list itself stays below the button.
	return false;
}

GrassEditorPlugin::GrassEditorPlugin() {
	if (ClassDB::is_asosdot_class_group_yielded("grass")) {
		return;
	}
	Ref<GrassInteractor3DGizmoPlugin> gizmo;
	gizmo.instantiate();
	Node3DEditor::get_singleton()->add_gizmo_plugin(gizmo);

	GrassExcludeDialog *dialog = memnew(GrassExcludeDialog);
	EditorNode::get_singleton()->get_gui_base()->add_child(dialog);
	Ref<GrassInspectorPlugin> inspector;
	inspector.instantiate();
	inspector->set_dialog(dialog);
	add_inspector_plugin(inspector);
}

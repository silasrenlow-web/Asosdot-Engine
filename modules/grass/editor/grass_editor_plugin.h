/**************************************************************************/
/*  grass_editor_plugin.h                                                 */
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

#pragma once

#include "core/templates/hash_set.h"
#include "editor/inspector/editor_inspector.h"
#include "editor/plugins/editor_plugin.h"
#include "editor/scene/3d/node_3d_editor_gizmos.h"
#include "scene/gui/dialogs.h"

class Grass3D;
class LineEdit;
class Tree;
class TreeItem;

// Shows the size of a GrassInteractor3D, which has nothing to see of its own.
class GrassInteractor3DGizmoPlugin : public EditorNode3DGizmoPlugin {
	GDCLASS(GrassInteractor3DGizmoPlugin, EditorNode3DGizmoPlugin);

public:
	virtual bool has_gizmo(Node3D *p_spatial) override;
	virtual String get_gizmo_name() const override;
	virtual int get_priority() const override;
	virtual void redraw(EditorNode3DGizmo *p_gizmo) override;

	GrassInteractor3DGizmoPlugin();
};

// A tick list of the scene's meshes, for Grass3D's Exclude Meshes.
class GrassExcludeDialog : public ConfirmationDialog {
	GDCLASS(GrassExcludeDialog, ConfirmationDialog);

	LineEdit *filter = nullptr;
	Tree *tree = nullptr;
	ObjectID grass_id;
	HashSet<NodePath> picked;

	bool _add_node(Node *p_node, TreeItem *p_parent);
	void _fill(const String &p_filter);
	void _item_edited();
	void _apply();

protected:
	virtual void ok_pressed() override;

public:
	void open(Grass3D *p_grass);

	GrassExcludeDialog();
};

class GrassInspectorPlugin : public EditorInspectorPlugin {
	GDCLASS(GrassInspectorPlugin, EditorInspectorPlugin);

	GrassExcludeDialog *dialog = nullptr;

	void _pick(ObjectID p_grass);

public:
	virtual bool can_handle(Object *p_object) override;
	virtual bool parse_property(Object *p_object, const Variant::Type p_type, const String &p_path, const PropertyHint p_hint, const String &p_hint_text, const BitField<PropertyUsageFlags> p_usage, const bool p_wide = false) override;

	void set_dialog(GrassExcludeDialog *p_dialog) { dialog = p_dialog; }
};

class GrassEditorPlugin : public EditorPlugin {
	GDCLASS(GrassEditorPlugin, EditorPlugin);

public:
	virtual String get_plugin_name() const override { return "Grass3D"; }

	GrassEditorPlugin();
};

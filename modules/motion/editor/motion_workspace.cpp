/**************************************************************************/
/*  motion_workspace.cpp                                                  */
/**************************************************************************/
/*  Asosdot: the Motion tab, where cutscenes (.maa) are made.             */
/**************************************************************************/

#include "motion_workspace.h"

#include "../motion_player.h"
#include "motion_controls.h"
#include "motion_item_edit.h"
#include "motion_timeline.h"

#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "editor/animation/animation_camera_monitor.h"
#include "editor/animation/animation_graph_editor.h"
#include "editor/docks/editor_dock_manager.h"
#include "editor/docks/inspector_dock.h"
#include "editor/editor_node.h"
#include "editor/editor_string_names.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/gui/editor_bottom_panel.h"
#include "editor/gui/editor_file_dialog.h"
#include "editor/gui/editor_toaster.h"
#include "editor/scene/3d/node_3d_editor_plugin.h"
#include "editor/scene/3d/skeleton_3d_editor_plugin.h"
#include "editor/scene/scene_tree_editor.h"
#include "editor/settings/editor_settings.h"
#include "editor/themes/editor_scale.h"
#include "scene/3d/camera_3d.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/3d/skeleton_3d.h"
#include "scene/animation/animation_player.h"
#include "scene/gui/button.h"
#include "scene/gui/dialogs.h"
#include "scene/gui/item_list.h"
#include "scene/gui/label.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/menu_button.h"
#include "scene/gui/rich_text_label.h"
#include "scene/gui/separator.h"
#include "scene/gui/text_edit.h"
#include "scene/gui/tree.h"
#include "scene/main/scene_tree.h"
#include "scene/main/viewport.h"
#include "scene/main/window.h"
#include "scene/resources/animation_library.h"
#include "scene/resources/packed_scene.h"

namespace {

String unique_element_name(const Ref<MotionAnimation> &p_motion, const String &p_base) {
	String base = p_base.validate_node_name().replace(".", "_").replace(":", "_").replace("@", "_").replace("/", "_").replace("\"", "_").replace("%", "_").strip_edges();
	if (base.is_empty()) {
		base = "Element";
	}
	String name = base;
	int n = 2;
	while (p_motion->find_element(name) >= 0) {
		name = base + itos(n++);
	}
	return name;
}

} // namespace

// Preview.

MotionPlayer *MotionWorkspace::_get_preview() const {
	return ObjectDB::get_instance<MotionPlayer>(preview_id);
}

Node *MotionWorkspace::_get_scene_root() const {
	return EditorNode::get_singleton()->get_edited_scene();
}

void MotionWorkspace::_queue_rebuild() {
	rebuild_queued = true;
}

void MotionWorkspace::_end_preview() {
	applied_valid = false;
	MotionPlayer *preview = _get_preview();
	if (preview) {
		preview->preview_end();
		// Freed at the frame's end: the scene may be busy with its children now (a save, a close).
		preview->queue_free();
	}
	preview_id = ObjectID();
}

void MotionWorkspace::_update_preview() {
	rebuild_queued = false;
	Node *root = _get_scene_root();
	MotionPlayer *preview = _get_preview();
	if (!active || motion.is_null() || !root) {
		_end_preview();
		return;
	}
	if (preview && (preview->get_parent() != root || preview->get_motion() != motion)) {
		_end_preview();
		preview = nullptr;
	}
	if (!preview) {
		preview = memnew(MotionPlayer);
		preview->set_name("MotionPreview");
		preview->set_editor_preview(true);
		preview->set_show_subtitles(false);
		preview->set_motion(motion);
		root->add_child(preview, false, Node::INTERNAL_MODE_BACK);
		preview_id = preview->get_instance_id();
	}
	playhead = CLAMP(playhead, 0.0, motion->get_length());
	_rebuild_preview(preview);
	_update_list(true);
	timeline->update_rows();

	if (!String(pending_select).is_empty()) {
		// A new element of the cutscene's own: select it, to move it where it belongs.
		Node *node = preview->get_element_node(pending_select);
		pending_select = StringName();
		if (node) {
			EditorSelection *selection = EditorNode::get_singleton()->get_editor_selection();
			selection->clear();
			selection->add_node(node);
			EditorNode::get_singleton()->push_item(node);
		}
	}
	if (Node3DEditor::get_singleton()) {
		Node3DEditor::get_singleton()->update_all_gizmos();
	}
}

void MotionWorkspace::scene_saving() {
	// The scene is saved as the level has it, without the cutscene over it.
	_end_preview();
	_queue_rebuild();
}

void MotionWorkspace::scene_saved() {
	_queue_rebuild();
}

void MotionWorkspace::preview_changed() {
	change_count++;
	MotionPlayer *preview = _get_preview();
	if (preview) {
		_rebuild_preview(preview);
	} else {
		_queue_rebuild();
	}
}

// Undo.

bool MotionWorkspace::begin_edit() {
	ERR_FAIL_COND_V(motion.is_null(), false);
	if (editing) {
		return false;
	}
	edit_before = motion->duplicate(true);
	editing = true;
	return true;
}

void MotionWorkspace::commit_edit(const String &p_action) {
	if (!editing) {
		return;
	}
	editing = false;
	const Ref<MotionAnimation> after = motion->duplicate(true);
	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	// The cutscene's own history: its edits don't mark the level unsaved.
	undo_redo->create_action_for_history(p_action, EditorUndoRedoManager::GLOBAL_HISTORY, UndoRedo::MERGE_DISABLE, false, false);
	undo_redo->add_do_method(this, "_apply_snapshot", motion, after, 1);
	undo_redo->add_undo_method(this, "_apply_snapshot", motion, edit_before, -1);
	undo_redo->commit_action(false);
	edit_before.unref();
	version++;
	_changed();
}

void MotionWorkspace::cancel_edit() {
	if (!editing) {
		return;
	}
	editing = false;
	const Ref<MotionAnimation> before = edit_before;
	edit_before.unref();
	_apply_snapshot(motion, before, 0);
}

void MotionWorkspace::_apply_snapshot(const Ref<MotionAnimation> &p_target, const Ref<MotionAnimation> &p_snapshot, int p_version_step) {
	ERR_FAIL_COND(p_target.is_null() || p_snapshot.is_null());
	Ref<Animation> animation = p_snapshot->get_animation().is_valid() ? Ref<Animation>(p_snapshot->get_animation()->duplicate(true)) : Ref<Animation>();
	if (animation.is_null()) {
		animation.instantiate();
	}
	p_target->set_animation(animation);
	p_target->set_length(p_snapshot->get_length());
	p_target->set_fps(p_snapshot->get_fps());
	p_target->set_stage_scene(p_snapshot->get_stage_scene());
	p_target->set_fire_on_skip(p_snapshot->get_fire_on_skip());
	for (int list = 0; list < MotionAnimation::LIST_MAX; list++) {
		const MotionAnimation::ListType type = MotionAnimation::ListType(list);
		p_target->clear_items(type);
		for (int i = 0; i < p_snapshot->get_item_count(type); i++) {
			p_target->add_item(type, p_snapshot->get_item(type, i));
		}
	}
	if (p_target == motion) {
		version += p_version_step;
		_changed();
	}
}

void MotionWorkspace::_changed() {
	change_count++;
	_update_title();
	timeline->update_rows();
	if (graph && graph->is_visible()) {
		// An undo puts in another Animation.
		_set_graph_animation();
		graph->animation_changed();
	}
	if (item_edit->get_mode() != MotionItemEdit::MODE_NONE) {
		item_edit->refresh();
	}
	MotionPlayer *preview = _get_preview();
	if (preview && !editing) {
		_rebuild_preview(preview);
	} else {
		_queue_rebuild();
	}
	list_queued = true;
}

// Files.

void MotionWorkspace::_set_motion(const Ref<MotionAnimation> &p_motion) {
	_end_preview();
	if (editing) {
		cancel_edit();
	}
	motion = p_motion;
	change_count++;
	time_selection.active = false;
	worked_elements.clear();
	controls->set_actor(StringName());
	version = 0;
	saved_version = 0;
	dirty = false;
	playhead = 0.0;
	timeline->clear_selection();
	item_edit->edit_none();
	_update_title();
	_update_list(true);
	timeline->update_rows();
	_queue_rebuild();
	if (motion.is_valid()) {
		inspect_settings();
	}
}

void MotionWorkspace::edit_motion(const Ref<MotionAnimation> &p_motion) {
	if (p_motion == motion) {
		return;
	}
	if (is_dirty()) {
		pending_open = p_motion;
		pending_file_action = -2;
		discard_dialog->popup_centered();
		return;
	}
	_set_motion(p_motion);
}

void MotionWorkspace::new_motion() {
	Ref<MotionAnimation> created;
	created.instantiate();
	Node *root = _get_scene_root();
	if (root) {
		created->set_stage_scene(root->get_scene_file_path());
	}
	_set_motion(created);
}

Error MotionWorkspace::save_motion(const String &p_path) {
	ERR_FAIL_COND_V(motion.is_null(), ERR_UNCONFIGURED);
	const String path = p_path.is_empty() ? motion->get_path() : p_path;
	ERR_FAIL_COND_V(path.is_empty(), ERR_FILE_BAD_PATH);
	if (motion->get_path() != path) {
		motion->set_path(path, true);
	}
	const Error err = ResourceSaver::save(motion, path);
	if (err != OK) {
		show_message(vformat(TTR("Couldn't save the cutscene to \"%s\"."), path));
		return err;
	}
	EditorFileSystem::get_singleton()->update_file(path);
	saved_version = version;
	dirty = false;
	_update_title();
	return OK;
}

void MotionWorkspace::_file_menu_pressed(int p_id) {
	if ((p_id == FILE_NEW || p_id == FILE_OPEN) && is_dirty()) {
		pending_file_action = p_id;
		discard_dialog->popup_centered();
		return;
	}
	_do_file_action(p_id);
}

void MotionWorkspace::_do_file_action(int p_id) {
	switch (p_id) {
		case FILE_NEW:
			new_motion();
			break;
		case FILE_OPEN:
			open_dialog->popup_file_dialog();
			break;
		case FILE_SAVE:
			if (motion.is_valid() && !motion->get_path().is_empty() && !motion->get_path().contains("::")) {
				save_motion();
				break;
			}
			[[fallthrough]];
		case FILE_SAVE_AS: {
			if (motion.is_null()) {
				break;
			}
			String suggestion = motion->get_path();
			if (suggestion.is_empty()) {
				Node *root = _get_scene_root();
				const String scene = root ? root->get_scene_file_path() : String();
				suggestion = scene.is_empty() ? String("res://cutscene.maa") : scene.get_base_dir().path_join(scene.get_file().get_basename() + "_cutscene.maa");
			}
			save_dialog->set_current_path(suggestion);
			save_dialog->popup_file_dialog();
		} break;
		case FILE_SETTINGS:
			inspect_settings();
			break;
		case FILE_BAKE:
			_bake_pressed();
			break;
		case FILE_SHORTCUTS: {
			EditorNode::get_singleton()->show_shortcut_settings("motion_editor/");
		} break;
		case FILE_GUIDE:
			show_guide();
			break;
	}
}

void MotionWorkspace::_discard_confirmed() {
	if (pending_file_action == -2) {
		const Ref<MotionAnimation> next = pending_open;
		pending_open.unref();
		_set_motion(next);
	} else if (pending_file_action >= 0) {
		_do_file_action(pending_file_action);
	}
	pending_file_action = -1;
}

void MotionWorkspace::_open_chosen(const String &p_path) {
	const Ref<MotionAnimation> loaded = ResourceLoader::load(p_path);
	if (loaded.is_null()) {
		show_message(vformat(TTR("\"%s\" isn't a cutscene that can be opened."), p_path));
		return;
	}
	_set_motion(loaded);
}

void MotionWorkspace::_save_chosen(const String &p_path) {
	save_motion(p_path);
}

void MotionWorkspace::_open_stage() {
	if (motion.is_valid() && !motion->get_stage_scene().is_empty()) {
		EditorNode::get_singleton()->load_scene(motion->get_stage_scene());
	}
}

void MotionWorkspace::_update_title() {
	String text = TTR("Cutscene");
	if (motion.is_valid()) {
		const String path = motion->get_path();
		text = path.is_empty() ? TTR("[unsaved cutscene]") : path.get_file();
		if (is_dirty()) {
			text += "(*)";
		}
	}
	file_menu->set_text(text);
	title->set_text(motion.is_valid() ? text : TTR("No cutscene open"));

	Node *root = _get_scene_root();
	const String stage = motion.is_valid() ? motion->get_stage_scene() : String();
	const bool elsewhere = !stage.is_empty() && (!root || root->get_scene_file_path() != stage);
	stage_button->set_visible(elsewhere);
	if (elsewhere) {
		stage_button->set_text(vformat(TTR("Open %s"), stage.get_file()));
		stage_button->set_tooltip_text(vformat(TTR("This cutscene was made in %s. Open it to see it there."), stage));
	}
	PopupMenu *popup = file_menu->get_popup();
	for (int id : { FILE_SAVE, FILE_SAVE_AS, FILE_SETTINGS }) {
		popup->set_item_disabled(popup->get_item_index(id), motion.is_null());
	}
}

// Elements.

Ref<Texture2D> MotionWorkspace::get_element_icon(int p_element) const {
	if (motion.is_null() || p_element < 0 || p_element >= motion->get_item_count(MotionAnimation::LIST_ELEMENTS)) {
		return Ref<Texture2D>();
	}
	switch (int(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, p_element, "kind"))) {
		case MotionAnimation::KIND_ACTOR:
			return get_editor_theme_icon(SNAME("Skeleton3D"));
		case MotionAnimation::KIND_CAMERA:
			return get_editor_theme_icon(SNAME("Camera3D"));
		case MotionAnimation::KIND_POINT:
			return get_editor_theme_icon(SNAME("Marker3D"));
		default: {
			Node *node = get_element_node(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, p_element, "name"));
			return node ? EditorNode::get_singleton()->get_object_icon(node, "Node3D") : get_editor_theme_icon(SNAME("Node3D"));
		}
	}
}

Node *MotionWorkspace::get_element_node(const StringName &p_element) const {
	MotionPlayer *preview = _get_preview();
	if (preview && preview->is_active()) {
		return preview->get_element_node(p_element);
	}
	Node *root = _get_scene_root();
	if (!root || motion.is_null()) {
		return nullptr;
	}
	const int index = motion->find_element(p_element);
	if (index < 0) {
		return nullptr;
	}
	const NodePath path = motion->get_item_field(MotionAnimation::LIST_ELEMENTS, index, "path");
	return path.is_empty() ? nullptr : root->get_node_or_null(path);
}

bool MotionWorkspace::is_element_shown(const StringName &p_element) const {
	Node *node = get_element_node(p_element);
	for (TreeItem *item = element_tree->get_root() ? element_tree->get_root()->get_first_child() : nullptr; item; item = item->get_next()) {
		if (item->is_selected(0) && StringName(item->get_metadata(0)) == p_element) {
			return true;
		}
	}
	if (!node) {
		return false;
	}
	for (Node *selected : EditorNode::get_singleton()->get_editor_selection()->get_top_selected_node_list()) {
		// Its own nodes, not those of an element inside it.
		NodePath sub;
		const int element = const_cast<MotionWorkspace *>(this)->_element_for_node(selected, false, &sub);
		if (element >= 0 && StringName(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, element, "name")) == p_element) {
			return true;
		}
	}
	return false;
}

void MotionWorkspace::_elements_worked_on(const HashSet<StringName> &p_elements) {
	if (p_elements.is_empty()) {
		return; // Nothing selected for now: the next selection decides.
	}
	bool shared = false;
	for (const StringName &name : p_elements) {
		if (worked_elements.has(name)) {
			shared = true;
			break;
		}
	}
	if (!shared && !worked_elements.is_empty() && time_selection.active) {
		clear_time_selection();
	}
	worked_elements = p_elements;
}

void MotionWorkspace::_element_tree_empty_clicked(const Vector2 &p_position, MouseButton p_button) {
	if (p_button != MouseButton::LEFT) {
		return;
	}
	element_tree->deselect_all();
	EditorNode::get_singleton()->get_editor_selection()->clear();
	inspect_none();
	timeline->update_rows();
}

int MotionWorkspace::_get_selected_element() const {
	TreeItem *item = element_tree->get_selected();
	if (!item || motion.is_null()) {
		return -1;
	}
	return motion->find_element(item->get_metadata(0));
}

void MotionWorkspace::_update_list(bool p_force) {
	if (motion.is_null()) {
		if (element_tree->get_root()) {
			element_tree->clear();
		}
		listed_hash = 0;
		hint->set_text(TTR("Open or make a cutscene with the menu in the toolbar (the cutscene's name). It is made over the scene open now: the level."));
		return;
	}
	uint32_t hash = hash_murmur3_one_32(motion->get_item_count(MotionAnimation::LIST_ELEMENTS));
	for (int i = 0; i < motion->get_item_count(MotionAnimation::LIST_ELEMENTS); i++) {
		const StringName name = motion->get_item_field(MotionAnimation::LIST_ELEMENTS, i, "name");
		hash = hash_murmur3_one_32(String(name).hash(), hash);
		hash = hash_murmur3_one_32(int(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, i, "kind")), hash);
		hash = hash_murmur3_one_32(int(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, i, "source")), hash);
		hash = hash_murmur3_one_64(uint64_t(ObjectID(get_element_node(name) ? get_element_node(name)->get_instance_id() : ObjectID())), hash);
	}
	if (!p_force && hash == listed_hash) {
		return;
	}
	listed_hash = hash;

	HashSet<StringName> selected;
	for (TreeItem *item = element_tree->get_root() ? element_tree->get_root()->get_first_child() : nullptr; item; item = item->get_next()) {
		if (item->is_selected(0)) {
			selected.insert(item->get_metadata(0));
		}
	}
	updating_list = true;
	element_tree->clear();
	TreeItem *root = element_tree->create_item();
	const Color dim = get_theme_color(SceneStringName(font_color), SNAME("Label")) * Color(1, 1, 1, 0.55);
	for (int i = 0; i < motion->get_item_count(MotionAnimation::LIST_ELEMENTS); i++) {
		const StringName name = motion->get_item_field(MotionAnimation::LIST_ELEMENTS, i, "name");
		const bool owned = int(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, i, "source")) == MotionAnimation::SOURCE_OWNED;
		Node *node = get_element_node(name);
		TreeItem *item = element_tree->create_item(root);
		item->set_text(0, name);
		item->set_icon(0, get_element_icon(i));
		item->set_metadata(0, name);
		item->set_editable(0, true);
		if (owned) {
			item->set_text(1, TTR("own"));
			item->set_custom_color(1, dim);
			item->set_tooltip_text(0, TTR("The cutscene's own: made when it plays, freed when it ends."));
		} else if (!node) {
			item->set_text(1, TTR("missing"));
			item->set_custom_color(1, Color(1, 0.45, 0.4));
			item->set_tooltip_text(0, vformat(TTR("Not found in this scene by its path \"%s\". Its tracks are left out of the preview."), String(NodePath(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, i, "path")))));
		} else {
			item->set_tooltip_text(0, vformat(TTR("Found in the level: %s"), String(_get_scene_root()->get_path_to(node))));
		}
		if (selected.has(name)) {
			item->select(0);
		}
	}
	updating_list = false;
	hint->set_text(motion->get_item_count(MotionAnimation::LIST_ELEMENTS) == 0 ? TTR("Press Bind to pick what the cutscene moves from the scene (or click it in the viewer first). Add the cutscene's own cameras with +.") : String());
	hint->set_visible(!hint->get_text().is_empty());
}

void MotionWorkspace::_element_selected() {
	if (updating_list || motion.is_null()) {
		return;
	}
	EditorSelection *selection = EditorNode::get_singleton()->get_editor_selection();
	HashSet<StringName> picked;
	for (TreeItem *item = element_tree->get_root() ? element_tree->get_root()->get_first_child() : nullptr; item; item = item->get_next()) {
		if (item->is_selected(0)) {
			picked.insert(item->get_metadata(0));
		}
	}
	_elements_worked_on(picked);
	updating_list = true;
	selection->clear();
	Node *last = nullptr;
	StringName actor;
	for (TreeItem *item = element_tree->get_root() ? element_tree->get_root()->get_first_child() : nullptr; item; item = item->get_next()) {
		if (!item->is_selected(0)) {
			continue;
		}
		const StringName name = item->get_metadata(0);
		Node *node = get_element_node(name);
		const int index = motion->find_element(name);
		if (node && index >= 0 && int(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, index, "kind")) == MotionAnimation::KIND_ACTOR) {
			// A character is posed through its rig: its skeleton is what the viewer edits.
			// "(whole)" in the Controls list selects the actor itself.
			actor = String(actor).is_empty() ? name : actor;
			controls->set_actor(name);
			if (Skeleton3D *skeleton = controls->get_skeleton()) {
				node = skeleton;
			}
		}
		if (node) {
			selection->add_node(node);
			last = node;
		}
	}
	updating_list = false;
	if (last) {
		EditorNode::get_singleton()->push_item(last);
	} else if (_get_selected_element() >= 0) {
		inspect_item(MotionAnimation::LIST_ELEMENTS, _get_selected_element());
	}
	timeline->update_rows();
}

void MotionWorkspace::_element_edited() {
	TreeItem *item = element_tree->get_edited();
	if (!item || motion.is_null()) {
		return;
	}
	const int index = motion->find_element(item->get_metadata(0));
	const String name = item->get_text(0).strip_edges();
	if (index < 0 || name == String(StringName(item->get_metadata(0)))) {
		return;
	}
	begin_edit();
	if (motion->rename_element(index, name) != OK) {
		cancel_edit();
		show_message(TTR("That name is taken, or can't start a track path (it may not hold . : @ / \" %)."));
		callable_mp(this, &MotionWorkspace::_update_list).call_deferred(true);
		return;
	}
	commit_edit(TTR("Rename Element"));
}

void MotionWorkspace::_element_activated() {
	const int index = _get_selected_element();
	if (index >= 0) {
		inspect_item(MotionAnimation::LIST_ELEMENTS, index);
	}
}

void MotionWorkspace::_settings_pressed() {
	_element_activated();
}

void MotionWorkspace::_editor_selection_changed() {
	if (updating_list || !active || motion.is_null()) {
		return;
	}
	// Follow the editor's selection in the list. An empty selection leaves the list as it is:
	// showing a clip or a key in the Inspector clears it, and the element's tracks should stay.
	const List<Node *> selected = EditorNode::get_singleton()->get_editor_selection()->get_top_selected_node_list();
	if (selected.is_empty()) {
		// Clicked off in the viewer: nothing is selected. (Showing a clip or a key in the Inspector
		// also empties it, and the element's tracks should stay then.)
		if (InspectorDock::get_inspector_singleton()->get_edited_object() != item_edit) {
			updating_list = true;
			element_tree->deselect_all();
			updating_list = false;
			timeline->update_rows();
		}
		return;
	}
	// The elements the selected nodes are in: the nearest one around each (a character riding in a
	// helicopter is the character's, not the helicopter's).
	HashSet<StringName> owners;
	// Every selected node, not only the top ones: a character selected with the helicopter it
	// rides in is worked on too.
	for (Node *n : EditorNode::get_singleton()->get_editor_selection()->get_full_selected_node_list()) {
		NodePath sub;
		const int element = _element_for_node(n, false, &sub);
		if (element >= 0) {
			owners.insert(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, element, "name"));
		}
	}
	_remember_applied(true);
	_elements_worked_on(owners);
	updating_list = true;
	for (TreeItem *item = element_tree->get_root() ? element_tree->get_root()->get_first_child() : nullptr; item; item = item->get_next()) {
		const bool on = owners.has(StringName(item->get_metadata(0)));
		if (on) {
			item->select(0);
		} else {
			item->deselect(0);
		}
	}
	updating_list = false;
	// Clicking a character in the viewer poses it.
	for (Node *n : selected) {
		const StringName actor = controls->find_actor_of(n);
		if (!String(actor).is_empty()) {
			controls->set_actor(actor);
			break;
		}
	}
	timeline->update_rows();
}

bool MotionWorkspace::is_track_shown(int p_track) const {
	if (motion.is_null() || String(controls->get_actor()).is_empty() || motion->get_track_element(p_track) != controls->get_actor() || !controls->has_selected_controls()) {
		return true;
	}
	return controls->is_track_of_selected(motion->get_animation()->track_get_path(p_track));
}

void MotionWorkspace::key_bones(Skeleton3D *p_skeleton, const PackedInt32Array &p_bones) {
	Vector<int> bones;
	for (int bone : p_bones) {
		bones.push_back(bone);
	}
	keying_insert_bones(p_skeleton, bones, true, true, false, false);
}

// Whether a skeleton is the node's own: in it, and not inside another element (or another node
// being bound with it). A helicopter carrying a character is not an actor; the character is.
bool MotionWorkspace::_has_own_skeleton(Node *p_node, const LocalVector<Node *> &p_binding) const {
	if (Object::cast_to<Skeleton3D>(p_node)) {
		return true;
	}
	HashSet<Node *> others;
	for (Node *n : p_binding) {
		others.insert(n);
	}
	if (motion.is_valid()) {
		for (const String &name : motion->get_element_names()) {
			if (Node *n = get_element_node(name)) {
				others.insert(n);
			}
		}
	}
	others.erase(p_node);
	for (const Variant &found : p_node->find_children("*", "Skeleton3D", true, false)) {
		Node *skeleton = Object::cast_to<Node>(found);
		bool own = true;
		for (Node *n = skeleton; n && n != p_node; n = n->get_parent()) {
			if (others.has(n)) {
				own = false;
				break;
			}
		}
		if (own) {
			return true;
		}
	}
	return false;
}

int MotionWorkspace::_add_element_for(Node *p_node, const LocalVector<Node *> &p_binding) {
	Node *root = _get_scene_root();
	ERR_FAIL_NULL_V(root, -1);
	MotionAnimation::ElementKind kind = MotionAnimation::KIND_NODE;
	if (Object::cast_to<Camera3D>(p_node)) {
		kind = MotionAnimation::KIND_CAMERA;
	} else if (_has_own_skeleton(p_node, p_binding)) {
		kind = MotionAnimation::KIND_ACTOR;
	}
	NodePath path;
	if (p_node->is_unique_name_in_owner() && p_node->get_owner() == root) {
		path = NodePath("%" + String(p_node->get_name()));
	} else {
		path = root->get_path_to(p_node);
	}
	const String name = unique_element_name(motion, p_node == root ? String("Level") : String(p_node->get_name()));
	return motion->add_element(name, kind, path);
}

void MotionWorkspace::bind_nodes(const Array &p_nodes) {
	Node *root = _get_scene_root();
	if (motion.is_null() || !root) {
		return;
	}
	const bool own = begin_edit();
	int added = 0;
	LocalVector<Node *> binding;
	for (const Variant &entry : p_nodes) {
		Node *node = Object::cast_to<Node>(entry.get_validated_object());
		if (!node && entry.get_type() == Variant::NODE_PATH) {
			node = get_tree()->get_root()->get_node_or_null(NodePath(entry));
		}
		if (node && (node == root || root->is_ancestor_of(node))) {
			binding.push_back(node);
		}
	}
	for (Node *node : binding) {
		bool known = false;
		for (const String &name : motion->get_element_names()) {
			if (get_element_node(name) == node) {
				known = true;
			}
		}
		if (!known && _add_element_for(node, binding) >= 0) {
			added++;
		}
	}
	// An actor that carries a character bound now, and has no skeleton of its own, is a node.
	for (int i = 0; added > 0 && i < motion->get_item_count(MotionAnimation::LIST_ELEMENTS); i++) {
		if (int(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, i, "kind")) != MotionAnimation::KIND_ACTOR) {
			continue;
		}
		Node *node = get_element_node(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, i, "name"));
		if (node && !_has_own_skeleton(node, binding)) {
			motion->set_item_field(MotionAnimation::LIST_ELEMENTS, i, "kind", MotionAnimation::KIND_NODE);
		}
	}
	if (!own) {
		return;
	}
	if (added > 0) {
		commit_edit(added == 1 ? TTR("Bind Element") : TTR("Bind Elements"));
	} else {
		cancel_edit();
	}
}

void MotionWorkspace::_bind_selected() {
	Array nodes;
	for (Node *node : EditorNode::get_singleton()->get_editor_selection()->get_top_selected_node_list()) {
		nodes.push_back(node);
	}
	if (nodes.is_empty()) {
		// Nothing picked in the viewer: pick from the scene's nodes.
		if (motion.is_valid() && _get_scene_root()) {
			bind_dialog->popup_scenetree_dialog();
		}
		return;
	}
	bind_nodes(nodes);
}

void MotionWorkspace::_bind_chosen(const NodePath &p_path) {
	Node *node = get_tree()->get_root()->get_node_or_null(p_path);
	if (node) {
		Array nodes;
		nodes.push_back(node);
		bind_nodes(nodes);
	}
}

void MotionWorkspace::_apply_full_space(bool p_full) {
	// The tab takes the whole window: the side docks make way (the Inspector stays, it is where
	// keys, clips and settings are edited) and the bottom panel closes. Leaving gives them back.
	EditorDockManager::get_singleton()->set_side_docks_hidden(p_full, p_full ? InspectorDock::get_singleton() : nullptr);
	EditorBottomPanel *bottom = EditorNode::get_bottom_panel();
	if (!bottom) {
		return;
	}
	if (p_full) {
		saved_bottom_tab = bottom->get_current_tab();
		bottom->hide_bottom_panel();
	} else if (saved_bottom_tab >= 0) {
		if (bottom->get_current_tab() == -1 && saved_bottom_tab < bottom->get_tab_count()) {
			bottom->set_current_tab(saved_bottom_tab);
		}
		saved_bottom_tab = -1;
	}
}

Transform3D MotionWorkspace::_view_transform(float p_ahead) const {
	Transform3D view;
	if (Node3DEditor::get_singleton()) {
		Camera3D *camera = Node3DEditor::get_singleton()->get_editor_viewport(0)->get_camera_3d();
		if (camera) {
			view = camera->get_global_transform();
		}
	}
	if (p_ahead > 0.0) {
		view.origin -= view.basis.get_column(2).normalized() * p_ahead;
		view.basis = Basis();
	}
	// Owned elements sit in the stage, under the scene's root.
	Node3D *root = Object::cast_to<Node3D>(_get_scene_root());
	return root ? root->get_global_transform().affine_inverse() * view : view;
}

int MotionWorkspace::_add_owned(MotionAnimation::ElementKind p_kind, const String &p_name, const Ref<PackedScene> &p_scene) {
	const bool own = begin_edit();
	const String name = unique_element_name(motion, p_name);
	const int index = motion->add_element(name, p_kind);
	motion->set_item_field(MotionAnimation::LIST_ELEMENTS, index, "source", MotionAnimation::SOURCE_OWNED);
	motion->set_item_field(MotionAnimation::LIST_ELEMENTS, index, "transform", _view_transform(p_kind == MotionAnimation::KIND_CAMERA ? 0.0 : 4.0));
	if (p_scene.is_valid()) {
		motion->set_item_field(MotionAnimation::LIST_ELEMENTS, index, "scene", p_scene);
	}
	if (own) {
		commit_edit(vformat(TTR("Add %s"), name));
	}
	pending_select = name;
	return index;
}

void MotionWorkspace::_add_menu_pressed(int p_id) {
	if (motion.is_null()) {
		return;
	}
	switch (p_id) {
		case ADD_CAMERA:
			_add_owned(MotionAnimation::KIND_CAMERA, "Camera", Ref<PackedScene>());
			break;
		case ADD_POINT:
			_add_owned(MotionAnimation::KIND_POINT, "Point", Ref<PackedScene>());
			break;
		case ADD_SCENE:
			scene_dialog->popup_file_dialog();
			break;
	}
}

void MotionWorkspace::_scene_chosen(const String &p_path) {
	const Ref<PackedScene> scene = ResourceLoader::load(p_path);
	if (scene.is_null()) {
		show_message(vformat(TTR("\"%s\" isn't a scene."), p_path));
		return;
	}
	_add_owned(MotionAnimation::KIND_NODE, p_path.get_file().get_basename(), scene);
}

void MotionWorkspace::_remove_selected() {
	const int index = _get_selected_element();
	if (index < 0) {
		return;
	}
	const StringName name = motion->get_item_field(MotionAnimation::LIST_ELEMENTS, index, "name");
	begin_edit();
	// Its tracks, its on/off lane and its sounds' attachment go with it.
	Ref<Animation> animation = motion->get_animation();
	for (int t = animation->get_track_count() - 1; t >= 0; t--) {
		if (motion->get_track_element(t) == name) {
			animation->remove_track(t);
		}
	}
	const int lane = motion->find_switch(name);
	if (lane >= 0) {
		motion->remove_item(MotionAnimation::LIST_SWITCHES, lane);
	}
	for (int i = 0; i < motion->get_item_count(MotionAnimation::LIST_SOUNDS); i++) {
		if (StringName(motion->get_item_field(MotionAnimation::LIST_SOUNDS, i, "attach")) == name) {
			motion->set_item_field(MotionAnimation::LIST_SOUNDS, i, "attach", StringName());
		}
	}
	motion->remove_item(MotionAnimation::LIST_ELEMENTS, index);
	commit_edit(vformat(TTR("Remove %s"), name));
	inspect_none();
}

Variant MotionWorkspace::_list_drag_data(const Point2 &p_point) {
	return Variant();
}

bool MotionWorkspace::_list_can_drop(const Point2 &p_point, const Variant &p_data) const {
	const Dictionary data = p_data;
	return motion.is_valid() && String(data.get("type", String())) == "nodes";
}

void MotionWorkspace::_list_drop(const Point2 &p_point, const Variant &p_data) {
	const Dictionary data = p_data;
	bind_nodes(data["nodes"]);
}

void MotionWorkspace::_sync_owned_transforms() {
	// A cutscene camera moved in the viewer stays where it was put, as long as it has no keys
	// of its own (then the keys say where it is).
	MotionPlayer *preview = _get_preview();
	if (!preview || !preview->is_active() || motion.is_null() || editing) {
		return;
	}
	const Ref<Animation> animation = motion->get_animation();
	bool own = false;
	for (int i = 0; i < motion->get_item_count(MotionAnimation::LIST_ELEMENTS); i++) {
		if (int(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, i, "source")) != MotionAnimation::SOURCE_OWNED) {
			continue;
		}
		const StringName name = motion->get_item_field(MotionAnimation::LIST_ELEMENTS, i, "name");
		Node3D *node = Object::cast_to<Node3D>(preview->get_element_node(name));
		if (!node) {
			continue;
		}
		const NodePath own_path = NodePath(String(name));
		if (animation.is_valid() && (animation->find_track(own_path, Animation::TYPE_POSITION_3D) >= 0 || animation->find_track(own_path, Animation::TYPE_ROTATION_3D) >= 0)) {
			continue;
		}
		const Transform3D stored = motion->get_item_field(MotionAnimation::LIST_ELEMENTS, i, "transform");
		if (stored.is_equal_approx(node->get_transform())) {
			continue;
		}
		if (!own) {
			own = begin_edit();
		}
		motion->set_item_field(MotionAnimation::LIST_ELEMENTS, i, "transform", node->get_transform());
	}
	if (own) {
		commit_edit(TTR("Move Cutscene Element"));
	}
}

void MotionWorkspace::_history_changed() {
	// Emitted when an action is committed (not on undo or redo, which emit version_changed).
	if (!active || motion.is_null() || auto_key_queued || auto_keying) {
		// Auto Key's own commit: looking again would key forever when the keyed pose can't be shown exactly.
		return;
	}
	auto_key_queued = true;
	callable_mp(this, &MotionWorkspace::_after_commit).call_deferred();
}

void MotionWorkspace::_after_commit() {
	auto_key_queued = false;
	if (!active || motion.is_null()) {
		return;
	}
	if (auto_key && !editing && !is_playing()) {
		LocalVector<LivePose> changes;
		_unkeyed_changes(changes);
		// The camera being piloted moves with the view all the time: Key keys it.
		Camera3D *piloted = pilot ? ObjectDB::get_instance<Camera3D>(pilot_camera) : nullptr;
		for (uint32_t i = 0; i < changes.size(); i++) {
			if (piloted && changes[i].node == piloted->get_instance_id()) {
				changes.remove_at(i--);
			}
		}
		if (!changes.is_empty()) {
			const bool own = begin_edit();
			_key_live_changes(changes);
			if (own) {
				auto_keying = true;
				commit_edit(TTR("Auto Key"));
				auto_keying = false;
			}
			// What is on screen is keyed now: a pose the keys can't show exactly (between frames) isn't a new change.
			_remember_applied();
		}
	}
	_sync_owned_transforms();
}

// Unkeyed changes.

void MotionWorkspace::_update_live_targets() {
	if (live_targets_version == change_count) {
		return;
	}
	live_targets_version = change_count;
	live_nodes.clear();
	live_skeletons.clear();
	if (motion.is_null()) {
		return;
	}
	HashSet<ObjectID> seen;
	const auto add_node = [&](Node *p_node) {
		if (Object::cast_to<Node3D>(p_node) && !seen.has(p_node->get_instance_id())) {
			seen.insert(p_node->get_instance_id());
			live_nodes.push_back(p_node->get_instance_id());
		}
	};
	for (int i = 0; i < motion->get_item_count(MotionAnimation::LIST_ELEMENTS); i++) {
		Node *node = get_element_node(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, i, "name"));
		if (!node) {
			continue;
		}
		add_node(node);
		// The skeletons in it: a character's bones.
		TypedArray<Node> skeletons = node->find_children("*", "Skeleton3D", true, false);
		if (Object::cast_to<Skeleton3D>(node)) {
			skeletons.push_back(node);
		}
		for (int s = 0; s < skeletons.size(); s++) {
			Node *skeleton = Object::cast_to<Node>(skeletons[s]);
			if (skeleton && !seen.has(skeleton->get_instance_id())) {
				seen.insert(skeleton->get_instance_id());
				live_skeletons.push_back(skeleton->get_instance_id());
			}
		}
	}
	// Nodes inside elements that have transform tracks.
	const Ref<Animation> animation = motion->get_animation();
	for (int t = 0; animation.is_valid() && t < animation->get_track_count(); t++) {
		const Animation::TrackType type = animation->track_get_type(t);
		if ((type == Animation::TYPE_POSITION_3D || type == Animation::TYPE_ROTATION_3D || type == Animation::TYPE_SCALE_3D) && animation->track_get_path(t).get_subname_count() == 0) {
			add_node(_track_node(animation->track_get_path(t)));
		}
	}
}

void MotionWorkspace::_capture_live(LocalVector<LivePose> &r_poses) {
	_update_live_targets();
	r_poses.clear();
	for (const ObjectID &id : live_nodes) {
		if (Node3D *node = ObjectDB::get_instance<Node3D>(id)) {
			LivePose pose;
			pose.node = id;
			pose.transform = node->get_transform();
			r_poses.push_back(pose);
		}
	}
	// Selected nodes inside an element (a prop in a character's hand).
	for (Node *selected : EditorNode::get_singleton()->get_editor_selection()->get_top_selected_node_list()) {
		NodePath sub;
		Node3D *node = Object::cast_to<Node3D>(selected);
		if (node && !live_nodes.has(node->get_instance_id()) && _element_for_node(node, false, &sub) >= 0) {
			LivePose pose;
			pose.node = node->get_instance_id();
			pose.transform = node->get_transform();
			r_poses.push_back(pose);
		}
	}
	for (const ObjectID &id : live_skeletons) {
		Skeleton3D *skeleton = ObjectDB::get_instance<Skeleton3D>(id);
		if (!skeleton) {
			continue;
		}
		for (int bone = 0; bone < skeleton->get_bone_count(); bone++) {
			LivePose pose;
			pose.node = id;
			pose.bone = bone;
			pose.position = skeleton->get_bone_pose_position(bone);
			pose.rotation = skeleton->get_bone_pose_rotation(bone);
			pose.scale = skeleton->get_bone_pose_scale(bone);
			r_poses.push_back(pose);
		}
	}
}

static uint64_t live_pose_key(const ObjectID &p_node, int p_bone) {
	return hash_murmur3_one_64(uint64_t(p_node), hash_murmur3_one_32(uint32_t(p_bone + 1)));
}

void MotionWorkspace::_remember_applied(bool p_add_only) {
	MotionPlayer *preview = _get_preview();
	if (!preview || !preview->is_active()) {
		applied_valid = false;
		return;
	}
	if (!p_add_only || !applied_valid) {
		_capture_live(applied);
		applied_valid = true;
		return;
	}
	// A node selected now: what it is now is what the preview left it as.
	LocalVector<LivePose> live;
	_capture_live(live);
	HashSet<uint64_t> known;
	for (const LivePose &pose : applied) {
		known.insert(live_pose_key(pose.node, pose.bone));
	}
	for (const LivePose &pose : live) {
		if (!known.has(live_pose_key(pose.node, pose.bone))) {
			applied.push_back(pose);
		}
	}
}

void MotionWorkspace::_unkeyed_changes(LocalVector<LivePose> &r_changes) {
	r_changes.clear();
	if (!applied_valid) {
		return;
	}
	HashMap<uint64_t, uint32_t> index;
	for (uint32_t i = 0; i < applied.size(); i++) {
		index[live_pose_key(applied[i].node, applied[i].bone)] = i;
	}
	LocalVector<LivePose> live;
	_capture_live(live);
	for (const LivePose &pose : live) {
		const uint32_t *found = index.getptr(live_pose_key(pose.node, pose.bone));
		if (!found) {
			continue;
		}
		const LivePose &was = applied[*found];
		const bool same = pose.bone < 0 ? pose.transform.is_equal_approx(was.transform) : (pose.position.is_equal_approx(was.position) && (pose.rotation.is_equal_approx(was.rotation) || pose.rotation.is_equal_approx(-was.rotation)) && pose.scale.is_equal_approx(was.scale));
		if (!same) {
			r_changes.push_back(pose);
		}
	}
}

void MotionWorkspace::_put_back(const LocalVector<LivePose> &p_changes) {
	for (const LivePose &pose : p_changes) {
		if (pose.bone < 0) {
			if (Node3D *node = ObjectDB::get_instance<Node3D>(pose.node)) {
				node->set_transform(pose.transform);
			}
		} else if (Skeleton3D *skeleton = ObjectDB::get_instance<Skeleton3D>(pose.node)) {
			if (pose.bone < skeleton->get_bone_count()) {
				skeleton->set_bone_pose_position(pose.bone, pose.position);
				skeleton->set_bone_pose_rotation(pose.bone, pose.rotation);
				skeleton->set_bone_pose_scale(pose.bone, pose.scale);
			}
		}
	}
}

void MotionWorkspace::_rebuild_preview(MotionPlayer *p_preview) {
	LocalVector<LivePose> changes;
	if (p_preview->is_active()) {
		_unkeyed_changes(changes);
	}
	p_preview->preview_rebuild(playhead);
	_remember_applied();
	_put_back(changes);
}

void MotionWorkspace::begin_sampling() {
	if (sampling_depth++ == 0) {
		_unkeyed_changes(sampling_changes);
	}
}

void MotionWorkspace::end_sampling() {
	ERR_FAIL_COND(sampling_depth <= 0);
	if (--sampling_depth == 0) {
		_put_back(sampling_changes);
		sampling_changes.clear();
	}
}

PackedStringArray MotionWorkspace::get_unkeyed_changes() {
	PackedStringArray result;
	LocalVector<LivePose> changes;
	_unkeyed_changes(changes);
	Node *root = _get_scene_root();
	for (const LivePose &pose : changes) {
		Node *node = ObjectDB::get_instance<Node>(pose.node);
		if (!node || !root) {
			continue;
		}
		String path = String(root->get_path_to(node));
		if (pose.bone >= 0) {
			path += ":" + Object::cast_to<Skeleton3D>(node)->get_bone_name(pose.bone);
		}
		result.push_back(path);
	}
	return result;
}

// Keys what was moved by hand, at the playhead: what changed, and what already has keys.
void MotionWorkspace::_key_live_changes(const LocalVector<LivePose> &p_changes) {
	HashMap<uint64_t, uint32_t> index;
	for (uint32_t i = 0; i < applied.size(); i++) {
		index[live_pose_key(applied[i].node, applied[i].bone)] = i;
	}
	const Ref<Animation> animation = motion->get_animation();
	for (const LivePose &pose : p_changes) {
		Node *node = ObjectDB::get_instance<Node>(pose.node);
		NodePath sub;
		const int element = node ? _element_for_node(node, false, &sub) : -1;
		const uint32_t *found = index.getptr(live_pose_key(pose.node, pose.bone));
		if (element < 0 || !found) {
			continue;
		}
		const LivePose &was = applied[*found];
		const StringName name = motion->get_item_field(MotionAnimation::LIST_ELEMENTS, element, "name");
		Vector<StringName> subnames;
		Vector3 position;
		Quaternion rotation;
		Vector3 scale;
		bool moved, turned, scaled;
		if (pose.bone >= 0) {
			Skeleton3D *skeleton = Object::cast_to<Skeleton3D>(node);
			subnames.push_back(skeleton->get_bone_name(pose.bone));
			position = pose.position / skeleton->get_motion_scale();
			rotation = pose.rotation;
			scale = pose.scale;
			moved = !pose.position.is_equal_approx(was.position);
			turned = !pose.rotation.is_equal_approx(was.rotation) && !pose.rotation.is_equal_approx(-was.rotation);
			scaled = !pose.scale.is_equal_approx(was.scale);
		} else {
			position = pose.transform.origin;
			rotation = pose.transform.basis.get_rotation_quaternion();
			scale = pose.transform.basis.get_scale();
			moved = !position.is_equal_approx(was.transform.origin);
			turned = !pose.transform.basis.orthonormalized().is_equal_approx(was.transform.basis.orthonormalized());
			scaled = !scale.is_equal_approx(was.transform.basis.get_scale());
		}
		const NodePath path = _make_path(name, sub, subnames);
		if (moved || animation->find_track(path, Animation::TYPE_POSITION_3D) >= 0) {
			_insert_key(path, Animation::TYPE_POSITION_3D, position);
		}
		if (turned || animation->find_track(path, Animation::TYPE_ROTATION_3D) >= 0) {
			_insert_key(path, Animation::TYPE_ROTATION_3D, rotation);
		}
		if (scaled || animation->find_track(path, Animation::TYPE_SCALE_3D) >= 0) {
			_insert_key(path, Animation::TYPE_SCALE_3D, scale);
		}
	}
}

void MotionWorkspace::set_auto_key(bool p_auto_key) {
	auto_key = p_auto_key;
	auto_key_button->set_pressed_no_signal(auto_key);
}

// Keys.

NodePath MotionWorkspace::_make_path(const StringName &p_element, const NodePath &p_sub, const Vector<StringName> &p_subnames) const {
	Vector<StringName> names;
	if (!String(p_element).is_empty()) {
		names.push_back(p_element);
	}
	for (int i = 0; i < p_sub.get_name_count(); i++) {
		if (p_sub.get_name(i) != StringName(".")) {
			names.push_back(p_sub.get_name(i));
		}
	}
	if (names.is_empty()) {
		names.push_back(".");
	}
	return NodePath(names, p_subnames, false);
}

int MotionWorkspace::_element_for_node(Node *p_node, bool p_add, NodePath *r_sub_path) {
	Node *root = _get_scene_root();
	if (!p_node || motion.is_null()) {
		return -1;
	}
	// The nearest element around the node.
	for (Node *n = p_node; n; n = n->get_parent()) {
		for (int i = 0; i < motion->get_item_count(MotionAnimation::LIST_ELEMENTS); i++) {
			if (get_element_node(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, i, "name")) == n) {
				*r_sub_path = n->get_path_to(p_node);
				return i;
			}
		}
		if (n == root) {
			break;
		}
	}
	if (!p_add || !root || (p_node != root && !root->is_ancestor_of(p_node))) {
		return -1;
	}
	// A new element: the nearest instanced scene around it (a character, a prop), or the node.
	Node *element_node = p_node;
	for (Node *n = p_node; n && n != root; n = n->get_parent()) {
		if (!n->get_scene_file_path().is_empty()) {
			element_node = n;
			break;
		}
	}
	const int index = _add_element_for(element_node);
	if (index >= 0) {
		*r_sub_path = element_node->get_path_to(p_node);
	}
	return index;
}

int MotionWorkspace::_ensure_track(const NodePath &p_path, Animation::TrackType p_type, const Variant &p_value) {
	Ref<Animation> animation = motion->get_animation();
	int track = animation->find_track(p_path, p_type);
	if (track >= 0) {
		return track;
	}
	// After Auto Smooth, new motion moves smoothly too.
	bool smooth = false;
	for (int t = 0; t < animation->get_track_count() && !smooth; t++) {
		smooth = MotionFalloff::is_motion_track(animation, t) && animation->track_get_interpolation_type(t) == Animation::INTERPOLATION_CUBIC;
	}
	track = animation->add_track(p_type);
	animation->track_set_path(track, p_path);
	if (p_type == Animation::TYPE_VALUE) {
		animation->value_track_set_update_mode(track, Animation::is_variant_interpolatable(p_value) ? Animation::UPDATE_CONTINUOUS : Animation::UPDATE_DISCRETE);
	}
	if (smooth && p_type != Animation::TYPE_VALUE) {
		animation->track_set_interpolation_type(track, Animation::INTERPOLATION_CUBIC);
	}
	return track;
}

void MotionWorkspace::_insert_key(const NodePath &p_path, Animation::TrackType p_type, const Variant &p_value) {
	Ref<Animation> animation = motion->get_animation();
	const double time = snap_time(playhead);
	if (time_selection.contains(time)) {
		// A motion edit: the change made at the playhead spreads over the selection.
		const int found = animation->find_track(p_path, p_type);
		const Variant from = found >= 0 && animation->track_get_key_count(found) > 0 ? MotionFalloff::track_value(animation, found, time) : _track_original(p_path, p_type);
		if (from.get_type() != Variant::NIL) {
			const int track = _ensure_track(p_path, p_type, p_value);
			MotionFalloff::apply_change(animation, track, time_selection, time, 1.0 / MAX(1.0, motion->get_fps()), from, p_value);
			return;
		}
		// What it was before is unknown: a plain key.
	}
	const int track = _ensure_track(p_path, p_type, p_value);
	const int existing = animation->track_find_key(track, time, Animation::FIND_MODE_APPROX);
	if (existing >= 0) {
		animation->track_set_key_value(track, existing, p_value);
	} else {
		animation->track_insert_key(track, time, p_value);
	}
}

void MotionWorkspace::keying_insert_property(Object *p_object, const String &p_property, const Variant &p_value) {
	Node *node = Object::cast_to<Node>(p_object);
	if (motion.is_null()) {
		show_message(TTR("Open or make a cutscene first."));
		return;
	}
	if (!node) {
		show_message(TTR("The Motion tab keys properties of nodes in the open scene."));
		return;
	}
	const bool own = begin_edit();
	NodePath sub;
	const int element = _element_for_node(node, true, &sub);
	if (element < 0) {
		if (own) {
			cancel_edit();
		}
		show_message(TTR("This node isn't in the open scene, so the cutscene can't key it."));
		return;
	}
	const StringName name = motion->get_item_field(MotionAnimation::LIST_ELEMENTS, element, "name");
	const PackedStringArray parts = p_property.split("/");
	Skeleton3D *skeleton = Object::cast_to<Skeleton3D>(node);
	Node3D *node_3d = Object::cast_to<Node3D>(node);
	MeshInstance3D *mesh = Object::cast_to<MeshInstance3D>(node);
	if (skeleton && parts.size() == 3 && parts[0] == "bones" && parts[1].is_valid_int()) {
		const int bone = parts[1].to_int();
		Vector<StringName> subnames;
		subnames.push_back(skeleton->get_bone_name(bone));
		const NodePath path = _make_path(name, sub, subnames);
		if (parts[2] == "position") {
			_insert_key(path, Animation::TYPE_POSITION_3D, Vector3(p_value) / skeleton->get_motion_scale());
		} else if (parts[2] == "rotation") {
			_insert_key(path, Animation::TYPE_ROTATION_3D, p_value);
		} else if (parts[2] == "scale") {
			_insert_key(path, Animation::TYPE_SCALE_3D, p_value);
		}
	} else if (node_3d && (p_property == "position" || p_property == "rotation" || p_property == "quaternion" || p_property == "scale")) {
		const NodePath path = _make_path(name, sub, Vector<StringName>());
		if (p_property == "position") {
			_insert_key(path, Animation::TYPE_POSITION_3D, p_value);
		} else if (p_property == "rotation") {
			_insert_key(path, Animation::TYPE_ROTATION_3D, Basis::from_euler(p_value, node_3d->get_rotation_order()).get_rotation_quaternion());
		} else if (p_property == "quaternion") {
			_insert_key(path, Animation::TYPE_ROTATION_3D, p_value);
		} else {
			_insert_key(path, Animation::TYPE_SCALE_3D, p_value);
		}
	} else if (mesh && parts.size() == 2 && parts[0] == "blend_shapes") {
		Vector<StringName> subnames;
		subnames.push_back(parts[1]);
		_insert_key(_make_path(name, sub, subnames), Animation::TYPE_BLEND_SHAPE, p_value);
	} else {
		Vector<StringName> subnames;
		for (const String &part : p_property.split(":")) {
			subnames.push_back(part);
		}
		_insert_key(_make_path(name, sub, subnames), Animation::TYPE_VALUE, p_value);
	}
	if (own) {
		commit_edit(vformat(TTR("Key %s"), p_property));
	}
}

void MotionWorkspace::keying_insert_transform(Node3D *p_node, const Transform3D &p_transform) {
	if (motion.is_null() || !p_node) {
		show_message(TTR("Open or make a cutscene first."));
		return;
	}
	const bool own = begin_edit();
	NodePath sub;
	const int element = _element_for_node(p_node, true, &sub);
	if (element < 0) {
		if (own) {
			cancel_edit();
		}
		return;
	}
	const StringName name = motion->get_item_field(MotionAnimation::LIST_ELEMENTS, element, "name");
	const NodePath path = _make_path(name, sub, Vector<StringName>());
	_insert_key(path, Animation::TYPE_POSITION_3D, p_transform.origin);
	_insert_key(path, Animation::TYPE_ROTATION_3D, p_transform.basis.get_rotation_quaternion());
	const Vector3 scale = p_transform.basis.get_scale();
	if (!scale.is_equal_approx(Vector3(1, 1, 1)) || motion->get_animation()->find_track(path, Animation::TYPE_SCALE_3D) >= 0) {
		_insert_key(path, Animation::TYPE_SCALE_3D, scale);
	}
	if (own) {
		commit_edit(vformat(TTR("Key %s"), name));
	}
}

void MotionWorkspace::_key_bones(Skeleton3D *p_skeleton, const Vector<int> &p_bones, bool p_position, bool p_rotation, bool p_scale, bool p_existing_only) {
	NodePath sub;
	const int element = _element_for_node(p_skeleton, true, &sub);
	if (element < 0) {
		return;
	}
	const StringName name = motion->get_item_field(MotionAnimation::LIST_ELEMENTS, element, "name");
	const Ref<Animation> animation = motion->get_animation();
	Vector<int> bones = p_bones;
	if (bones.is_empty()) {
		for (int i = 0; i < p_skeleton->get_bone_count(); i++) {
			bones.push_back(i);
		}
	}
	for (int bone : bones) {
		if (bone < 0 || bone >= p_skeleton->get_bone_count()) {
			continue;
		}
		Vector<StringName> subnames;
		subnames.push_back(p_skeleton->get_bone_name(bone));
		const NodePath path = _make_path(name, sub, subnames);
		if (p_position && (!p_existing_only || animation->find_track(path, Animation::TYPE_POSITION_3D) >= 0)) {
			_insert_key(path, Animation::TYPE_POSITION_3D, p_skeleton->get_bone_pose_position(bone) / p_skeleton->get_motion_scale());
		}
		if (p_rotation && (!p_existing_only || animation->find_track(path, Animation::TYPE_ROTATION_3D) >= 0)) {
			_insert_key(path, Animation::TYPE_ROTATION_3D, p_skeleton->get_bone_pose_rotation(bone));
		}
		if (p_scale && (!p_existing_only || animation->find_track(path, Animation::TYPE_SCALE_3D) >= 0)) {
			_insert_key(path, Animation::TYPE_SCALE_3D, p_skeleton->get_bone_pose_scale(bone));
		}
	}
}

void MotionWorkspace::keying_insert_bones(Skeleton3D *p_skeleton, const Vector<int> &p_bones, bool p_position, bool p_rotation, bool p_scale, bool p_existing_only) {
	if (motion.is_null() || !p_skeleton) {
		show_message(TTR("Open or make a cutscene first."));
		return;
	}
	const bool own = begin_edit();
	_key_bones(p_skeleton, p_bones, p_position, p_rotation, p_scale, p_existing_only);
	if (own) {
		commit_edit(TTR("Key Bones"));
	}
}

void MotionWorkspace::_key_pressed() {
	if (motion.is_null()) {
		show_message(TTR("Open or make a cutscene first."));
		return;
	}
	if (pilot) {
		// Piloting: the camera being steered is what gets keyed.
		StringName element;
		if (_get_shot_camera(&element) && !String(element).is_empty()) {
			key_element(element);
			return;
		}
	}
	const List<Node *> selected = EditorNode::get_singleton()->get_editor_selection()->get_top_selected_node_list();
	if (selected.is_empty()) {
		show_message(TTR("Select what to key: a node, or bones of a skeleton."));
		return;
	}
	const bool own = begin_edit();
	for (Node *node : selected) {
		Skeleton3D *skeleton = Object::cast_to<Skeleton3D>(node);
		if (skeleton && !Skeleton3DEditor::get_selected_bones(skeleton).is_empty()) {
			Vector<int> bones;
			for (int bone : Skeleton3DEditor::get_selected_bones(skeleton)) {
				bones.push_back(bone);
			}
			_key_bones(skeleton, bones, true, true, false, false);
		} else if (Node3D *node_3d = Object::cast_to<Node3D>(node)) {
			keying_insert_transform(node_3d, node_3d->get_transform());
		}
	}
	if (own) {
		commit_edit(TTR("Key Selected"));
	}
}

void MotionWorkspace::key_element(const StringName &p_element) {
	Node3D *node = Object::cast_to<Node3D>(get_element_node(p_element));
	if (!node) {
		show_message(TTR("This element isn't in the scene, so there is nothing to key."));
		return;
	}
	keying_insert_transform(node, node->get_transform());
}

// Lanes.

double MotionWorkspace::snap_time(double p_time) const {
	if (motion.is_null()) {
		return MAX(0.0, p_time);
	}
	const double fps = MAX(1.0, motion->get_fps());
	return CLAMP(Math::round(p_time * fps) / fps, 0.0, motion->get_length());
}

void MotionWorkspace::add_shot_at_playhead() {
	if (motion.is_null()) {
		return;
	}
	StringName camera;
	const int selected = _get_selected_element();
	if (selected >= 0 && int(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, selected, "kind")) == MotionAnimation::KIND_CAMERA) {
		camera = motion->get_item_field(MotionAnimation::LIST_ELEMENTS, selected, "name");
	}
	if (String(camera).is_empty()) {
		for (int i = 0; i < motion->get_item_count(MotionAnimation::LIST_ELEMENTS); i++) {
			if (int(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, i, "kind")) == MotionAnimation::KIND_CAMERA) {
				camera = motion->get_item_field(MotionAnimation::LIST_ELEMENTS, i, "name");
				break;
			}
		}
	}
	if (String(camera).is_empty()) {
		show_message(TTR("Add a camera first: + > Camera at View in the elements, or bind a Camera3D of the level."));
		return;
	}
	const double time = snap_time(playhead);
	begin_edit();
	for (int i = motion->get_item_count(MotionAnimation::LIST_SHOTS) - 1; i >= 0; i--) {
		if (Math::abs(double(motion->get_item_field(MotionAnimation::LIST_SHOTS, i, "start")) - time) < 0.0005) {
			motion->remove_item(MotionAnimation::LIST_SHOTS, i); // One shot per time: the new one replaces it.
		}
	}
	const int index = motion->add_shot(time, camera);
	commit_edit(vformat(TTR("Cut to %s"), camera));
	timeline->select_item(MotionAnimation::LIST_SHOTS, index);
	inspect_item(MotionAnimation::LIST_SHOTS, index);
}

void MotionWorkspace::open_sound_dialog(double p_time) {
	if (motion.is_null()) {
		return;
	}
	sound_time = p_time;
	sound_dialog->popup_file_dialog();
}

void MotionWorkspace::_sound_chosen(const PackedStringArray &p_paths) {
	Vector<String> paths;
	for (const String &path : p_paths) {
		paths.push_back(path);
	}
	add_sounds(paths, snap_time(sound_time));
}

void MotionWorkspace::add_sounds(const Vector<String> &p_paths, double p_time) {
	if (motion.is_null() || p_paths.is_empty()) {
		return;
	}
	StringName attach;
	const int selected = _get_selected_element();
	if (selected >= 0) {
		attach = motion->get_item_field(MotionAnimation::LIST_ELEMENTS, selected, "name");
	}
	begin_edit();
	int last = -1;
	double at = p_time;
	for (const String &path : p_paths) {
		const Ref<Resource> stream = ResourceLoader::load(path);
		if (stream.is_null()) {
			continue;
		}
		last = motion->add_sound(at, stream, attach);
		// Without an element to ride on, a sound plays plainly, not at the stage's middle.
		motion->set_item_field(MotionAnimation::LIST_SOUNDS, last, "positional", !String(attach).is_empty());
		at = MIN(motion->get_length(), motion->get_sound_end(last));
	}
	if (last < 0) {
		cancel_edit();
		return;
	}
	commit_edit(String(attach).is_empty() ? TTR("Add Sound") : vformat(TTR("Add Sound on %s"), attach));
	timeline->select_item(MotionAnimation::LIST_SOUNDS, last);
	inspect_item(MotionAnimation::LIST_SOUNDS, last);
}

void MotionWorkspace::add_subtitle_at_playhead() {
	if (motion.is_null()) {
		return;
	}
	String speaker;
	const int selected = _get_selected_element();
	if (selected >= 0 && int(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, selected, "kind")) == MotionAnimation::KIND_ACTOR) {
		speaker = String(StringName(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, selected, "name")));
	}
	begin_edit();
	const double start = snap_time(playhead);
	const int index = motion->add_subtitle(start, MIN(2.0, MAX(0.1, motion->get_length() - start)), TTR("New line"), speaker);
	commit_edit(TTR("Add Subtitle"));
	timeline->select_item(MotionAnimation::LIST_SUBTITLES, index);
	inspect_item(MotionAnimation::LIST_SUBTITLES, index);
}

void MotionWorkspace::add_event_at_playhead(EventMenu p_kind) {
	if (motion.is_null()) {
		return;
	}
	const double time = snap_time(playhead);
	begin_edit();
	Ref<Animation> animation = motion->get_animation();
	int track = -1;
	if (p_kind == EVENT_CALL) {
		// On the selected element, or on the level's root.
		NodePath path(".");
		const int selected = _get_selected_element();
		if (selected >= 0) {
			path = NodePath(String(StringName(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, selected, "name"))));
		}
		track = _ensure_track(path, Animation::TYPE_METHOD, Variant());
		Dictionary key;
		key["method"] = StringName("on_cutscene_event");
		key["args"] = Array();
		animation->track_insert_key(track, time, key);
		commit_edit(TTR("Add Method Call"));
	} else {
		track = _ensure_track(NodePath("."), Animation::TYPE_TRANSMIT, Variant());
		Dictionary key;
		key["channel"] = StringName("cutscene");
		key["arguments"] = Array();
		animation->track_insert_key(track, time, key);
		commit_edit(TTR("Add Transmission"));
	}
	timeline->select_key(track, time);
	inspect_key(track, time);
}

void MotionWorkspace::add_switch_key_at_playhead() {
	const int selected = _get_selected_element();
	if (motion.is_null() || selected < 0) {
		show_message(TTR("Select the element to switch on or off in the elements list."));
		return;
	}
	const StringName element = motion->get_item_field(MotionAnimation::LIST_ELEMENTS, selected, "name");
	const double time = snap_time(playhead);
	const int lane = motion->find_switch(element);
	const int state = lane >= 0 ? motion->get_switch_state(lane, time) : -1;
	begin_edit();
	motion->set_switch_key(element, time, state == 0);
	commit_edit(state == 0 ? TTR("Key On") : TTR("Key Off"));
	inspect_switch_key(element, time);
}

void MotionWorkspace::popup_event_menu(const Point2 &p_screen_position) {
	PopupMenu *popup = event_menu->get_popup();
	popup->set_position(p_screen_position);
	popup->reset_size();
	popup->popup();
}

// The Graph view.

void MotionWorkspace::set_graph_view(bool p_graph) {
	if (!graph) {
		return;
	}
	if (graph_button->is_pressed() != p_graph) {
		graph_button->set_pressed_no_signal(p_graph);
	}
	timeline->set_ruler_only(p_graph);
	graph->set_visible(p_graph);
	if (p_graph) {
		_set_graph_animation();
		graph->set_play_position(playhead);
		graph->animation_changed();
		graph->grab_view_focus();
	}
	timeline->queue_redraw();
}

void MotionWorkspace::_set_graph_animation() {
	const Ref<Animation> animation = motion.is_valid() ? motion->get_animation() : Ref<Animation>();
	const Callable changed = callable_mp(this, &MotionWorkspace::_graph_animation_changed);
	if (graph_animation != animation) {
		if (graph_animation.is_valid() && graph_animation->is_connected(CoreStringName(changed), changed)) {
			graph_animation->disconnect_changed(changed);
		}
		graph_animation = animation;
		if (graph_animation.is_valid()) {
			graph_animation->connect_changed(changed);
		}
	}
	graph->set_animation(animation, false);
}

void MotionWorkspace::_graph_animation_changed() {
	// Keys dragged in the curves: the viewer follows them, once a frame.
	if (is_graph_view()) {
		graph_preview_queued = true;
	}
}

bool MotionWorkspace::is_graph_view() const {
	return graph && graph->is_visible();
}

int MotionWorkspace::get_graph_curve_count() const {
	return graph ? graph->get_channel_labels().size() : 0;
}

void MotionWorkspace::_timeline_drawn() {
	if (graph && graph->is_visible()) {
		graph->set_play_position(playhead);
		graph->update_view();
	}
}

void MotionWorkspace::_graph_playhead(float p_position, bool p_timeline_only) {
	set_playhead(snap_time(p_position));
}

Node *MotionWorkspace::get_track_node(const NodePath &p_path) const {
	return _track_node(p_path);
}

// The time selection.

Node *MotionWorkspace::_track_node(const NodePath &p_path) const {
	if (p_path.get_name_count() == 0) {
		return nullptr;
	}
	Node *node = get_element_node(p_path.get_name(0));
	for (int i = 1; node && i < p_path.get_name_count(); i++) {
		node = node->get_node_or_null(NodePath(String(p_path.get_name(i))));
	}
	return node;
}

static StringName transform_part(Animation::TrackType p_type) {
	switch (p_type) {
		case Animation::TYPE_POSITION_3D:
			return SNAME("position");
		case Animation::TYPE_ROTATION_3D:
			return SNAME("rotation");
		default:
			return SNAME("scale");
	}
}

Variant MotionWorkspace::_track_original(const NodePath &p_path, Animation::TrackType p_type) const {
	MotionPlayer *preview = _get_preview();
	Node *node = _track_node(p_path);
	if (!preview || !node) {
		return Variant();
	}
	switch (p_type) {
		case Animation::TYPE_POSITION_3D:
		case Animation::TYPE_ROTATION_3D:
		case Animation::TYPE_SCALE_3D: {
			Vector<StringName> part;
			part.push_back(transform_part(p_type));
			Skeleton3D *skeleton = Object::cast_to<Skeleton3D>(node);
			if (skeleton && p_path.get_subname_count() == 1) {
				const int bone = skeleton->find_bone(p_path.get_subname(0));
				Variant value = bone >= 0 ? preview->preview_get_original(skeleton, part, bone) : Variant();
				if (p_type == Animation::TYPE_POSITION_3D && value.get_type() == Variant::VECTOR3) {
					value = Vector3(value) / skeleton->get_motion_scale();
				}
				return value;
			}
			return preview->preview_get_original(node, part);
		}
		case Animation::TYPE_BLEND_SHAPE: {
			MeshInstance3D *mesh = Object::cast_to<MeshInstance3D>(node);
			if (!mesh || p_path.get_subname_count() != 1) {
				return Variant();
			}
			Vector<StringName> part;
			part.push_back(SNAME("blend_shape"));
			const Variant value = preview->preview_get_original(mesh, part, mesh->find_blend_shape_by_name(p_path.get_subname(0)));
			return value.get_type() == Variant::NIL ? Variant(0.0f) : value;
		}
		case Animation::TYPE_VALUE: {
			Vector<StringName> property;
			for (int i = 0; i < p_path.get_subname_count(); i++) {
				property.push_back(p_path.get_subname(i));
			}
			return preview->preview_get_original(node, property);
		}
		default:
			return Variant();
	}
}

Variant MotionWorkspace::_track_rest(const NodePath &p_path, Animation::TrackType p_type) const {
	Node *node = _track_node(p_path);
	Skeleton3D *skeleton = Object::cast_to<Skeleton3D>(node);
	if (skeleton && p_path.get_subname_count() == 1 && (p_type == Animation::TYPE_POSITION_3D || p_type == Animation::TYPE_ROTATION_3D || p_type == Animation::TYPE_SCALE_3D)) {
		const int bone = skeleton->find_bone(p_path.get_subname(0));
		if (bone < 0) {
			return Variant();
		}
		const Transform3D rest = skeleton->get_bone_rest(bone);
		switch (p_type) {
			case Animation::TYPE_POSITION_3D:
				return rest.origin / skeleton->get_motion_scale();
			case Animation::TYPE_ROTATION_3D:
				return rest.basis.get_rotation_quaternion();
			default:
				return rest.basis.get_scale();
		}
	}
	if (p_type == Animation::TYPE_BLEND_SHAPE) {
		return 0.0f;
	}
	// A node's rest is where the level has it.
	return _track_original(p_path, p_type);
}

LocalVector<int> MotionWorkspace::_operation_tracks() const {
	LocalVector<int> tracks;
	Ref<Animation> animation = motion.is_valid() ? motion->get_animation() : Ref<Animation>();
	if (animation.is_null()) {
		return tracks;
	}
	const bool all = timeline->is_showing_all();
	for (int track = 0; track < animation->get_track_count(); track++) {
		const Animation::TrackType type = animation->track_get_type(track);
		if (type != Animation::TYPE_POSITION_3D && type != Animation::TYPE_ROTATION_3D && type != Animation::TYPE_SCALE_3D && type != Animation::TYPE_BLEND_SHAPE && type != Animation::TYPE_VALUE) {
			continue;
		}
		const StringName element = motion->get_track_element(track);
		if (String(element).is_empty() || (!all && (!is_element_shown(element) || !is_track_shown(track)))) {
			continue;
		}
		tracks.push_back(track);
	}
	return tracks;
}

void MotionWorkspace::set_time_selection_value(const MotionTimeSelection &p_selection) {
	time_selection = p_selection;
	_update_time_menu();
	timeline->queue_redraw();
}

void MotionWorkspace::set_time_selection(double p_ramp_in, double p_hold_in, double p_hold_out, double p_ramp_out) {
	MotionTimeSelection selection = time_selection;
	selection.set(p_ramp_in, p_hold_in, p_hold_out, p_ramp_out);
	set_time_selection_value(selection);
}

void MotionWorkspace::time_selection_edge_at_playhead(int p_handle) {
	if (motion.is_null()) {
		return;
	}
	MotionTimeSelection selection = time_selection;
	const double time = snap_time(playhead);
	if (!selection.active) {
		// A new one: the hold at the playhead, with half-second ramps.
		selection.set(MAX(0.0, time - 0.5), time, time, MIN(motion->get_length(), time + 0.5));
	} else {
		selection.move_handle(p_handle, time);
	}
	set_time_selection_value(selection);
}

void MotionWorkspace::change_time_selection_falloff(double p_amount, int p_side) {
	if (motion.is_null() || !time_selection.active || p_amount == 0.0) {
		return;
	}
	const double frame = 1.0 / MAX(1.0, motion->get_fps());
	const double amount = SIGN(p_amount) * MAX(frame, Math::round(Math::abs(p_amount) / frame) * frame);
	MotionTimeSelection selection = time_selection;
	if (p_side <= 0) {
		const double time = CLAMP(selection.times[MotionTimeSelection::RAMP_IN] - amount, 0.0, selection.times[MotionTimeSelection::HOLD_IN]);
		selection.move_handle(MotionTimeSelection::RAMP_IN, time);
	}
	if (p_side != 0) {
		const double time = CLAMP(selection.times[MotionTimeSelection::RAMP_OUT] + amount, selection.times[MotionTimeSelection::HOLD_OUT], motion->get_length());
		selection.move_handle(MotionTimeSelection::RAMP_OUT, time);
	}
	set_time_selection_value(selection);
}

void MotionWorkspace::clear_time_selection() {
	MotionTimeSelection selection = time_selection;
	selection.active = false;
	set_time_selection_value(selection);
}

PackedFloat64Array MotionWorkspace::get_time_selection_times() const {
	PackedFloat64Array times;
	if (time_selection.active) {
		for (int i = 0; i < 4; i++) {
			times.push_back(time_selection.times[i]);
		}
	}
	return times;
}

void MotionWorkspace::set_time_selection_shape(int p_shape) {
	ERR_FAIL_INDEX(p_shape, MotionTimeSelection::SHAPE_MAX);
	MotionTimeSelection selection = time_selection;
	selection.shape = MotionTimeSelection::Shape(p_shape);
	set_time_selection_value(selection);
}

void MotionWorkspace::time_selection_operation(int p_operation) {
	if (motion.is_null()) {
		return;
	}
	const LocalVector<int> tracks = _operation_tracks();
	if (tracks.is_empty()) {
		show_message(TTR("Select the controls or elements to work on: the timeline shows their tracks."));
		return;
	}
	const bool own = begin_edit();
	Ref<Animation> animation = motion->get_animation();
	const double frame = 1.0 / MAX(1.0, motion->get_fps());
	const double time = snap_time(playhead);
	int thinned = 0;
	for (int track : tracks) {
		switch (p_operation) {
			case TIME_HOLD:
				MotionFalloff::blend_to(animation, track, time_selection, frame, MotionFalloff::track_value(animation, track, time));
				break;
			case TIME_REST:
				MotionFalloff::blend_to(animation, track, time_selection, frame, _track_rest(animation->track_get_path(track), animation->track_get_type(track)));
				break;
			case TIME_SMOOTH:
				MotionFalloff::smooth(animation, track, time_selection, frame);
				break;
			case TIME_THIN:
				thinned += MotionFalloff::thin(animation, track, time_selection);
				break;
			case TIME_STOP: {
				// Still where it is at the playhead, or where it is when the stop starts.
				const double hold_in = time_selection.times[MotionTimeSelection::HOLD_IN];
				const double hold_out = time_selection.times[MotionTimeSelection::HOLD_OUT];
				const double at = time >= hold_in - 1e-6 && time <= hold_out + 1e-6 ? time : hold_in;
				if (MotionFalloff::is_motion_track(animation, track)) {
					MotionFalloff::stop(animation, track, time_selection, frame, MotionFalloff::track_value(animation, track, at));
				}
			} break;
		}
	}
	if (own) {
		static const char *names[] = { TTRC("Hold the Pose"), TTRC("Blend to Rest"), TTRC("Smooth"), TTRC("Thin Keys"), TTRC("Stop") };
		commit_edit(TTRGET(names[CLAMP(p_operation, 0, 4)]));
	}
	if (p_operation == TIME_THIN) {
		show_message(vformat(TTR("%d keys thinned away."), thinned));
	}
}

void MotionWorkspace::auto_smooth() {
	if (motion.is_null()) {
		return;
	}
	Ref<Animation> animation = motion->get_animation();
	const double frame = 1.0 / MAX(1.0, motion->get_fps());
	const bool own = begin_edit();
	animation = motion->get_animation();
	int smoothed = 0;
	int stops = 0;
	int motion_tracks = 0;
	for (int track = 0; track < animation->get_track_count(); track++) {
		bool changed = false;
		const int kept = MotionFalloff::auto_smooth(animation, track, frame, &changed);
		if (kept >= 0) {
			motion_tracks++;
			stops += kept;
			smoothed += changed ? 1 : 0;
		}
	}
	if (own) {
		if (smoothed > 0) {
			commit_edit(TTR("Auto Smooth"));
		} else {
			cancel_edit();
		}
	}
	if (smoothed > 0) {
		show_message(vformat(TTR("%d tracks smoothed, %d new stops kept still. What was smoothed before is left as it was."), smoothed, stops));
	} else if (motion_tracks > 0) {
		show_message(TTR("Already smooth: nothing new since the last Auto Smooth."));
	} else {
		show_message(TTR("Nothing to smooth: key something first."));
	}
}

void MotionWorkspace::stop_motion() {
	if (motion.is_null()) {
		return;
	}
	if (!time_selection.active) {
		// A half-second stop from the playhead, easing in and out over a quarter second.
		const double time = snap_time(playhead);
		const double length = motion->get_length();
		const double hold_out = MIN(length, time + 0.5);
		set_time_selection(MAX(0.0, time - 0.25), time, hold_out, MIN(length, hold_out + 0.25));
	}
	time_selection_operation(TIME_STOP);
}

void MotionWorkspace::_time_menu_pressed(int p_id) {
	if (p_id >= TIME_MENU_SHAPE) {
		set_time_selection_shape(p_id - TIME_MENU_SHAPE);
	} else if (p_id == TIME_MENU_SELECT_ALL) {
		if (motion.is_valid()) {
			set_time_selection(0.0, 0.0, motion->get_length(), motion->get_length());
		}
	} else if (p_id == TIME_MENU_CLEAR) {
		clear_time_selection();
	} else if (p_id == TIME_STOP) {
		stop_motion();
	} else if (p_id >= TIME_MENU_HOLD_IN && p_id <= TIME_MENU_RAMP_OUT) {
		static const int handles[] = { MotionTimeSelection::HOLD_IN, MotionTimeSelection::HOLD_OUT, MotionTimeSelection::RAMP_IN, MotionTimeSelection::RAMP_OUT };
		time_selection_edge_at_playhead(handles[p_id - TIME_MENU_HOLD_IN]);
	} else {
		time_selection_operation(p_id);
	}
}

void MotionWorkspace::_update_time_menu() {
	PopupMenu *popup = time_menu->get_popup();
	for (int i = 0; i < MotionTimeSelection::SHAPE_MAX; i++) {
		popup->set_item_checked(popup->get_item_index(TIME_MENU_SHAPE + i), time_selection.shape == i);
	}
	popup->set_item_disabled(popup->get_item_index(TIME_MENU_CLEAR), !time_selection.active);
	time_menu->set_text(time_selection.active ? TTR("Time Selection") + " *" : TTR("Time Selection"));
}

void MotionWorkspace::_event_menu_pressed(int p_id) {
	if (p_id == 2) {
		add_switch_key_at_playhead();
	} else {
		add_event_at_playhead(EventMenu(p_id));
	}
}

// Inspector.

void MotionWorkspace::inspect_none() {
	item_edit->edit_none();
	if (InspectorDock::get_inspector_singleton()->get_edited_object() == item_edit) {
		EditorNode::get_singleton()->push_item(nullptr);
	}
}

void MotionWorkspace::inspect_settings() {
	item_edit->edit_settings();
	EditorNode::get_singleton()->push_item(item_edit);
}

void MotionWorkspace::inspect_item(MotionAnimation::ListType p_list, int p_index) {
	item_edit->edit_item(p_list, p_index);
	EditorNode::get_singleton()->push_item(item_edit);
}

void MotionWorkspace::inspect_key(int p_track, double p_time) {
	item_edit->edit_key(p_track, p_time);
	EditorNode::get_singleton()->push_item(item_edit);
}

void MotionWorkspace::inspect_switch_key(const StringName &p_element, double p_time) {
	item_edit->edit_switch_key(p_element, p_time);
	EditorNode::get_singleton()->push_item(item_edit);
}

void MotionWorkspace::show_message(const String &p_text) {
	EditorToaster::get_singleton()->popup_str(p_text, EditorToaster::SEVERITY_WARNING);
}

// Playback and view.

bool MotionWorkspace::is_playing() const {
	MotionPlayer *preview = _get_preview();
	return preview && preview->get_state() == MotionPlayer::STATE_PLAYING;
}

void MotionWorkspace::set_playhead(double p_time) {
	playhead = motion.is_valid() ? CLAMP(p_time, 0.0, motion->get_length()) : 0.0;
	MotionPlayer *preview = _get_preview();
	if (preview && preview->is_active()) {
		preview->seek(playhead);
		_remember_applied();
	}
	timeline->queue_redraw();
	_update_timecode();
	if (Node3DEditor::get_singleton()) {
		Node3DEditor::get_singleton()->update_transform_gizmo();
	}
}

// Shortcuts.

static const struct {
	const char *name;
	const char *title;
	Key key;
} motion_shortcuts[MotionWorkspace::SHORTCUT_MAX] = {
	{ "play_pause", TTRC("Play/Pause"), Key::SPACE },
	{ "play_from_start", TTRC("Play from Start"), Key::NONE },
	{ "go_to_start", TTRC("Go to Start"), Key::HOME },
	{ "go_to_end", TTRC("Go to End"), Key::END },
	{ "previous_frame", TTRC("Previous Frame"), Key::LEFT },
	{ "next_frame", TTRC("Next Frame"), Key::RIGHT },
	{ "previous_key", TTRC("Previous Key"), Key::DOWN },
	{ "next_key", TTRC("Next Key"), Key::UP },
	{ "key", TTRC("Key Selection"), Key::K },
	{ "auto_key", TTRC("Auto Key"), Key::NONE },
	{ "hold_start", TTRC("Hold Starts at the Playhead"), Key::BRACKETLEFT },
	{ "hold_end", TTRC("Hold Ends at the Playhead"), Key::BRACKETRIGHT },
	{ "ramp_start", TTRC("Ramp Starts at the Playhead"), Key::NONE },
	{ "ramp_end", TTRC("Ramp Ends at the Playhead"), Key::NONE },
	{ "clear_time_selection", TTRC("Clear Time Selection"), Key::NONE },
	{ "smooth", TTRC("Smooth"), Key::NONE },
	{ "stop", TTRC("Stop"), Key::NONE },
	{ "auto_smooth", TTRC("Auto Smooth"), Key::NONE },
	{ "shot_view", TTRC("Shot View"), Key::C },
	{ "pilot", TTRC("Pilot Shot Camera"), Key::NONE },
	{ "monitor", TTRC("Shot Monitor"), Key::NONE },
	{ "graph", TTRC("Graph View"), Key::NONE },
	{ "show_all", TTRC("Show All Tracks"), Key::NONE },
	{ "motion_path", TTRC("Motion Path"), Key::NONE },
	{ "onion_skin", TTRC("Onion Skin"), Key::NONE },
};

String MotionWorkspace::_shortcut_path(TabShortcut p_shortcut) {
	return String("motion_editor/") + motion_shortcuts[p_shortcut].name;
}

void MotionWorkspace::_register_shortcuts() {
	ED_SHORTCUT("motion_editor/play_from_start", motion_shortcuts[SHORTCUT_PLAY_FROM_START].title, KeyModifierMask::SHIFT | Key::SPACE);
	ED_SHORTCUT("motion_editor/pilot", motion_shortcuts[SHORTCUT_PILOT].title, KeyModifierMask::SHIFT | Key::C);
	ED_SHORTCUT("motion_editor/graph", motion_shortcuts[SHORTCUT_GRAPH].title, KeyModifierMask::CTRL | Key::TAB);
	ED_SHORTCUT("motion_editor/auto_key", motion_shortcuts[SHORTCUT_AUTO_KEY].title, KeyModifierMask::SHIFT | Key::K);
	ED_SHORTCUT("motion_editor/ramp_start", motion_shortcuts[SHORTCUT_RAMP_START].title, KeyModifierMask::SHIFT | Key::BRACKETLEFT);
	ED_SHORTCUT("motion_editor/ramp_end", motion_shortcuts[SHORTCUT_RAMP_END].title, KeyModifierMask::SHIFT | Key::BRACKETRIGHT);
	ED_SHORTCUT("motion_editor/clear_time_selection", motion_shortcuts[SHORTCUT_CLEAR_TIME_SELECTION].title, KeyModifierMask::ALT | Key::BRACKETLEFT);
	ED_SHORTCUT("motion_editor/smooth", motion_shortcuts[SHORTCUT_SMOOTH].title, KeyModifierMask::ALT | Key::S);
	ED_SHORTCUT("motion_editor/stop", motion_shortcuts[SHORTCUT_STOP].title, KeyModifierMask::ALT | Key::H);
	for (int i = 0; i < SHORTCUT_MAX; i++) {
		// The ones with a modifier are registered above; asking again keeps them.
		if (i != SHORTCUT_PLAY_FROM_START && i != SHORTCUT_PILOT && i != SHORTCUT_GRAPH && i != SHORTCUT_AUTO_KEY && i != SHORTCUT_RAMP_START && i != SHORTCUT_RAMP_END && i != SHORTCUT_CLEAR_TIME_SELECTION && i != SHORTCUT_SMOOTH && i != SHORTCUT_STOP) {
			ED_SHORTCUT(_shortcut_path(TabShortcut(i)), motion_shortcuts[i].title, motion_shortcuts[i].key);
		}
	}
}

bool MotionWorkspace::_can_use_shortcut(const Ref<InputEventKey> &p_key) const {
	// Typing comes first.
	Control *focus = get_viewport()->gui_get_focus_owner();
	if (Object::cast_to<LineEdit>(focus) || Object::cast_to<TextEdit>(focus)) {
		return false;
	}
	// So do flying through the view (WASD), a move being made and a drag.
	if (Node3DEditor::get_singleton()) {
		for (int i = 0; i < Node3DEditor::VIEWPORTS_COUNT; i++) {
			if (Node3DEditor::get_singleton()->get_editor_viewport(i)->is_navigating_or_transforming()) {
				return false;
			}
		}
	}
	if (timeline->is_dragging() || graph->is_modal()) {
		return false;
	}
	if (!focus) {
		return true;
	}
	// The Graph Editor's own keys win while it has the focus.
	if (graph == focus || graph->is_ancestor_of(focus)) {
		List<String> names;
		EditorSettings::get_singleton()->get_shortcut_list(&names);
		for (const String &name : names) {
			if (name.begins_with("graph_editor/") && ED_IS_SHORTCUT(name, p_key)) {
				return false;
			}
		}
	}
	// Arrows, Home and End move within another panel's list or slider.
	const Key code = p_key->get_keycode();
	if (code == Key::LEFT || code == Key::RIGHT || code == Key::UP || code == Key::DOWN || code == Key::HOME || code == Key::END) {
		const bool in_tab = is_ancestor_of(focus) || timeline_panel->is_ancestor_of(focus);
		if (!in_tab && (Object::cast_to<Tree>(focus) || Object::cast_to<ItemList>(focus) || Object::cast_to<Range>(focus))) {
			return false;
		}
	}
	return true;
}

void MotionWorkspace::input(const Ref<InputEvent> &p_event) {
	const Ref<InputEventKey> key = p_event;
	if (!active || key.is_null()) {
		return;
	}
	if (!key->is_pressed()) {
		if (taken_keys.erase(key->get_keycode())) {
			get_viewport()->set_input_as_handled();
		}
		return;
	}
	int found = -1;
	for (int i = 0; i < SHORTCUT_MAX; i++) {
		if (ED_IS_SHORTCUT(_shortcut_path(TabShortcut(i)), p_event)) {
			found = i;
			break;
		}
	}
	if (found < 0 || !_can_use_shortcut(key)) {
		return;
	}
	taken_keys.insert(key->get_keycode());
	get_viewport()->set_input_as_handled();
	// Held down, only stepping repeats.
	const bool steps = found >= SHORTCUT_PREVIOUS_FRAME && found <= SHORTCUT_NEXT_KEY;
	if (!key->is_echo() || steps) {
		_run_shortcut(TabShortcut(found));
	}
}

void MotionWorkspace::_run_shortcut(TabShortcut p_shortcut) {
	if (motion.is_null()) {
		show_message(TTR("Open or make a cutscene first."));
		return;
	}
	MotionPlayer *preview = _get_preview();
	const bool playing = preview && preview->get_state() == MotionPlayer::STATE_PLAYING;
	// Going somewhere in time stops playback there.
	if (playing && p_shortcut >= SHORTCUT_GO_TO_START && p_shortcut <= SHORTCUT_NEXT_KEY) {
		preview->pause();
	}
	const double frame = 1.0 / MAX(1.0, motion->get_fps());
	switch (p_shortcut) {
		case SHORTCUT_PLAY_PAUSE: {
			_play_pressed();
		} break;
		case SHORTCUT_PLAY_FROM_START: {
			_rewind_pressed();
			_play_pressed();
		} break;
		case SHORTCUT_GO_TO_START: {
			_rewind_pressed();
		} break;
		case SHORTCUT_GO_TO_END: {
			set_playhead(motion->get_length());
			timeline->ensure_playhead_visible();
		} break;
		case SHORTCUT_PREVIOUS_FRAME:
		case SHORTCUT_NEXT_FRAME: {
			set_playhead(snap_time(playhead + (p_shortcut == SHORTCUT_NEXT_FRAME ? frame : -frame)));
			timeline->ensure_playhead_visible();
		} break;
		case SHORTCUT_PREVIOUS_KEY:
		case SHORTCUT_NEXT_KEY: {
			_jump_to_key(p_shortcut == SHORTCUT_NEXT_KEY);
		} break;
		case SHORTCUT_KEY: {
			_key_pressed();
		} break;
		case SHORTCUT_HOLD_START: {
			time_selection_edge_at_playhead(MotionTimeSelection::HOLD_IN);
		} break;
		case SHORTCUT_HOLD_END: {
			time_selection_edge_at_playhead(MotionTimeSelection::HOLD_OUT);
		} break;
		case SHORTCUT_RAMP_START: {
			time_selection_edge_at_playhead(MotionTimeSelection::RAMP_IN);
		} break;
		case SHORTCUT_RAMP_END: {
			time_selection_edge_at_playhead(MotionTimeSelection::RAMP_OUT);
		} break;
		case SHORTCUT_CLEAR_TIME_SELECTION: {
			clear_time_selection();
		} break;
		case SHORTCUT_SMOOTH: {
			time_selection_operation(TIME_SMOOTH);
		} break;
		case SHORTCUT_STOP: {
			stop_motion();
		} break;
		case SHORTCUT_AUTO_SMOOTH: {
			auto_smooth();
		} break;
		case SHORTCUT_AUTO_KEY: {
			auto_key_button->set_pressed(!auto_key_button->is_pressed());
		} break;
		case SHORTCUT_SHOT_VIEW: {
			shot_button->set_pressed(!shot_button->is_pressed());
		} break;
		case SHORTCUT_PILOT: {
			pilot_button->set_pressed(!pilot_button->is_pressed());
		} break;
		case SHORTCUT_MONITOR: {
			monitor_button->set_pressed(!monitor_button->is_pressed());
		} break;
		case SHORTCUT_GRAPH: {
			set_graph_view(!is_graph_view());
		} break;
		case SHORTCUT_SHOW_ALL: {
			show_all_button->set_pressed(!show_all_button->is_pressed());
		} break;
		case SHORTCUT_MOTION_PATH: {
			path_button->set_pressed(!path_button->is_pressed());
		} break;
		case SHORTCUT_ONION_SKIN: {
			onion_button->set_pressed(!onion_button->is_pressed());
		} break;
		case SHORTCUT_MAX: {
		} break;
	}
}

// The nearest key or shot start before or after the playhead, of the tracks the timeline shows
// (of all of them when it shows none).
void MotionWorkspace::_jump_to_key(bool p_next) {
	const Ref<Animation> animation = motion->get_animation();
	const double margin = 0.5 / MAX(1.0, motion->get_fps());
	double best = -1.0;
	const auto consider = [&](double p_time) {
		if (p_next ? (p_time > playhead + margin && (best < 0.0 || p_time < best)) : (p_time < playhead - margin && p_time > best)) {
			best = p_time;
		}
	};
	bool any_shown = false;
	for (int pass = 0; pass < 2 && !any_shown; pass++) {
		for (int t = 0; t < animation->get_track_count(); t++) {
			const NodePath path = animation->track_get_path(t);
			const bool shown = path.get_name_count() > 0 && is_element_shown(path.get_name(0)) && is_track_shown(t);
			if (pass == 0 && !shown) {
				continue;
			}
			any_shown = true;
			for (int k = 0; k < animation->track_get_key_count(t); k++) {
				consider(animation->track_get_key_time(t, k));
			}
		}
	}
	for (int i = 0; i < motion->get_item_count(MotionAnimation::LIST_SHOTS); i++) {
		consider(motion->get_item_field(MotionAnimation::LIST_SHOTS, i, "start"));
	}
	if (best >= 0.0) {
		set_playhead(best);
		timeline->ensure_playhead_visible();
	}
}

void MotionWorkspace::_play_pressed() {
	MotionPlayer *preview = _get_preview();
	if (!preview || !preview->is_active()) {
		return;
	}
	if (preview->get_state() == MotionPlayer::STATE_PLAYING) {
		preview->pause();
		// Keys go on frames: stopping between two would show a pose no key can make.
		set_playhead(snap_time(preview->get_time()));
	} else {
		if (playhead >= motion->get_length() - CMP_EPSILON) {
			set_playhead(0.0);
		}
		preview->play();
	}
}

void MotionWorkspace::_rewind_pressed() {
	MotionPlayer *preview = _get_preview();
	if (preview && preview->get_state() == MotionPlayer::STATE_PLAYING) {
		preview->pause();
	}
	set_playhead(0.0);
	timeline->ensure_playhead_visible();
}

void MotionWorkspace::_shot_toggled(bool p_pressed) {
	shot_view = p_pressed;
	if (shot_view) {
		set_pilot(false);
	}
	_apply_shot_view();
}

void MotionWorkspace::_apply_shot_view() {
	if (!Node3DEditor::get_singleton()) {
		return;
	}
	// Through the scene's current camera, which the preview makes the shot's camera.
	Node3DEditor::get_singleton()->get_editor_viewport(0)->set_cinematic_preview(active && shot_view && !pilot);
}

Camera3D *MotionWorkspace::_get_shot_camera(StringName *r_element) const {
	MotionPlayer *preview = _get_preview();
	if (!preview || !preview->is_active() || motion.is_null()) {
		return nullptr;
	}
	const int shot = preview->get_current_shot();
	if (shot < 0 || shot >= motion->get_item_count(MotionAnimation::LIST_SHOTS)) {
		return nullptr;
	}
	if (r_element) {
		*r_element = motion->get_item_field(MotionAnimation::LIST_SHOTS, shot, "camera");
	}
	return preview->get_shot_camera();
}

// Pilot.

void MotionWorkspace::set_pilot(bool p_pilot) {
	if (pilot == p_pilot) {
		return;
	}
	Node3DEditorViewport *view = Node3DEditor::get_singleton() ? Node3DEditor::get_singleton()->get_editor_viewport(0) : nullptr;
	if (p_pilot && !_get_shot_camera()) {
		pilot_button->set_pressed_no_signal(false);
		show_message(TTR("There is no shot at the playhead to pilot. Add a shot with a camera first."));
		return;
	}
	pilot = p_pilot;
	pilot_button->set_pressed_no_signal(pilot);
	pilot_camera = ObjectID();
	if (view) {
		if (pilot) {
			// The view comes back where it was when the pilot gets out.
			pilot_saved_view = view->get_camera_3d()->get_global_transform();
			pilot_saved_fov = view->get_camera_3d()->get_fov();
		} else {
			view->set_view_camera_transform(pilot_saved_view, pilot_saved_fov);
		}
	}
	_apply_shot_view();
	_update_pilot();
	_update_monitor();
}

void MotionWorkspace::_update_pilot() {
	if (!pilot) {
		return;
	}
	Node3DEditorViewport *view = Node3DEditor::get_singleton() ? Node3DEditor::get_singleton()->get_editor_viewport(0) : nullptr;
	Camera3D *camera = _get_shot_camera();
	if (!view || !camera) {
		pilot_camera = ObjectID();
		return;
	}
	const Transform3D camera_transform = camera->get_global_transform();
	if (camera->get_instance_id() != pilot_camera || !camera_transform.is_equal_approx(pilot_camera_last)) {
		// A cut, a seek, a key or an undo moved the camera: the view goes with it.
		view->set_view_camera_transform(camera_transform, camera->get_fov());
		pilot_camera = camera->get_instance_id();
		pilot_camera_last = camera_transform;
		pilot_view_last = view->get_camera_3d()->get_global_transform();
		return;
	}
	const Transform3D view_transform = view->get_camera_3d()->get_global_transform();
	if (!view_transform.is_equal_approx(pilot_view_last)) {
		// The view was navigated: the camera follows it.
		camera->set_global_transform(view_transform);
		pilot_camera_last = camera->get_global_transform();
		pilot_view_last = view_transform;
		if (Node3DEditor::get_singleton()) {
			Node3DEditor::get_singleton()->update_transform_gizmo();
		}
	}
}

// The shot monitor.

void MotionWorkspace::set_monitor_visible(bool p_visible) {
	monitor_button->set_pressed_no_signal(p_visible);
	_update_monitor();
}

bool MotionWorkspace::is_monitor_shown() const {
	return monitor_panel->is_visible();
}

void MotionWorkspace::_update_monitor() {
	StringName element;
	Camera3D *camera = _get_shot_camera(&element);
	// Shot View and the pilot already look through the shot's camera.
	const bool shown = active && monitor_button->is_pressed() && !shot_view && !pilot && motion.is_valid();
	monitor_panel->set_visible(shown);
	if (!shown) {
		monitor->set_camera(nullptr);
		return;
	}
	monitor->set_camera(camera);
	const String text = camera ? vformat(TTR("Shot: %s"), element) : TTR("No shot at the playhead");
	if (monitor_label->get_text() != text) {
		monitor_label->set_text(text);
	}
	if (camera) {
		const Size2 size = Node3DEditor::get_singleton() ? Node3DEditor::get_singleton()->get_editor_viewport(0)->get_size() : Size2(16, 9);
		monitor->set_aspect(size.height > 0 ? size.width / size.height : 16.0f / 9.0f);
	}
}

// Bake.

void MotionWorkspace::_bake_pressed() {
	Node *player = nullptr;
	for (Node *node : EditorNode::get_singleton()->get_editor_selection()->get_top_selected_node_list()) {
		if (Object::cast_to<AnimationPlayer>(node)) {
			player = node;
			break;
		}
	}
	const Dictionary result = bake_to_animation_player(player);
	if (result.is_empty()) {
		return;
	}
	String text = vformat(TTR("Baked into %s as \"%s\"."), String(result["player"]), String(result["animation"]));
	const PackedStringArray notes = result["notes"];
	for (const String &line : notes) {
		text += "\n" + line;
	}
	EditorToaster::get_singleton()->popup_str(text, notes.is_empty() ? EditorToaster::SEVERITY_INFO : EditorToaster::SEVERITY_WARNING);
}

Dictionary MotionWorkspace::bake_to_animation_player(Node *p_player) {
	Node *root = _get_scene_root();
	if (motion.is_null() || !root) {
		show_message(TTR("Open or make a cutscene first, with its level open."));
		return Dictionary();
	}
	AnimationPlayer *player = Object::cast_to<AnimationPlayer>(p_player);
	const bool made = !player;
	if (made) {
		player = memnew(AnimationPlayer);
		String name = "CutscenePlayer";
		for (int n = 2; root->has_node(NodePath(name)); n++) {
			name = "CutscenePlayer" + itos(n);
		}
		player->set_name(name);
	}
	Node *animation_root = made ? root : player->get_node_or_null(player->get_root_node());
	if (!animation_root) {
		show_message(TTR("The AnimationPlayer's root node isn't found."));
		return Dictionary();
	}
	PackedStringArray notes;
	const Ref<Animation> baked = motion->bake_animation(animation_root, root, &notes);
	ERR_FAIL_COND_V(baked.is_null(), Dictionary());
	String name = motion->get_path().is_resource_file() ? motion->get_path().get_file().get_basename() : String("cutscene");
	name = AnimationLibrary::validate_library_name(name);
	if (name.is_empty()) {
		name = "cutscene";
	}

	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	undo_redo->create_action(TTR("Bake Cutscene"), UndoRedo::MERGE_DISABLE, root);
	if (made) {
		undo_redo->add_do_method(root, "add_child", player, true);
		undo_redo->add_do_method(player, "set_owner", root);
		undo_redo->add_do_reference(player);
		undo_redo->add_undo_method(root, "remove_child", player);
	}
	Ref<AnimationLibrary> library = made || !player->has_animation_library(StringName()) ? Ref<AnimationLibrary>() : player->get_animation_library(StringName());
	if (library.is_null()) {
		library.instantiate();
		library->add_animation(name, baked);
		undo_redo->add_do_method(player, "add_animation_library", StringName(), library);
		undo_redo->add_undo_method(player, "remove_animation_library", StringName());
	} else {
		const Ref<Animation> old = library->has_animation(name) ? library->get_animation(name) : Ref<Animation>();
		if (old.is_valid()) {
			undo_redo->add_do_method(library.ptr(), "remove_animation", name);
		}
		undo_redo->add_do_method(library.ptr(), "add_animation", name, baked);
		undo_redo->add_undo_method(library.ptr(), "remove_animation", name);
		if (old.is_valid()) {
			undo_redo->add_undo_method(library.ptr(), "add_animation", name, old);
		}
	}
	undo_redo->commit_action();

	Dictionary result;
	result["player"] = root->get_path_to(player);
	result["animation"] = name;
	result["notes"] = notes;
	last_bake = result;
	return result;
}

// The guide.

void MotionWorkspace::show_guide() {
	guide_dialog->popup_centered_clamped(Size2(620, 560) * EDSCALE, 0.8);
}

void MotionWorkspace::_update_timecode() {
	if (motion.is_null()) {
		timecode->set_text(String());
		return;
	}
	const double fps = MAX(1.0, motion->get_fps());
	const int frame = int(Math::round(playhead * fps));
	const int seconds = int(playhead);
	timecode->set_text(vformat("%02d:%02d.%02d  f%d / %s s", seconds / 60, seconds % 60, frame - int(seconds * fps), frame, String::num(motion->get_length(), 2)));
}

String MotionWorkspace::get_subtitle_text() const {
	MotionPlayer *preview = _get_preview();
	if (!preview || motion.is_null()) {
		return String();
	}
	const int line = preview->get_current_subtitle();
	if (line < 0 || line >= motion->get_item_count(MotionAnimation::LIST_SUBTITLES)) {
		return String();
	}
	const String speaker = motion->get_item_field(MotionAnimation::LIST_SUBTITLES, line, "speaker");
	const String text = motion->get_item_field(MotionAnimation::LIST_SUBTITLES, line, "text");
	return speaker.is_empty() ? text : speaker + ": " + text;
}

void MotionWorkspace::set_active(bool p_active) {
	if (active == p_active) {
		return;
	}
	active = p_active;
	toolbar->set_visible(active);
	timeline_panel->set_visible(active);
	set_visible(active);
	set_process(active);
	set_process_input(active);
	taken_keys.clear();
	if (active) {
		_apply_full_space(true);
		AnimationPlayerEditor::set_keying_target(this);
		controls->set_active(true);
		shot_view_was_on = Node3DEditor::get_singleton() && Node3DEditor::get_singleton()->get_editor_viewport(0)->is_cinematic_preview();
		_apply_shot_view();
		_update_title();
		_update_list(true);
		timeline->update_rows();
		_queue_rebuild();
	} else {
		set_pilot(false);
		_apply_full_space(false);
		controls->set_active(false);
		if (AnimationPlayerEditor::get_keying_target() == this) {
			AnimationPlayerEditor::set_keying_target(nullptr);
		}
		if (editing) {
			cancel_edit();
		}
		_end_preview();
		if (Node3DEditor::get_singleton() && shot_view) {
			Node3DEditor::get_singleton()->get_editor_viewport(0)->set_cinematic_preview(shot_view_was_on);
		}
	}
}

Dictionary MotionWorkspace::get_layout() const {
	Dictionary layout;
	layout["shot_view"] = shot_view;
	layout["motion_path"] = controls->is_showing_path();
	layout["onion_skin"] = controls->is_showing_onion();
	layout["timeline"] = timeline->get_layout();
	layout["graph"] = is_graph_view();
	layout["auto_key"] = auto_key;
	if (motion.is_valid() && !motion->get_path().is_empty() && !motion->get_path().contains("::")) {
		layout["open"] = motion->get_path();
	}
	return layout;
}

void MotionWorkspace::set_layout(const Dictionary &p_layout) {
	shot_view = p_layout.get("shot_view", false);
	shot_button->set_pressed_no_signal(shot_view);
	controls->set_show_path(p_layout.get("motion_path", true));
	controls->set_show_onion(p_layout.get("onion_skin", false));
	path_button->set_pressed_no_signal(controls->is_showing_path());
	onion_button->set_pressed_no_signal(controls->is_showing_onion());
	timeline->set_layout(p_layout.get("timeline", Dictionary()));
	set_graph_view(p_layout.get("graph", false));
	set_auto_key(p_layout.get("auto_key", true));
	show_all_button->set_pressed_no_signal(timeline->is_showing_all());
	const String open = p_layout.get("open", String());
	if (motion.is_null() && !open.is_empty() && ResourceLoader::exists(open)) {
		const Ref<MotionAnimation> loaded = ResourceLoader::load(open);
		if (loaded.is_valid()) {
			_set_motion(loaded);
		}
	}
	if (active) {
		_apply_shot_view();
	}
}

void MotionWorkspace::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE: {
			EditorNode::get_singleton()->get_editor_selection()->connect(SNAME("selection_changed"), callable_mp(this, &MotionWorkspace::_editor_selection_changed));
			EditorUndoRedoManager::get_singleton()->connect(SNAME("history_changed"), callable_mp(this, &MotionWorkspace::_history_changed));
		} break;

		case NOTIFICATION_THEME_CHANGED: {
			stage_button->set_button_icon(get_editor_theme_icon(SNAME("PackedScene")));
			rewind_button->set_button_icon(get_editor_theme_icon(SNAME("PlayStartBackwards")));
			play_button->set_button_icon(get_editor_theme_icon(SNAME("MainPlay")));
			key_button->set_button_icon(get_editor_theme_icon(SNAME("Key")));
			auto_key_button->set_button_icon(get_editor_theme_icon(SNAME("AutoKey")));
			shot_button->set_button_icon(get_editor_theme_icon(SNAME("Camera3D")));
			path_button->set_button_icon(get_editor_theme_icon(SNAME("Path3D")));
			onion_button->set_button_icon(get_editor_theme_icon(SNAME("Onion")));
			file_menu->set_button_icon(get_editor_theme_icon(SNAME("MotionAnimation")));
			bind_button->set_button_icon(get_editor_theme_icon(SNAME("Instance")));
			add_menu->set_button_icon(get_editor_theme_icon(SNAME("Add")));
			settings_button->set_button_icon(get_editor_theme_icon(SNAME("Tools")));
			remove_button->set_button_icon(get_editor_theme_icon(SNAME("Remove")));
			show_all_button->set_button_icon(get_editor_theme_icon(SNAME("GuiVisibilityVisible")));
			PopupMenu *add_popup = add_menu->get_popup();
			add_popup->set_item_icon(add_popup->get_item_index(ADD_CAMERA), get_editor_theme_icon(SNAME("Camera3D")));
			add_popup->set_item_icon(add_popup->get_item_index(ADD_POINT), get_editor_theme_icon(SNAME("Marker3D")));
			add_popup->set_item_icon(add_popup->get_item_index(ADD_SCENE), get_editor_theme_icon(SNAME("PackedScene")));
			PopupMenu *event_popup = event_menu->get_popup();
			event_popup->set_item_icon(0, get_editor_theme_icon(SNAME("MemberMethod")));
			event_popup->set_item_icon(1, get_editor_theme_icon(SNAME("Signal")));
			event_popup->set_item_icon(2, get_editor_theme_icon(SNAME("GuiVisibilityVisible")));
		} break;

		case NOTIFICATION_PROCESS: {
			if (rebuild_queued) {
				_update_preview();
			}
			_update_pilot();
			_update_monitor();
			if (graph_preview_queued) {
				graph_preview_queued = false;
				MotionPlayer *graph_preview = _get_preview();
				if (graph_preview && graph_preview->is_active()) {
					_rebuild_preview(graph_preview);
				}
			}
			MotionPlayer *preview = _get_preview();
			Node *root = _get_scene_root();
			if (motion.is_valid() && root && (!preview || preview->get_parent() != root)) {
				// Another scene came to the front.
				_update_preview();
				_update_title();
				preview = _get_preview();
			}
			const bool playing = preview && preview->get_state() == MotionPlayer::STATE_PLAYING;
			if (playing) {
				applied_valid = false;
			} else if (!applied_valid && preview && preview->is_active() && !editing) {
				_remember_applied();
			}
			if (playing || (preview && preview->is_active() && preview->get_time() != playhead)) {
				playhead = preview->get_time();
				timeline->ensure_playhead_visible();
				_update_timecode();
			}
			play_button->set_button_icon(get_editor_theme_icon(playing ? SNAME("Pause") : SNAME("MainPlay")));
			if (list_queued) {
				list_queued = false;
				_update_list(true);
			} else {
				_update_list();
			}
			controls->update();
			// Subtitles show over the shot view.
			static int shown_subtitle = -2;
			const int subtitle = preview ? preview->get_current_subtitle() : -1;
			if (subtitle != shown_subtitle) {
				shown_subtitle = subtitle;
				if (Node3DEditor::get_singleton()) {
					Node3DEditor::get_singleton()->update_all_gizmos();
					for (int i = 0; i < Node3DEditor::VIEWPORTS_COUNT; i++) {
						Node3DEditor::get_singleton()->get_editor_viewport(i)->update_surface();
					}
				}
			}
		} break;
	}
}

void MotionWorkspace::_bind_methods() {
	ClassDB::bind_method(D_METHOD("_apply_snapshot", "target", "snapshot", "version_step"), &MotionWorkspace::_apply_snapshot);

	// For editor scripts and tests: what the tab's buttons do.
	ClassDB::bind_method(D_METHOD("get_motion"), &MotionWorkspace::get_motion);
	ClassDB::bind_method(D_METHOD("edit_motion", "motion"), &MotionWorkspace::edit_motion);
	ClassDB::bind_method(D_METHOD("new_motion"), &MotionWorkspace::new_motion);
	ClassDB::bind_method(D_METHOD("save_motion", "path"), &MotionWorkspace::save_motion, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("is_dirty"), &MotionWorkspace::is_dirty);
	ClassDB::bind_method(D_METHOD("bind_nodes", "nodes"), &MotionWorkspace::bind_nodes);
	ClassDB::bind_method(D_METHOD("set_playhead", "time"), &MotionWorkspace::set_playhead);
	ClassDB::bind_method(D_METHOD("get_playhead"), &MotionWorkspace::get_playhead);
	ClassDB::bind_method(D_METHOD("add_shot_at_playhead"), &MotionWorkspace::add_shot_at_playhead);
	ClassDB::bind_method(D_METHOD("add_subtitle_at_playhead"), &MotionWorkspace::add_subtitle_at_playhead);
	ClassDB::bind_method(D_METHOD("add_sounds", "paths", "time"), &MotionWorkspace::add_sounds);
	ClassDB::bind_method(D_METHOD("add_switch_key_at_playhead"), &MotionWorkspace::add_switch_key_at_playhead);
	ClassDB::bind_method(D_METHOD("key_element", "element"), &MotionWorkspace::key_element);
	ClassDB::bind_method(D_METHOD("get_element_node", "element"), &MotionWorkspace::get_element_node);
	ClassDB::bind_method(D_METHOD("get_toolbar"), &MotionWorkspace::get_toolbar);
	ClassDB::bind_method(D_METHOD("get_timeline_panel"), &MotionWorkspace::get_timeline_panel);
	ClassDB::bind_method(D_METHOD("get_controls"), &MotionWorkspace::get_controls);
	ClassDB::bind_method(D_METHOD("key_bones", "skeleton", "bones"), &MotionWorkspace::key_bones);
	ClassDB::bind_method(D_METHOD("is_track_shown", "track"), &MotionWorkspace::is_track_shown);
	ClassDB::bind_method(D_METHOD("set_time_selection", "ramp_in", "hold_in", "hold_out", "ramp_out"), &MotionWorkspace::set_time_selection);
	ClassDB::bind_method(D_METHOD("clear_time_selection"), &MotionWorkspace::clear_time_selection);
	ClassDB::bind_method(D_METHOD("time_selection_edge_at_playhead", "handle"), &MotionWorkspace::time_selection_edge_at_playhead);
	ClassDB::bind_method(D_METHOD("change_time_selection_falloff", "amount", "side"), &MotionWorkspace::change_time_selection_falloff, DEFVAL(-1));
	ClassDB::bind_method(D_METHOD("auto_smooth"), &MotionWorkspace::auto_smooth);
	ClassDB::bind_method(D_METHOD("stop_motion"), &MotionWorkspace::stop_motion);
	ClassDB::bind_method(D_METHOD("get_time_selection_times"), &MotionWorkspace::get_time_selection_times);
	ClassDB::bind_method(D_METHOD("set_time_selection_shape", "shape"), &MotionWorkspace::set_time_selection_shape);
	ClassDB::bind_method(D_METHOD("get_falloff_weight", "time"), &MotionWorkspace::get_falloff_weight);
	ClassDB::bind_method(D_METHOD("time_selection_operation", "operation"), &MotionWorkspace::time_selection_operation);
	ClassDB::bind_method(D_METHOD("set_graph_view", "graph"), &MotionWorkspace::set_graph_view);
	ClassDB::bind_method(D_METHOD("set_pilot", "pilot"), &MotionWorkspace::set_pilot);
	ClassDB::bind_method(D_METHOD("is_pilot"), &MotionWorkspace::is_pilot);
	ClassDB::bind_method(D_METHOD("set_monitor_visible", "visible"), &MotionWorkspace::set_monitor_visible);
	ClassDB::bind_method(D_METHOD("is_monitor_shown"), &MotionWorkspace::is_monitor_shown);
	ClassDB::bind_method(D_METHOD("bake_to_animation_player", "player"), &MotionWorkspace::bake_to_animation_player);
	ClassDB::bind_method(D_METHOD("show_guide"), &MotionWorkspace::show_guide);
	ClassDB::bind_method(D_METHOD("set_auto_key", "auto_key"), &MotionWorkspace::set_auto_key);
	ClassDB::bind_method(D_METHOD("is_auto_key"), &MotionWorkspace::is_auto_key);
	ClassDB::bind_method(D_METHOD("get_unkeyed_changes"), &MotionWorkspace::get_unkeyed_changes);
	ClassDB::bind_method(D_METHOD("is_graph_view"), &MotionWorkspace::is_graph_view);
	ClassDB::bind_method(D_METHOD("get_graph_editor"), &MotionWorkspace::get_graph_editor);
}

static Button *make_flat_button(const String &p_tooltip) {
	Button *button = memnew(Button);
	button->set_theme_type_variation("FlatButton");
	button->set_tooltip_text(p_tooltip);
	return button;
}

// The button's tooltip names the shortcut, as rebound. The context is the button itself: the tab
// reads the keys (input()), not the button.
static void show_shortcut(Button *p_button, const Ref<Shortcut> &p_shortcut) {
	p_button->set_shortcut(p_shortcut);
	p_button->set_shortcut_context(p_button);
}

MotionWorkspace::MotionWorkspace() {
	_register_shortcuts();
	set_name(TTRC("Motion"));
	set_custom_minimum_size(Size2(230 * EDSCALE, 0));

	item_edit = memnew(MotionItemEdit);
	item_edit->set_workspace(this);

	// The toolbar, in the 3D editor's menu bar.
	toolbar = memnew(HBoxContainer);
	toolbar->add_child(memnew(VSeparator));
	file_menu = memnew(MenuButton);
	file_menu->set_flat(false);
	file_menu->set_theme_type_variation("FlatMenuButton");
	file_menu->set_tooltip_text(TTRC("The cutscene being made: new, open, save."));
	PopupMenu *file_popup = file_menu->get_popup();
	file_popup->add_item(TTRC("New Cutscene"), FILE_NEW);
	file_popup->add_item(TTRC("Open Cutscene..."), FILE_OPEN);
	file_popup->add_separator();
	file_popup->add_item(TTRC("Save Cutscene"), FILE_SAVE);
	file_popup->add_item(TTRC("Save Cutscene As..."), FILE_SAVE_AS);
	file_popup->add_separator();
	file_popup->add_item(TTRC("Cutscene Settings"), FILE_SETTINGS);
	file_popup->add_separator();
	file_popup->add_item(TTRC("Bake to AnimationPlayer"), FILE_BAKE);
	file_popup->set_item_tooltip(-1, TTRC("An ordinary animation of this cutscene, in the AnimationPlayer selected in the level or in a new one. Cameras cut through their Current, on/off keys become Visible and Process Mode. What an AnimationPlayer can't do (the cutscene's own elements, subtitles, camera blends, most sounds) is left out and listed."));
	file_popup->add_separator();
	file_popup->add_item(TTRC("Guide"), FILE_GUIDE);
	file_popup->add_item(TTRC("Keyboard Shortcuts..."), FILE_SHORTCUTS);
	file_popup->connect(SceneStringName(id_pressed), callable_mp(this, &MotionWorkspace::_file_menu_pressed));
	toolbar->add_child(file_menu);
	stage_button = make_flat_button(String());
	stage_button->connect(SceneStringName(pressed), callable_mp(this, &MotionWorkspace::_open_stage));
	stage_button->hide();
	toolbar->add_child(stage_button);
	toolbar->add_child(memnew(VSeparator));
	rewind_button = make_flat_button(TTRC("Back to the start."));
	rewind_button->connect(SceneStringName(pressed), callable_mp(this, &MotionWorkspace::_rewind_pressed));
	toolbar->add_child(rewind_button);
	play_button = make_flat_button(TTRC("Play or pause the cutscene over the scene."));
	play_button->connect(SceneStringName(pressed), callable_mp(this, &MotionWorkspace::_play_pressed));
	toolbar->add_child(play_button);
	timecode = memnew(Label);
	timecode->set_custom_minimum_size(Size2(150 * EDSCALE, 0));
	timecode->set_tooltip_text(TTRC("Minutes:seconds.frames, the frame, and the cutscene's length."));
	timecode->set_mouse_filter(MOUSE_FILTER_PASS);
	toolbar->add_child(timecode);
	toolbar->add_child(memnew(VSeparator));
	key_button = make_flat_button(TTRC("Key the selection at the playhead: its position and rotation, or the selected bones.\nThe Inspector's key buttons key any property, and K in the viewer keys the selection too."));
	key_button->set_text(TTRC("Key"));
	key_button->connect(SceneStringName(pressed), callable_mp(this, &MotionWorkspace::_key_pressed));
	toolbar->add_child(key_button);
	auto_key_button = make_flat_button(TTRC("Auto Key: what you move or pose is keyed at the playhead as soon as you let go, with no need to press Key.\nTurned off, a change stays until you go to another time; press Key to keep it."));
	auto_key_button->set_toggle_mode(true);
	auto_key_button->set_pressed_no_signal(auto_key);
	auto_key_button->connect(SceneStringName(toggled), callable_mp(this, &MotionWorkspace::set_auto_key));
	toolbar->add_child(auto_key_button);
	shot_button = make_flat_button(TTRC("Shot View: look through the shot's camera at the playhead, with its subtitles."));
	shot_button->set_toggle_mode(true);
	shot_button->connect(SceneStringName(toggled), callable_mp(this, &MotionWorkspace::_shot_toggled));
	toolbar->add_child(shot_button);
	pilot_button = make_flat_button(TTRC("Pilot: navigate the view to move the shot's camera at the playhead, as you'd fly the editor's camera. Key keys the camera. Seeking or a cut takes the view to the camera there."));
	pilot_button->set_text(TTRC("Pilot"));
	pilot_button->set_toggle_mode(true);
	pilot_button->connect(SceneStringName(toggled), callable_mp(this, &MotionWorkspace::set_pilot));
	toolbar->add_child(pilot_button);
	monitor_button = make_flat_button(TTRC("Shot Monitor: what the shot's camera at the playhead sees, under the controls, while you work in the view."));
	monitor_button->set_text(TTRC("Monitor"));
	monitor_button->set_toggle_mode(true);
	monitor_button->set_pressed_no_signal(true);
	monitor_button->connect(SceneStringName(toggled), callable_mp(this, &MotionWorkspace::set_monitor_visible));
	toolbar->add_child(monitor_button);
	toolbar->add_child(memnew(VSeparator));
	path_button = make_flat_button(TTRC("Motion Path: where the selected controls and nodes go over the cutscene. A dot each frame, a bigger dot on each key, a ring at the playhead."));
	path_button->set_toggle_mode(true);
	path_button->set_pressed_no_signal(true);
	toolbar->add_child(path_button);
	onion_button = make_flat_button(TTRC("Onion Skin: the posed character a few frames before (orange) and after (green) the playhead."));
	onion_button->set_toggle_mode(true);
	toolbar->add_child(onion_button);
	toolbar->hide();

	// Elements.
	title = memnew(Label);
	title->set_theme_type_variation("HeaderSmall");
	title->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	add_child(title);

	HBoxContainer *element_bar = memnew(HBoxContainer);
	Label *elements_label = memnew(Label);
	elements_label->set_text(TTRC("Elements"));
	elements_label->set_h_size_flags(SIZE_EXPAND_FILL);
	element_bar->add_child(elements_label);
	bind_button = make_flat_button(TTRC("Bind: the nodes selected in the viewer become elements of the cutscene, found in the level by their path.\nWith nothing selected, pick one from the scene."));
	bind_button->set_text(TTRC("Bind"));
	bind_button->connect(SceneStringName(pressed), callable_mp(this, &MotionWorkspace::_bind_selected));
	element_bar->add_child(bind_button);
	add_menu = memnew(MenuButton);
	add_menu->set_tooltip_text(TTRC("Add an element of the cutscene's own, made when it plays and freed when it ends."));
	add_menu->get_popup()->add_item(TTRC("Camera at View"), ADD_CAMERA);
	add_menu->get_popup()->add_item(TTRC("Point at View"), ADD_POINT);
	add_menu->get_popup()->add_item(TTRC("Instance of a Scene..."), ADD_SCENE);
	add_menu->get_popup()->connect(SceneStringName(id_pressed), callable_mp(this, &MotionWorkspace::_add_menu_pressed));
	element_bar->add_child(add_menu);
	settings_button = make_flat_button(TTRC("The selected element's settings, in the Inspector: how it is found, what is put back, what it hides."));
	settings_button->connect(SceneStringName(pressed), callable_mp(this, &MotionWorkspace::_settings_pressed));
	element_bar->add_child(settings_button);
	remove_button = make_flat_button(TTRC("Remove the selected element, with its tracks."));
	remove_button->connect(SceneStringName(pressed), callable_mp(this, &MotionWorkspace::_remove_selected));
	element_bar->add_child(remove_button);
	add_child(element_bar);

	element_tree = memnew(Tree);
	element_tree->set_columns(2);
	element_tree->set_column_expand(1, false);
	element_tree->set_column_custom_minimum_width(1, 56 * EDSCALE);
	element_tree->set_hide_root(true);
	element_tree->set_select_mode(Tree::SELECT_MULTI);
	element_tree->set_v_size_flags(SIZE_EXPAND_FILL);
	// A few elements; the character's controls get the room.
	element_tree->set_stretch_ratio(0.5);
	element_tree->set_theme_type_variation("TreeSecondary");
	element_tree->connect("multi_selected", callable_mp(this, &MotionWorkspace::_element_selected).unbind(3));
	element_tree->connect("item_edited", callable_mp(this, &MotionWorkspace::_element_edited));
	element_tree->connect("item_activated", callable_mp(this, &MotionWorkspace::_element_activated));
	element_tree->connect("empty_clicked", callable_mp(this, &MotionWorkspace::_element_tree_empty_clicked));
	element_tree->set_tooltip_text(TTRC("Click an element to select it, Ctrl+click to add or take one away, click empty space to select none."));
	element_tree->set_drag_forwarding(callable_mp(this, &MotionWorkspace::_list_drag_data), callable_mp(this, &MotionWorkspace::_list_can_drop), callable_mp(this, &MotionWorkspace::_list_drop));
	add_child(element_tree);

	hint = memnew(Label);
	hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	hint->set_custom_minimum_size(Size2(100 * EDSCALE, 0));
	hint->set_theme_type_variation("EditorHelpBitContent");
	add_child(hint);

	controls = memnew(MotionControls);
	controls->set_workspace(this);
	controls->set_v_size_flags(SIZE_EXPAND_FILL);
	controls->set_stretch_ratio(1.6);
	add_child(controls);

	monitor_panel = memnew(VBoxContainer);
	monitor_label = memnew(Label);
	monitor_label->set_theme_type_variation("HeaderSmall");
	monitor_label->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	monitor_panel->add_child(monitor_label);
	monitor = memnew(AsosdotCameraView);
	monitor->set_custom_minimum_size(Size2(0, 150 * EDSCALE));
	monitor->set_half_resolution(true);
	monitor_panel->add_child(monitor);
	monitor_panel->hide();
	add_child(monitor_panel);

	guide_dialog = memnew(AcceptDialog);
	guide_dialog->set_title(TTRC("Motion Editor Guide"));
	{
		RichTextLabel *guide_text = memnew(RichTextLabel);
		guide_text->set_use_bbcode(true);
		guide_text->set_fit_content(false);
		guide_text->set_custom_minimum_size(Size2(560, 460) * EDSCALE);
		guide_text->set_text(TTR("[b]1. Start.[/b] Open the level the cutscene plays in, then this tab. Cutscene > New Cutscene.\n\n"
								 "[b]2. Bind.[/b] Select what moves (a character, a door, a camera) and press Bind. [b]+[/b] adds the cutscene's own camera, point or scene instance.\n\n"
								 "[b]3. Pose and key.[/b] Move the playhead, then move or pose an element: with Auto Key on (the key button with the dot) it is keyed when you let go. A character's rig controls are listed under the elements: select one, move its handle. Motion Path and Onion Skin show where things go.\n\n"
								 "[b]4. Falloff: change the motion, not a frame.[/b] Make a time selection: Shift+drag on the ruler, or [ and ] at the playhead (Shift+[ and Shift+] for the ramps). A pose made inside it changes the motion around the playhead, fading out through the ramps. Shift+wheel over the timeline widens or narrows the fade (Ctrl+Shift+wheel: the side under the mouse). Time Selection > Smooth (Alt+S) softens the motion in it. Alt+[ clears it.\n\n"
								 "[b]Smooth and stop.[/b] Auto Smooth (timeline bar) makes everything move smoothly between its keys, any time. Stop (Alt+H) makes the selected thing come to rest across the time selection's hold and set off again, easing in and out.\n\n"
								 "[b]5. Shape the curves.[/b] Graph shows the shown tracks as curves (G grab, S scale, T interpolation, V handles).\n\n"
								 "[b]6. Shots.[/b] Select a camera element and press the Shots lane's [b]+[/b]: from there on, that camera is on screen. Shot View looks through it. Pilot flies it with the view's navigation; Key keys it. The Monitor shows the shot while you work.\n\n"
								 "[b]7. Sound, subtitles, events.[/b] Drop audio on the timeline. The Subtitles and Events lanes' [b]+[/b] add lines, method calls and transmissions.\n\n"
								 "[b]8. Save and play.[/b] Cutscene > Save. From the level's script:\n[code]await MotionPlayer.play_file(\"res://cutscenes/outro.maa\", self).finished[/code]\n\n"
								 "[b]9. Or bake.[/b] Cutscene > Bake to AnimationPlayer makes an ordinary animation of it in the level.\n\n"
								 "[b]Keys.[/b] Space plays and pauses, Shift+Space from the start, Home and End, Left and Right a frame, Up and Down the next key, K keys, Shift+K Auto Key, [ and ] the time selection, Alt+S Smooth, C Shot View, Shift+C Pilot, Ctrl+Tab the Graph. Cutscene > Keyboard Shortcuts rebinds them."));
		guide_dialog->add_child(guide_text);
	}
	add_child(guide_dialog);
	show_shortcut(rewind_button, ED_GET_SHORTCUT("motion_editor/go_to_start"));
	show_shortcut(play_button, ED_GET_SHORTCUT("motion_editor/play_pause"));
	show_shortcut(key_button, ED_GET_SHORTCUT("motion_editor/key"));
	show_shortcut(auto_key_button, ED_GET_SHORTCUT("motion_editor/auto_key"));
	show_shortcut(shot_button, ED_GET_SHORTCUT("motion_editor/shot_view"));
	show_shortcut(pilot_button, ED_GET_SHORTCUT("motion_editor/pilot"));
	show_shortcut(monitor_button, ED_GET_SHORTCUT("motion_editor/monitor"));
	show_shortcut(path_button, ED_GET_SHORTCUT("motion_editor/motion_path"));
	show_shortcut(onion_button, ED_GET_SHORTCUT("motion_editor/onion_skin"));
	path_button->connect(SceneStringName(toggled), callable_mp(controls, &MotionControls::set_show_path));
	onion_button->connect(SceneStringName(toggled), callable_mp(controls, &MotionControls::set_show_onion));

	// The timeline.
	timeline_panel = memnew(VBoxContainer);
	timeline_panel->set_custom_minimum_size(Size2(0, 300 * EDSCALE));
	HBoxContainer *timeline_bar = memnew(HBoxContainer);
	Label *timeline_label = memnew(Label);
	timeline_label->set_text(TTRC("Timeline"));
	timeline_label->set_theme_type_variation("HeaderSmall");
	timeline_bar->add_child(timeline_label);
	Label *timeline_help = memnew(Label);
	timeline_help->set_text(TTRC("Drag a box on empty space to select keys. Shift+drag the ruler, or [ and ], for a time selection; Shift+wheel widens its falloff. Ctrl+wheel zooms, middle drag pans."));
	timeline_help->set_h_size_flags(SIZE_EXPAND_FILL);
	timeline_help->set_text_overrun_behavior(TextServer::OVERRUN_TRIM_ELLIPSIS);
	timeline_help->set_modulate(Color(1, 1, 1, 0.55));
	timeline_bar->add_child(timeline_help);
	show_all_button = make_flat_button(TTRC("Show the tracks of every element, not only of the selected ones."));
	show_all_button->set_text(TTRC("Show All"));
	show_all_button->set_toggle_mode(true);
	timeline_bar->add_child(show_all_button);
	show_shortcut(show_all_button, ED_GET_SHORTCUT("motion_editor/show_all"));
	event_menu = memnew(MenuButton);
	event_menu->hide();
	event_menu->get_popup()->add_item(TTRC("Call Method (on the selected element)"), EVENT_CALL);
	event_menu->get_popup()->add_item(TTRC("Transmit"), EVENT_TRANSMIT);
	event_menu->get_popup()->add_item(TTRC("On/Off Key (of the selected element)"), 2);
	event_menu->get_popup()->connect(SceneStringName(id_pressed), callable_mp(this, &MotionWorkspace::_event_menu_pressed));
	timeline_bar->add_child(event_menu);
	time_menu = memnew(MenuButton);
	time_menu->set_text(TTRC("Time Selection"));
	time_menu->set_tooltip_text(TTRC("Shift+drag on the ruler makes a time selection: a hold where a key counts fully and ramps where it fades out. Keying inside it changes the motion around the playhead, not just one frame."));
	{
		PopupMenu *popup = time_menu->get_popup();
		popup->add_item(TTRC("Hold the Pose"), TIME_HOLD);
		popup->set_item_tooltip(-1, TTRC("The pose at the playhead, held across the selection (faded through the ramps)."));
		popup->add_item(TTRC("Blend to Rest"), TIME_REST);
		popup->set_item_tooltip(-1, TTRC("Back toward the rest pose (bones) or where the level has it (nodes) across the selection."));
		popup->add_shortcut(ED_GET_SHORTCUT("motion_editor/stop"), TIME_STOP);
		popup->set_item_tooltip(-1, TTRC("Makes what the timeline shows stop across the hold and set off again after it, easing into the stop and out of it through the ramps, without a wobble. Without a time selection, a half-second stop from the playhead."));
		popup->add_shortcut(ED_GET_SHORTCUT("motion_editor/smooth"), TIME_SMOOTH);
		popup->set_item_tooltip(-1, TTRC("Softens the motion: rounds off sudden starts, stops and turns, and takes the jitter out. Full in the hold, fading through the ramps; the whole cutscene without a time selection. Again to smooth more."));
		popup->add_item(TTRC("Thin Keys"), TIME_THIN);
		popup->set_item_tooltip(-1, TTRC("Removes the keys the keys around them give anyway."));
		popup->add_separator(TTRC("Falloff"));
		popup->add_radio_check_item(TTRC("Linear"), TIME_MENU_SHAPE + MotionTimeSelection::SHAPE_LINEAR);
		popup->add_radio_check_item(TTRC("Smooth"), TIME_MENU_SHAPE + MotionTimeSelection::SHAPE_SMOOTH);
		popup->add_radio_check_item(TTRC("Ease In"), TIME_MENU_SHAPE + MotionTimeSelection::SHAPE_EASE_IN);
		popup->add_radio_check_item(TTRC("Ease Out"), TIME_MENU_SHAPE + MotionTimeSelection::SHAPE_EASE_OUT);
		popup->add_separator(TTRC("Make one"));
		popup->add_shortcut(ED_GET_SHORTCUT("motion_editor/hold_start"), TIME_MENU_HOLD_IN);
		popup->add_shortcut(ED_GET_SHORTCUT("motion_editor/hold_end"), TIME_MENU_HOLD_OUT);
		popup->add_shortcut(ED_GET_SHORTCUT("motion_editor/ramp_start"), TIME_MENU_RAMP_IN);
		popup->add_shortcut(ED_GET_SHORTCUT("motion_editor/ramp_end"), TIME_MENU_RAMP_OUT);
		popup->add_item(TTRC("Select All Time"), TIME_MENU_SELECT_ALL);
		popup->add_item(TTRC("Clear Time Selection"), TIME_MENU_CLEAR);
		popup->connect(SceneStringName(id_pressed), callable_mp(this, &MotionWorkspace::_time_menu_pressed));
	}
	// The tab's own key handling runs these (it knows when to leave a key alone).
	time_menu->set_disable_shortcuts(true);
	timeline_bar->add_child(time_menu);
	timeline_bar->move_child(time_menu, show_all_button->get_index());
	auto_smooth_button = make_flat_button(TTRC("Auto Smooth: every track of the cutscene moves smoothly between its keys (a curve instead of straight lines), the keys staying as they are, and where something holds still it stays still. Use it any time; new keys follow. One undo step."));
	auto_smooth_button->set_text(TTRC("Auto Smooth"));
	auto_smooth_button->connect(SceneStringName(pressed), callable_mp(this, &MotionWorkspace::auto_smooth));
	timeline_bar->add_child(auto_smooth_button);
	timeline_bar->move_child(auto_smooth_button, time_menu->get_index());
	stop_button = make_flat_button(TTRC("Stop: what the timeline shows stops across the time selection's hold and sets off again after it, easing in and out through its ramps. Without a time selection, a half-second stop from the playhead."));
	stop_button->set_text(TTRC("Stop"));
	stop_button->connect(SceneStringName(pressed), callable_mp(this, &MotionWorkspace::stop_motion));
	timeline_bar->add_child(stop_button);
	timeline_bar->move_child(stop_button, time_menu->get_index());
	show_shortcut(stop_button, ED_GET_SHORTCUT("motion_editor/stop"));
	show_shortcut(auto_smooth_button, ED_GET_SHORTCUT("motion_editor/auto_smooth"));
	graph_button = make_flat_button(TTRC("Graph: the shown tracks' numbers as curves, to shape how they move between keys. Ctrl+Tab in the curves, or the button, goes back to the keys."));
	graph_button->set_text(TTRC("Graph"));
	graph_button->set_toggle_mode(true);
	timeline_bar->add_child(graph_button);
	timeline_bar->move_child(graph_button, time_menu->get_index());
	_update_time_menu();
	timeline_panel->add_child(timeline_bar);
	timeline = memnew(MotionTimeline);
	timeline->set_workspace(this);
	timeline_panel->add_child(timeline);
	show_all_button->connect(SceneStringName(toggled), callable_mp(timeline, &MotionTimeline::set_show_all));
	graph = memnew(AsosdotGraphEditor);
	graph->set_v_size_flags(SIZE_EXPAND_FILL);
	graph->set_host(timeline);
	graph->hide();
	graph->connect("timeline_changed", callable_mp(this, &MotionWorkspace::_graph_playhead));
	timeline_panel->add_child(graph);
	timeline->connect(SceneStringName(draw), callable_mp(this, &MotionWorkspace::_timeline_drawn));
	graph_button->connect(SceneStringName(toggled), callable_mp(this, &MotionWorkspace::set_graph_view));
	timeline_panel->hide();

	// Dialogs.
	open_dialog = memnew(EditorFileDialog);
	open_dialog->set_file_mode(EditorFileDialog::FILE_MODE_OPEN_FILE);
	open_dialog->add_filter("*.maa", TTRC("Cutscene"));
	open_dialog->connect("file_selected", callable_mp(this, &MotionWorkspace::_open_chosen));
	add_child(open_dialog);
	save_dialog = memnew(EditorFileDialog);
	save_dialog->set_file_mode(EditorFileDialog::FILE_MODE_SAVE_FILE);
	save_dialog->add_filter("*.maa", TTRC("Cutscene"));
	save_dialog->connect("file_selected", callable_mp(this, &MotionWorkspace::_save_chosen));
	add_child(save_dialog);
	scene_dialog = memnew(EditorFileDialog);
	scene_dialog->set_file_mode(EditorFileDialog::FILE_MODE_OPEN_FILE);
	scene_dialog->add_filter("*.tscn,*.scn", TTRC("Scene"));
	scene_dialog->connect("file_selected", callable_mp(this, &MotionWorkspace::_scene_chosen));
	add_child(scene_dialog);
	sound_dialog = memnew(EditorFileDialog);
	sound_dialog->set_file_mode(EditorFileDialog::FILE_MODE_OPEN_FILES);
	List<String> sound_extensions;
	ResourceLoader::get_recognized_extensions_for_type("AudioStream", &sound_extensions);
	for (const String &extension : sound_extensions) {
		sound_dialog->add_filter("*." + extension);
	}
	sound_dialog->connect("files_selected", callable_mp(this, &MotionWorkspace::_sound_chosen));
	add_child(sound_dialog);
	bind_dialog = memnew(SceneTreeDialog);
	bind_dialog->set_title(TTRC("Bind a Node to the Cutscene"));
	bind_dialog->connect("selected", callable_mp(this, &MotionWorkspace::_bind_chosen));
	add_child(bind_dialog);
	discard_dialog = memnew(ConfirmationDialog);
	discard_dialog->set_text(TTRC("The cutscene has changes that aren't saved. Drop them?"));
	discard_dialog->set_ok_button_text(TTRC("Drop Changes"));
	discard_dialog->connect(SceneStringName(confirmed), callable_mp(this, &MotionWorkspace::_discard_confirmed));
	add_child(discard_dialog);

	hide();
	_update_title();
	_update_list(true);
}

MotionWorkspace::~MotionWorkspace() {
	if (AnimationPlayerEditor::get_keying_target() == this) {
		AnimationPlayerEditor::set_keying_target(nullptr);
	}
	memdelete(item_edit);
}

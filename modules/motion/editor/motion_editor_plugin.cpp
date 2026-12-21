/**************************************************************************/
/*  motion_editor_plugin.cpp                                              */
/**************************************************************************/
/*  Asosdot: editor side of the Motion Editor and .maa cutscenes.         */
/**************************************************************************/

#include "motion_editor_plugin.h"

#include "../motion_animation.h"
#include "motion_controls.h"
#include "motion_workspace.h"

#include "core/io/resource_saver.h"
#include "core/object/callable_mp.h"
#include "editor/editor_interface.h"
#include "editor/editor_main_screen.h"
#include "editor/editor_node.h"
#include "editor/editor_string_names.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/gui/editor_file_dialog.h"
#include "editor/gui/editor_toaster.h"
#include "editor/themes/editor_scale.h"
#include "scene/animation/animation_player.h"
#include "scene/gui/menu_button.h"
#include "scene/resources/font.h"

Error MotionAnimationPlayerInspectorPlugin::save_as_cutscene(AnimationPlayer *p_player, const StringName &p_animation, const String &p_path, Node *p_context, String *r_summary) {
	ERR_FAIL_NULL_V(p_player, ERR_INVALID_PARAMETER);
	ERR_FAIL_NULL_V(p_context, ERR_INVALID_PARAMETER);
	ERR_FAIL_COND_V(!p_player->has_animation(p_animation), ERR_DOES_NOT_EXIST);
	Node *root = p_player->get_node_or_null(p_player->get_root_node());
	ERR_FAIL_NULL_V_MSG(root, ERR_INVALID_PARAMETER, "The AnimationPlayer's root node isn't found.");

	Ref<MotionAnimation> motion;
	motion.instantiate();
	const Error err = motion->import_animation(p_player->get_animation(p_animation), root, p_context);
	ERR_FAIL_COND_V(err != OK, err);
	if (!p_context->get_scene_file_path().is_empty()) {
		motion->set_stage_scene(p_context->get_scene_file_path());
	}
	const Error save_err = ResourceSaver::save(motion, p_path);
	ERR_FAIL_COND_V_MSG(save_err != OK, save_err, vformat("Couldn't save the cutscene to \"%s\".", p_path));
	if (r_summary) {
		*r_summary = vformat(TTR("%d elements, %d shots, %d sound clips, %d tracks."),
				motion->get_item_count(MotionAnimation::LIST_ELEMENTS), motion->get_item_count(MotionAnimation::LIST_SHOTS),
				motion->get_item_count(MotionAnimation::LIST_SOUNDS), motion->get_animation()->get_track_count());
	}
	return OK;
}

bool MotionAnimationPlayerInspectorPlugin::can_handle(Object *p_object) {
	return Object::cast_to<AnimationPlayer>(p_object) != nullptr;
}

void MotionAnimationPlayerInspectorPlugin::parse_begin(Object *p_object) {
	AnimationPlayer *anim_player = Object::cast_to<AnimationPlayer>(p_object);
	if (!anim_player) {
		return;
	}
	MenuButton *button = memnew(MenuButton);
	button->set_text(TTR("Save as Cutscene (.maa)..."));
	button->set_tooltip_text(TTR("Turn one of this player's animations into a cutscene file that a MotionPlayer plays.\nCamera3D \"current\" keys become shots and audio tracks become sound clips."));
	button->set_flat(false);
	button->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	const ObjectID id = anim_player->get_instance_id();
	button->get_popup()->connect(SNAME("about_to_popup"), callable_mp(this, &MotionAnimationPlayerInspectorPlugin::_menu_about_to_popup).bind(button, id));
	button->get_popup()->connect(SceneStringName(id_pressed), callable_mp(this, &MotionAnimationPlayerInspectorPlugin::_animation_chosen).bind(button, id));
	add_custom_control(button);
}

void MotionAnimationPlayerInspectorPlugin::_menu_about_to_popup(MenuButton *p_button, ObjectID p_player) {
	PopupMenu *menu = p_button->get_popup();
	menu->clear();
	AnimationPlayer *anim_player = ObjectDB::get_instance<AnimationPlayer>(p_player);
	if (!anim_player) {
		return;
	}
	LocalVector<StringName> names;
	anim_player->get_animation_list(&names);
	int id = 0;
	for (const StringName &name : names) {
		menu->add_item(String(name), id);
		menu->set_item_metadata(-1, String(name));
		id++;
	}
	if (names.is_empty()) {
		menu->add_item(TTR("This player has no animations."));
		menu->set_item_disabled(-1, true);
	}
}

void MotionAnimationPlayerInspectorPlugin::_animation_chosen(int p_id, MenuButton *p_button, ObjectID p_player) {
	PopupMenu *menu = p_button->get_popup();
	const int index = menu->get_item_index(p_id);
	if (index < 0) {
		return;
	}
	player = p_player;
	animation = String(menu->get_item_metadata(index));
	if (!file_dialog) {
		file_dialog = memnew(EditorFileDialog);
		file_dialog->set_file_mode(EditorFileDialog::FILE_MODE_SAVE_FILE);
		file_dialog->add_filter("*.maa", TTR("Motion Animation (Cutscene)"));
		file_dialog->connect("file_selected", callable_mp(this, &MotionAnimationPlayerInspectorPlugin::_file_chosen));
		EditorNode::get_singleton()->get_gui_base()->add_child(file_dialog);
	}
	file_dialog->set_title(vformat(TTR("Save \"%s\" as a Cutscene"), animation));
	String file = String(animation).validate_filename().replace(" ", "_").to_lower();
	if (file.is_empty()) {
		file = "cutscene";
	}
	Node *scene = EditorInterface::get_singleton()->get_edited_scene_root();
	const String folder = scene && !scene->get_scene_file_path().is_empty() ? scene->get_scene_file_path().get_base_dir() : String("res://");
	file_dialog->set_current_path(folder.path_join(file + ".maa"));
	file_dialog->popup_file_dialog();
}

void MotionAnimationPlayerInspectorPlugin::_file_chosen(const String &p_path) {
	AnimationPlayer *anim_player = ObjectDB::get_instance<AnimationPlayer>(player);
	Node *scene = EditorInterface::get_singleton()->get_edited_scene_root();
	if (!anim_player || !scene) {
		return;
	}
	String summary;
	const Error err = save_as_cutscene(anim_player, animation, p_path, scene, &summary);
	if (err != OK) {
		EditorToaster::get_singleton()->popup_str(vformat(TTR("Couldn't save \"%s\" as a cutscene."), animation), EditorToaster::SEVERITY_ERROR);
		return;
	}
	EditorFileSystem::get_singleton()->update_file(p_path);
	EditorToaster::get_singleton()->popup_str(vformat(TTR("Saved %s: %s"), p_path.get_file(), summary));
}

/// The Motion tab.

EditorPlugin *MotionEditorPlugin::_get_node_3d_plugin() {
	if (!node_3d_plugin) {
		node_3d_plugin = EditorNode::get_singleton()->get_editor_main_screen()->get_plugin_by_name("3D");
	}
	return node_3d_plugin;
}

const Ref<Texture2D> MotionEditorPlugin::get_plugin_icon() const {
	return EditorNode::get_singleton()->get_editor_theme()->get_icon(SNAME("MotionAnimation"), EditorStringName(EditorIcons));
}

bool MotionEditorPlugin::hosts_main_screen_of(const EditorPlugin *p_plugin) const {
	// The viewer is the 3D editor: picking a 3D node to bind or key it doesn't leave the tab.
	return workspace->is_active() && p_plugin && p_plugin == node_3d_plugin;
}

void MotionEditorPlugin::make_visible(bool p_visible) {
	EditorPlugin *viewer = _get_node_3d_plugin();
	ERR_FAIL_NULL(viewer);
	if (p_visible) {
		viewer->make_visible(true);
		workspace->set_active(true);
		Node *selected = nullptr;
		const List<Node *> top = EditorNode::get_singleton()->get_editor_selection()->get_top_selected_node_list();
		if (!top.is_empty()) {
			selected = top.front()->get();
		}
		viewer->edit(Object::cast_to<Node3D>(selected));
	} else {
		workspace->set_active(false);
		viewer->make_visible(false);
	}
}

bool MotionEditorPlugin::handles(Object *p_object) const {
	return Object::cast_to<MotionAnimation>(p_object) != nullptr;
}

void MotionEditorPlugin::edit(Object *p_object) {
	MotionAnimation *motion = Object::cast_to<MotionAnimation>(p_object);
	if (motion) {
		// A cutscene opened from the FileSystem dock: edit it here, as a file of its own.
		if (!motion->get_path().is_empty() && !motion->get_path().contains("::")) {
			workspace->edit_motion(Ref<MotionAnimation>(motion));
		}
		return;
	}
	if (workspace->is_active() && _get_node_3d_plugin()) {
		node_3d_plugin->edit(p_object);
	}
}

void MotionEditorPlugin::forward_3d_force_draw_over_viewport(Control *p_overlay) {
	if (!workspace->is_active()) {
		return;
	}
	if (!workspace->shot_view) {
		// Motion paths and onion skins: in the work view only, the shot shows the cutscene as it plays.
		for (int i = 0; i < Node3DEditor::VIEWPORTS_COUNT; i++) {
			Node3DEditorViewport *viewport = Node3DEditor::get_singleton()->get_editor_viewport(i);
			if (viewport->get_surface() == p_overlay) {
				workspace->get_controls()->draw_overlay(p_overlay, viewport->get_camera_3d());
			}
		}
		return;
	}
	const String text = workspace->get_subtitle_text();
	if (text.is_empty()) {
		return;
	}
	// The line as the player will read it, low in the shot.
	const Ref<Font> font = p_overlay->get_theme_font(SceneStringName(font), SNAME("Label"));
	const int size = int(MAX(14.0, p_overlay->get_size().height * 0.035));
	const float width = p_overlay->get_size().width * 0.8;
	const Vector2 text_size = font->get_multiline_string_size(text, HORIZONTAL_ALIGNMENT_CENTER, width, size);
	const Vector2 position((p_overlay->get_size().width - width) * 0.5, p_overlay->get_size().height * 0.9 - text_size.height);
	const Rect2 back(Vector2(p_overlay->get_size().width * 0.5 - text_size.width * 0.5 - size * 0.5, position.y - size * 0.25), Vector2(text_size.width + size, text_size.height + size * 0.5));
	p_overlay->draw_rect(back, Color(0, 0, 0, 0.55));
	p_overlay->draw_multiline_string(font, position + Vector2(0, font->get_ascent(size)), text, HORIZONTAL_ALIGNMENT_CENTER, width, size, -1, Color(1, 1, 1));
}

String MotionEditorPlugin::get_unsaved_status(const String &p_for_scene) const {
	// Asked for a scene, it is the level's business; asked on quit, the cutscene's too.
	if (!p_for_scene.is_empty() || !workspace->is_dirty()) {
		return String();
	}
	const String path = workspace->get_motion()->get_path();
	return path.is_empty() ? TTR("Save the unsaved cutscene before closing?") : vformat(TTR("Save changes to the cutscene \"%s\" before closing?"), path.get_file());
}

void MotionEditorPlugin::save_external_data() {
	// Saving the scene saves the cutscene made over it too, when it has a file.
	const Ref<MotionAnimation> motion = workspace->get_motion();
	if (workspace->is_dirty() && !motion->get_path().is_empty() && !motion->get_path().contains("::")) {
		workspace->save_motion();
	}
}

void MotionEditorPlugin::apply_changes() {
	workspace->scene_saving();
}

void MotionEditorPlugin::_scene_saved(const String &p_path) {
	workspace->scene_saved();
}

void MotionEditorPlugin::_scene_changed() {
	workspace->scene_saved();
}

void MotionEditorPlugin::set_window_layout(Ref<ConfigFile> p_layout) {
	if (p_layout->has_section_key("MotionEditor", "layout")) {
		workspace->set_layout(p_layout->get_value("MotionEditor", "layout"));
	}
}

void MotionEditorPlugin::get_window_layout(Ref<ConfigFile> p_layout) {
	p_layout->set_value("MotionEditor", "layout", workspace->get_layout());
}

MotionEditorPlugin::MotionEditorPlugin() {
	Ref<MotionAnimationPlayerInspectorPlugin> inspector_plugin;
	inspector_plugin.instantiate();
	add_inspector_plugin(inspector_plugin);

	workspace = memnew(MotionWorkspace);
	add_control_to_container(CONTAINER_SPATIAL_EDITOR_SIDE_LEFT, workspace);
	add_control_to_container(CONTAINER_SPATIAL_EDITOR_MENU, workspace->get_toolbar());
	add_control_to_container(CONTAINER_SPATIAL_EDITOR_BOTTOM, workspace->get_timeline_panel());
}

void MotionEditorPlugin::_notification(int p_what) {
	if (p_what == NOTIFICATION_ENTER_TREE) {
		// The editor's lists of plugins are made after the plugins themselves.
		set_force_draw_over_forwarding_enabled();
		EditorNode::get_singleton()->connect("scene_saved", callable_mp(this, &MotionEditorPlugin::_scene_saved));
		EditorNode::get_singleton()->connect("scene_changed", callable_mp(this, &MotionEditorPlugin::_scene_changed));
	}
}

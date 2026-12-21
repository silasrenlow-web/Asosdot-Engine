/**************************************************************************/
/*  motion_editor_plugin.cpp                                              */
/**************************************************************************/
/*  Asosdot: editor side of the Motion Editor and .maa cutscenes.         */
/**************************************************************************/

#include "motion_editor_plugin.h"

#include "../motion_animation.h"

#include "core/io/resource_saver.h"
#include "core/object/callable_mp.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/gui/editor_file_dialog.h"
#include "editor/gui/editor_toaster.h"
#include "editor/themes/editor_scale.h"
#include "scene/animation/animation_player.h"
#include "scene/gui/menu_button.h"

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

MotionEditorPlugin::MotionEditorPlugin() {
	Ref<MotionAnimationPlayerInspectorPlugin> inspector_plugin;
	inspector_plugin.instantiate();
	add_inspector_plugin(inspector_plugin);
}

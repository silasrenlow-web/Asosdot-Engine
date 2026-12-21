/**************************************************************************/
/*  motion_editor_plugin.h                                                */
/**************************************************************************/
/*  Asosdot: editor side of the Motion Editor and .maa cutscenes.         */
/**************************************************************************/

#pragma once

#include "editor/inspector/editor_inspector.h"
#include "editor/plugins/editor_plugin.h"

class AnimationPlayer;
class EditorFileDialog;
class MenuButton;

// At the top of an AnimationPlayer's Inspector: "Save as Cutscene (.maa)", which turns
// one of its animations into a MotionAnimation (cameras cut by Camera3D:current keys
// become shots, audio tracks become sound clips).
class MotionAnimationPlayerInspectorPlugin : public EditorInspectorPlugin {
	GDCLASS(MotionAnimationPlayerInspectorPlugin, EditorInspectorPlugin);

	ObjectID player;
	StringName animation;
	EditorFileDialog *file_dialog = nullptr;

	void _menu_about_to_popup(MenuButton *p_button, ObjectID p_player);
	void _animation_chosen(int p_id, MenuButton *p_button, ObjectID p_player);
	void _file_chosen(const String &p_path);

public:
	static Error save_as_cutscene(AnimationPlayer *p_player, const StringName &p_animation, const String &p_path, Node *p_context, String *r_summary = nullptr);

	virtual bool can_handle(Object *p_object) override;
	virtual void parse_begin(Object *p_object) override;
};

class MotionEditorPlugin : public EditorPlugin {
	GDCLASS(MotionEditorPlugin, EditorPlugin);

public:
	virtual String get_plugin_name() const override { return "Motion"; }

	MotionEditorPlugin();
};

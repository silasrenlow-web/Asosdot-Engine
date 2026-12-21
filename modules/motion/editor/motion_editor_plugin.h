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
class MotionWorkspace;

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

// The Motion tab, where cutscenes are made. The 3D editor is its viewer, shown in its place
// without being moved, as the Animation tab does.
class MotionEditorPlugin : public EditorPlugin {
	GDCLASS(MotionEditorPlugin, EditorPlugin);

	MotionWorkspace *workspace = nullptr;
	EditorPlugin *node_3d_plugin = nullptr;

	EditorPlugin *_get_node_3d_plugin();
	void _scene_saved(const String &p_path);
	void _scene_changed();

protected:
	void _notification(int p_what);

public:
	virtual String get_plugin_name() const override { return "Motion"; }
	virtual const Ref<Texture2D> get_plugin_icon() const override;
	virtual bool has_main_screen() const override { return true; }
	virtual bool hosts_main_screen_of(const EditorPlugin *p_plugin) const override;
	virtual void make_visible(bool p_visible) override;
	virtual void edit(Object *p_object) override;
	virtual bool handles(Object *p_object) const override;
	virtual void forward_3d_force_draw_over_viewport(Control *p_overlay) override;
	virtual String get_unsaved_status(const String &p_for_scene = "") const override;
	virtual void save_external_data() override;
	virtual void apply_changes() override;
	virtual void set_window_layout(Ref<ConfigFile> p_layout) override;
	virtual void get_window_layout(Ref<ConfigFile> p_layout) override;

	MotionWorkspace *get_workspace() const { return workspace; }

	MotionEditorPlugin();
};

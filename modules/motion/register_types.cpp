/**************************************************************************/
/*  register_types.cpp                                                    */
/**************************************************************************/
/*  Asosdot: the Motion Editor module (.maa cutscenes).                   */
/**************************************************************************/

#include "register_types.h"

#include "motion_animation.h"
#include "motion_player.h"

#ifdef TOOLS_ENABLED
#include "editor/motion_editor_plugin.h"
#endif

#include "core/object/class_db.h"
#include "scene/resources/resource_format_text.h"

void initialize_motion_module(ModuleInitializationLevel p_level) {
	if (p_level == MODULE_INITIALIZATION_LEVEL_SCENE) {
		GDREGISTER_CLASS(MotionAnimation);
		GDREGISTER_CLASS(MotionPlayer);
		// A project with its own classes of these names keeps them, as in Godot 4.7.
		ClassDB::add_asosdot_class_group("motion", { "MotionAnimation", "MotionPlayer" });
		// .maa: a cutscene, saved as a text resource (diffable, with uids and dependencies).
		ResourceFormatLoaderText::add_custom_extension("maa", "MotionAnimation");
	}
#ifdef TOOLS_ENABLED
	if (p_level == MODULE_INITIALIZATION_LEVEL_EDITOR) {
		EditorPlugins::add_by_type<MotionEditorPlugin>();
	}
#endif
}

void uninitialize_motion_module(ModuleInitializationLevel p_level) {
	if (p_level == MODULE_INITIALIZATION_LEVEL_SCENE) {
		ResourceFormatLoaderText::remove_custom_extension("maa");
	}
}

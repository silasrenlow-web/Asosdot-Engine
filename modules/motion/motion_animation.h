/**************************************************************************/
/*  motion_animation.h                                                    */
/**************************************************************************/
/*  Asosdot: a cutscene, saved as a .maa file ("Motion Animated           */
/*  Animation"), that a MotionPlayer plays in a level.                    */
/**************************************************************************/

#pragma once

#include "core/io/resource.h"
#include "scene/resources/animation.h"

class Node;

// A cutscene: the things it moves (elements), an Animation whose track paths start
// with an element's name ("Grandma/Skeleton3D:HandIK.L"), and the lanes an Animation
// has no track for: camera shots, sound clips, subtitles and on/off switches.
//
// Elements are found in the level when it plays (by path, unique name or group, or
// given from code), or belong to the cutscene (cameras, points, instances of a scene),
// so one .maa plays in whatever level has the things it names.
//
// Lists are kept the way Animation keeps tracks ("sounds/2/volume_db = -6.0"), and
// only what differs from a field's default is saved, so a .maa diffs well.
class MotionAnimation : public Resource {
	GDCLASS(MotionAnimation, Resource);

public:
	static constexpr int CURRENT_VERSION = 1;

	enum ListType {
		LIST_ELEMENTS,
		LIST_SHOTS,
		LIST_SOUNDS,
		LIST_SUBTITLES,
		LIST_SWITCHES,
		LIST_MAX,
	};

	enum ElementKind {
		KIND_NODE,
		KIND_ACTOR,
		KIND_CAMERA,
		KIND_POINT,
	};

	enum ElementSource {
		SOURCE_FIND,
		SOURCE_OWNED,
	};

	enum SwitchMode {
		SWITCH_VISIBLE,
		SWITCH_PROCESS,
		SWITCH_BOTH,
	};

	struct FieldInfo {
		const char *name = nullptr;
		Variant::Type type = Variant::NIL;
		PropertyHint hint = PROPERTY_HINT_NONE;
		const char *hint_string = "";
	};

private:
	double length = 10.0;
	double fps = 30.0;
	String stage_scene;
	PackedStringArray fire_on_skip;
	Ref<Animation> animation;

	LocalVector<Dictionary> lists[LIST_MAX];

	// The version of the file being loaded; 0 when not loading one.
	int loading_version = 0;

	static const char *_get_list_name(ListType p_list);
	static int _find_list(const String &p_name);
	static int _find_field(ListType p_list, const StringName &p_field);
	static Variant _field_default(ListType p_list, int p_field);
	static Dictionary _make_item(ListType p_list);
	bool _has_content() const;
	void _sort_list(ListType p_list);
	void _rename_in_path(NodePath &r_path, const StringName &p_from, const StringName &p_to) const;

protected:
	bool _set(const StringName &p_name, const Variant &p_value);
	bool _get(const StringName &p_name, Variant &r_ret) const;
	void _get_property_list(List<PropertyInfo> *p_list) const;
	static void _bind_methods();

public:
	static const FieldInfo *get_fields(ListType p_list, int *r_count);

	void set_length(double p_length);
	double get_length() const;
	void set_fps(double p_fps);
	double get_fps() const;
	void set_stage_scene(const String &p_path);
	String get_stage_scene() const;
	void set_fire_on_skip(const PackedStringArray &p_paths);
	PackedStringArray get_fire_on_skip() const;
	void set_animation(const Ref<Animation> &p_animation);
	Ref<Animation> get_animation() const;
	int get_format_version() const;

	// Any list, by field name.
	int get_item_count(ListType p_list) const;
	int add_item(ListType p_list, const Dictionary &p_fields = Dictionary());
	void remove_item(ListType p_list, int p_index);
	void clear_items(ListType p_list);
	Variant get_item_field(ListType p_list, int p_index, const StringName &p_field) const;
	void set_item_field(ListType p_list, int p_index, const StringName &p_field, const Variant &p_value);
	Dictionary get_item(ListType p_list, int p_index) const;
	PackedStringArray get_field_names(ListType p_list) const;

	// Elements.
	int add_element(const StringName &p_name, ElementKind p_kind = KIND_NODE, const NodePath &p_path = NodePath());
	int find_element(const StringName &p_name) const;
	PackedStringArray get_element_names() const;
	Error rename_element(int p_index, const StringName &p_name);
	StringName get_track_element(int p_track) const;

	// Shots: camera segments; one ends where the next starts.
	int add_shot(double p_start, const StringName &p_camera, double p_blend = 0.0);
	int get_shot_at(double p_time) const;
	double get_shot_end(int p_index) const;

	// Sound clips.
	int add_sound(double p_start, const Ref<Resource> &p_stream, const StringName &p_attach = StringName());
	double get_sound_end(int p_index) const;

	// Subtitles.
	int add_subtitle(double p_start, double p_duration, const String &p_text, const String &p_speaker = String());
	int get_subtitle_at(double p_time) const;

	// On/off switches: one lane per element.
	int set_switch_key(const StringName &p_element, double p_time, bool p_on, SwitchMode p_mode = SWITCH_BOTH);
	bool remove_switch_key(const StringName &p_element, double p_time);
	int find_switch(const StringName &p_element) const;
	int get_switch_state(int p_index, double p_time) const;

	// Turns an AnimationPlayer's animation into this cutscene: a node it animates becomes
	// an element found by its path from p_context, Camera3D:current keys become shots,
	// audio tracks become sound clips. What was here before is replaced.
	Error import_animation(const Ref<Animation> &p_animation, Node *p_animation_root, Node *p_context);
	// The other way: an ordinary Animation for an AnimationPlayer whose root node is p_animation_root.
	// Elements are found from p_context as a MotionPlayer would find them. Tracks get the paths of
	// what their elements found, shots become the cameras' `current`, switches `visible` and
	// `process_mode`, sounds on AudioStreamPlayer elements audio tracks. What an AnimationPlayer
	// can't do (owned elements, sounds elsewhere, subtitles, camera blends) is left out and listed
	// in r_notes.
	Ref<Animation> bake_animation(Node *p_animation_root, Node *p_context, PackedStringArray *r_notes = nullptr) const;
	Ref<Animation> _bake_animation_bind(Node *p_animation_root, Node *p_context) const;

	MotionAnimation();
};

VARIANT_ENUM_CAST(MotionAnimation::ListType);
VARIANT_ENUM_CAST(MotionAnimation::ElementKind);
VARIANT_ENUM_CAST(MotionAnimation::ElementSource);
VARIANT_ENUM_CAST(MotionAnimation::SwitchMode);

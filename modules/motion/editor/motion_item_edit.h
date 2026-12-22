/**************************************************************************/
/*  motion_item_edit.h                                                    */
/**************************************************************************/
/*  Asosdot: what the Inspector shows for a part of a cutscene.           */
/**************************************************************************/

#pragma once

#include "../motion_animation.h"

#include "core/object/object.h"

class MotionWorkspace;

// The Inspector is the Motion tab's only property panel. This object stands for what is selected
// in the tab: the cutscene's settings, an element, a shot, a sound clip, a subtitle line, a key of
// a track or an on/off key. Each change is one undo step.
class MotionItemEdit : public Object {
	GDCLASS(MotionItemEdit, Object);

public:
	enum Mode {
		MODE_NONE,
		MODE_SETTINGS,
		MODE_ITEM,
		MODE_KEY,
		MODE_SWITCH_KEY,
	};

private:
	MotionWorkspace *workspace = nullptr;
	Mode mode = MODE_NONE;
	MotionAnimation::ListType list = MotionAnimation::LIST_ELEMENTS;
	int index = -1;
	// A key is found by its track and time: its index changes when keys move.
	int track = -1;
	double key_time = 0.0;
	StringName switch_element;
	// What the Inspector was last told the fields are.
	uint32_t listed_hash = 0;

	Ref<MotionAnimation> _get_motion() const;
	int _find_key() const;
	int _find_switch_key(int *r_lane) const;
	void _element_names(String &r_all, String &r_cameras) const;
	void _update_list(bool p_force);

protected:
	bool _set(const StringName &p_name, const Variant &p_value);
	bool _get(const StringName &p_name, Variant &r_ret) const;
	void _get_property_list(List<PropertyInfo> *p_list) const;
	static void _bind_methods();

public:
	bool _dont_undo_redo() const { return true; }
	bool _hide_script_from_inspector() const { return true; }
	bool _hide_metadata_from_inspector() const { return true; }

	Mode get_mode() const { return mode; }
	MotionAnimation::ListType get_list() const { return list; }
	int get_index() const { return index; }
	int get_track() const { return track; }
	double get_key_time() const { return key_time; }

	void edit_none();
	void edit_settings();
	void edit_item(MotionAnimation::ListType p_list, int p_index);
	void edit_key(int p_track, double p_time);
	void edit_switch_key(const StringName &p_element, double p_time);
	// After an undo or another change: still there? Then show it again.
	bool refresh();

	void set_workspace(MotionWorkspace *p_workspace) { workspace = p_workspace; }
};

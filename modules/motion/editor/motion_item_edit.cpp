/**************************************************************************/
/*  motion_item_edit.cpp                                                  */
/**************************************************************************/
/*  Asosdot: what the Inspector shows for a part of a cutscene.           */
/**************************************************************************/

#include "motion_item_edit.h"

#include "motion_workspace.h"

#include "core/object/class_db.h"

Ref<MotionAnimation> MotionItemEdit::_get_motion() const {
	return workspace ? workspace->get_motion() : Ref<MotionAnimation>();
}

int MotionItemEdit::_find_key() const {
	const Ref<MotionAnimation> motion = _get_motion();
	if (motion.is_null()) {
		return -1;
	}
	const Ref<Animation> animation = motion->get_animation();
	if (animation.is_null() || track < 0 || track >= animation->get_track_count()) {
		return -1;
	}
	return animation->track_find_key(track, key_time, Animation::FIND_MODE_APPROX);
}

int MotionItemEdit::_find_switch_key(int *r_lane) const {
	const Ref<MotionAnimation> motion = _get_motion();
	*r_lane = motion.is_valid() ? motion->find_switch(switch_element) : -1;
	if (*r_lane < 0) {
		return -1;
	}
	const PackedFloat64Array times = motion->get_item_field(MotionAnimation::LIST_SWITCHES, *r_lane, "times");
	for (int i = 0; i < times.size(); i++) {
		if (Math::abs(times[i] - key_time) < 0.0005) {
			return i;
		}
	}
	return -1;
}

void MotionItemEdit::_element_names(String &r_all, String &r_cameras) const {
	const Ref<MotionAnimation> motion = _get_motion();
	r_all = String();
	r_cameras = String();
	if (motion.is_null()) {
		return;
	}
	for (int i = 0; i < motion->get_item_count(MotionAnimation::LIST_ELEMENTS); i++) {
		const String name = String(StringName(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, i, "name")));
		r_all += (r_all.is_empty() ? "" : ",") + name;
		if (int(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, i, "kind")) == MotionAnimation::KIND_CAMERA) {
			r_cameras += (r_cameras.is_empty() ? "" : ",") + name;
		}
	}
}

void MotionItemEdit::edit_none() {
	mode = MODE_NONE;
	_update_list(true);
}

void MotionItemEdit::edit_settings() {
	mode = MODE_SETTINGS;
	_update_list(true);
}

void MotionItemEdit::edit_item(MotionAnimation::ListType p_list, int p_index) {
	mode = MODE_ITEM;
	list = p_list;
	index = p_index;
	_update_list(true);
}

void MotionItemEdit::edit_key(int p_track, double p_time) {
	mode = MODE_KEY;
	track = p_track;
	key_time = p_time;
	_update_list(true);
}

void MotionItemEdit::edit_switch_key(const StringName &p_element, double p_time) {
	mode = MODE_SWITCH_KEY;
	switch_element = p_element;
	key_time = p_time;
	_update_list(true);
}

bool MotionItemEdit::refresh() {
	const Ref<MotionAnimation> motion = _get_motion();
	bool valid = motion.is_valid();
	if (valid) {
		switch (mode) {
			case MODE_NONE:
				valid = false;
				break;
			case MODE_SETTINGS:
				break;
			case MODE_ITEM:
				valid = index >= 0 && index < motion->get_item_count(list);
				break;
			case MODE_KEY:
				valid = _find_key() >= 0;
				break;
			case MODE_SWITCH_KEY: {
				int lane = -1;
				valid = _find_switch_key(&lane) >= 0;
			} break;
		}
	}
	if (!valid) {
		mode = MODE_NONE;
	}
	// Only when the fields themselves change: rebuilding the Inspector after every typed letter put the
	// caret back at the start of the box, so text came out backwards. Values show by themselves.
	_update_list(false);
	return valid;
}

void MotionItemEdit::_update_list(bool p_force) {
	List<PropertyInfo> properties;
	_get_property_list(&properties);
	uint32_t hash = hash_murmur3_one_32(uint32_t(mode));
	for (const PropertyInfo &info : properties) {
		hash = hash_murmur3_one_32(info.name.hash(), hash);
		hash = hash_murmur3_one_32(uint32_t(info.type), hash);
		hash = hash_murmur3_one_32(uint32_t(info.hint), hash);
		hash = hash_murmur3_one_32(info.hint_string.hash(), hash);
		hash = hash_murmur3_one_32(info.usage, hash);
	}
	if (p_force || hash != listed_hash) {
		listed_hash = hash;
		notify_property_list_changed();
	}
}

void MotionItemEdit::_get_property_list(List<PropertyInfo> *p_list) const {
	const Ref<MotionAnimation> motion = _get_motion();
	if (motion.is_null()) {
		return;
	}
	String all_elements;
	String cameras;
	_element_names(all_elements, cameras);

	switch (mode) {
		case MODE_NONE:
			break;

		case MODE_SETTINGS: {
			p_list->push_back(PropertyInfo(Variant::NIL, TTRC("Cutscene"), PROPERTY_HINT_NONE, "", PROPERTY_USAGE_CATEGORY));
			p_list->push_back(PropertyInfo(Variant::FLOAT, "length", PROPERTY_HINT_RANGE, "0.05,3600,0.01,or_greater,suffix:s"));
			p_list->push_back(PropertyInfo(Variant::FLOAT, "fps", PROPERTY_HINT_RANGE, "1,240,1"));
			p_list->push_back(PropertyInfo(Variant::STRING, "stage_scene", PROPERTY_HINT_FILE, "*.tscn,*.scn"));
		} break;

		case MODE_ITEM: {
			if (index < 0 || index >= motion->get_item_count(list)) {
				return;
			}
			static const char *titles[MotionAnimation::LIST_MAX] = { TTRC("Element"), TTRC("Shot"), TTRC("Sound Clip"), TTRC("Subtitle"), TTRC("On/Off Lane") };
			p_list->push_back(PropertyInfo(Variant::NIL, titles[list], PROPERTY_HINT_NONE, "", PROPERTY_USAGE_CATEGORY));
			int count = 0;
			const MotionAnimation::FieldInfo *fields = MotionAnimation::get_fields(list, &count);
			const bool owned = list == MotionAnimation::LIST_ELEMENTS && int(motion->get_item_field(list, index, "source")) == MotionAnimation::SOURCE_OWNED;
			for (int i = 0; i < count; i++) {
				const String name = fields[i].name;
				PropertyInfo info(fields[i].type, name, fields[i].hint, fields[i].hint_string);
				if (list == MotionAnimation::LIST_SWITCHES && (name == "times" || name == "states")) {
					continue; // Keys are edited on the timeline.
				}
				if (list == MotionAnimation::LIST_ELEMENTS) {
					// What applies depends on where the element comes from.
					if (owned && (name == "path" || name == "group" || name == "restore" || name == "take_over" || name == "hide" || name == "stop_processing")) {
						continue;
					}
					if (!owned && (name == "scene" || name == "parent" || name == "transform")) {
						continue;
					}
					if (name == "parent") {
						// Not itself: its own name changes as it is typed, and the list mustn't.
						PackedStringArray others = all_elements.split(",", false);
						others.erase(String(motion->get_item_field(list, index, "name")));
						info.hint = PROPERTY_HINT_ENUM_SUGGESTION;
						info.hint_string = String(",").join(others);
					}
				}
				if ((list == MotionAnimation::LIST_SHOTS && name == "camera")) {
					info.hint = PROPERTY_HINT_ENUM_SUGGESTION;
					info.hint_string = cameras;
				}
				if ((list == MotionAnimation::LIST_SOUNDS && name == "attach") || (list == MotionAnimation::LIST_SWITCHES && name == "element")) {
					info.hint = PROPERTY_HINT_ENUM_SUGGESTION;
					info.hint_string = all_elements;
				}
				p_list->push_back(info);
			}
		} break;

		case MODE_KEY: {
			const int key = _find_key();
			if (key < 0) {
				return;
			}
			const Ref<Animation> animation = motion->get_animation();
			p_list->push_back(PropertyInfo(Variant::NIL, TTRC("Key"), PROPERTY_HINT_NONE, "", PROPERTY_USAGE_CATEGORY));
			p_list->push_back(PropertyInfo(Variant::STRING, "track", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_EDITOR | PROPERTY_USAGE_READ_ONLY));
			p_list->push_back(PropertyInfo(Variant::FLOAT, "time", PROPERTY_HINT_RANGE, "0," + rtos(motion->get_length()) + ",0.001,suffix:s"));
			switch (animation->track_get_type(track)) {
				case Animation::TYPE_VALUE: {
					const Variant value = animation->track_get_key_value(track, key);
					p_list->push_back(PropertyInfo(value.get_type(), "value"));
					p_list->push_back(PropertyInfo(Variant::FLOAT, "easing", PROPERTY_HINT_EXP_EASING));
				} break;
				case Animation::TYPE_POSITION_3D:
				case Animation::TYPE_SCALE_3D:
					p_list->push_back(PropertyInfo(Variant::VECTOR3, "value"));
					p_list->push_back(PropertyInfo(Variant::FLOAT, "easing", PROPERTY_HINT_EXP_EASING));
					break;
				case Animation::TYPE_ROTATION_3D:
					p_list->push_back(PropertyInfo(Variant::VECTOR3, "rotation_degrees", PROPERTY_HINT_NONE, "suffix:\u00B0"));
					p_list->push_back(PropertyInfo(Variant::FLOAT, "easing", PROPERTY_HINT_EXP_EASING));
					break;
				case Animation::TYPE_BLEND_SHAPE:
					p_list->push_back(PropertyInfo(Variant::FLOAT, "value", PROPERTY_HINT_RANGE, "-1,2,0.001,or_less,or_greater"));
					p_list->push_back(PropertyInfo(Variant::FLOAT, "easing", PROPERTY_HINT_EXP_EASING));
					break;
				case Animation::TYPE_BEZIER:
					p_list->push_back(PropertyInfo(Variant::FLOAT, "value"));
					p_list->push_back(PropertyInfo(Variant::VECTOR2, "in_handle"));
					p_list->push_back(PropertyInfo(Variant::VECTOR2, "out_handle"));
					break;
				case Animation::TYPE_METHOD:
					p_list->push_back(PropertyInfo(Variant::STRING_NAME, "method"));
					p_list->push_back(PropertyInfo(Variant::ARRAY, "arguments"));
					p_list->push_back(PropertyInfo(Variant::BOOL, "fire_on_skip"));
					break;
				case Animation::TYPE_TRANSMIT:
					p_list->push_back(PropertyInfo(Variant::STRING, "channel"));
					p_list->push_back(PropertyInfo(Variant::ARRAY, "arguments"));
					p_list->push_back(PropertyInfo(Variant::BOOL, "fire_on_skip"));
					break;
				default:
					break;
			}
		} break;

		case MODE_SWITCH_KEY: {
			int lane = -1;
			if (_find_switch_key(&lane) < 0) {
				return;
			}
			p_list->push_back(PropertyInfo(Variant::NIL, TTRC("On/Off Key"), PROPERTY_HINT_NONE, "", PROPERTY_USAGE_CATEGORY));
			p_list->push_back(PropertyInfo(Variant::STRING_NAME, "element", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_EDITOR | PROPERTY_USAGE_READ_ONLY));
			p_list->push_back(PropertyInfo(Variant::FLOAT, "time", PROPERTY_HINT_RANGE, "0," + rtos(motion->get_length()) + ",0.001,suffix:s"));
			p_list->push_back(PropertyInfo(Variant::BOOL, "on"));
			p_list->push_back(PropertyInfo(Variant::INT, "mode", PROPERTY_HINT_ENUM, "Visible,Processing,Both"));
		} break;
	}
}

bool MotionItemEdit::_get(const StringName &p_name, Variant &r_ret) const {
	const Ref<MotionAnimation> motion = _get_motion();
	if (motion.is_null()) {
		return false;
	}
	const String name = p_name;
	switch (mode) {
		case MODE_NONE:
			return false;

		case MODE_SETTINGS: {
			if (name == "length") {
				r_ret = motion->get_length();
			} else if (name == "fps") {
				r_ret = motion->get_fps();
			} else if (name == "stage_scene") {
				r_ret = motion->get_stage_scene();
			} else {
				return false;
			}
			return true;
		}

		case MODE_ITEM: {
			if (index < 0 || index >= motion->get_item_count(list)) {
				return false;
			}
			const PackedStringArray names = motion->get_field_names(list);
			if (!names.has(name)) {
				return false;
			}
			r_ret = motion->get_item_field(list, index, p_name);
			return true;
		}

		case MODE_KEY: {
			const int key = _find_key();
			if (key < 0) {
				return false;
			}
			const Ref<Animation> animation = motion->get_animation();
			const Animation::TrackType type = animation->track_get_type(track);
			if (name == "track") {
				r_ret = String(animation->track_get_path(track));
			} else if (name == "time") {
				r_ret = animation->track_get_key_time(track, key);
			} else if (name == "easing") {
				r_ret = animation->track_get_key_transition(track, key);
			} else if (name == "value") {
				if (type == Animation::TYPE_BEZIER) {
					r_ret = animation->bezier_track_get_key_value(track, key);
				} else {
					r_ret = animation->track_get_key_value(track, key);
				}
			} else if (name == "rotation_degrees") {
				const Quaternion q = animation->track_get_key_value(track, key);
				const Vector3 euler = Basis(q).get_euler();
				r_ret = Vector3(Math::rad_to_deg(euler.x), Math::rad_to_deg(euler.y), Math::rad_to_deg(euler.z));
			} else if (name == "in_handle") {
				r_ret = animation->bezier_track_get_key_in_handle(track, key);
			} else if (name == "out_handle") {
				r_ret = animation->bezier_track_get_key_out_handle(track, key);
			} else if (name == "method") {
				r_ret = animation->method_track_get_name(track, key);
			} else if (name == "channel") {
				r_ret = String(animation->transmit_track_get_channel(track, key));
			} else if (name == "arguments") {
				if (type == Animation::TYPE_METHOD) {
					Array args;
					for (const Variant &arg : animation->method_track_get_params(track, key)) {
						args.push_back(arg);
					}
					r_ret = args;
				} else {
					r_ret = animation->transmit_track_get_arguments(track, key);
				}
			} else if (name == "fire_on_skip") {
				r_ret = motion->get_fire_on_skip().has(String(animation->track_get_path(track)));
			} else {
				return false;
			}
			return true;
		}

		case MODE_SWITCH_KEY: {
			int lane = -1;
			const int key = _find_switch_key(&lane);
			if (key < 0) {
				return false;
			}
			if (name == "element") {
				r_ret = switch_element;
			} else if (name == "time") {
				r_ret = key_time;
			} else if (name == "on") {
				const PackedByteArray states = motion->get_item_field(MotionAnimation::LIST_SWITCHES, lane, "states");
				r_ret = key < states.size() && states[key] != 0;
			} else if (name == "mode") {
				r_ret = motion->get_item_field(MotionAnimation::LIST_SWITCHES, lane, "mode");
			} else {
				return false;
			}
			return true;
		}
	}
	return false;
}

bool MotionItemEdit::_set(const StringName &p_name, const Variant &p_value) {
	const Ref<MotionAnimation> motion = _get_motion();
	if (motion.is_null() || !workspace) {
		return false;
	}
	const String name = p_name;
	switch (mode) {
		case MODE_NONE:
			return false;

		case MODE_SETTINGS: {
			if (name != "length" && name != "fps" && name != "stage_scene") {
				return false;
			}
			workspace->begin_edit();
			motion->set(p_name, p_value);
			workspace->commit_edit(vformat(TTR("Set Cutscene %s"), name.capitalize()));
			return true;
		}

		case MODE_ITEM: {
			if (index < 0 || index >= motion->get_item_count(list) || !motion->get_field_names(list).has(name)) {
				return false;
			}
			workspace->begin_edit();
			if (list == MotionAnimation::LIST_ELEMENTS && name == "name") {
				const Error err = motion->rename_element(index, p_value);
				if (err != OK) {
					workspace->cancel_edit();
					workspace->show_message(TTR("That name is taken, or can't start a track path (it may not hold . : @ / \" %)."));
					return true;
				}
			} else {
				const double old_start = list == MotionAnimation::LIST_SHOTS || list == MotionAnimation::LIST_SUBTITLES ? double(motion->get_item_field(list, index, "start")) : 0.0;
				motion->set_item_field(list, index, p_name, p_value);
				if (name == "start" && (list == MotionAnimation::LIST_SHOTS || list == MotionAnimation::LIST_SUBTITLES)) {
					// The list stays in time order: follow the item to where it landed.
					const double start = motion->get_item_field(list, index, "start");
					if (start != old_start) {
						for (int i = 0; i < motion->get_item_count(list); i++) {
							if (double(motion->get_item_field(list, i, "start")) == start) {
								index = i;
							}
						}
					}
				}
			}
			workspace->commit_edit(vformat(TTR("Set %s"), name.capitalize()));
			return true;
		}

		case MODE_KEY: {
			const int key = _find_key();
			if (key < 0) {
				return false;
			}
			Ref<Animation> animation = motion->get_animation();
			const Animation::TrackType type = animation->track_get_type(track);
			workspace->begin_edit();
			if (name == "time") {
				const double time = CLAMP(double(p_value), 0.0, motion->get_length());
				const int existing = animation->track_find_key(track, time, Animation::FIND_MODE_APPROX);
				if (existing >= 0 && existing != key) {
					animation->track_remove_key(track, existing);
				}
				const int moved = animation->track_find_key(track, key_time, Animation::FIND_MODE_APPROX);
				animation->track_set_key_time(track, moved, time);
				key_time = time;
			} else if (name == "easing") {
				animation->track_set_key_transition(track, key, p_value);
			} else if (name == "value") {
				if (type == Animation::TYPE_BEZIER) {
					animation->bezier_track_set_key_value(track, key, p_value);
				} else {
					animation->track_set_key_value(track, key, p_value);
				}
			} else if (name == "rotation_degrees") {
				const Vector3 degrees = p_value;
				const Vector3 euler(Math::deg_to_rad(degrees.x), Math::deg_to_rad(degrees.y), Math::deg_to_rad(degrees.z));
				animation->track_set_key_value(track, key, Basis::from_euler(euler).get_rotation_quaternion());
			} else if (name == "in_handle") {
				animation->bezier_track_set_key_in_handle(track, key, p_value);
			} else if (name == "out_handle") {
				animation->bezier_track_set_key_out_handle(track, key, p_value);
			} else if (name == "method" || (name == "arguments" && type == Animation::TYPE_METHOD)) {
				Dictionary d = animation->track_get_key_value(track, key);
				if (name == "method") {
					d["method"] = StringName(p_value);
				} else {
					d["args"] = Array(p_value);
				}
				animation->track_set_key_value(track, key, d);
			} else if (name == "channel" || (name == "arguments" && type == Animation::TYPE_TRANSMIT)) {
				Dictionary d;
				const String channel = name == "channel" ? String(p_value) : String(animation->transmit_track_get_channel(track, key));
				d["channel"] = channel.is_valid_int() ? Variant(channel.to_int()) : Variant(StringName(channel));
				d["arguments"] = name == "arguments" ? Array(p_value) : animation->transmit_track_get_arguments(track, key);
				const double time = animation->track_get_key_time(track, key);
				const real_t transition = animation->track_get_key_transition(track, key);
				animation->track_remove_key(track, key);
				animation->track_insert_key(track, time, d, transition);
			} else if (name == "fire_on_skip") {
				PackedStringArray paths = motion->get_fire_on_skip();
				const String path = String(animation->track_get_path(track));
				if (bool(p_value) && !paths.has(path)) {
					paths.push_back(path);
				} else if (!bool(p_value)) {
					paths.erase(path);
				}
				motion->set_fire_on_skip(paths);
			} else {
				workspace->cancel_edit();
				return false;
			}
			workspace->commit_edit(vformat(TTR("Set Key %s"), name.capitalize()));
			return true;
		}

		case MODE_SWITCH_KEY: {
			int lane = -1;
			const int key = _find_switch_key(&lane);
			if (key < 0) {
				return false;
			}
			workspace->begin_edit();
			const PackedByteArray states = motion->get_item_field(MotionAnimation::LIST_SWITCHES, lane, "states");
			const bool on = key < states.size() && states[key] != 0;
			const MotionAnimation::SwitchMode switch_mode = MotionAnimation::SwitchMode(int(motion->get_item_field(MotionAnimation::LIST_SWITCHES, lane, "mode")));
			if (name == "time") {
				motion->remove_switch_key(switch_element, key_time);
				key_time = CLAMP(double(p_value), 0.0, motion->get_length());
				motion->set_switch_key(switch_element, key_time, on, switch_mode);
			} else if (name == "on") {
				motion->set_switch_key(switch_element, key_time, p_value, switch_mode);
			} else if (name == "mode") {
				motion->set_item_field(MotionAnimation::LIST_SWITCHES, lane, "mode", p_value);
			} else {
				workspace->cancel_edit();
				return false;
			}
			workspace->commit_edit(vformat(TTR("Set On/Off %s"), name.capitalize()));
			return true;
		}
	}
	return false;
}

void MotionItemEdit::_bind_methods() {
	ClassDB::bind_method(D_METHOD("_dont_undo_redo"), &MotionItemEdit::_dont_undo_redo);
	ClassDB::bind_method(D_METHOD("_hide_script_from_inspector"), &MotionItemEdit::_hide_script_from_inspector);
	ClassDB::bind_method(D_METHOD("_hide_metadata_from_inspector"), &MotionItemEdit::_hide_metadata_from_inspector);
}

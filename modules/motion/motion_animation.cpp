/**************************************************************************/
/*  motion_animation.cpp                                                  */
/**************************************************************************/
/*  Asosdot: a cutscene, saved as a .maa file ("Motion Animated           */
/*  Animation"), that a MotionPlayer plays in a level.                    */
/**************************************************************************/

#include "motion_animation.h"

#include "core/object/class_db.h"
#include "scene/3d/audio_stream_player_3d.h"
#include "scene/3d/camera_3d.h"
#include "scene/3d/skeleton_3d.h"
#include "scene/audio/audio_stream_player.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "servers/audio/audio_stream.h"

namespace {

const MotionAnimation::FieldInfo element_fields[] = {
	{ "name", Variant::STRING_NAME },
	{ "kind", Variant::INT, PROPERTY_HINT_ENUM, "Node,Actor,Camera,Point" },
	{ "source", Variant::INT, PROPERTY_HINT_ENUM, "Find in the Level,Owned by the Cutscene" },
	{ "path", Variant::NODE_PATH },
	{ "group", Variant::STRING_NAME },
	{ "scene", Variant::OBJECT, PROPERTY_HINT_RESOURCE_TYPE, "PackedScene" },
	{ "parent", Variant::STRING_NAME },
	{ "transform", Variant::TRANSFORM3D },
	{ "restore", Variant::BOOL },
	{ "take_over", Variant::BOOL },
	{ "hide", Variant::BOOL },
	{ "stop_processing", Variant::BOOL },
};

const MotionAnimation::FieldInfo shot_fields[] = {
	{ "start", Variant::FLOAT, PROPERTY_HINT_RANGE, "0,3600,0.001,or_greater,suffix:s" },
	{ "camera", Variant::STRING_NAME },
	{ "blend", Variant::FLOAT, PROPERTY_HINT_RANGE, "0,10,0.001,or_greater,suffix:s" },
	{ "blend_curve", Variant::FLOAT, PROPERTY_HINT_EXP_EASING },
	{ "name", Variant::STRING },
};

const MotionAnimation::FieldInfo sound_fields[] = {
	{ "start", Variant::FLOAT, PROPERTY_HINT_RANGE, "0,3600,0.001,or_greater,suffix:s" },
	{ "stream", Variant::OBJECT, PROPERTY_HINT_RESOURCE_TYPE, "AudioStream" },
	{ "clip_in", Variant::FLOAT, PROPERTY_HINT_RANGE, "0,3600,0.001,or_greater,suffix:s" },
	{ "duration", Variant::FLOAT, PROPERTY_HINT_RANGE, "0,3600,0.001,or_greater,suffix:s" },
	{ "attach", Variant::STRING_NAME },
	{ "positional", Variant::BOOL },
	{ "offset", Variant::VECTOR3, PROPERTY_HINT_NONE, "suffix:m" },
	{ "volume_db", Variant::FLOAT, PROPERTY_HINT_RANGE, "-80,24,0.1,suffix:dB" },
	{ "pitch_scale", Variant::FLOAT, PROPERTY_HINT_RANGE, "0.01,4,0.01" },
	{ "unit_size", Variant::FLOAT, PROPERTY_HINT_RANGE, "0.1,100,0.01,or_greater" },
	{ "max_distance", Variant::FLOAT, PROPERTY_HINT_RANGE, "0,4096,0.01,or_greater,suffix:m" },
	{ "bus", Variant::STRING_NAME },
	{ "fade_in", Variant::FLOAT, PROPERTY_HINT_RANGE, "0,60,0.001,or_greater,suffix:s" },
	{ "fade_out", Variant::FLOAT, PROPERTY_HINT_RANGE, "0,60,0.001,or_greater,suffix:s" },
	{ "name", Variant::STRING },
};

const MotionAnimation::FieldInfo subtitle_fields[] = {
	{ "start", Variant::FLOAT, PROPERTY_HINT_RANGE, "0,3600,0.001,or_greater,suffix:s" },
	{ "duration", Variant::FLOAT, PROPERTY_HINT_RANGE, "0,60,0.001,or_greater,suffix:s" },
	{ "text", Variant::STRING, PROPERTY_HINT_MULTILINE_TEXT },
	{ "speaker", Variant::STRING },
};

const MotionAnimation::FieldInfo switch_fields[] = {
	{ "element", Variant::STRING_NAME },
	{ "mode", Variant::INT, PROPERTY_HINT_ENUM, "Visible,Processing,Both" },
	{ "times", Variant::PACKED_FLOAT64_ARRAY },
	{ "states", Variant::PACKED_BYTE_ARRAY },
};

bool equal_values(const Variant &p_a, const Variant &p_b) {
	return p_a.get_type() == p_b.get_type() && bool(Variant::evaluate(Variant::OP_EQUAL, p_a, p_b));
}

} // namespace

const MotionAnimation::FieldInfo *MotionAnimation::get_fields(ListType p_list, int *r_count) {
	switch (p_list) {
		case LIST_ELEMENTS:
			*r_count = std::size(element_fields);
			return element_fields;
		case LIST_SHOTS:
			*r_count = std::size(shot_fields);
			return shot_fields;
		case LIST_SOUNDS:
			*r_count = std::size(sound_fields);
			return sound_fields;
		case LIST_SUBTITLES:
			*r_count = std::size(subtitle_fields);
			return subtitle_fields;
		case LIST_SWITCHES:
			*r_count = std::size(switch_fields);
			return switch_fields;
		default:
			*r_count = 0;
			return nullptr;
	}
}

const char *MotionAnimation::_get_list_name(ListType p_list) {
	static const char *names[LIST_MAX] = { "elements", "shots", "sounds", "subtitles", "switches" };
	return names[p_list];
}

int MotionAnimation::_find_list(const String &p_name) {
	for (int i = 0; i < LIST_MAX; i++) {
		if (p_name == _get_list_name(ListType(i))) {
			return i;
		}
	}
	return -1;
}

int MotionAnimation::_find_field(ListType p_list, const StringName &p_field) {
	int count = 0;
	const FieldInfo *fields = get_fields(p_list, &count);
	for (int i = 0; i < count; i++) {
		if (p_field == StringName(fields[i].name)) {
			return i;
		}
	}
	return -1;
}

Variant MotionAnimation::_field_default(ListType p_list, int p_field) {
	int count = 0;
	const FieldInfo *fields = get_fields(p_list, &count);
	ERR_FAIL_INDEX_V(p_field, count, Variant());
	const String name = fields[p_field].name;
	switch (p_list) {
		case LIST_ELEMENTS:
			if (name == "restore" || name == "take_over") {
				return true;
			}
			break;
		case LIST_SHOTS:
			if (name == "blend_curve") {
				return -2.0;
			}
			break;
		case LIST_SOUNDS:
			if (name == "positional") {
				return true;
			} else if (name == "pitch_scale") {
				return 1.0;
			} else if (name == "unit_size") {
				return 10.0;
			} else if (name == "bus") {
				return StringName("Master");
			}
			break;
		case LIST_SUBTITLES:
			if (name == "duration") {
				return 3.0;
			}
			break;
		case LIST_SWITCHES:
			if (name == "mode") {
				return int(SWITCH_BOTH);
			}
			break;
		default:
			break;
	}
	if (fields[p_field].type == Variant::OBJECT) {
		return Variant();
	}
	Callable::CallError ce;
	Variant value;
	Variant::construct(fields[p_field].type, value, nullptr, 0, ce);
	return value;
}

Dictionary MotionAnimation::_make_item(ListType p_list) {
	Dictionary item;
	int count = 0;
	const FieldInfo *fields = get_fields(p_list, &count);
	for (int i = 0; i < count; i++) {
		item[StringName(fields[i].name)] = _field_default(p_list, i);
	}
	return item;
}

bool MotionAnimation::_has_content() const {
	for (int i = 0; i < LIST_MAX; i++) {
		if (!lists[i].is_empty()) {
			return true;
		}
	}
	return (animation.is_valid() && animation->get_track_count() > 0) || length != 10.0 || fps != 30.0 || !stage_scene.is_empty() || !fire_on_skip.is_empty();
}

void MotionAnimation::_sort_list(ListType p_list) {
	if (p_list != LIST_SHOTS && p_list != LIST_SUBTITLES) {
		return;
	}
	// Stable, so items that start together keep their order.
	LocalVector<Dictionary> &list = lists[p_list];
	for (uint32_t i = 1; i < list.size(); i++) {
		Dictionary item = list[i];
		const double start = item["start"];
		int j = int(i) - 1;
		while (j >= 0 && double(list[j]["start"]) > start) {
			list[j + 1] = list[j];
			j--;
		}
		list[j + 1] = item;
	}
}

// Settings.

void MotionAnimation::set_length(double p_length) {
	length = MAX(0.001, p_length);
	if (animation.is_valid()) {
		animation->set_length(length);
	}
	emit_changed();
}

double MotionAnimation::get_length() const {
	return length;
}

void MotionAnimation::set_fps(double p_fps) {
	fps = CLAMP(p_fps, 1.0, 240.0);
	if (animation.is_valid()) {
		animation->set_step(1.0 / fps);
	}
	emit_changed();
}

double MotionAnimation::get_fps() const {
	return fps;
}

void MotionAnimation::set_stage_scene(const String &p_path) {
	stage_scene = p_path;
}

String MotionAnimation::get_stage_scene() const {
	return stage_scene;
}

void MotionAnimation::set_fire_on_skip(const PackedStringArray &p_paths) {
	fire_on_skip = p_paths;
	emit_changed();
}

PackedStringArray MotionAnimation::get_fire_on_skip() const {
	return fire_on_skip;
}

void MotionAnimation::set_animation(const Ref<Animation> &p_animation) {
	animation = p_animation;
	if (animation.is_null()) {
		animation.instantiate();
		animation->set_length(length);
		animation->set_step(1.0 / fps);
	}
	emit_changed();
}

Ref<Animation> MotionAnimation::get_animation() const {
	return animation;
}

int MotionAnimation::get_format_version() const {
	return CURRENT_VERSION;
}

// Lists.

int MotionAnimation::get_item_count(ListType p_list) const {
	ERR_FAIL_INDEX_V(p_list, LIST_MAX, 0);
	return lists[p_list].size();
}

int MotionAnimation::add_item(ListType p_list, const Dictionary &p_fields) {
	ERR_FAIL_INDEX_V(p_list, LIST_MAX, -1);
	Dictionary item = _make_item(p_list);
	lists[p_list].push_back(item);
	int index = lists[p_list].size() - 1;
	for (const KeyValue<Variant, Variant> &E : p_fields) {
		const int field = _find_field(p_list, E.key);
		ERR_CONTINUE_MSG(field < 0, vformat("MotionAnimation: %s have no field \"%s\".", _get_list_name(p_list), String(E.key)));
		int count = 0;
		const FieldInfo *fields = get_fields(p_list, &count);
		Variant value = E.value;
		if (fields[field].type != Variant::OBJECT && value.get_type() != fields[field].type) {
			const Variant *arg = &value;
			Callable::CallError ce;
			Variant converted;
			Variant::construct(fields[field].type, converted, &arg, 1, ce);
			if (ce.error == Callable::CallError::CALL_OK) {
				value = converted;
			}
		}
		item[StringName(fields[field].name)] = value;
	}
	if (item.has("start")) {
		_sort_list(p_list);
		for (uint32_t i = 0; i < lists[p_list].size(); i++) {
			if (lists[p_list][i].id() == item.id()) {
				index = i;
				break;
			}
		}
	}
	emit_changed();
	notify_property_list_changed();
	return index;
}

void MotionAnimation::remove_item(ListType p_list, int p_index) {
	ERR_FAIL_INDEX(p_list, LIST_MAX);
	ERR_FAIL_INDEX(p_index, int(lists[p_list].size()));
	lists[p_list].remove_at(p_index);
	emit_changed();
	notify_property_list_changed();
}

void MotionAnimation::clear_items(ListType p_list) {
	ERR_FAIL_INDEX(p_list, LIST_MAX);
	lists[p_list].clear();
	emit_changed();
	notify_property_list_changed();
}

Variant MotionAnimation::get_item_field(ListType p_list, int p_index, const StringName &p_field) const {
	ERR_FAIL_INDEX_V(p_list, LIST_MAX, Variant());
	ERR_FAIL_INDEX_V(p_index, int(lists[p_list].size()), Variant());
	ERR_FAIL_COND_V_MSG(_find_field(p_list, p_field) < 0, Variant(), vformat("MotionAnimation: %s have no field \"%s\".", _get_list_name(p_list), p_field));
	return lists[p_list][p_index][p_field];
}

void MotionAnimation::set_item_field(ListType p_list, int p_index, const StringName &p_field, const Variant &p_value) {
	ERR_FAIL_INDEX(p_list, LIST_MAX);
	ERR_FAIL_INDEX(p_index, int(lists[p_list].size()));
	const int field = _find_field(p_list, p_field);
	ERR_FAIL_COND_MSG(field < 0, vformat("MotionAnimation: %s have no field \"%s\".", _get_list_name(p_list), p_field));
	int count = 0;
	const FieldInfo *fields = get_fields(p_list, &count);
	Variant value = p_value;
	if (fields[field].type == Variant::OBJECT) {
		ERR_FAIL_COND_MSG(value.get_type() != Variant::OBJECT && value.get_type() != Variant::NIL, vformat("MotionAnimation: %s/%s takes a resource.", _get_list_name(p_list), p_field));
	} else if (value.get_type() != fields[field].type) {
		const Variant *arg = &value;
		Callable::CallError ce;
		Variant converted;
		Variant::construct(fields[field].type, converted, &arg, 1, ce);
		ERR_FAIL_COND_MSG(ce.error != Callable::CallError::CALL_OK, vformat("MotionAnimation: %s/%s takes a %s.", _get_list_name(p_list), p_field, Variant::get_type_name(fields[field].type)));
		value = converted;
	}
	lists[p_list][p_index][p_field] = value;
	if (p_field == SNAME("start")) {
		_sort_list(p_list);
	}
	emit_changed();
}

Dictionary MotionAnimation::get_item(ListType p_list, int p_index) const {
	ERR_FAIL_INDEX_V(p_list, LIST_MAX, Dictionary());
	ERR_FAIL_INDEX_V(p_index, int(lists[p_list].size()), Dictionary());
	return lists[p_list][p_index].duplicate();
}

PackedStringArray MotionAnimation::get_field_names(ListType p_list) const {
	PackedStringArray names;
	int count = 0;
	const FieldInfo *fields = get_fields(p_list, &count);
	for (int i = 0; i < count; i++) {
		names.push_back(fields[i].name);
	}
	return names;
}

// Elements.

int MotionAnimation::add_element(const StringName &p_name, ElementKind p_kind, const NodePath &p_path) {
	ERR_FAIL_COND_V_MSG(String(p_name).is_empty(), -1, "MotionAnimation: an element needs a name.");
	ERR_FAIL_COND_V_MSG(String(p_name).validate_node_name() != String(p_name), -1, vformat("MotionAnimation: \"%s\" can't be an element's name, as it starts track paths (no . : @ / \" %% characters).", p_name));
	ERR_FAIL_COND_V_MSG(find_element(p_name) >= 0, -1, vformat("MotionAnimation: there is already an element named \"%s\".", p_name));
	Dictionary fields;
	fields["name"] = p_name;
	fields["kind"] = int(p_kind);
	fields["path"] = p_path;
	return add_item(LIST_ELEMENTS, fields);
}

int MotionAnimation::find_element(const StringName &p_name) const {
	for (uint32_t i = 0; i < lists[LIST_ELEMENTS].size(); i++) {
		if (StringName(lists[LIST_ELEMENTS][i]["name"]) == p_name) {
			return i;
		}
	}
	return -1;
}

PackedStringArray MotionAnimation::get_element_names() const {
	PackedStringArray names;
	for (const Dictionary &element : lists[LIST_ELEMENTS]) {
		names.push_back(element["name"]);
	}
	return names;
}

void MotionAnimation::_rename_in_path(NodePath &r_path, const StringName &p_from, const StringName &p_to) const {
	Vector<StringName> names = r_path.get_names();
	if (names.is_empty() || names[0] != p_from) {
		return;
	}
	names.write[0] = p_to;
	r_path = NodePath(names, r_path.get_subnames(), r_path.is_absolute());
}

Error MotionAnimation::rename_element(int p_index, const StringName &p_name) {
	ERR_FAIL_INDEX_V(p_index, int(lists[LIST_ELEMENTS].size()), ERR_INVALID_PARAMETER);
	ERR_FAIL_COND_V_MSG(String(p_name).is_empty() || String(p_name).validate_node_name() != String(p_name), ERR_INVALID_PARAMETER, vformat("MotionAnimation: \"%s\" can't be an element's name.", p_name));
	const StringName old_name = lists[LIST_ELEMENTS][p_index]["name"];
	if (old_name == p_name) {
		return OK;
	}
	ERR_FAIL_COND_V_MSG(find_element(p_name) >= 0, ERR_ALREADY_EXISTS, vformat("MotionAnimation: there is already an element named \"%s\".", p_name));
	lists[LIST_ELEMENTS][p_index]["name"] = p_name;

	if (animation.is_valid()) {
		for (int i = 0; i < animation->get_track_count(); i++) {
			NodePath path = animation->track_get_path(i);
			_rename_in_path(path, old_name, p_name);
			animation->track_set_path(i, path);
		}
	}
	for (int i = 0; i < fire_on_skip.size(); i++) {
		NodePath path = fire_on_skip[i];
		_rename_in_path(path, old_name, p_name);
		fire_on_skip.set(i, String(path));
	}
	const struct {
		ListType list;
		const char *field;
	} references[] = {
		{ LIST_ELEMENTS, "parent" },
		{ LIST_SHOTS, "camera" },
		{ LIST_SOUNDS, "attach" },
		{ LIST_SWITCHES, "element" },
	};
	for (const auto &reference : references) {
		for (Dictionary &item : lists[reference.list]) {
			if (StringName(item[reference.field]) == old_name) {
				item[reference.field] = p_name;
			}
		}
	}
	emit_changed();
	return OK;
}

StringName MotionAnimation::get_track_element(int p_track) const {
	ERR_FAIL_COND_V(animation.is_null(), StringName());
	ERR_FAIL_INDEX_V(p_track, animation->get_track_count(), StringName());
	const NodePath path = animation->track_get_path(p_track);
	if (path.get_name_count() == 0) {
		return StringName();
	}
	const StringName first = path.get_name(0);
	return find_element(first) >= 0 ? first : StringName();
}

// Shots.

int MotionAnimation::add_shot(double p_start, const StringName &p_camera, double p_blend) {
	Dictionary fields;
	fields["start"] = MAX(0.0, p_start);
	fields["camera"] = p_camera;
	fields["blend"] = MAX(0.0, p_blend);
	return add_item(LIST_SHOTS, fields);
}

int MotionAnimation::get_shot_at(double p_time) const {
	// The shot that started last, at or before the time (the later one of two that start together).
	int found = -1;
	double found_start = -1.0;
	for (uint32_t i = 0; i < lists[LIST_SHOTS].size(); i++) {
		const double start = lists[LIST_SHOTS][i]["start"];
		if (start <= p_time + CMP_EPSILON && start >= found_start) {
			found = i;
			found_start = start;
		}
	}
	return found;
}

double MotionAnimation::get_shot_end(int p_index) const {
	ERR_FAIL_INDEX_V(p_index, int(lists[LIST_SHOTS].size()), 0.0);
	const double start = lists[LIST_SHOTS][p_index]["start"];
	double end = length;
	for (uint32_t i = 0; i < lists[LIST_SHOTS].size(); i++) {
		const double other = lists[LIST_SHOTS][i]["start"];
		if (int(i) != p_index && other > start && other < end) {
			end = other;
		}
	}
	return end;
}

// Sounds.

int MotionAnimation::add_sound(double p_start, const Ref<Resource> &p_stream, const StringName &p_attach) {
	ERR_FAIL_COND_V_MSG(p_stream.is_valid() && !Object::cast_to<AudioStream>(p_stream.ptr()), -1, "MotionAnimation: a sound clip takes an AudioStream.");
	Dictionary fields;
	fields["start"] = MAX(0.0, p_start);
	fields["stream"] = p_stream;
	fields["attach"] = p_attach;
	return add_item(LIST_SOUNDS, fields);
}

double MotionAnimation::get_sound_end(int p_index) const {
	ERR_FAIL_INDEX_V(p_index, int(lists[LIST_SOUNDS].size()), 0.0);
	const Dictionary &clip = lists[LIST_SOUNDS][p_index];
	const double start = clip["start"];
	const double pitch = MAX(0.01, double(clip["pitch_scale"]));
	double duration = clip["duration"];
	if (duration <= 0.0) {
		const Ref<AudioStream> stream = clip["stream"];
		const double stream_length = stream.is_valid() ? stream->get_length() : 0.0;
		if (stream_length <= 0.0) {
			// A stream with no length (a generator, a stream without an end) lasts as long as the cutscene.
			return MAX(start, length);
		}
		duration = MAX(0.0, stream_length - double(clip["clip_in"]));
	}
	return start + duration / pitch;
}

// Subtitles.

int MotionAnimation::add_subtitle(double p_start, double p_duration, const String &p_text, const String &p_speaker) {
	Dictionary fields;
	fields["start"] = MAX(0.0, p_start);
	fields["duration"] = MAX(0.0, p_duration);
	fields["text"] = p_text;
	fields["speaker"] = p_speaker;
	return add_item(LIST_SUBTITLES, fields);
}

int MotionAnimation::get_subtitle_at(double p_time) const {
	// The latest line that started and has not ended: a new line takes over from the one before.
	int found = -1;
	double found_start = -1.0;
	for (uint32_t i = 0; i < lists[LIST_SUBTITLES].size(); i++) {
		const Dictionary &line = lists[LIST_SUBTITLES][i];
		const double start = line["start"];
		if (start <= p_time + CMP_EPSILON && p_time < start + double(line["duration"]) && start >= found_start) {
			found = i;
			found_start = start;
		}
	}
	return found;
}

// Switches.

int MotionAnimation::find_switch(const StringName &p_element) const {
	for (uint32_t i = 0; i < lists[LIST_SWITCHES].size(); i++) {
		if (StringName(lists[LIST_SWITCHES][i]["element"]) == p_element) {
			return i;
		}
	}
	return -1;
}

int MotionAnimation::set_switch_key(const StringName &p_element, double p_time, bool p_on, SwitchMode p_mode) {
	int index = find_switch(p_element);
	if (index < 0) {
		Dictionary fields;
		fields["element"] = p_element;
		fields["mode"] = int(p_mode);
		index = add_item(LIST_SWITCHES, fields);
	}
	Dictionary &lane = lists[LIST_SWITCHES][index];
	PackedFloat64Array times = lane["times"];
	PackedByteArray states = lane["states"];
	const double time = MAX(0.0, p_time);
	int at = 0;
	while (at < times.size() && times[at] < time - CMP_EPSILON) {
		at++;
	}
	if (at < times.size() && Math::abs(times[at] - time) <= CMP_EPSILON) {
		states.set(at, p_on ? 1 : 0);
	} else {
		times.insert(at, time);
		states.insert(at, p_on ? 1 : 0);
	}
	lane["times"] = times;
	lane["states"] = states;
	emit_changed();
	return index;
}

bool MotionAnimation::remove_switch_key(const StringName &p_element, double p_time) {
	const int index = find_switch(p_element);
	if (index < 0) {
		return false;
	}
	Dictionary &lane = lists[LIST_SWITCHES][index];
	PackedFloat64Array times = lane["times"];
	PackedByteArray states = lane["states"];
	for (int i = 0; i < times.size(); i++) {
		if (Math::abs(times[i] - p_time) <= CMP_EPSILON) {
			times.remove_at(i);
			states.remove_at(i);
			lane["times"] = times;
			lane["states"] = states;
			emit_changed();
			return true;
		}
	}
	return false;
}

int MotionAnimation::get_switch_state(int p_index, double p_time) const {
	ERR_FAIL_INDEX_V(p_index, int(lists[LIST_SWITCHES].size()), -1);
	const Dictionary &lane = lists[LIST_SWITCHES][p_index];
	const PackedFloat64Array times = lane["times"];
	const PackedByteArray states = lane["states"];
	int state = -1;
	for (int i = 0; i < times.size() && i < states.size(); i++) {
		if (times[i] <= p_time + CMP_EPSILON) {
			state = states[i] ? 1 : 0;
		} else {
			break;
		}
	}
	return state;
}

// Import.

Error MotionAnimation::import_animation(const Ref<Animation> &p_animation, Node *p_animation_root, Node *p_context) {
	ERR_FAIL_COND_V(p_animation.is_null(), ERR_INVALID_PARAMETER);
	ERR_FAIL_NULL_V(p_animation_root, ERR_INVALID_PARAMETER);
	ERR_FAIL_NULL_V(p_context, ERR_INVALID_PARAMETER);

	for (int i = 0; i < LIST_MAX; i++) {
		lists[i].clear();
	}
	fire_on_skip.clear();
	Ref<Animation> result;
	result.instantiate();
	animation = result;
	length = MAX(0.001, double(p_animation->get_length()));
	animation->set_length(length);
	animation->set_step(p_animation->get_step() > 0.0 ? p_animation->get_step() : 1.0 / fps);
	if (p_animation->get_step() > 0.0) {
		fps = CLAMP(Math::round(1.0 / p_animation->get_step()), 1.0, 240.0);
	}

	HashMap<ObjectID, StringName> element_of;
	// The thing a track animates, as the cutscene names it: the nearest instanced scene
	// around it (a character, a prop), or the node itself.
	auto element_for = [&](Node *p_node) -> StringName {
		Node *node = p_node;
		for (Node *up = p_node; up && up != p_animation_root && up != p_context; up = up->get_parent()) {
			if (!up->get_scene_file_path().is_empty()) {
				node = up;
				break;
			}
		}
		if (const StringName *existing = element_of.getptr(node->get_instance_id())) {
			return *existing;
		}
		String base = String(node->get_name()).validate_node_name();
		if (base.is_empty()) {
			base = "Element";
		}
		String name = base;
		for (int n = 2; find_element(name) >= 0; n++) {
			name = base + itos(n);
		}
		ElementKind kind = KIND_NODE;
		if (Object::cast_to<Camera3D>(node)) {
			kind = KIND_CAMERA;
		} else if (Object::cast_to<Skeleton3D>(node) || !node->find_children("*", "Skeleton3D", true, false).is_empty()) {
			kind = KIND_ACTOR;
		}
		Dictionary fields;
		fields["name"] = name;
		fields["kind"] = int(kind);
		fields["path"] = p_context->is_ancestor_of(node) || node == p_context ? p_context->get_path_to(node) : NodePath(String(node->get_path()));
		add_item(LIST_ELEMENTS, fields);
		element_of[node->get_instance_id()] = name;
		element_of[p_node->get_instance_id()] = name;
		return name;
	};

	for (int t = 0; t < p_animation->get_track_count(); t++) {
		const NodePath path = p_animation->track_get_path(t);
		const Animation::TrackType type = p_animation->track_get_type(t);
		if (type == Animation::TYPE_TRANSMIT) {
			p_animation->copy_track(t, animation);
			continue;
		}
		Node *node = p_animation_root->get_node_or_null(NodePath(path.get_names(), path.is_absolute()));
		if (!node) {
			WARN_PRINT(vformat("MotionAnimation: the track \"%s\" animates nothing in the scene; it is kept as it is.", String(path)));
			p_animation->copy_track(t, animation);
			continue;
		}

		// Camera cuts.
		if (type == Animation::TYPE_VALUE && Object::cast_to<Camera3D>(node) && path.get_subname_count() == 1 && path.get_subname(0) == SNAME("current")) {
			const StringName camera = element_for(node);
			for (int k = 0; k < p_animation->track_get_key_count(t); k++) {
				if (bool(p_animation->track_get_key_value(t, k))) {
					add_shot(p_animation->track_get_key_time(t, k), camera);
				}
			}
			continue;
		}

		// Audio becomes sound clips at the player, with its settings.
		if (type == Animation::TYPE_AUDIO) {
			AudioStreamPlayer3D *player_3d = Object::cast_to<AudioStreamPlayer3D>(node);
			AudioStreamPlayer *player = Object::cast_to<AudioStreamPlayer>(node);
			const StringName attach = element_for(node);
			for (int k = 0; k < p_animation->track_get_key_count(t); k++) {
				const Ref<AudioStream> stream = p_animation->audio_track_get_key_stream(t, k);
				if (stream.is_null()) {
					continue;
				}
				const int clip = add_sound(p_animation->track_get_key_time(t, k), stream, attach);
				Dictionary &item = lists[LIST_SOUNDS][clip];
				const double start_offset = p_animation->audio_track_get_key_start_offset(t, k);
				const double end_offset = p_animation->audio_track_get_key_end_offset(t, k);
				item["clip_in"] = start_offset;
				if (end_offset > 0.0 && stream->get_length() > 0.0) {
					item["duration"] = MAX(0.0, stream->get_length() - start_offset - end_offset);
				}
				double volume = p_animation->audio_track_get_key_volume_db(t, k);
				item["pitch_scale"] = p_animation->audio_track_get_key_pitch_scale(t, k);
				if (player_3d) {
					volume += player_3d->get_volume_db();
					item["unit_size"] = player_3d->get_unit_size();
					item["max_distance"] = player_3d->get_max_distance();
					item["bus"] = player_3d->get_bus();
				} else {
					item["positional"] = false;
					if (player) {
						volume += player->get_volume_db();
						item["bus"] = player->get_bus();
					}
				}
				item["volume_db"] = volume;
				item["name"] = stream->get_path().get_file().get_basename();
			}
			continue;
		}

		// Everything else keeps its keys, under its element's name.
		const StringName element = element_for(node);
		Node *element_node = nullptr;
		for (const KeyValue<ObjectID, StringName> &E : element_of) {
			if (E.value == element) {
				Node *candidate = ObjectDB::get_instance<Node>(E.key);
				if (candidate && (!element_node || candidate->is_ancestor_of(element_node))) {
					element_node = candidate;
				}
			}
		}
		Vector<StringName> names;
		names.push_back(element);
		if (element_node && element_node != node) {
			const NodePath inside = element_node->get_path_to(node);
			for (int n = 0; n < inside.get_name_count(); n++) {
				names.push_back(inside.get_name(n));
			}
		}
		p_animation->copy_track(t, animation);
		animation->track_set_path(animation->get_track_count() - 1, NodePath(names, path.get_subnames(), false));
	}

	const PackedStringArray markers = p_animation->get_marker_names();
	for (const String &marker : markers) {
		animation->add_marker(marker, p_animation->get_marker_time(marker));
		animation->set_marker_color(marker, p_animation->get_marker_color(marker));
	}
	emit_changed();
	notify_property_list_changed();
	return OK;
}

Ref<Animation> MotionAnimation::bake_animation(Node *p_animation_root, Node *p_context, PackedStringArray *r_notes) const {
	ERR_FAIL_NULL_V(p_animation_root, Ref<Animation>());
	ERR_FAIL_NULL_V(p_context, Ref<Animation>());
	Ref<Animation> result;
	result.instantiate();
	result->set_length(length);
	result->set_step(1.0 / MAX(1.0, fps));
	PackedStringArray notes;
	auto note = [&](const String &p_note) {
		if (!notes.has(p_note)) {
			notes.push_back(p_note);
		}
	};

	// What each element finds, as a MotionPlayer would: its path from the context, else the first
	// node of its group. Owned elements exist only while a cutscene plays.
	HashMap<StringName, Node *> found;
	for (const Dictionary &element : lists[LIST_ELEMENTS]) {
		const StringName name = element["name"];
		if (int(element.get("source", SOURCE_FIND)) == SOURCE_OWNED) {
			note(vformat(RTR("\"%s\" is made by the cutscene, so it has nothing to animate in the level: its tracks are left out."), name));
			continue;
		}
		Node *node = nullptr;
		const NodePath path = element.get("path", NodePath());
		if (!path.is_empty()) {
			node = p_context->get_node_or_null(path);
		} else if (!StringName(element.get("group", StringName())).is_empty() && p_context->is_inside_tree()) {
			node = p_context->get_tree()->get_first_node_in_group(element["group"]);
		}
		if (node) {
			found[name] = node;
		} else {
			note(vformat(RTR("\"%s\" isn't found in the level: its tracks are left out."), name));
		}
	}
	auto path_to = [&](Node *p_node, const Vector<StringName> &p_subnames) -> NodePath {
		const NodePath to = p_animation_root->get_path_to(p_node);
		return NodePath(to.get_names(), p_subnames, false);
	};

	// Tracks: the element's name gives way to the path of what it found.
	if (animation.is_valid()) {
		for (int t = 0; t < animation->get_track_count(); t++) {
			const NodePath path = animation->track_get_path(t);
			if (animation->track_get_type(t) == Animation::TYPE_TRANSMIT) {
				animation->copy_track(t, result);
				continue;
			}
			Node *node = nullptr;
			const StringName element = get_track_element(t);
			if (!String(element).is_empty()) {
				Node **base = found.getptr(element);
				if (!base) {
					continue; // Noted above.
				}
				node = *base;
				for (int n = 1; node && n < path.get_name_count(); n++) {
					node = node->get_node_or_null(NodePath(String(path.get_name(n))));
				}
			} else {
				node = p_context->get_node_or_null(NodePath(path.get_names(), path.is_absolute()));
			}
			if (!node) {
				note(vformat(RTR("The track \"%s\" animates nothing in the level: it is left out."), String(path)));
				continue;
			}
			animation->copy_track(t, result);
			result->track_set_path(result->get_track_count() - 1, path_to(node, path.get_subnames()));
		}
		for (const String &marker : animation->get_marker_names()) {
			result->add_marker(marker, animation->get_marker_time(marker));
			result->set_marker_color(marker, animation->get_marker_color(marker));
		}
	}

	// Shots: each camera on from its shot's start, off from the next shot's.
	HashMap<StringName, int> camera_tracks;
	const Vector<StringName> current = { SNAME("current") };
	for (const Dictionary &shot : lists[LIST_SHOTS]) {
		const StringName camera = shot["camera"];
		Node **node = found.getptr(camera);
		if (!node || !Object::cast_to<Camera3D>(*node)) {
			note(vformat(RTR("The shots on \"%s\" are left out: only cameras found in the level can be cut to."), camera));
			continue;
		}
		if (!camera_tracks.has(camera)) {
			const int track = result->add_track(Animation::TYPE_VALUE);
			result->track_set_path(track, path_to(*node, current));
			result->value_track_set_update_mode(track, Animation::UPDATE_DISCRETE);
			camera_tracks[camera] = track;
		}
		if (double(shot.get("blend", 0.0)) > 0.0) {
			note(RTR("Camera blends are left out: an AnimationPlayer cuts."));
		}
	}
	for (const Dictionary &shot : lists[LIST_SHOTS]) {
		const StringName camera = shot["camera"];
		if (!camera_tracks.has(camera)) {
			continue;
		}
		const double start = shot["start"];
		for (const KeyValue<StringName, int> &E : camera_tracks) {
			result->track_insert_key(E.value, start, E.key == camera);
		}
	}

	// Switches.
	for (const Dictionary &lane : lists[LIST_SWITCHES]) {
		const StringName element = lane["element"];
		Node **node = found.getptr(element);
		if (!node) {
			continue;
		}
		const int mode = lane.get("mode", SWITCH_BOTH);
		const PackedFloat64Array times = lane.get("times", PackedFloat64Array());
		const PackedByteArray states = lane.get("states", PackedByteArray());
		const bool has_visible = (mode == SWITCH_VISIBLE || mode == SWITCH_BOTH) && (*node)->has_method(SNAME("set_visible"));
		const bool has_process = mode == SWITCH_PROCESS || mode == SWITCH_BOTH;
		int visible_track = -1;
		int process_track = -1;
		if (has_visible) {
			visible_track = result->add_track(Animation::TYPE_VALUE);
			result->track_set_path(visible_track, path_to(*node, { SNAME("visible") }));
			result->value_track_set_update_mode(visible_track, Animation::UPDATE_DISCRETE);
		}
		if (has_process) {
			process_track = result->add_track(Animation::TYPE_VALUE);
			result->track_set_path(process_track, path_to(*node, { SNAME("process_mode") }));
			result->value_track_set_update_mode(process_track, Animation::UPDATE_DISCRETE);
		}
		for (int k = 0; k < MIN(times.size(), states.size()); k++) {
			const bool on = states[k] != 0;
			if (visible_track >= 0) {
				result->track_insert_key(visible_track, times[k], on);
			}
			if (process_track >= 0) {
				result->track_insert_key(process_track, times[k], int(on ? Node::PROCESS_MODE_INHERIT : Node::PROCESS_MODE_DISABLED));
			}
		}
	}

	// Sounds, on players the level has.
	HashMap<StringName, int> audio_tracks;
	for (const Dictionary &clip : lists[LIST_SOUNDS]) {
		const StringName attach = clip.get("attach", StringName());
		Node **node = found.getptr(attach);
		if (!node || !(Object::cast_to<AudioStreamPlayer>(*node) || Object::cast_to<AudioStreamPlayer3D>(*node))) {
			note(RTR("Sounds are left out unless their element is an AudioStreamPlayer or AudioStreamPlayer3D in the level."));
			continue;
		}
		const Ref<AudioStream> stream = clip.get("stream", Ref<AudioStream>());
		if (stream.is_null()) {
			continue;
		}
		if (!audio_tracks.has(attach)) {
			const int track = result->add_track(Animation::TYPE_AUDIO);
			result->track_set_path(track, path_to(*node, Vector<StringName>()));
			audio_tracks[attach] = track;
		}
		const int track = audio_tracks[attach];
		const double clip_in = clip.get("clip_in", 0.0);
		const double duration = clip.get("duration", 0.0);
		const double end_offset = duration > 0.0 && stream->get_length() > 0.0 ? MAX(0.0, stream->get_length() - clip_in - duration) : 0.0;
		const int key = result->audio_track_insert_key(track, clip["start"], stream, clip_in, end_offset);
		result->audio_track_set_key_volume_db(track, key, clip.get("volume_db", 0.0));
		if (double(clip.get("fade_in", 0.0)) > 0.0 || double(clip.get("fade_out", 0.0)) > 0.0) {
			note(RTR("Sound fades are left out."));
		}
	}
	if (!lists[LIST_SUBTITLES].is_empty()) {
		note(RTR("Subtitles are left out: an AnimationPlayer has nowhere to show them."));
	}
	if (r_notes) {
		*r_notes = notes;
	}
	return result;
}

Ref<Animation> MotionAnimation::_bake_animation_bind(Node *p_animation_root, Node *p_context) const {
	return bake_animation(p_animation_root, p_context);
}

// Storage.

bool MotionAnimation::_set(const StringName &p_name, const Variant &p_value) {
	const String property = p_name;
	if (property == "maa_version") {
		loading_version = p_value;
		ERR_FAIL_COND_V_MSG(loading_version > CURRENT_VERSION, true, vformat("MotionAnimation: this .maa is version %d; this engine reads up to %d. Some of it may be missing.", loading_version, CURRENT_VERSION));
		return true;
	}
	const int slash = property.find_char('/');
	if (slash < 0) {
		return false;
	}
	const int list = _find_list(property.substr(0, slash));
	if (list < 0) {
		return false;
	}
	const PackedStringArray parts = property.split("/");
	if (parts.size() != 3 || !parts[1].is_valid_int()) {
		return false;
	}
	const int index = parts[1].to_int();
	ERR_FAIL_COND_V(index < 0 || index > 100000, false);
	const int field = _find_field(ListType(list), parts[2]);
	if (field < 0) {
		// A field of a newer version: kept out, as is everything this version doesn't know.
		return false;
	}
	while (int(lists[list].size()) <= index) {
		lists[list].push_back(_make_item(ListType(list)));
	}
	int count = 0;
	const FieldInfo *fields = get_fields(ListType(list), &count);
	Variant value = p_value;
	if (fields[field].type != Variant::OBJECT && value.get_type() != fields[field].type) {
		const Variant *arg = &value;
		Callable::CallError ce;
		Variant converted;
		Variant::construct(fields[field].type, converted, &arg, 1, ce);
		if (ce.error == Callable::CallError::CALL_OK) {
			value = converted;
		}
	}
	// Never re-sorted here: a file is read item by item, by index. Lookups don't need sorted lists.
	lists[list][index][StringName(fields[field].name)] = value;
	emit_changed();
	return true;
}

bool MotionAnimation::_get(const StringName &p_name, Variant &r_ret) const {
	const String property = p_name;
	if (property == "maa_version") {
		r_ret = CURRENT_VERSION;
		return true;
	}
	const int slash = property.find_char('/');
	if (slash < 0) {
		return false;
	}
	const int list = _find_list(property.substr(0, slash));
	if (list < 0) {
		return false;
	}
	const PackedStringArray parts = property.split("/");
	if (parts.size() != 3 || !parts[1].is_valid_int()) {
		return false;
	}
	const int index = parts[1].to_int();
	if (index < 0 || index >= int(lists[list].size())) {
		return false;
	}
	const StringName field = parts[2];
	if (!lists[list][index].has(field)) {
		return false;
	}
	r_ret = lists[list][index][field];
	return true;
}

void MotionAnimation::_get_property_list(List<PropertyInfo> *p_list) const {
	// The version goes first, so a loaded file's version is known before anything else is read.
	// A new, empty MotionAnimation doesn't list it: that is what the saver compares with, so a
	// .maa with anything in it always says which version wrote it.
	if (_has_content()) {
		p_list->push_front(PropertyInfo(Variant::INT, "maa_version", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_STORAGE));
	}
	for (int list = 0; list < LIST_MAX; list++) {
		int count = 0;
		const FieldInfo *fields = get_fields(ListType(list), &count);
		const String list_name = _get_list_name(ListType(list));
		for (uint32_t i = 0; i < lists[list].size(); i++) {
			const Dictionary &item = lists[list][i];
			for (int f = 0; f < count; f++) {
				const StringName field = fields[f].name;
				uint32_t usage = PROPERTY_USAGE_EDITOR;
				// The first field always, so the item is made when the file is read; the rest
				// only when they differ from their default.
				if (f == 0 || !equal_values(item[field], _field_default(ListType(list), f))) {
					usage |= PROPERTY_USAGE_STORAGE;
				}
				p_list->push_back(PropertyInfo(fields[f].type, vformat("%s/%d/%s", list_name, i, String(field)), fields[f].hint, fields[f].hint_string, usage));
			}
		}
	}
}

void MotionAnimation::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_length", "length"), &MotionAnimation::set_length);
	ClassDB::bind_method(D_METHOD("get_length"), &MotionAnimation::get_length);
	ClassDB::bind_method(D_METHOD("set_fps", "fps"), &MotionAnimation::set_fps);
	ClassDB::bind_method(D_METHOD("get_fps"), &MotionAnimation::get_fps);
	ClassDB::bind_method(D_METHOD("set_stage_scene", "path"), &MotionAnimation::set_stage_scene);
	ClassDB::bind_method(D_METHOD("get_stage_scene"), &MotionAnimation::get_stage_scene);
	ClassDB::bind_method(D_METHOD("set_fire_on_skip", "paths"), &MotionAnimation::set_fire_on_skip);
	ClassDB::bind_method(D_METHOD("get_fire_on_skip"), &MotionAnimation::get_fire_on_skip);
	ClassDB::bind_method(D_METHOD("set_animation", "animation"), &MotionAnimation::set_animation);
	ClassDB::bind_method(D_METHOD("get_animation"), &MotionAnimation::get_animation);
	ClassDB::bind_method(D_METHOD("get_format_version"), &MotionAnimation::get_format_version);

	ClassDB::bind_method(D_METHOD("get_item_count", "list"), &MotionAnimation::get_item_count);
	ClassDB::bind_method(D_METHOD("add_item", "list", "fields"), &MotionAnimation::add_item, DEFVAL(Dictionary()));
	ClassDB::bind_method(D_METHOD("remove_item", "list", "index"), &MotionAnimation::remove_item);
	ClassDB::bind_method(D_METHOD("clear_items", "list"), &MotionAnimation::clear_items);
	ClassDB::bind_method(D_METHOD("get_item_field", "list", "index", "field"), &MotionAnimation::get_item_field);
	ClassDB::bind_method(D_METHOD("set_item_field", "list", "index", "field", "value"), &MotionAnimation::set_item_field);
	ClassDB::bind_method(D_METHOD("get_item", "list", "index"), &MotionAnimation::get_item);
	ClassDB::bind_method(D_METHOD("get_field_names", "list"), &MotionAnimation::get_field_names);

	ClassDB::bind_method(D_METHOD("add_element", "name", "kind", "path"), &MotionAnimation::add_element, DEFVAL(KIND_NODE), DEFVAL(NodePath()));
	ClassDB::bind_method(D_METHOD("find_element", "name"), &MotionAnimation::find_element);
	ClassDB::bind_method(D_METHOD("get_element_names"), &MotionAnimation::get_element_names);
	ClassDB::bind_method(D_METHOD("rename_element", "index", "name"), &MotionAnimation::rename_element);
	ClassDB::bind_method(D_METHOD("get_track_element", "track"), &MotionAnimation::get_track_element);

	ClassDB::bind_method(D_METHOD("add_shot", "start", "camera", "blend"), &MotionAnimation::add_shot, DEFVAL(0.0));
	ClassDB::bind_method(D_METHOD("get_shot_at", "time"), &MotionAnimation::get_shot_at);
	ClassDB::bind_method(D_METHOD("get_shot_end", "index"), &MotionAnimation::get_shot_end);

	ClassDB::bind_method(D_METHOD("add_sound", "start", "stream", "attach"), &MotionAnimation::add_sound, DEFVAL(StringName()));
	ClassDB::bind_method(D_METHOD("get_sound_end", "index"), &MotionAnimation::get_sound_end);

	ClassDB::bind_method(D_METHOD("add_subtitle", "start", "duration", "text", "speaker"), &MotionAnimation::add_subtitle, DEFVAL(String()));
	ClassDB::bind_method(D_METHOD("get_subtitle_at", "time"), &MotionAnimation::get_subtitle_at);

	ClassDB::bind_method(D_METHOD("set_switch_key", "element", "time", "on", "mode"), &MotionAnimation::set_switch_key, DEFVAL(SWITCH_BOTH));
	ClassDB::bind_method(D_METHOD("remove_switch_key", "element", "time"), &MotionAnimation::remove_switch_key);
	ClassDB::bind_method(D_METHOD("find_switch", "element"), &MotionAnimation::find_switch);
	ClassDB::bind_method(D_METHOD("get_switch_state", "index", "time"), &MotionAnimation::get_switch_state);

	ClassDB::bind_method(D_METHOD("import_animation", "animation", "animation_root", "context"), &MotionAnimation::import_animation);
	ClassDB::bind_method(D_METHOD("bake_animation", "animation_root", "context"), &MotionAnimation::_bake_animation_bind);

	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "length", PROPERTY_HINT_RANGE, "0.001,3600,0.001,or_greater,suffix:s"), "set_length", "get_length");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fps", PROPERTY_HINT_RANGE, "1,240,1"), "set_fps", "get_fps");
	ADD_PROPERTY(PropertyInfo(Variant::STRING, "stage_scene", PROPERTY_HINT_FILE, "*.tscn,*.scn"), "set_stage_scene", "get_stage_scene");
	ADD_PROPERTY(PropertyInfo(Variant::PACKED_STRING_ARRAY, "fire_on_skip"), "set_fire_on_skip", "get_fire_on_skip");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "animation", PROPERTY_HINT_RESOURCE_TYPE, "Animation", PROPERTY_USAGE_DEFAULT | PROPERTY_USAGE_EDITOR_INSTANTIATE_OBJECT), "set_animation", "get_animation");

	BIND_ENUM_CONSTANT(LIST_ELEMENTS);
	BIND_ENUM_CONSTANT(LIST_SHOTS);
	BIND_ENUM_CONSTANT(LIST_SOUNDS);
	BIND_ENUM_CONSTANT(LIST_SUBTITLES);
	BIND_ENUM_CONSTANT(LIST_SWITCHES);
	BIND_ENUM_CONSTANT(LIST_MAX);

	BIND_ENUM_CONSTANT(KIND_NODE);
	BIND_ENUM_CONSTANT(KIND_ACTOR);
	BIND_ENUM_CONSTANT(KIND_CAMERA);
	BIND_ENUM_CONSTANT(KIND_POINT);

	BIND_ENUM_CONSTANT(SOURCE_FIND);
	BIND_ENUM_CONSTANT(SOURCE_OWNED);

	BIND_ENUM_CONSTANT(SWITCH_VISIBLE);
	BIND_ENUM_CONSTANT(SWITCH_PROCESS);
	BIND_ENUM_CONSTANT(SWITCH_BOTH);

	BIND_CONSTANT(CURRENT_VERSION);
}

MotionAnimation::MotionAnimation() {
	animation.instantiate();
	animation->set_length(length);
	animation->set_step(1.0 / fps);
}

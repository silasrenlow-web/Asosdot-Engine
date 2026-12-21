/**************************************************************************/
/*  motion_timeline.cpp                                                   */
/**************************************************************************/
/*  Asosdot: the Motion tab's timeline.                                   */
/**************************************************************************/

#include "motion_timeline.h"

#include "motion_workspace.h"

#include "core/input/input.h"
#include "core/io/resource_loader.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/os/keyboard.h"
#include "editor/audio/audio_stream_preview.h"
#include "editor/editor_string_names.h"
#include "editor/themes/editor_scale.h"
#include "scene/gui/scroll_bar.h"
#include "servers/audio/audio_stream.h"

namespace {

constexpr double MIN_ITEM_LENGTH = 0.05;

bool is_event_track(const Ref<Animation> &p_animation, int p_track) {
	const Animation::TrackType type = p_animation->track_get_type(p_track);
	return type == Animation::TYPE_METHOD || type == Animation::TYPE_TRANSMIT;
}

} // namespace

// Layout.

float MotionTimeline::_name_width() const {
	return 200 * EDSCALE;
}

float MotionTimeline::_ruler_height() const {
	return 26 * EDSCALE;
}

float MotionTimeline::_row_height() const {
	return 24 * EDSCALE;
}

float MotionTimeline::_time_to_x(double p_time) const {
	return _name_width() + float((p_time - scroll_time) * px_per_sec);
}

double MotionTimeline::_x_to_time(float p_x) const {
	return scroll_time + (p_x - _name_width()) / px_per_sec;
}

Color MotionTimeline::_shot_color(const StringName &p_camera) const {
	const uint32_t hash = String(p_camera).hash();
	return Color::from_hsv((hash % 360) / 360.0, 0.45, 0.62);
}

String MotionTimeline::_track_label(const Ref<MotionAnimation> &p_motion, int p_track) const {
	const Ref<Animation> animation = p_motion->get_animation();
	const NodePath path = animation->track_get_path(p_track);
	const bool in_element = !String(p_motion->get_track_element(p_track)).is_empty();
	String base;
	for (int i = in_element ? 1 : 0; i < path.get_name_count(); i++) {
		base += (base.is_empty() ? "" : "/") + String(path.get_name(i));
	}
	String sub;
	for (int i = 0; i < path.get_subname_count(); i++) {
		sub += (sub.is_empty() ? "" : ":") + String(path.get_subname(i));
	}
	String kind;
	switch (animation->track_get_type(p_track)) {
		case Animation::TYPE_POSITION_3D:
			kind = TTR("position");
			break;
		case Animation::TYPE_ROTATION_3D:
			kind = TTR("rotation");
			break;
		case Animation::TYPE_SCALE_3D:
			kind = TTR("scale");
			break;
		case Animation::TYPE_BLEND_SHAPE:
			kind = TTR("blend");
			break;
		case Animation::TYPE_AUDIO:
			kind = TTR("audio");
			break;
		case Animation::TYPE_ANIMATION:
			kind = TTR("animation");
			break;
		default:
			break;
	}
	if (base.is_empty() && sub.is_empty()) {
		return kind.is_empty() ? String(path) : kind;
	}
	String label = base;
	if (!sub.is_empty()) {
		label += (label.is_empty() ? "" : ":") + sub;
	}
	if (!kind.is_empty()) {
		label += " " + kind;
	}
	return label;
}

void MotionTimeline::_pack_lanes(const Ref<MotionAnimation> &p_motion, MotionAnimation::ListType p_list, LocalVector<int> &r_lanes, int &r_count) const {
	const int count = p_motion->get_item_count(p_list);
	r_lanes.resize(count);
	LocalVector<int> order;
	for (int i = 0; i < count; i++) {
		order.push_back(i);
	}
	// Lists are kept sorted by start, except while a file is read: sort a copy of the order.
	LocalVector<double> starts;
	for (int i : order) {
		starts.push_back(p_motion->get_item_field(p_list, i, "start"));
	}
	for (uint32_t a = 1; a < order.size(); a++) {
		for (uint32_t b = a; b > 0 && starts[b] < starts[b - 1]; b--) {
			SWAP(starts[b], starts[b - 1]);
			SWAP(order[b], order[b - 1]);
		}
	}
	LocalVector<double> lane_ends;
	for (int i : order) {
		const double start = p_motion->get_item_field(p_list, i, "start");
		const double end = p_list == MotionAnimation::LIST_SOUNDS ? p_motion->get_sound_end(i) : start + double(p_motion->get_item_field(p_list, i, "duration"));
		int lane = -1;
		for (uint32_t l = 0; l < lane_ends.size(); l++) {
			if (lane_ends[l] <= start + CMP_EPSILON) {
				lane = l;
				break;
			}
		}
		if (lane < 0) {
			lane = lane_ends.size();
			lane_ends.push_back(end);
		} else {
			lane_ends[lane] = end;
		}
		r_lanes[i] = lane;
	}
	r_count = MAX(1, int(lane_ends.size()));
}

void MotionTimeline::_build_rows() {
	rows.clear();
	content_height = 0.0;
	filter_version++;
	const Ref<MotionAnimation> motion = workspace ? workspace->get_motion() : Ref<MotionAnimation>();
	if (motion.is_null() || ruler_only) {
		return;
	}
	const float rh = _row_height();
	float y = 0.0;
	auto add = [&](RowKind p_kind, const String &p_label, float p_height, int p_index = -1, const StringName &p_element = StringName(), int p_lanes = 1) {
		Row row;
		row.kind = p_kind;
		row.label = p_label;
		row.y = y;
		row.height = p_height;
		row.index = p_index;
		row.element = p_element;
		row.lanes = p_lanes;
		rows.push_back(row);
		y += p_height;
	};

	add(ROW_SHOTS, TTR("Shots"), rh * 1.25);
	int sound_count = 1;
	_pack_lanes(motion, MotionAnimation::LIST_SOUNDS, sound_lanes, sound_count);
	add(ROW_SOUNDS, TTR("Sounds"), rh * sound_count, -1, StringName(), sound_count);
	int subtitle_count = 1;
	_pack_lanes(motion, MotionAnimation::LIST_SUBTITLES, subtitle_lanes, subtitle_count);
	add(ROW_SUBTITLES, TTR("Subtitles"), rh * subtitle_count, -1, StringName(), subtitle_count);
	add(ROW_EVENTS, TTR("Events"), rh);
	for (int i = 0; i < motion->get_item_count(MotionAnimation::LIST_SWITCHES); i++) {
		const StringName element = motion->get_item_field(MotionAnimation::LIST_SWITCHES, i, "element");
		add(ROW_SWITCH, vformat(TTR("%s on/off"), element), rh, i, element);
	}

	const Ref<Animation> animation = motion->get_animation();
	const int track_count = animation.is_valid() ? animation->get_track_count() : 0;
	for (int e = 0; e < motion->get_item_count(MotionAnimation::LIST_ELEMENTS); e++) {
		const StringName name = motion->get_item_field(MotionAnimation::LIST_ELEMENTS, e, "name");
		if (!show_all && !workspace->is_element_shown(name)) {
			continue;
		}
		add(ROW_ELEMENT, name, rh, e, name);
		for (int t = 0; t < track_count; t++) {
			if (!is_event_track(animation, t) && motion->get_track_element(t) == name && (show_all || workspace->is_track_shown(t))) {
				add(ROW_TRACK, _track_label(motion, t), rh, t, name);
			}
		}
	}
	if (show_all) {
		// Tracks with paths from the level itself, not through an element.
		bool header = false;
		for (int t = 0; t < track_count; t++) {
			if (is_event_track(animation, t) || !String(motion->get_track_element(t)).is_empty()) {
				continue;
			}
			if (!header) {
				add(ROW_ELEMENT, TTR("Level"), rh, -1, StringName());
				header = true;
			}
			add(ROW_TRACK, _track_label(motion, t), rh, t, StringName());
		}
	}
	content_height = y;
}

void MotionTimeline::_update_scrollbars() {
	const Ref<MotionAnimation> motion = workspace ? workspace->get_motion() : Ref<MotionAnimation>();
	updating_scroll = true;
	const double visible = MAX(0.01, (get_size().width - _name_width()) / px_per_sec);
	const double length = motion.is_valid() ? motion->get_length() : 1.0;
	h_scroll->set_max(MAX(length + visible * 0.25, visible));
	h_scroll->set_page(visible);
	scroll_time = CLAMP(scroll_time, 0.0, MAX(0.0, h_scroll->get_max() - visible));
	h_scroll->set_value(scroll_time);
	const float visible_height = MAX(1.0f, get_size().height - _ruler_height() - h_scroll->get_minimum_size().height);
	v_scroll->set_max(content_height);
	v_scroll->set_page(visible_height);
	v_scroll->set_visible(content_height > visible_height);
	scroll_y = CLAMP(scroll_y, 0.0f, MAX(0.0f, content_height - visible_height));
	v_scroll->set_value(scroll_y);
	updating_scroll = false;
}

void MotionTimeline::_scrolled(double p_value) {
	if (updating_scroll) {
		return;
	}
	scroll_time = h_scroll->get_value();
	scroll_y = v_scroll->get_value();
	queue_redraw();
}

// Picking.

MotionTimeline::Pick MotionTimeline::_pick(const Point2 &p_pos) const {
	Pick pick;
	const Ref<MotionAnimation> motion = workspace ? workspace->get_motion() : Ref<MotionAnimation>();
	if (motion.is_null()) {
		return pick;
	}
	const float name_width = _name_width();
	const float ruler = _ruler_height();
	if (p_pos.y < ruler) {
		if (p_pos.x >= name_width) {
			pick.kind = PICK_RULER;
			pick.time = _x_to_time(p_pos.x);
			// The time selection's handles, at the ruler's foot; the hold's win a tie.
			const MotionTimeSelection &selection = workspace->get_time_selection();
			if (selection.active && p_pos.y > ruler * 0.4) {
				float best = 6 * EDSCALE;
				static const int order[4] = { MotionTimeSelection::HOLD_IN, MotionTimeSelection::HOLD_OUT, MotionTimeSelection::RAMP_IN, MotionTimeSelection::RAMP_OUT };
				for (int handle : order) {
					const float distance = Math::abs(p_pos.x - _time_to_x(selection.times[handle]));
					if (distance < best - 0.5f) {
						best = distance;
						pick.kind = PICK_TIME_HANDLE;
						pick.index = handle;
					}
				}
			}
		}
		return pick;
	}
	const float content_y = p_pos.y - ruler + scroll_y;
	int row_index = -1;
	for (uint32_t i = 0; i < rows.size(); i++) {
		if (content_y >= rows[i].y && content_y < rows[i].y + rows[i].height) {
			row_index = i;
			break;
		}
	}
	if (row_index < 0) {
		return pick;
	}
	const Row &row = rows[row_index];
	pick.row = row_index;
	pick.time = _x_to_time(p_pos.x);
	const float rh = _row_height();

	if (p_pos.x < name_width) {
		// The "+" at the right of a lane's name.
		const bool has_add = row.kind != ROW_TRACK && !(row.kind == ROW_ELEMENT && row.index < 0);
		if (has_add && p_pos.x > name_width - rh && content_y < row.y + rh) {
			pick.kind = PICK_ADD;
		} else {
			pick.kind = PICK_ROW;
		}
		return pick;
	}

	const float key_reach = 6 * EDSCALE;
	const float edge_reach = 5 * EDSCALE;
	const Ref<Animation> animation = motion->get_animation();
	auto near_key = [&](double p_time) {
		return Math::abs(_time_to_x(p_time) - p_pos.x) <= key_reach;
	};

	switch (row.kind) {
		case ROW_SHOTS: {
			for (int i = 0; i < motion->get_item_count(MotionAnimation::LIST_SHOTS); i++) {
				const double start = motion->get_item_field(MotionAnimation::LIST_SHOTS, i, "start");
				const double end = motion->get_shot_end(i);
				if (pick.time >= start && pick.time < end) {
					pick.kind = PICK_SHOT;
					pick.index = i;
				}
			}
		} break;
		case ROW_SOUNDS:
		case ROW_SUBTITLES: {
			const MotionAnimation::ListType list = row.kind == ROW_SOUNDS ? MotionAnimation::LIST_SOUNDS : MotionAnimation::LIST_SUBTITLES;
			const LocalVector<int> &lanes = row.kind == ROW_SOUNDS ? sound_lanes : subtitle_lanes;
			const int lane = int((content_y - row.y) / rh);
			for (int i = 0; i < motion->get_item_count(list); i++) {
				if (i >= int(lanes.size()) || lanes[i] != lane) {
					continue;
				}
				const double start = motion->get_item_field(list, i, "start");
				const double end = list == MotionAnimation::LIST_SOUNDS ? motion->get_sound_end(i) : start + double(motion->get_item_field(list, i, "duration"));
				const float x_end = _time_to_x(end);
				if (Math::abs(p_pos.x - x_end) <= edge_reach) {
					pick.kind = list == MotionAnimation::LIST_SOUNDS ? PICK_SOUND_END : PICK_SUBTITLE_END;
					pick.index = i;
					break;
				}
				if (pick.time >= start && pick.time < end) {
					pick.kind = list == MotionAnimation::LIST_SOUNDS ? PICK_SOUND : PICK_SUBTITLE;
					pick.index = i;
					break;
				}
			}
		} break;
		case ROW_EVENTS: {
			if (animation.is_null()) {
				break;
			}
			double best = 1e20;
			for (int t = 0; t < animation->get_track_count(); t++) {
				if (!is_event_track(animation, t)) {
					continue;
				}
				for (int k = 0; k < animation->track_get_key_count(t); k++) {
					const double at = animation->track_get_key_time(t, k);
					const double distance = Math::abs(_time_to_x(at) - p_pos.x);
					if (near_key(at) && distance < best) {
						best = distance;
						pick.kind = PICK_KEY;
						pick.index = t;
						pick.time = at;
					}
				}
			}
		} break;
		case ROW_SWITCH: {
			const PackedFloat64Array times = motion->get_item_field(MotionAnimation::LIST_SWITCHES, row.index, "times");
			for (int k = 0; k < times.size(); k++) {
				if (near_key(times[k])) {
					pick.kind = PICK_SWITCH_KEY;
					pick.index = row.index;
					pick.time = times[k];
				}
			}
		} break;
		case ROW_ELEMENT: {
			if (animation.is_null()) {
				break;
			}
			for (int t = 0; t < animation->get_track_count(); t++) {
				if (is_event_track(animation, t) || motion->get_track_element(t) != row.element) {
					continue;
				}
				for (int k = 0; k < animation->track_get_key_count(t); k++) {
					const double at = animation->track_get_key_time(t, k);
					if (near_key(at)) {
						pick.kind = PICK_SUMMARY_KEY;
						pick.index = row.index;
						pick.time = at;
						return pick;
					}
				}
			}
		} break;
		case ROW_TRACK: {
			if (animation.is_null() || row.index >= animation->get_track_count()) {
				break;
			}
			for (int k = 0; k < animation->track_get_key_count(row.index); k++) {
				const double at = animation->track_get_key_time(row.index, k);
				if (near_key(at)) {
					pick.kind = PICK_KEY;
					pick.index = row.index;
					pick.time = at;
				}
			}
		} break;
	}
	return pick;
}

bool MotionTimeline::_is_key_selected(int p_track, double p_time) const {
	for (const KeyRef &key : selected_keys) {
		if (key.track == p_track && Math::abs(key.time - p_time) < 0.0005) {
			return true;
		}
	}
	return false;
}

void MotionTimeline::_select_keys_of_element(const StringName &p_element, double p_time, bool p_add) {
	const Ref<MotionAnimation> motion = workspace->get_motion();
	const Ref<Animation> animation = motion->get_animation();
	if (!p_add) {
		clear_selection();
	}
	for (int t = 0; t < animation->get_track_count(); t++) {
		if (is_event_track(animation, t) || motion->get_track_element(t) != p_element) {
			continue;
		}
		const int key = animation->track_find_key(t, p_time, Animation::FIND_MODE_APPROX);
		if (key >= 0 && !_is_key_selected(t, p_time)) {
			selected_keys.push_back({ t, animation->track_get_key_time(t, key) });
		}
	}
}

void MotionTimeline::_inspect_selection() {
	if (!workspace) {
		return;
	}
	if (selected_item >= 0) {
		workspace->inspect_item(selected_list, selected_item);
	} else if (selected_keys.size() == 1) {
		workspace->inspect_key(selected_keys[0].track, selected_keys[0].time);
	} else if (selected_switch_time >= 0.0) {
		workspace->inspect_switch_key(selected_switch, selected_switch_time);
	} else if (selected_keys.is_empty()) {
		workspace->inspect_none();
	}
}

// Selection.

void MotionTimeline::clear_selection() {
	selected_list = MotionAnimation::LIST_MAX;
	selected_item = -1;
	selected_keys.clear();
	selected_switch = StringName();
	selected_switch_time = -1.0;
	queue_redraw();
}

void MotionTimeline::select_item(MotionAnimation::ListType p_list, int p_index) {
	clear_selection();
	selected_list = p_list;
	selected_item = p_index;
	queue_redraw();
}

void MotionTimeline::select_key(int p_track, double p_time) {
	clear_selection();
	selected_keys.push_back({ p_track, p_time });
	queue_redraw();
}

bool MotionTimeline::has_selection() const {
	return selected_item >= 0 || !selected_keys.is_empty() || selected_switch_time >= 0.0;
}

void MotionTimeline::delete_selection() {
	const Ref<MotionAnimation> motion = workspace ? workspace->get_motion() : Ref<MotionAnimation>();
	if (motion.is_null() || !has_selection()) {
		return;
	}
	workspace->begin_edit();
	String action;
	if (selected_item >= 0 && selected_list != MotionAnimation::LIST_ELEMENTS && selected_item < motion->get_item_count(selected_list)) {
		motion->remove_item(selected_list, selected_item);
		static const char *names[MotionAnimation::LIST_MAX] = { TTRC("Remove Element"), TTRC("Remove Shot"), TTRC("Remove Sound Clip"), TTRC("Remove Subtitle"), TTRC("Remove On/Off Lane") };
		action = TTRGET(names[selected_list]);
	}
	if (!selected_keys.is_empty()) {
		const Ref<Animation> animation = motion->get_animation();
		// Highest track first, so removing an emptied track doesn't shift the others.
		LocalVector<KeyRef> keys(selected_keys);
		struct ByTrack {
			bool operator()(const KeyRef &a, const KeyRef &b) const { return a.track > b.track; }
		};
		keys.sort_custom<ByTrack>();
		for (const KeyRef &key : keys) {
			if (key.track >= animation->get_track_count()) {
				continue;
			}
			const int index = animation->track_find_key(key.track, key.time, Animation::FIND_MODE_APPROX);
			if (index >= 0) {
				animation->track_remove_key(key.track, index);
			}
		}
		for (const KeyRef &key : keys) {
			if (key.track < animation->get_track_count() && animation->track_get_key_count(key.track) == 0) {
				const String path = String(animation->track_get_path(key.track));
				animation->remove_track(key.track);
				PackedStringArray skip = motion->get_fire_on_skip();
				if (skip.has(path) && animation->find_track(NodePath(path), Animation::TYPE_METHOD) < 0 && animation->find_track(NodePath(path), Animation::TYPE_TRANSMIT) < 0) {
					skip.erase(path);
					motion->set_fire_on_skip(skip);
				}
			}
		}
		action = TTR("Delete Keys");
	}
	if (selected_switch_time >= 0.0) {
		motion->remove_switch_key(selected_switch, selected_switch_time);
		const int lane = motion->find_switch(selected_switch);
		if (lane >= 0 && PackedFloat64Array(motion->get_item_field(MotionAnimation::LIST_SWITCHES, lane, "times")).is_empty()) {
			motion->remove_item(MotionAnimation::LIST_SWITCHES, lane);
		}
		action = TTR("Delete On/Off Key");
	}
	clear_selection();
	workspace->commit_edit(action);
	workspace->inspect_none();
}

// Dragging.

void MotionTimeline::_apply_key_drag(double p_delta) {
	const Ref<MotionAnimation> motion = workspace->get_motion();
	const Ref<MotionAnimation> before = workspace->get_edit_before();
	if (motion.is_null() || before.is_null()) {
		return;
	}
	const Ref<Animation> animation = motion->get_animation();
	const Ref<Animation> original = before->get_animation();
	const double length = motion->get_length();
	HashSet<int> tracks;
	for (const KeyRef &key : drag_keys) {
		tracks.insert(key.track);
	}
	for (int track : tracks) {
		if (track >= animation->get_track_count() || track >= original->get_track_count()) {
			continue;
		}
		while (animation->track_get_key_count(track) > 0) {
			animation->track_remove_key(track, 0);
		}
		// Keys that stay first, then the moved ones over them.
		for (int pass = 0; pass < 2; pass++) {
			for (int k = 0; k < original->track_get_key_count(track); k++) {
				const double at = original->track_get_key_time(track, k);
				bool moved = false;
				for (const KeyRef &key : drag_keys) {
					if (key.track == track && Math::abs(key.time - at) < 0.0005) {
						moved = true;
						break;
					}
				}
				if (moved != (pass == 1)) {
					continue;
				}
				const double time = moved ? CLAMP(at + p_delta, 0.0, length) : at;
				animation->track_insert_key(track, time, original->track_get_key_value(track, k), original->track_get_key_transition(track, k));
			}
		}
	}
	selected_keys.clear();
	for (const KeyRef &key : drag_keys) {
		selected_keys.push_back({ key.track, CLAMP(key.time + p_delta, 0.0, length) });
	}
}

void MotionTimeline::_apply_item_drag(double p_delta) {
	const Ref<MotionAnimation> motion = workspace->get_motion();
	if (motion.is_null() || selected_item < 0 || selected_item >= motion->get_item_count(selected_list)) {
		return;
	}
	const double length = motion->get_length();
	if (drag == DRAG_ITEM) {
		const double start = CLAMP(drag_orig_a + p_delta, 0.0, MAX(0.0, length - MIN_ITEM_LENGTH));
		motion->set_item_field(selected_list, selected_item, "start", start);
		if (selected_list == MotionAnimation::LIST_SHOTS || selected_list == MotionAnimation::LIST_SUBTITLES) {
			// Kept in time order: follow it to where it landed.
			for (int i = 0; i < motion->get_item_count(selected_list); i++) {
				if (double(motion->get_item_field(selected_list, i, "start")) == start) {
					selected_item = i;
				}
			}
		}
	} else if (drag == DRAG_ITEM_END) {
		const double start = motion->get_item_field(selected_list, selected_item, "start");
		double duration = MAX(MIN_ITEM_LENGTH, drag_orig_b + p_delta);
		if (selected_list == MotionAnimation::LIST_SOUNDS) {
			// The duration is in stream time at the clip's pitch.
			const double pitch = MAX(0.01, double(motion->get_item_field(selected_list, selected_item, "pitch_scale")));
			duration = MAX(MIN_ITEM_LENGTH, (drag_orig_b + p_delta) * pitch);
		}
		(void)start;
		motion->set_item_field(selected_list, selected_item, "duration", duration);
	}
}

void MotionTimeline::_apply_switch_drag(double p_delta) {
	const Ref<MotionAnimation> motion = workspace->get_motion();
	const Ref<MotionAnimation> before = workspace->get_edit_before();
	const int lane = motion->find_switch(selected_switch);
	const int before_lane = before.is_valid() ? before->find_switch(selected_switch) : -1;
	if (lane < 0 || before_lane < 0) {
		return;
	}
	motion->set_item_field(MotionAnimation::LIST_SWITCHES, lane, "times", before->get_item_field(MotionAnimation::LIST_SWITCHES, before_lane, "times"));
	motion->set_item_field(MotionAnimation::LIST_SWITCHES, lane, "states", before->get_item_field(MotionAnimation::LIST_SWITCHES, before_lane, "states"));
	const int state = motion->get_switch_state(lane, drag_orig_a);
	const MotionAnimation::SwitchMode mode = MotionAnimation::SwitchMode(int(motion->get_item_field(MotionAnimation::LIST_SWITCHES, lane, "mode")));
	motion->remove_switch_key(selected_switch, drag_orig_a);
	const double time = CLAMP(drag_orig_a + p_delta, 0.0, motion->get_length());
	motion->set_switch_key(selected_switch, time, state == 1, mode);
	selected_switch_time = time;
}

void MotionTimeline::_select_box() {
	selected_list = MotionAnimation::LIST_MAX;
	selected_item = -1;
	selected_switch = StringName();
	selected_switch_time = -1.0;
	selected_keys.clear();
	if (box_add) {
		selected_keys = box_before;
	}
	const Ref<MotionAnimation> motion = workspace->get_motion();
	const Ref<Animation> animation = motion.is_valid() ? motion->get_animation() : Ref<Animation>();
	if (animation.is_null()) {
		return;
	}
	const Rect2 box = Rect2(box_from, Vector2()).expand(box_to);
	const float ruler = _ruler_height();
	const float name_width = _name_width();
	const float key_reach = 4 * EDSCALE;
	auto take = [&](int p_track) {
		for (int k = 0; k < animation->track_get_key_count(p_track); k++) {
			const double time = animation->track_get_key_time(p_track, k);
			const float x = _time_to_x(time);
			if (x >= name_width && x + key_reach >= box.position.x && x - key_reach <= box.get_end().x && !_is_key_selected(p_track, time)) {
				selected_keys.push_back({ p_track, time });
			}
		}
	};
	for (const Row &row : rows) {
		const float top = ruler + row.y - scroll_y;
		if (top + row.height < box.position.y || top > box.get_end().y || top + row.height <= ruler) {
			continue;
		}
		switch (row.kind) {
			case ROW_TRACK:
				if (row.index >= 0 && row.index < animation->get_track_count()) {
					take(row.index);
				}
				break;
			case ROW_ELEMENT:
				// The element's summary keys: every key of its tracks at those times.
				for (int t = 0; t < animation->get_track_count(); t++) {
					if (!is_event_track(animation, t) && motion->get_track_element(t) == row.element) {
						take(t);
					}
				}
				break;
			case ROW_EVENTS:
				for (int t = 0; t < animation->get_track_count(); t++) {
					if (is_event_track(animation, t)) {
						take(t);
					}
				}
				break;
			default:
				break;
		}
	}
}

void MotionTimeline::select_keys_in_box(const Rect2 &p_box, bool p_add) {
	if (!workspace || workspace->get_motion().is_null()) {
		return;
	}
	box_from = p_box.position;
	box_to = p_box.get_end();
	box_add = p_add;
	box_before = selected_keys;
	_select_box();
	_inspect_selection();
	queue_redraw();
}

void MotionTimeline::_finish_drag(bool p_commit) {
	const DragMode was = drag;
	drag = DRAG_NONE;
	if (was == DRAG_BOX) {
		if (!drag_moved && !box_add) {
			// A click on empty space selects nothing.
			clear_selection();
		}
		box_before.clear();
		_inspect_selection();
	}
	if (was == DRAG_TIME_NEW && !drag_moved) {
		// Shift+click on the ruler: no time selection.
		workspace->clear_time_selection();
	}
	if (was == DRAG_KEYS || was == DRAG_ITEM || was == DRAG_ITEM_END || was == DRAG_SWITCH_KEY) {
		if (p_commit) {
			static const char *names[] = { "", "", TTRC("Move Clip"), TTRC("Change Clip Length"), TTRC("Move Keys"), TTRC("Move On/Off Key") };
			workspace->commit_edit(TTRGET(names[was]));
		} else {
			workspace->cancel_edit();
		}
		_inspect_selection();
	}
	queue_redraw();
}

// Input.

void MotionTimeline::gui_input(const Ref<InputEvent> &p_event) {
	if (!workspace || workspace->get_motion().is_null()) {
		return;
	}
	const Ref<MotionAnimation> motion = workspace->get_motion();

	const Ref<InputEventMouseButton> mb = p_event;
	if (mb.is_valid()) {
		if (mb->is_pressed() && (mb->get_button_index() == MouseButton::WHEEL_UP || mb->get_button_index() == MouseButton::WHEEL_DOWN)) {
			const float direction = mb->get_button_index() == MouseButton::WHEEL_UP ? -1.0 : 1.0;
			const bool falloff = mb->is_shift_pressed() && workspace->get_time_selection().active;
			if (mb->is_command_or_control_pressed() && !falloff) {
				// Zoom about the mouse.
				const double at = _x_to_time(mb->get_position().x);
				px_per_sec = CLAMP(px_per_sec * (direction < 0 ? 1.2 : 1.0 / 1.2), 5.0, 4000.0);
				scroll_time = MAX(0.0, at - (mb->get_position().x - _name_width()) / px_per_sec);
			} else if (falloff) {
				// The falloff, as in SFM: wheel up widens the ramps, down narrows them, by about
				// 8 pixels a notch (a frame at least). With Ctrl, only the ramp on the mouse's side.
				const MotionTimeSelection &selection = workspace->get_time_selection();
				int side = -1;
				if (mb->is_command_or_control_pressed()) {
					const double middle = (selection.times[MotionTimeSelection::HOLD_IN] + selection.times[MotionTimeSelection::HOLD_OUT]) * 0.5;
					side = _x_to_time(mb->get_position().x) < middle ? 0 : 1;
				}
				workspace->change_time_selection_falloff(-direction * 8.0 * EDSCALE / px_per_sec, side);
			} else if (mb->is_shift_pressed()) {
				scroll_time = MAX(0.0, scroll_time + direction * 60.0 / px_per_sec);
			} else {
				scroll_y = MAX(0.0f, scroll_y + direction * _row_height() * 2);
			}
			_update_scrollbars();
			queue_redraw();
			accept_event();
			return;
		}
		if (mb->get_button_index() == MouseButton::MIDDLE) {
			if (mb->is_pressed()) {
				drag = DRAG_PAN;
				drag_from_x = mb->get_position().x;
				drag_orig_a = scroll_time;
			} else if (drag == DRAG_PAN) {
				drag = DRAG_NONE;
			}
			accept_event();
			return;
		}
		if (mb->get_button_index() != MouseButton::LEFT) {
			return;
		}
		if (!mb->is_pressed()) {
			if (drag != DRAG_NONE) {
				_finish_drag(drag_moved);
			}
			accept_event();
			return;
		}
		grab_focus();
		const Pick pick = _pick(mb->get_position());
		press_pick = pick;
		drag_from_x = mb->get_position().x;
		drag_moved = false;
		drag_delta = 0.0;
		const bool add = mb->is_shift_pressed() || mb->is_command_or_control_pressed();
		switch (pick.kind) {
			case PICK_NONE: {
				// Empty space: a box selects the keys in it.
				if (mb->get_position().x >= _name_width() && mb->get_position().y >= _ruler_height()) {
					drag = DRAG_BOX;
					box_from = mb->get_position();
					box_to = box_from;
					box_add = add;
					box_before = selected_keys;
				}
			} break;
			case PICK_RULER: {
				if (mb->is_shift_pressed()) {
					// Shift+drag: a new time selection (a hold without ramps; drag its handles for them).
					drag = DRAG_TIME_NEW;
					drag_orig_a = CLAMP(workspace->snap_time(pick.time), 0.0, motion->get_length());
					break;
				}
				drag = DRAG_PLAYHEAD;
				workspace->set_playhead(workspace->snap_time(pick.time));
			} break;
			case PICK_TIME_HANDLE: {
				drag = DRAG_TIME_HANDLE;
			} break;
			case PICK_ADD: {
				const Row &row = rows[pick.row];
				switch (row.kind) {
					case ROW_SHOTS:
						workspace->add_shot_at_playhead();
						break;
					case ROW_SOUNDS:
						workspace->open_sound_dialog(workspace->get_playhead());
						break;
					case ROW_SUBTITLES:
						workspace->add_subtitle_at_playhead();
						break;
					case ROW_EVENTS:
						workspace->popup_event_menu(get_screen_position() + mb->get_position());
						break;
					case ROW_ELEMENT:
						workspace->key_element(row.element);
						break;
					default:
						break;
				}
				if (row.kind == ROW_SWITCH) {
					const int lane = row.index;
					const StringName element = row.element;
					const double time = workspace->snap_time(workspace->get_playhead());
					const int state = motion->get_switch_state(lane, time);
					const MotionAnimation::SwitchMode mode = MotionAnimation::SwitchMode(int(motion->get_item_field(MotionAnimation::LIST_SWITCHES, lane, "mode")));
					workspace->begin_edit();
					// An element starts on: its first key switches it off.
					motion->set_switch_key(element, time, state == 0, mode);
					workspace->commit_edit(state == 0 ? TTR("Key On") : TTR("Key Off"));
					clear_selection();
					selected_switch = element;
					selected_switch_time = time;
					_inspect_selection();
				}
			} break;
			case PICK_ROW: {
				const Row &row = rows[pick.row];
				clear_selection();
				if (row.kind == ROW_ELEMENT && row.index >= 0) {
					workspace->inspect_item(MotionAnimation::LIST_ELEMENTS, row.index);
				} else if (row.kind == ROW_SWITCH) {
					workspace->inspect_item(MotionAnimation::LIST_SWITCHES, row.index);
				} else if (row.kind == ROW_TRACK) {
					// Every key of the track.
					const Ref<Animation> animation = motion->get_animation();
					for (int k = 0; k < animation->track_get_key_count(row.index); k++) {
						selected_keys.push_back({ row.index, animation->track_get_key_time(row.index, k) });
					}
					_inspect_selection();
				} else {
					workspace->inspect_none();
				}
			} break;
			case PICK_SHOT:
			case PICK_SOUND:
			case PICK_SUBTITLE:
			case PICK_SOUND_END:
			case PICK_SUBTITLE_END: {
				const MotionAnimation::ListType list = pick.kind == PICK_SHOT ? MotionAnimation::LIST_SHOTS : (pick.kind == PICK_SOUND || pick.kind == PICK_SOUND_END) ? MotionAnimation::LIST_SOUNDS
																																									   : MotionAnimation::LIST_SUBTITLES;
				select_item(list, pick.index);
				workspace->begin_edit();
				drag_orig_a = motion->get_item_field(list, pick.index, "start");
				if (pick.kind == PICK_SOUND_END) {
					const double pitch = MAX(0.01, double(motion->get_item_field(list, pick.index, "pitch_scale")));
					drag_orig_b = (motion->get_sound_end(pick.index) - drag_orig_a);
					(void)pitch;
					drag = DRAG_ITEM_END;
				} else if (pick.kind == PICK_SUBTITLE_END) {
					drag_orig_b = motion->get_item_field(list, pick.index, "duration");
					drag = DRAG_ITEM_END;
				} else {
					drag = DRAG_ITEM;
				}
				_inspect_selection();
			} break;
			case PICK_KEY:
			case PICK_SUMMARY_KEY: {
				if (pick.kind == PICK_SUMMARY_KEY) {
					_select_keys_of_element(rows[pick.row].element, pick.time, add);
				} else if (add) {
					if (_is_key_selected(pick.index, pick.time)) {
						for (uint32_t i = 0; i < selected_keys.size(); i++) {
							if (selected_keys[i].track == pick.index && Math::abs(selected_keys[i].time - pick.time) < 0.0005) {
								selected_keys.remove_at(i);
								break;
							}
						}
						queue_redraw();
						_inspect_selection();
						break;
					}
					selected_item = -1;
					selected_switch_time = -1.0;
					selected_keys.push_back({ pick.index, pick.time });
				} else if (!_is_key_selected(pick.index, pick.time)) {
					select_key(pick.index, pick.time);
				}
				drag_keys = selected_keys;
				workspace->begin_edit();
				drag = DRAG_KEYS;
				_inspect_selection();
			} break;
			case PICK_SWITCH_KEY: {
				clear_selection();
				selected_switch = rows[pick.row].element;
				selected_switch_time = pick.time;
				drag_orig_a = pick.time;
				workspace->begin_edit();
				drag = DRAG_SWITCH_KEY;
				_inspect_selection();
			} break;
		}
		queue_redraw();
		accept_event();
		return;
	}

	const Ref<InputEventMouseMotion> mm = p_event;
	if (mm.is_valid() && drag != DRAG_NONE) {
		if (drag == DRAG_PAN) {
			scroll_time = MAX(0.0, drag_orig_a - (mm->get_position().x - drag_from_x) / px_per_sec);
			_update_scrollbars();
			queue_redraw();
			return;
		}
		if (drag == DRAG_PLAYHEAD) {
			workspace->set_playhead(workspace->snap_time(_x_to_time(mm->get_position().x)));
			return;
		}
		if (drag == DRAG_BOX) {
			box_to = mm->get_position();
			if (!drag_moved && box_from.distance_to(box_to) < 3 * EDSCALE) {
				return;
			}
			drag_moved = true;
			_select_box();
			queue_redraw();
			return;
		}
		if (drag == DRAG_TIME_NEW || drag == DRAG_TIME_HANDLE) {
			const double time = CLAMP(workspace->snap_time(_x_to_time(mm->get_position().x)), 0.0, motion->get_length());
			MotionTimeSelection selection = workspace->get_time_selection();
			if (drag == DRAG_TIME_NEW) {
				if (!drag_moved && Math::abs(mm->get_position().x - drag_from_x) < 3 * EDSCALE) {
					return;
				}
				selection.set(MIN(drag_orig_a, time), MIN(drag_orig_a, time), MAX(drag_orig_a, time), MAX(drag_orig_a, time));
			} else {
				selection.move_handle(press_pick.index, time);
			}
			drag_moved = true;
			workspace->set_time_selection_value(selection);
			return;
		}
		const double fps = MAX(1.0, motion->get_fps());
		const double delta = Math::round((mm->get_position().x - drag_from_x) / px_per_sec * fps) / fps;
		if (delta == drag_delta) {
			return;
		}
		drag_delta = delta;
		drag_moved = true;
		if (drag == DRAG_KEYS) {
			_apply_key_drag(delta);
		} else if (drag == DRAG_ITEM || drag == DRAG_ITEM_END) {
			_apply_item_drag(delta);
		} else if (drag == DRAG_SWITCH_KEY) {
			_apply_switch_drag(delta);
		}
		workspace->preview_changed();
		update_rows();
		return;
	}

	const Ref<InputEventKey> k = p_event;
	if (k.is_valid() && k->is_pressed() && !k->is_echo()) {
		if (k->get_keycode() == Key::KEY_DELETE || k->get_keycode() == Key::BACKSPACE) {
			delete_selection();
			accept_event();
		} else if (k->get_keycode() == Key::ESCAPE && drag == DRAG_BOX) {
			// The selection from before the box.
			selected_keys = box_before;
			drag_moved = true;
			_finish_drag(false);
			accept_event();
		} else if (k->get_keycode() == Key::ESCAPE && drag != DRAG_NONE) {
			// Back to where the drag started.
			if (drag == DRAG_KEYS || drag == DRAG_ITEM || drag == DRAG_ITEM_END || drag == DRAG_SWITCH_KEY) {
				Ref<MotionAnimation> before = workspace->get_edit_before();
				drag_moved = false;
				_finish_drag(false);
				if (before.is_valid()) {
					workspace->begin_edit();
					workspace->cancel_edit();
				}
			}
			accept_event();
		}
	}
}

String MotionTimeline::get_tooltip(const Point2 &p_pos) const {
	const Ref<MotionAnimation> motion = workspace ? workspace->get_motion() : Ref<MotionAnimation>();
	if (motion.is_null()) {
		return Control::get_tooltip(p_pos);
	}
	const Pick pick = _pick(p_pos);
	switch (pick.kind) {
		case PICK_TIME_HANDLE:
			return pick.index == MotionTimeSelection::HOLD_IN || pick.index == MotionTimeSelection::HOLD_OUT ? TTR("Where the hold starts or ends: an edit counts fully inside it. Its ramp moves along.") : TTR("Where the ramp ends: an edit fades out to nothing here.");
		case PICK_RULER:
			return TTR("Click or drag to move the playhead.\nShift+drag: a time selection, so a key changes the motion around it with a falloff. Shift+click clears it.\nShift+wheel widens or narrows its falloff (Ctrl+Shift+wheel: the side under the mouse).");
		case PICK_NONE:
			if (pick.row >= 0 && p_pos.x >= _name_width()) {
				return TTR("Drag a box to select the keys in it (Shift or Ctrl adds them). A click here selects nothing.");
			}
			break;
		case PICK_ADD: {
			switch (rows[pick.row].kind) {
				case ROW_SHOTS:
					return TTR("Cut to the selected camera element at the playhead.");
				case ROW_SOUNDS:
					return TTR("Add a sound clip at the playhead. Sounds of the selected element ride on it in 3D.\nYou can also drop sound files here.");
				case ROW_SUBTITLES:
					return TTR("Add a subtitle line at the playhead.");
				case ROW_EVENTS:
					return TTR("Add a method call or a transmission at the playhead.");
				case ROW_SWITCH:
					return TTR("Key on or off at the playhead.");
				case ROW_ELEMENT:
					return TTR("Key the element's position and rotation at the playhead.");
				default:
					return String();
			}
		}
		case PICK_SHOT: {
			const Dictionary shot = motion->get_item(MotionAnimation::LIST_SHOTS, pick.index);
			return vformat(TTR("Shot through %s, from %s s"), shot["camera"], String::num(double(shot["start"]), 2)) + (double(shot["blend"]) > 0.0 ? vformat(TTR(", gliding in over %s s"), String::num(double(shot["blend"]), 2)) : String());
		}
		case PICK_SOUND: {
			const Dictionary sound = motion->get_item(MotionAnimation::LIST_SOUNDS, pick.index);
			const Ref<Resource> stream = sound["stream"];
			const String attach = String(StringName(sound["attach"]));
			return (stream.is_valid() ? stream->get_path().get_file() : TTR("No sound")) + (attach.is_empty() ? String() : "\n" + vformat(TTR("On %s"), attach));
		}
		case PICK_SOUND_END:
		case PICK_SUBTITLE_END:
			return TTR("Drag to change its length.");
		case PICK_SUBTITLE: {
			const Dictionary line = motion->get_item(MotionAnimation::LIST_SUBTITLES, pick.index);
			const String speaker = line["speaker"];
			return (speaker.is_empty() ? String() : speaker + ": ") + String(line["text"]);
		}
		case PICK_KEY: {
			const Ref<Animation> animation = motion->get_animation();
			const int key = animation->track_find_key(pick.index, pick.time, Animation::FIND_MODE_APPROX);
			if (key < 0) {
				return String();
			}
			String text = String(animation->track_get_path(pick.index)) + "\n" + String::num(pick.time, 3) + " s";
			if (animation->track_get_type(pick.index) == Animation::TYPE_METHOD) {
				text += "\n" + String(animation->method_track_get_name(pick.index, key)) + "()";
			} else if (animation->track_get_type(pick.index) == Animation::TYPE_TRANSMIT) {
				text += "\n" + vformat(TTR("Transmit on %s"), String(animation->transmit_track_get_channel(pick.index, key)));
			} else {
				text += "\n" + String(animation->track_get_key_value(pick.index, key)).left(80);
			}
			return text;
		}
		case PICK_SWITCH_KEY: {
			const int state = motion->get_switch_state(pick.index, pick.time);
			return vformat(state == 1 ? TTR("%s on from %s s") : TTR("%s off from %s s"), rows[pick.row].element, String::num(pick.time, 2));
		}
		case PICK_SUMMARY_KEY:
			return TTR("Keys of the element at this time. Drag to move them together.");
		default:
			break;
	}
	return Control::get_tooltip(p_pos);
}

Control::CursorShape MotionTimeline::get_cursor_shape(const Point2 &p_pos) const {
	if (drag == DRAG_ITEM_END) {
		return CURSOR_HSIZE;
	}
	const Pick pick = _pick(p_pos);
	if (pick.kind == PICK_SOUND_END || pick.kind == PICK_SUBTITLE_END || pick.kind == PICK_TIME_HANDLE || drag == DRAG_TIME_HANDLE) {
		return CURSOR_HSIZE;
	}
	return Control::get_cursor_shape(p_pos);
}

bool MotionTimeline::can_drop_data(const Point2 &p_point, const Variant &p_data) const {
	if (!workspace || workspace->get_motion().is_null()) {
		return false;
	}
	const Dictionary data = p_data;
	const String type = data.get("type", String());
	if (type == "nodes") {
		return true;
	}
	if (type == "files") {
		const PackedStringArray files = data["files"];
		for (const String &file : files) {
			if (ClassDB::is_parent_class(ResourceLoader::get_resource_type(file), "AudioStream")) {
				return true;
			}
		}
	}
	return false;
}

void MotionTimeline::drop_data(const Point2 &p_point, const Variant &p_data) {
	const Dictionary data = p_data;
	const String type = data.get("type", String());
	if (type == "nodes") {
		workspace->bind_nodes(data["nodes"]);
	} else if (type == "files") {
		Vector<String> sounds;
		for (const String &file : PackedStringArray(data["files"])) {
			if (ClassDB::is_parent_class(ResourceLoader::get_resource_type(file), "AudioStream")) {
				sounds.push_back(file);
			}
		}
		workspace->add_sounds(sounds, workspace->snap_time(MAX(0.0, _x_to_time(p_point.x))));
	}
}

// Drawing.

void MotionTimeline::_preview_updated(ObjectID p_id) {
	queue_redraw();
}

void MotionTimeline::_draw_waveform(const Ref<Resource> &p_stream, const Rect2 &p_rect, double p_clip_in, double p_pitch, const Color &p_color) {
	const Ref<AudioStream> stream = p_stream;
	if (stream.is_null() || !AudioStreamPreviewGenerator::get_singleton()) {
		return;
	}
	const Ref<AudioStreamPreview> preview = AudioStreamPreviewGenerator::get_singleton()->generate_preview(stream);
	if (preview.is_null() || preview->get_length() <= 0.0) {
		return;
	}
	const float mid = p_rect.position.y + p_rect.size.y * 0.5;
	const float half = p_rect.size.y * 0.42;
	const int from = MAX(0, int(p_rect.position.x));
	const int to = MIN(int(get_size().width), int(p_rect.position.x + p_rect.size.x));
	Vector<Vector2> lines;
	for (int x = from; x < to; x++) {
		const double t0 = p_clip_in + (x - p_rect.position.x) / px_per_sec * p_pitch;
		const double t1 = t0 + p_pitch / px_per_sec;
		if (t0 >= preview->get_length()) {
			break;
		}
		const float high = preview->get_max(t0, t1);
		const float low = preview->get_min(t0, t1);
		lines.push_back(Vector2(x + 0.5, mid - high * half));
		lines.push_back(Vector2(x + 0.5, mid - low * half + 1));
	}
	if (!lines.is_empty()) {
		draw_multiline(lines, p_color);
	}
}

void MotionTimeline::_draw_timeline() {
	const Ref<Font> font = get_theme_font(SceneStringName(font), SNAME("Label"));
	const int font_size = get_theme_font_size(SceneStringName(font_size), SNAME("Label"));
	const Color base = get_theme_color(SNAME("base_color"), EditorStringName(Editor));
	const Color dark = get_theme_color(SNAME("dark_color_2"), EditorStringName(Editor));
	const Color accent = get_theme_color(SNAME("accent_color"), EditorStringName(Editor));
	const Color text = get_theme_color(SceneStringName(font_color), SNAME("Label"));
	const Color dim = text * Color(1, 1, 1, 0.55);
	const Color line = text * Color(1, 1, 1, 0.08);
	const Vector2 size = get_size();
	const float name_width = _name_width();
	const float ruler = _ruler_height();
	const float rh = _row_height();
	const float scrollbar = h_scroll->is_visible() ? h_scroll->get_minimum_size().height : 0.0f;
	const float bottom = size.height - scrollbar;
	const float right = size.width - (v_scroll->is_visible() ? v_scroll->get_minimum_size().width : 0.0);

	draw_rect(Rect2(Point2(), size), dark);

	const Ref<MotionAnimation> motion = workspace ? workspace->get_motion() : Ref<MotionAnimation>();
	if (motion.is_null()) {
		const String message = TTR("Open or make a cutscene (.maa) with the menu at the top left, or double-click one in the FileSystem dock.");
		draw_string(font, Point2(16 * EDSCALE, size.height * 0.5), message, HORIZONTAL_ALIGNMENT_LEFT, size.width - 32 * EDSCALE, font_size, dim);
		return;
	}
	const double length = motion->get_length();
	const double fps = MAX(1.0, motion->get_fps());
	const Ref<Animation> animation = motion->get_animation();

	// The cutscene's span, and what lies after its end.
	const float x_end = _time_to_x(length);
	if (x_end < right) {
		draw_rect(Rect2(MAX(name_width, x_end), ruler, right - MAX(name_width, x_end), bottom - ruler), Color(0, 0, 0, 0.25));
	}

	// Rows.
	const float top = ruler - scroll_y;
	for (uint32_t i = 0; i < rows.size(); i++) {
		const Row &row = rows[i];
		const float y = top + row.y;
		if (y > bottom || y + row.height < ruler) {
			continue;
		}
		Color row_color = row.kind == ROW_ELEMENT ? base.lerp(dark, 0.3) : (i % 2 ? dark : dark.lerp(base, 0.25));
		draw_rect(Rect2(name_width, y, right - name_width, row.height), row_color);
		draw_line(Point2(0, y + row.height), Point2(right, y + row.height), line);
	}

	// Ticks.
	static const double steps[] = { 1.0 / 60.0, 1.0 / 30.0, 0.1, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0, 120.0, 300.0 };
	double label_step = steps[0];
	for (double step : steps) {
		label_step = step;
		if (step * px_per_sec >= 70 * EDSCALE) {
			break;
		}
	}
	const double frame_px = px_per_sec / fps;
	const double first = Math::floor(scroll_time / label_step) * label_step;
	for (double t = first; _time_to_x(t) < right; t += label_step) {
		const float x = _time_to_x(t);
		if (x < name_width) {
			continue;
		}
		draw_line(Point2(x, ruler), Point2(x, bottom), line);
	}

	// Lanes.
	const Ref<Texture2D> key_icon = get_editor_theme_icon(SNAME("KeyValue"));
	const Ref<Texture2D> key_selected_icon = get_editor_theme_icon(SNAME("KeySelected"));
	const Ref<Texture2D> call_icon = get_editor_theme_icon(SNAME("KeyCall"));
	const Ref<Texture2D> add_icon = get_editor_theme_icon(SNAME("Add"));
	auto draw_key = [&](const Ref<Texture2D> &p_icon, double p_time, float p_y, float p_height, bool p_selected) {
		const float x = _time_to_x(p_time);
		if (x < name_width - 8 || x > right + 8) {
			return;
		}
		const Ref<Texture2D> icon = p_selected ? key_selected_icon : p_icon;
		const Size2 icon_size = icon->get_size();
		draw_texture(icon, Point2(x - icon_size.width * 0.5, p_y + (p_height - icon_size.height) * 0.5));
	};
	auto clip_rect = [&](double p_start, double p_end, float p_y, float p_height) {
		const float x0 = MAX(name_width, _time_to_x(p_start));
		const float x1 = MIN(right, _time_to_x(p_end));
		return Rect2(x0, p_y + 2 * EDSCALE, MAX(0.0f, x1 - x0), p_height - 4 * EDSCALE);
	};
	const float pad = 4 * EDSCALE;

	for (uint32_t i = 0; i < rows.size(); i++) {
		const Row &row = rows[i];
		const float y = top + row.y;
		if (y > bottom || y + row.height < ruler) {
			continue;
		}
		switch (row.kind) {
			case ROW_SHOTS: {
				for (int s = 0; s < motion->get_item_count(MotionAnimation::LIST_SHOTS); s++) {
					const double start = motion->get_item_field(MotionAnimation::LIST_SHOTS, s, "start");
					const double end = motion->get_shot_end(s);
					const Rect2 rect = clip_rect(start, end, y, row.height);
					if (rect.size.width <= 0) {
						continue;
					}
					const StringName camera = motion->get_item_field(MotionAnimation::LIST_SHOTS, s, "camera");
					const bool selected = selected_list == MotionAnimation::LIST_SHOTS && selected_item == s;
					const Color color = _shot_color(camera);
					draw_rect(rect, color * Color(1, 1, 1, 0.85));
					const double blend = motion->get_item_field(MotionAnimation::LIST_SHOTS, s, "blend");
					if (blend > 0.0) {
						// The glide in: a wedge from the shot before.
						const float bx = MIN(rect.position.x + rect.size.width, _time_to_x(start + blend));
						Vector<Point2> wedge = { Point2(rect.position.x, rect.position.y + rect.size.height), Point2(bx, rect.position.y), Point2(bx, rect.position.y + rect.size.height) };
						draw_colored_polygon(wedge, Color(1, 1, 1, 0.18));
					}
					if (motion->find_element(camera) < 0) {
						draw_rect(rect, Color(1, 0.3, 0.3, 0.9), false, 2 * EDSCALE);
					}
					if (selected) {
						draw_rect(rect, accent, false, 2 * EDSCALE);
					}
					draw_string(font, Point2(rect.position.x + pad, rect.position.y + (rect.size.height + font->get_ascent(font_size) - font->get_descent(font_size)) * 0.5), camera, HORIZONTAL_ALIGNMENT_LEFT, rect.size.width - pad * 2, font_size, Color(1, 1, 1));
				}
			} break;

			case ROW_SOUNDS:
			case ROW_SUBTITLES: {
				const bool sounds = row.kind == ROW_SOUNDS;
				const MotionAnimation::ListType list = sounds ? MotionAnimation::LIST_SOUNDS : MotionAnimation::LIST_SUBTITLES;
				const LocalVector<int> &lanes = sounds ? sound_lanes : subtitle_lanes;
				for (int c = 0; c < motion->get_item_count(list); c++) {
					const double start = motion->get_item_field(list, c, "start");
					const double end = sounds ? motion->get_sound_end(c) : start + double(motion->get_item_field(list, c, "duration"));
					const int lane = c < int(lanes.size()) ? lanes[c] : 0;
					const Rect2 rect = clip_rect(start, end, y + lane * rh, rh);
					if (rect.size.width <= 0) {
						continue;
					}
					const bool selected = selected_list == list && selected_item == c;
					const Color color = sounds ? Color(0.33, 0.55, 0.78) : Color(0.62, 0.55, 0.3);
					draw_rect(rect, color * Color(1, 1, 1, 0.8));
					String label;
					if (sounds) {
						const Ref<Resource> stream = motion->get_item_field(list, c, "stream");
						const double pitch = MAX(0.01, double(motion->get_item_field(list, c, "pitch_scale")));
						const Rect2 full(_time_to_x(start), rect.position.y, (end - start) * px_per_sec, rect.size.height);
						_draw_waveform(stream, full, motion->get_item_field(list, c, "clip_in"), pitch, Color(1, 1, 1, 0.35));
						label = stream.is_valid() ? stream->get_path().get_file().get_basename() : TTR("(no sound)");
						const String attach = String(StringName(motion->get_item_field(list, c, "attach")));
						if (!attach.is_empty()) {
							label += " \u2192 " + attach;
						}
						const double fade_in = motion->get_item_field(list, c, "fade_in");
						const double fade_out = motion->get_item_field(list, c, "fade_out");
						if (fade_in > 0.0) {
							draw_line(Point2(_time_to_x(start), rect.position.y + rect.size.height), Point2(_time_to_x(start + fade_in), rect.position.y), Color(1, 1, 1, 0.6));
						}
						if (fade_out > 0.0) {
							draw_line(Point2(_time_to_x(end - fade_out), rect.position.y), Point2(_time_to_x(end), rect.position.y + rect.size.height), Color(1, 1, 1, 0.6));
						}
					} else {
						const String speaker = motion->get_item_field(list, c, "speaker");
						label = (speaker.is_empty() ? String() : speaker + ": ") + String(motion->get_item_field(list, c, "text"));
					}
					if (selected) {
						draw_rect(rect, accent, false, 2 * EDSCALE);
					}
					draw_string(font, Point2(rect.position.x + pad, rect.position.y + (rect.size.height + font->get_ascent(font_size) - font->get_descent(font_size)) * 0.5), label, HORIZONTAL_ALIGNMENT_LEFT, rect.size.width - pad * 2, font_size, Color(1, 1, 1));
				}
			} break;

			case ROW_EVENTS: {
				if (animation.is_null()) {
					break;
				}
				for (int t = 0; t < animation->get_track_count(); t++) {
					if (!is_event_track(animation, t)) {
						continue;
					}
					const bool method = animation->track_get_type(t) == Animation::TYPE_METHOD;
					const StringName element = motion->get_track_element(t);
					for (int k = 0; k < animation->track_get_key_count(t); k++) {
						const double at = animation->track_get_key_time(t, k);
						draw_key(method ? call_icon : key_icon, at, y, row.height, _is_key_selected(t, at));
						String label = method ? String(animation->method_track_get_name(t, k)) + "()" : "#" + String(animation->transmit_track_get_channel(t, k));
						if (method && !String(element).is_empty()) {
							label = String(element) + "." + label;
						}
						const float x = _time_to_x(at) + 7 * EDSCALE;
						if (x > name_width && x < right) {
							draw_string(font, Point2(x, y + (row.height + font->get_ascent(font_size) - font->get_descent(font_size)) * 0.5), label, HORIZONTAL_ALIGNMENT_LEFT, MIN(160 * EDSCALE, right - x), font_size, dim);
						}
					}
				}
			} break;

			case ROW_SWITCH: {
				const PackedFloat64Array times = motion->get_item_field(MotionAnimation::LIST_SWITCHES, row.index, "times");
				const PackedByteArray states = motion->get_item_field(MotionAnimation::LIST_SWITCHES, row.index, "states");
				for (int k = 0; k < times.size(); k++) {
					const double end = k + 1 < times.size() ? times[k + 1] : length;
					const bool on = k < states.size() && states[k] != 0;
					const Rect2 rect = clip_rect(times[k], end, y + rh * 0.25, rh * 0.5);
					if (rect.size.width > 0) {
						draw_rect(rect, on ? Color(0.4, 0.75, 0.4, 0.75) : Color(0.15, 0.15, 0.15, 0.9));
					}
				}
				for (int k = 0; k < times.size(); k++) {
					const bool selected = selected_switch == row.element && Math::abs(selected_switch_time - times[k]) < 0.0005;
					draw_key(key_icon, times[k], y, row.height, selected);
				}
			} break;

			case ROW_ELEMENT: {
				if (animation.is_null() || row.index < 0) {
					break;
				}
				// The element's keys together: one mark per time.
				HashSet<int64_t> drawn;
				for (int t = 0; t < animation->get_track_count(); t++) {
					if (is_event_track(animation, t) || motion->get_track_element(t) != row.element) {
						continue;
					}
					for (int k = 0; k < animation->track_get_key_count(t); k++) {
						const double at = animation->track_get_key_time(t, k);
						const int64_t frame = int64_t(Math::round(at * fps * 16));
						if (drawn.has(frame)) {
							continue;
						}
						drawn.insert(frame);
						const float x = _time_to_x(at);
						if (x >= name_width && x <= right) {
							const float r = 4 * EDSCALE;
							Vector<Point2> diamond = { Point2(x, y + row.height * 0.5 - r), Point2(x + r, y + row.height * 0.5), Point2(x, y + row.height * 0.5 + r), Point2(x - r, y + row.height * 0.5) };
							draw_colored_polygon(diamond, text * Color(1, 1, 1, 0.7));
						}
					}
				}
			} break;

			case ROW_TRACK: {
				if (animation.is_null() || row.index >= animation->get_track_count()) {
					break;
				}
				for (int k = 0; k < animation->track_get_key_count(row.index); k++) {
					const double at = animation->track_get_key_time(row.index, k);
					draw_key(key_icon, at, y, row.height, _is_key_selected(row.index, at));
				}
			} break;
		}
	}

	// Names, over anything that runs under them.
	draw_rect(Rect2(0, ruler, name_width, bottom - ruler), base.lerp(dark, 0.55));
	for (uint32_t i = 0; i < rows.size(); i++) {
		const Row &row = rows[i];
		const float y = top + row.y;
		if (y > bottom || y + row.height < ruler) {
			continue;
		}
		float x = pad;
		Ref<Texture2D> icon;
		Color color = text;
		switch (row.kind) {
			case ROW_SHOTS:
				icon = get_editor_theme_icon(SNAME("Camera3D"));
				break;
			case ROW_SOUNDS:
				icon = get_editor_theme_icon(SNAME("AudioStreamPlayer3D"));
				break;
			case ROW_SUBTITLES:
				icon = get_editor_theme_icon(SNAME("Label"));
				break;
			case ROW_EVENTS:
				icon = get_editor_theme_icon(SNAME("MemberMethod"));
				break;
			case ROW_SWITCH:
				icon = get_editor_theme_icon(SNAME("GuiVisibilityVisible"));
				x += 12 * EDSCALE;
				color = dim;
				break;
			case ROW_ELEMENT:
				icon = row.index >= 0 ? workspace->get_element_icon(row.index) : get_editor_theme_icon(SNAME("PackedScene"));
				break;
			case ROW_TRACK:
				x += 16 * EDSCALE;
				color = dim;
				break;
		}
		if (icon.is_valid()) {
			const Size2 icon_size = icon->get_size();
			draw_texture(icon, Point2(x, y + (rh - icon_size.height) * 0.5));
			x += icon_size.width + pad;
		}
		const bool has_add = row.kind != ROW_TRACK && !(row.kind == ROW_ELEMENT && row.index < 0);
		draw_string(font, Point2(x, y + (rh + font->get_ascent(font_size) - font->get_descent(font_size)) * 0.5), row.label, HORIZONTAL_ALIGNMENT_LEFT, name_width - x - (has_add ? rh : 0) - pad, font_size, color);
		if (has_add) {
			const Size2 icon_size = add_icon->get_size();
			draw_texture(add_icon, Point2(name_width - rh + (rh - icon_size.width) * 0.5, y + (rh - icon_size.height) * 0.5), dim);
		}
	}
	draw_line(Point2(name_width, ruler), Point2(name_width, bottom), line * Color(1, 1, 1, 3));
	_draw_time_selection_band(this, name_width, ruler, right, bottom);

	// The ruler.
	draw_rect(Rect2(0, 0, size.width, ruler), base);
	for (double t = first; _time_to_x(t) < right; t += label_step) {
		const float x = _time_to_x(t);
		if (x < name_width || t < -CMP_EPSILON) {
			continue;
		}
		draw_line(Point2(x, ruler * 0.45), Point2(x, ruler), dim);
		const int frame = int(Math::round(t * fps));
		const String label = label_step < 1.0 ? vformat("%d:%02d", int(t), frame % int(fps)) : String::num(t, 0) + "s";
		draw_string(font, Point2(x + 3 * EDSCALE, ruler * 0.62), label, HORIZONTAL_ALIGNMENT_LEFT, -1, font_size - 2, dim);
	}
	if (frame_px >= 6 * EDSCALE) {
		const double first_frame = Math::floor(scroll_time * fps) / fps;
		for (double t = first_frame; _time_to_x(t) < right; t += 1.0 / fps) {
			const float x = _time_to_x(t);
			if (x >= name_width) {
				draw_line(Point2(x, ruler * 0.8), Point2(x, ruler), line * Color(1, 1, 1, 3));
			}
		}
	}
	// Markers.
	if (animation.is_valid()) {
		for (const String &marker : animation->get_marker_names()) {
			const float x = _time_to_x(animation->get_marker_time(marker));
			if (x >= name_width && x <= right) {
				const Color marker_color = animation->get_marker_color(marker);
				draw_line(Point2(x, 0), Point2(x, ruler), marker_color, 2 * EDSCALE);
				draw_string(font, Point2(x + 3 * EDSCALE, ruler * 0.3), marker, HORIZONTAL_ALIGNMENT_LEFT, -1, font_size - 3, marker_color);
			}
		}
	}
	_draw_time_selection_handles(name_width, ruler, right);
	draw_string(font, Point2(pad, ruler * 0.68), vformat(TTR("%s s at %d fps"), String::num(length, 2), int(fps)), HORIZONTAL_ALIGNMENT_LEFT, name_width - pad * 2, font_size - 2, dim);
	draw_line(Point2(0, ruler), Point2(size.width, ruler), line * Color(1, 1, 1, 3));

	// The playhead.
	const float px = _time_to_x(workspace->get_playhead());
	if (px >= name_width && px <= right) {
		draw_line(Point2(px, 0), Point2(px, bottom), accent, 2 * EDSCALE);
		const float w = 6 * EDSCALE;
		Vector<Point2> head = { Point2(px - w, 0), Point2(px + w, 0), Point2(px, w * 1.4) };
		draw_colored_polygon(head, accent);
	}

	// The box being drawn.
	if (drag == DRAG_BOX && drag_moved) {
		Rect2 box = Rect2(box_from, Vector2()).expand(box_to);
		box = box.intersection(Rect2(name_width, ruler, right - name_width, bottom - ruler));
		draw_rect(box, accent * Color(1, 1, 1, 0.15));
		draw_rect(box, accent, false, EDSCALE);
	}
}

void MotionTimeline::_draw_time_selection_band(CanvasItem *p_canvas, float p_name_width, float p_ruler, float p_right, float p_bottom) {
	const MotionTimeSelection &selection = workspace->get_time_selection();
	if (!selection.active) {
		return;
	}
	const Color accent = get_theme_color(SNAME("accent_color"), EditorStringName(Editor));
	const Color full = accent * Color(1, 1, 1, 0.13);
	const Color none = accent * Color(1, 1, 1, 0.0);
	float x[4];
	for (int i = 0; i < 4; i++) {
		x[i] = CLAMP(_time_to_x(selection.times[i]), p_name_width, p_right);
	}
	// The ramps fade (a straight fade: the curve is drawn on the ruler), the hold is flat.
	if (x[1] > x[0]) {
		const Vector<Point2> points = { Point2(x[0], p_ruler), Point2(x[1], p_ruler), Point2(x[1], p_bottom), Point2(x[0], p_bottom) };
		const Vector<Color> colors = { none, full, full, none };
		p_canvas->draw_polygon(points, colors);
	}
	if (x[2] > x[1]) {
		p_canvas->draw_rect(Rect2(x[1], p_ruler, x[2] - x[1], p_bottom - p_ruler), full);
	}
	if (x[3] > x[2]) {
		const Vector<Point2> points = { Point2(x[2], p_ruler), Point2(x[3], p_ruler), Point2(x[3], p_bottom), Point2(x[2], p_bottom) };
		const Vector<Color> colors = { full, none, none, full };
		p_canvas->draw_polygon(points, colors);
	}
	const Color edge = accent * Color(1, 1, 1, 0.45);
	for (int i = 1; i <= 2; i++) {
		if (x[i] > p_name_width && x[i] < p_right) {
			p_canvas->draw_line(Point2(x[i], p_ruler), Point2(x[i], p_bottom), edge);
		}
	}
}

void MotionTimeline::_draw_time_selection_handles(float p_name_width, float p_ruler, float p_right) {
	const MotionTimeSelection &selection = workspace->get_time_selection();
	if (!selection.active) {
		return;
	}
	const Color accent = get_theme_color(SNAME("accent_color"), EditorStringName(Editor));
	// The falloff's curve, its foot on the ruler's foot.
	const float low = p_ruler - 1 * EDSCALE;
	const float high = p_ruler * 0.42;
	Vector<Point2> curve;
	const double from = selection.times[0];
	const double to = selection.times[3];
	const int steps = 48;
	for (int i = 0; i <= steps; i++) {
		const double time = from + (to - from) * i / steps;
		const float x = _time_to_x(time);
		if (x < p_name_width || x > p_right) {
			continue;
		}
		curve.push_back(Point2(x, Math::lerp(low, high, selection.weight(time))));
	}
	if (curve.size() >= 2) {
		draw_polyline(curve, accent, 1.5 * EDSCALE, true);
	}
	const float w = 5 * EDSCALE;
	for (int i = 0; i < 4; i++) {
		const float x = _time_to_x(selection.times[i]);
		if (x < p_name_width - w || x > p_right + w) {
			continue;
		}
		const bool hold = i == MotionTimeSelection::HOLD_IN || i == MotionTimeSelection::HOLD_OUT;
		const Vector<Point2> head = { Point2(x - w, low - w * 1.6), Point2(x + w, low - w * 1.6), Point2(x, low) };
		if (hold) {
			draw_colored_polygon(head, accent);
		} else {
			draw_polyline({ head[0], head[1], head[2], head[0] }, accent, 1.0 * EDSCALE, true);
		}
	}
}

// Public.

void MotionTimeline::set_show_all(bool p_show_all) {
	show_all = p_show_all;
	update_rows();
}

void MotionTimeline::update_rows() {
	_build_rows();
	// What was selected may be gone.
	const Ref<MotionAnimation> motion = workspace ? workspace->get_motion() : Ref<MotionAnimation>();
	if (motion.is_valid()) {
		if (selected_item >= 0 && selected_item >= motion->get_item_count(selected_list)) {
			selected_item = -1;
		}
		const Ref<Animation> animation = motion->get_animation();
		for (int i = int(selected_keys.size()) - 1; i >= 0; i--) {
			if (selected_keys[i].track >= animation->get_track_count() || animation->track_find_key(selected_keys[i].track, selected_keys[i].time, Animation::FIND_MODE_APPROX) < 0) {
				selected_keys.remove_at(i);
			}
		}
	} else {
		clear_selection();
	}
	_update_scrollbars();
	queue_redraw();
}

void MotionTimeline::ensure_playhead_visible() {
	if (!workspace) {
		return;
	}
	const double visible = (get_size().width - _name_width()) / px_per_sec;
	const double t = workspace->get_playhead();
	if (t < scroll_time || t > scroll_time + visible * 0.95) {
		scroll_time = MAX(0.0, t - visible * 0.1);
		_update_scrollbars();
	}
	queue_redraw();
}

// The Graph view.

void MotionTimeline::set_ruler_only(bool p_ruler_only) {
	if (ruler_only == p_ruler_only) {
		return;
	}
	ruler_only = p_ruler_only;
	if (drag != DRAG_NONE) {
		_finish_drag(false);
	}
	h_scroll->set_visible(!ruler_only);
	set_custom_minimum_size(Size2(0, ruler_only ? _ruler_height() : 160 * EDSCALE));
	set_v_size_flags(ruler_only ? SIZE_FILL : SIZE_EXPAND_FILL);
	scroll_y = 0.0;
	update_rows();
}

void MotionTimeline::graph_set_scroll(double p_time) {
	scroll_time = MAX(0.0, p_time);
	_update_scrollbars();
	queue_redraw();
}

void MotionTimeline::graph_zoom(float p_factor, float p_x, const Ref<InputEvent> &p_event) {
	const double at = _x_to_time(p_x);
	px_per_sec = CLAMP(px_per_sec * p_factor, 5.0f, 4000.0f);
	scroll_time = MAX(0.0, at - (p_x - _name_width()) / px_per_sec);
	_update_scrollbars();
	queue_redraw();
}

void MotionTimeline::graph_fit() {
	const Ref<MotionAnimation> motion = workspace ? workspace->get_motion() : Ref<MotionAnimation>();
	const double length = motion.is_valid() ? MAX(0.1, motion->get_length()) : 1.0;
	px_per_sec = CLAMP(float((get_size().width - _name_width()) * 0.95 / length), 5.0f, 4000.0f);
	scroll_time = 0.0;
	_update_scrollbars();
	queue_redraw();
}

double MotionTimeline::graph_snap_time(double p_time) const {
	return workspace ? workspace->snap_time(p_time) : p_time;
}

void MotionTimeline::graph_toggle_dope_sheet() {
	if (workspace) {
		workspace->set_graph_view(false);
	}
}

bool MotionTimeline::graph_shows_track(int p_track) const {
	const Ref<MotionAnimation> motion = workspace ? workspace->get_motion() : Ref<MotionAnimation>();
	if (motion.is_null()) {
		return false;
	}
	if (show_all) {
		return true;
	}
	const StringName element = motion->get_track_element(p_track);
	return !String(element).is_empty() && workspace->is_element_shown(element) && workspace->is_track_shown(p_track);
}

Node *MotionTimeline::graph_get_node(const NodePath &p_path) const {
	return workspace ? workspace->get_track_node(p_path) : nullptr;
}

void MotionTimeline::graph_draw_background(Control *p_view, float p_left) {
	if (workspace) {
		_draw_time_selection_band(p_view, p_left, 0.0f, p_view->get_size().width, p_view->get_size().height);
	}
}

void MotionTimeline::graph_begin_edit() {
	graph_editing = workspace && workspace->begin_edit();
}

void MotionTimeline::graph_commit_edit(const String &p_action) {
	if (graph_editing) {
		graph_editing = false;
		workspace->commit_edit(p_action);
	}
}

Dictionary MotionTimeline::get_layout() const {
	Dictionary layout;
	layout["zoom"] = px_per_sec;
	layout["show_all"] = show_all;
	return layout;
}

void MotionTimeline::set_layout(const Dictionary &p_layout) {
	px_per_sec = CLAMP(float(p_layout.get("zoom", 120.0)), 5.0f, 4000.0f);
	show_all = p_layout.get("show_all", false);
	update_rows();
}

void MotionTimeline::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE: {
			if (AudioStreamPreviewGenerator::get_singleton() && !AudioStreamPreviewGenerator::get_singleton()->is_connected(SNAME("preview_updated"), callable_mp(this, &MotionTimeline::_preview_updated))) {
				AudioStreamPreviewGenerator::get_singleton()->connect(SNAME("preview_updated"), callable_mp(this, &MotionTimeline::_preview_updated));
			}
		} break;
		case NOTIFICATION_RESIZED: {
			const float scrollbar = h_scroll->get_minimum_size().height;
			h_scroll->set_position(Point2(_name_width(), get_size().height - scrollbar));
			h_scroll->set_size(Size2(MAX(0.0f, get_size().width - _name_width()), scrollbar));
			const float bar = v_scroll->get_minimum_size().width;
			v_scroll->set_position(Point2(get_size().width - bar, _ruler_height()));
			v_scroll->set_size(Size2(bar, MAX(0.0f, get_size().height - _ruler_height() - scrollbar)));
			_update_scrollbars();
		} break;
		case NOTIFICATION_DRAW: {
			_draw_timeline();
		} break;
		case NOTIFICATION_MOUSE_EXIT: {
			queue_redraw();
		} break;
	}
}

void MotionTimeline::_bind_methods() {
	ClassDB::bind_method(D_METHOD("select_keys_in_box", "box", "add"), &MotionTimeline::select_keys_in_box);
	ClassDB::bind_method(D_METHOD("get_selected_key_count"), &MotionTimeline::get_selected_key_count);
}

MotionTimeline::MotionTimeline() {
	set_focus_mode(FOCUS_ALL);
	set_clip_contents(true);
	set_custom_minimum_size(Size2(0, 160 * EDSCALE));
	set_v_size_flags(SIZE_EXPAND_FILL);
	set_tooltip_text(" "); // Tooltips come from get_tooltip().

	h_scroll = memnew(HScrollBar);
	h_scroll->connect(SceneStringName(value_changed), callable_mp(this, &MotionTimeline::_scrolled));
	add_child(h_scroll);
	v_scroll = memnew(VScrollBar);
	v_scroll->connect(SceneStringName(value_changed), callable_mp(this, &MotionTimeline::_scrolled));
	add_child(v_scroll);
}

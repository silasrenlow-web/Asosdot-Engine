/**************************************************************************/
/*  motion_timeline.h                                                     */
/**************************************************************************/
/*  Asosdot: the Motion tab's timeline.                                   */
/**************************************************************************/

#pragma once

#include "../motion_animation.h"

#include "editor/animation/animation_graph_editor.h"
#include "scene/gui/control.h"

class HScrollBar;
class MotionWorkspace;
class VScrollBar;

// One flat timeline under the viewer: the ruler, then fixed lanes for shots, sounds, subtitles,
// events (calls and transmissions) and on/off switches, then the key rows of the elements that
// are selected (or of all, with Show All). Two levels at most: an element and its tracks.
// In the Graph view it is the ruler alone, over the curves, and their host: they share its time.
class MotionTimeline : public Control, public AsosdotGraphHost {
	GDCLASS(MotionTimeline, Control);

public:
	enum RowKind {
		ROW_SHOTS,
		ROW_SOUNDS,
		ROW_SUBTITLES,
		ROW_EVENTS,
		ROW_SWITCH,
		ROW_ELEMENT,
		ROW_TRACK,
	};

	enum PickKind {
		PICK_NONE,
		PICK_RULER,
		PICK_ADD,
		PICK_ROW,
		PICK_SHOT,
		PICK_SOUND,
		PICK_SOUND_END,
		PICK_SUBTITLE,
		PICK_SUBTITLE_END,
		PICK_KEY,
		PICK_SWITCH_KEY,
		PICK_SUMMARY_KEY,
		PICK_TIME_HANDLE, // index: MotionTimeSelection::Handle.
	};

	struct Row {
		RowKind kind = ROW_SHOTS;
		int index = -1; // Switch lane, element or track.
		StringName element;
		String label;
		float y = 0.0;
		float height = 0.0;
		int lanes = 1;
	};

	struct Pick {
		PickKind kind = PICK_NONE;
		int row = -1;
		int index = -1; // Item, track or switch lane.
		double time = 0.0;
	};

	struct KeyRef {
		int track = -1;
		double time = 0.0;
	};

private:
	enum DragMode {
		DRAG_NONE,
		DRAG_PLAYHEAD,
		DRAG_ITEM,
		DRAG_ITEM_END,
		DRAG_KEYS,
		DRAG_SWITCH_KEY,
		DRAG_PAN,
		DRAG_TIME_NEW,
		DRAG_TIME_HANDLE,
		DRAG_BOX,
	};

	MotionWorkspace *workspace = nullptr;
	HScrollBar *h_scroll = nullptr;
	VScrollBar *v_scroll = nullptr;
	bool updating_scroll = false;

	float px_per_sec = 120.0;
	double scroll_time = 0.0;
	float scroll_y = 0.0;
	bool show_all = false;
	bool ruler_only = false;
	uint32_t filter_version = 0;
	bool graph_editing = false;

	LocalVector<Row> rows;
	float content_height = 0.0;
	LocalVector<int> sound_lanes;
	LocalVector<int> subtitle_lanes;

	// Selection: one clip or shot, or keys, or one on/off key.
	MotionAnimation::ListType selected_list = MotionAnimation::LIST_MAX;
	int selected_item = -1;
	LocalVector<KeyRef> selected_keys;
	StringName selected_switch;
	double selected_switch_time = -1.0;

	DragMode drag = DRAG_NONE;
	float drag_from_x = 0.0;
	double drag_delta = 0.0;
	double drag_orig_a = 0.0;
	double drag_orig_b = 0.0;
	bool drag_moved = false;
	LocalVector<KeyRef> drag_keys;
	Pick press_pick;
	// A box drawn on empty space selects the keys in it (Shift or Ctrl adds them).
	Point2 box_from;
	Point2 box_to;
	bool box_add = false;
	LocalVector<KeyRef> box_before;

	float _name_width() const;
	float _ruler_height() const;
	float _row_height() const;
	float _time_to_x(double p_time) const;
	double _x_to_time(float p_x) const;
	Color _shot_color(const StringName &p_camera) const;
	String _track_label(const Ref<MotionAnimation> &p_motion, int p_track) const;
	void _pack_lanes(const Ref<MotionAnimation> &p_motion, MotionAnimation::ListType p_list, LocalVector<int> &r_lanes, int &r_count) const;
	void _build_rows();
	void _update_scrollbars();
	void _scrolled(double p_value);
	Pick _pick(const Point2 &p_pos) const;
	bool _is_key_selected(int p_track, double p_time) const;
	void _select_keys_of_element(const StringName &p_element, double p_time, bool p_add);
	void _inspect_selection();
	void _apply_key_drag(double p_delta);
	void _apply_item_drag(double p_delta);
	void _apply_switch_drag(double p_delta);
	void _finish_drag(bool p_commit);
	void _select_box();
	void _draw_timeline();
	void _draw_time_selection_band(CanvasItem *p_canvas, float p_name_width, float p_top, float p_right, float p_bottom);
	void _draw_time_selection_handles(float p_name_width, float p_ruler, float p_right);
	void _draw_waveform(const Ref<Resource> &p_stream, const Rect2 &p_rect, double p_clip_in, double p_pitch, const Color &p_color);
	void _preview_updated(ObjectID p_id);

protected:
	void _notification(int p_what);
	static void _bind_methods();

public:
	bool is_dragging() const { return drag != DRAG_NONE; }
	// Selects the keys in a box (control coordinates), as a mouse drag does.
	void select_keys_in_box(const Rect2 &p_box, bool p_add);
	int get_selected_key_count() const { return selected_keys.size(); }
	virtual void gui_input(const Ref<InputEvent> &p_event) override;
	virtual String get_tooltip(const Point2 &p_pos) const override;
	virtual bool can_drop_data(const Point2 &p_point, const Variant &p_data) const override;
	virtual void drop_data(const Point2 &p_point, const Variant &p_data) override;
	virtual CursorShape get_cursor_shape(const Point2 &p_pos) const override;

	void set_workspace(MotionWorkspace *p_workspace) { workspace = p_workspace; }
	void set_show_all(bool p_show_all);
	bool is_showing_all() const { return show_all; }
	// The cutscene, its selection or the shown elements changed.
	void update_rows();
	void clear_selection();
	void select_item(MotionAnimation::ListType p_list, int p_index);
	void select_key(int p_track, double p_time);
	void delete_selection();
	bool has_selection() const;
	void ensure_playhead_visible();
	// The Graph view: the timeline shrinks to its ruler.
	void set_ruler_only(bool p_ruler_only);
	bool is_ruler_only() const { return ruler_only; }

	// AsosdotGraphHost.
	virtual float graph_get_name_width() const override { return _name_width(); }
	virtual double graph_get_scroll() const override { return scroll_time; }
	virtual void graph_set_scroll(double p_time) override;
	virtual double graph_get_zoom() const override { return px_per_sec; }
	virtual void graph_zoom(float p_factor, float p_x, const Ref<InputEvent> &p_event) override;
	virtual void graph_fit() override;
	virtual bool graph_uses_frames() const override { return true; }
	virtual double graph_snap_time(double p_time) const override;
	virtual void graph_toggle_dope_sheet() override;
	virtual bool graph_shows_track(int p_track) const override;
	virtual uint32_t graph_get_filter_hash() const override { return filter_version * 2 + (show_all ? 1 : 0); }
	virtual Node *graph_get_node(const NodePath &p_path) const override;
	virtual bool graph_resolves_nodes() const override { return true; }
	virtual void graph_draw_background(Control *p_view, float p_left) override;
	virtual bool graph_keeps_history() const override { return true; }
	virtual void graph_begin_edit() override;
	virtual void graph_commit_edit(const String &p_action) override;

	Dictionary get_layout() const;
	void set_layout(const Dictionary &p_layout);

	MotionTimeline();
};

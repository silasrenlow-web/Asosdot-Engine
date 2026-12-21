/**************************************************************************/
/*  motion_workspace.h                                                    */
/**************************************************************************/
/*  Asosdot: the Motion tab, where cutscenes (.maa) are made.             */
/**************************************************************************/

#pragma once

#include "../motion_animation.h"
#include "motion_falloff.h"

#include "editor/animation/animation_player_editor_plugin.h"
#include "scene/gui/box_container.h"

class AcceptDialog;
class AsosdotCameraView;
class AsosdotGraphEditor;
class Button;
class ConfirmationDialog;
class EditorFileDialog;
class Label;
class MenuButton;
class MotionControls;
class MotionItemEdit;
class MotionPlayer;
class MotionTimeline;
class PackedScene;
class SceneTreeDialog;
class Skeleton3D;
class Tree;
class TreeItem;

// The Motion tab: a cutscene is made over the open scene (the level). The 3D editor is the viewer;
// beside it the elements (what the cutscene moves or uses), under it the timeline, and the
// Inspector shows whatever is selected. Scrubbing previews the cutscene over the scene without
// changing it: the scene is put back on save and when the tab is left.
class MotionWorkspace : public VBoxContainer, public AnimationKeyingTarget {
	GDCLASS(MotionWorkspace, VBoxContainer);

	friend class MotionEditorPlugin;
	friend class MotionControls;

public:
	enum FileMenu {
		FILE_NEW,
		FILE_OPEN,
		FILE_SAVE,
		FILE_SAVE_AS,
		FILE_SETTINGS,
		FILE_BAKE,
		FILE_GUIDE,
		FILE_SHORTCUTS,
	};

	// The tab's keys, rebindable in Editor Settings > Shortcuts, under "motion_editor/".
	enum TabShortcut {
		SHORTCUT_PLAY_PAUSE,
		SHORTCUT_PLAY_FROM_START,
		SHORTCUT_GO_TO_START,
		SHORTCUT_GO_TO_END,
		SHORTCUT_PREVIOUS_FRAME,
		SHORTCUT_NEXT_FRAME,
		SHORTCUT_PREVIOUS_KEY,
		SHORTCUT_NEXT_KEY,
		SHORTCUT_KEY,
		SHORTCUT_AUTO_KEY,
		SHORTCUT_HOLD_START,
		SHORTCUT_HOLD_END,
		SHORTCUT_RAMP_START,
		SHORTCUT_RAMP_END,
		SHORTCUT_CLEAR_TIME_SELECTION,
		SHORTCUT_SMOOTH,
		SHORTCUT_STOP,
		SHORTCUT_AUTO_SMOOTH,
		SHORTCUT_SHOT_VIEW,
		SHORTCUT_PILOT,
		SHORTCUT_MONITOR,
		SHORTCUT_GRAPH,
		SHORTCUT_SHOW_ALL,
		SHORTCUT_MOTION_PATH,
		SHORTCUT_ONION_SKIN,
		SHORTCUT_MAX,
	};

	enum AddMenu {
		ADD_CAMERA,
		ADD_POINT,
		ADD_SCENE,
	};

	enum EventMenu {
		EVENT_CALL,
		EVENT_TRANSMIT,
	};

	enum TimeOperation {
		TIME_HOLD,
		TIME_REST,
		TIME_SMOOTH,
		TIME_THIN,
		TIME_STOP,
	};

	enum TimeMenu {
		TIME_MENU_SELECT_ALL = 10,
		TIME_MENU_CLEAR,
		TIME_MENU_HOLD_IN,
		TIME_MENU_HOLD_OUT,
		TIME_MENU_RAMP_IN,
		TIME_MENU_RAMP_OUT,
		TIME_MENU_SHAPE = 20, // + MotionTimeSelection::Shape.
	};

private:
	bool active = false;
	Ref<MotionAnimation> motion;
	// Undo steps since the last save; an undo counts back.
	int version = 0;
	int saved_version = 0;
	bool dirty = false;
	// Counts every change, undo included: what was worked out from the cutscene is stale.
	uint64_t change_count = 0;
	double playhead = 0.0;
	bool rebuild_queued = false;
	bool list_queued = false;
	ObjectID preview_id;
	bool shot_view = false;
	bool shot_view_was_on = false;

	// What the preview last put on the scene's nodes and bones (after a seek or a rebuild). A node or
	// bone that differs from it was moved by hand and isn't keyed yet: such a change stays through a
	// rebuild (a key of something else, an undo, the motion path's sampling) and is what Auto Key
	// keys. Going to another time drops it, as in Blender.
	struct LivePose {
		ObjectID node;
		int bone = -1;
		Transform3D transform; // A node's.
		Vector3 position; // A bone's pose.
		Quaternion rotation;
		Vector3 scale;
	};
	LocalVector<LivePose> applied;
	bool applied_valid = false;
	uint64_t live_targets_version = UINT64_MAX;
	LocalVector<ObjectID> live_nodes;
	LocalVector<ObjectID> live_skeletons;
	LocalVector<LivePose> sampling_changes;
	int sampling_depth = 0;
	bool auto_key = true;
	bool auto_key_queued = false;
	bool auto_keying = false;
	Button *auto_key_button = nullptr;

	// Keys taken by a shortcut, so their release goes nowhere else (the 3D view maximizes on Space's).
	HashSet<Key> taken_keys;

	// The cutscene before the edit being made, for its undo step.
	Ref<MotionAnimation> edit_before;
	bool editing = false;

	// The toolbar, in the 3D editor's menu bar while the tab is open.
	HBoxContainer *toolbar = nullptr;
	MenuButton *file_menu = nullptr;
	Button *stage_button = nullptr;
	Button *rewind_button = nullptr;
	Button *play_button = nullptr;
	Button *key_button = nullptr;
	Button *shot_button = nullptr;
	Label *timecode = nullptr;
	Button *path_button = nullptr;
	Button *onion_button = nullptr;
	Button *pilot_button = nullptr;
	Button *monitor_button = nullptr;
	Button *guide_button = nullptr;

	// Pilot: the view steers the shot's camera. The camera as last left by the pilot and the view
	// as last seen, to tell the user's navigating from a seek or a cut moving the camera.
	bool pilot = false;
	ObjectID pilot_camera;
	Transform3D pilot_camera_last;
	Transform3D pilot_view_last;
	Transform3D pilot_saved_view;
	real_t pilot_saved_fov = 0.0;

	// The shot monitor: the shot's camera at the playhead, under the controls.
	VBoxContainer *monitor_panel = nullptr;
	Label *monitor_label = nullptr;
	AsosdotCameraView *monitor = nullptr;

	AcceptDialog *guide_dialog = nullptr;
	Dictionary last_bake;

	// Elements.
	Label *title = nullptr;
	Tree *element_tree = nullptr;
	Button *bind_button = nullptr;
	MenuButton *add_menu = nullptr;
	Button *settings_button = nullptr;
	Button *remove_button = nullptr;
	Label *hint = nullptr;
	MotionControls *controls = nullptr;
	uint32_t listed_hash = 0;
	bool updating_list = false;

	// The timeline, under the viewer.
	VBoxContainer *timeline_panel = nullptr;
	Button *show_all_button = nullptr;
	MenuButton *event_menu = nullptr;
	MenuButton *time_menu = nullptr;
	Button *auto_smooth_button = nullptr;
	Button *stop_button = nullptr;
	Button *graph_button = nullptr;
	AsosdotGraphEditor *graph = nullptr;
	Ref<Animation> graph_animation;
	bool graph_preview_queued = false;
	MotionTimeSelection time_selection;
	MotionTimeline *timeline = nullptr;

	MotionItemEdit *item_edit = nullptr;

	EditorFileDialog *open_dialog = nullptr;
	EditorFileDialog *save_dialog = nullptr;
	EditorFileDialog *scene_dialog = nullptr;
	EditorFileDialog *sound_dialog = nullptr;
	ConfirmationDialog *discard_dialog = nullptr;
	SceneTreeDialog *bind_dialog = nullptr;
	// The bottom panel's open tab before the tab took the full space.
	int saved_bottom_tab = -1;
	int pending_file_action = -1;
	Ref<MotionAnimation> pending_open;
	double sound_time = 0.0;

	MotionPlayer *_get_preview() const;
	Node *_get_scene_root() const;
	void _queue_rebuild();
	void _update_preview();
	void _end_preview();
	void _apply_snapshot(const Ref<MotionAnimation> &p_target, const Ref<MotionAnimation> &p_snapshot, int p_version_step);
	void _set_motion(const Ref<MotionAnimation> &p_motion);
	StringName pending_select;
	void _changed();

	// Files.
	void _file_menu_pressed(int p_id);
	void _do_file_action(int p_id);
	void _discard_confirmed();
	void _open_chosen(const String &p_path);
	void _save_chosen(const String &p_path);
	void _open_stage();
	void _update_title();

	// Elements.
	void _update_list(bool p_force = false);
	void _element_selected();
	void _element_edited();
	void _element_activated();
	void _bind_selected();
	void _bind_chosen(const NodePath &p_path);
	void _apply_full_space(bool p_full);
	void _add_menu_pressed(int p_id);
	void _scene_chosen(const String &p_path);
	void _remove_selected();
	void _settings_pressed();
	int _get_selected_element() const;
	Variant _list_drag_data(const Point2 &p_point);
	bool _list_can_drop(const Point2 &p_point, const Variant &p_data) const;
	void _list_drop(const Point2 &p_point, const Variant &p_data);
	void _editor_selection_changed();
	void _sync_owned_transforms();

	// Keys.
	int _element_for_node(Node *p_node, bool p_add, NodePath *r_sub_path);
	int _add_element_for(Node *p_node, const LocalVector<Node *> &p_binding = LocalVector<Node *>());
	bool _has_own_skeleton(Node *p_node, const LocalVector<Node *> &p_binding) const;
	NodePath _make_path(const StringName &p_element, const NodePath &p_sub, const Vector<StringName> &p_subnames) const;
	void _key_bones(Skeleton3D *p_skeleton, const Vector<int> &p_bones, bool p_position, bool p_rotation, bool p_scale, bool p_existing_only);
	void _key_pressed();
	void _update_live_targets();
	void _capture_live(LocalVector<LivePose> &r_poses);
	void _remember_applied(bool p_add_only = false);
	void _unkeyed_changes(LocalVector<LivePose> &r_changes);
	void _put_back(const LocalVector<LivePose> &p_changes);
	void _rebuild_preview(MotionPlayer *p_preview);
	void _after_commit();
	void _key_live_changes(const LocalVector<LivePose> &p_changes);
	void _element_tree_empty_clicked(const Vector2 &p_position, MouseButton p_button);
	// The elements worked on last. Going to other ones clears the time selection: it was made
	// for the motion of these.
	HashSet<StringName> worked_elements;
	void _elements_worked_on(const HashSet<StringName> &p_elements);
	int _add_owned(MotionAnimation::ElementKind p_kind, const String &p_name, const Ref<PackedScene> &p_scene);
	Transform3D _view_transform(float p_ahead) const;
	int _ensure_track(const NodePath &p_path, Animation::TrackType p_type, const Variant &p_value);
	void _insert_key(const NodePath &p_path, Animation::TrackType p_type, const Variant &p_value);

	// Shortcuts.
	static String _shortcut_path(TabShortcut p_shortcut);
	static void _register_shortcuts();
	bool _can_use_shortcut(const Ref<InputEventKey> &p_key) const;
	void _run_shortcut(TabShortcut p_shortcut);
	void _jump_to_key(bool p_next);

	// Playback and view.
	void _play_pressed();
	void _rewind_pressed();
	void _shot_toggled(bool p_pressed);
	Camera3D *_get_shot_camera(StringName *r_element = nullptr) const;
	void _update_pilot();
	void _update_monitor();
	void _bake_pressed();
	void _apply_shot_view();
	void _update_timecode();
	void _event_menu_pressed(int p_id);
	void _sound_chosen(const PackedStringArray &p_paths);
	void _history_changed();
	void _timeline_drawn();
	void _set_graph_animation();
	void _graph_animation_changed();
	void _graph_playhead(float p_position, bool p_timeline_only);

	// The time selection.
	Node *_track_node(const NodePath &p_path) const;
	Variant _track_original(const NodePath &p_path, Animation::TrackType p_type) const;
	Variant _track_rest(const NodePath &p_path, Animation::TrackType p_type) const;
	LocalVector<int> _operation_tracks() const;
	void _time_menu_pressed(int p_id);
	void _update_time_menu();

protected:
	void _notification(int p_what);
	static void _bind_methods();

public:
	virtual void input(const Ref<InputEvent> &p_event) override;

	// AnimationKeyingTarget: the Inspector's key buttons, the 3D editor's Insert Key and bone keys.
	virtual void keying_insert_property(Object *p_object, const String &p_property, const Variant &p_value) override;
	virtual void keying_insert_transform(Node3D *p_node, const Transform3D &p_transform) override;
	virtual void keying_insert_bones(Skeleton3D *p_skeleton, const Vector<int> &p_bones, bool p_position, bool p_rotation, bool p_scale, bool p_existing_only) override;

	Ref<MotionAnimation> get_motion() const { return motion; }
	Ref<MotionAnimation> get_edit_before() const { return edit_before; }
	bool is_dirty() const { return motion.is_valid() && (dirty || version != saved_version); }

	void edit_motion(const Ref<MotionAnimation> &p_motion);
	void new_motion();
	Error save_motion(const String &p_path = String());
	// Before the scene is saved: put it back. After: preview again.
	void scene_saving();
	void scene_saved();

	// One undo step: take the state, change the cutscene, then commit (or cancel to drop it).
	// Returns false when an edit is already open: the caller then leaves the commit to its opener.
	bool begin_edit();
	void commit_edit(const String &p_action);
	void cancel_edit();
	// The cutscene changed during an edit (a drag): preview it at once.
	void preview_changed();

	double get_playhead() const { return playhead; }
	void set_playhead(double p_time);
	double snap_time(double p_time) const;
	bool is_playing() const;

	bool is_element_shown(const StringName &p_element) const;
	// The timeline shows only the tracks of the selected rig controls, when some are selected.
	bool is_track_shown(int p_track) const;
	void key_bones(Skeleton3D *p_skeleton, const PackedInt32Array &p_bones);
	MotionControls *get_controls() const { return controls; }
	Node *get_element_node(const StringName &p_element) const;
	Ref<Texture2D> get_element_icon(int p_element) const;

	void inspect_none();
	void inspect_settings();
	void inspect_item(MotionAnimation::ListType p_list, int p_index);
	void inspect_key(int p_track, double p_time);
	void inspect_switch_key(const StringName &p_element, double p_time);
	void show_message(const String &p_text);

	// Lanes.
	void add_shot_at_playhead();
	void open_sound_dialog(double p_time);
	void add_sounds(const Vector<String> &p_paths, double p_time);
	void add_subtitle_at_playhead();
	void add_event_at_playhead(EventMenu p_kind);
	void add_switch_key_at_playhead();
	void key_element(const StringName &p_element);
	void bind_nodes(const Array &p_nodes);
	void popup_event_menu(const Point2 &p_screen_position);

	// Auto Key: whatever is moved or posed by hand is keyed at the playhead when the move ends.
	void set_auto_key(bool p_auto_key);
	bool is_auto_key() const { return auto_key; }
	// What was moved by hand and isn't keyed: "node" or "node:bone" paths from the scene root.
	PackedStringArray get_unkeyed_changes();
	// Around sampling the cutscene at other times (the motion path, the onion skin): the scene is
	// left as it was, changes not keyed yet included.
	void begin_sampling();
	void end_sampling();

	void set_active(bool p_active);
	bool is_active() const { return active; }
	HBoxContainer *get_toolbar() const { return toolbar; }
	VBoxContainer *get_timeline_panel() const { return timeline_panel; }
	MotionTimeline *get_timeline() const { return timeline; }
	String get_subtitle_text() const;

	// Pilot: navigating the view moves the shot's camera at the playhead; Key keys it.
	void set_pilot(bool p_pilot);
	bool is_pilot() const { return pilot; }
	void set_monitor_visible(bool p_visible);
	bool is_monitor_shown() const;
	// Bakes the cutscene into an AnimationPlayer of the level (a new one under the scene's root
	// when p_player is null), as an animation named after the file. One undo step of the scene.
	// Returns "player" (its path from the scene root), "animation" and "notes" (what was left out).
	Dictionary bake_to_animation_player(Node *p_player);
	void show_guide();

	// The Graph view: the shown tracks' numbers as curves under the ruler, instead of key rows.
	void set_graph_view(bool p_graph);
	int get_graph_curve_count() const;
	bool is_graph_view() const;
	AsosdotGraphEditor *get_graph_editor() const { return graph; }
	// The node a track's path names: the element's node, then the path below it.
	Node *get_track_node(const NodePath &p_path) const;

	// The time selection: a key inside it changes the motion around the playhead with a falloff.
	const MotionTimeSelection &get_time_selection() const { return time_selection; }
	void set_time_selection_value(const MotionTimeSelection &p_selection);
	void set_time_selection(double p_ramp_in, double p_hold_in, double p_hold_out, double p_ramp_out);
	void clear_time_selection();
	// Puts one of the four handles (MotionTimeSelection::Handle) at the playhead; without a
	// selection, makes one there: a hold at the playhead with half-second ramps.
	void time_selection_edge_at_playhead(int p_handle);
	// Widens (positive) or narrows the ramps by p_amount seconds, snapped to frames (at least one
	// frame), the hold staying where it is. p_side: -1 both ramps, 0 the one before the hold, 1 the
	// one after it.
	void change_time_selection_falloff(double p_amount, int p_side = -1);
	PackedFloat64Array get_time_selection_times() const;
	void set_time_selection_shape(int p_shape);
	int get_time_selection_shape() const { return time_selection.shape; }
	float get_falloff_weight(double p_time) const { return time_selection.weight(p_time); }
	// Hold, Rest, Smooth or Thin over the time selection (or all of it without one), on the
	// tracks the timeline shows. One undo step.
	void time_selection_operation(int p_operation);
	// Smooth motion between the keys of every track in the cutscene, the keys staying as they are,
	// and stops kept still. One undo step.
	void auto_smooth();
	// Stops what the timeline shows across the time selection's hold, easing in and out through its
	// ramps. Without a time selection, makes one first: a half-second stop from the playhead.
	void stop_motion();

	Dictionary get_layout() const;
	void set_layout(const Dictionary &p_layout);

	MotionWorkspace();
	~MotionWorkspace();
};

/**************************************************************************/
/*  motion_player.h                                                       */
/**************************************************************************/
/*  Asosdot: plays a MotionAnimation (.maa cutscene) in a level.          */
/**************************************************************************/

#pragma once

#include "motion_animation.h"

#include "scene/main/node.h"

class AnimationPlayer;
class Camera3D;
class CanvasLayer;
class Label;
class LabelSettings;
class Node3D;

// Plays a cutscene in the level it's in: finds the cutscene's elements from its context
// node (or is given them with bind()), makes what the cutscene owns (cameras, points,
// instances of scenes), plays the animation, the shots, the sounds, the subtitles and
// the on/off switches, and when it ends puts back what it changed and gives the screen
// back to the camera that had it.
class MotionPlayer : public Node {
	GDCLASS(MotionPlayer, Node);

public:
	enum ProcessCallback {
		PROCESS_IDLE,
		PROCESS_PHYSICS,
	};

	enum State {
		STATE_STOPPED,
		STATE_PLAYING,
		STATE_PAUSED,
		STATE_BLENDING_OUT,
	};

private:
	enum RestoreKind {
		RESTORE_PROPERTY,
		RESTORE_TRANSFORM,
		RESTORE_BONE,
		RESTORE_BLEND_SHAPE,
		RESTORE_PROCESS_MODE,
		RESTORE_MIXER,
		RESTORE_CAMERA, // In the editor preview: whether a camera was the current one.
	};

	struct Restore {
		RestoreKind kind = RESTORE_PROPERTY;
		ObjectID object;
		Vector<StringName> property;
		int index = -1;
		Variant a;
		Variant b;
		Variant c;
	};

	struct ElementState {
		StringName name;
		ObjectID node;
		bool owned = false;
		bool restore = true;
	};

	struct Shot {
		double start = 0.0;
		StringName camera;
		double blend = 0.0;
		double blend_curve = -2.0;
	};

	struct SoundClip {
		double start = 0.0;
		double end = 0.0;
		double clip_in = 0.0;
		Ref<Resource> stream;
		StringName attach;
		bool positional = true;
		Vector3 offset;
		float volume_db = 0.0;
		float pitch_scale = 1.0;
		float unit_size = 10.0;
		float max_distance = 0.0;
		StringName bus;
		double fade_in = 0.0;
		double fade_out = 0.0;
		ObjectID player;
	};

	// Settings.
	Ref<MotionAnimation> motion;
	NodePath context = NodePath("..");
	bool autoplay = false;
	double speed_scale = 1.0;
	ProcessCallback process_callback = PROCESS_IDLE;
	bool skippable = true;
	StringName skip_action = StringName("ui_cancel");
	double skip_hold_time = 0.0;
	bool restore_camera = true;
	double camera_blend_out = 0.0;
	bool show_subtitles = true;
	Ref<LabelSettings> subtitle_settings;
	int subtitle_layer = 100;
	bool free_when_finished = false;
	HashMap<StringName, ObjectID> bindings;

	// The editor preview (the Motion tab): plays over the edited scene, starts paused, stays at the
	// end instead of finishing, and keeps the cutscene's own nodes between rebuilds, so they can be
	// selected and moved.
	bool editor_preview = false;
	bool exiting_tree = false;
	HashMap<StringName, ObjectID> kept_owned;

	// Playback.
	State state = STATE_STOPPED;
	bool play_on_ready = false;
	double time = 0.0;
	ObjectID context_id;
	AnimationPlayer *mixer = nullptr;
	Ref<Animation> playback;
	Node3D *stage = nullptr;
	ObjectID stage_id;
	LocalVector<ElementState> elements;
	HashMap<StringName, int> element_index;
	PackedStringArray missing;
	LocalVector<Restore> restores;
	HashSet<String> restore_keys;
	LocalVector<int> skip_tracks;
	LocalVector<Shot> shots;
	LocalVector<SoundClip> sounds;
	LocalVector<int> switch_states;
	ObjectID previous_camera;
	int current_shot = -1;
	int current_subtitle = -1;
	double skip_held = 0.0;
	bool skipped_end = false;

	// The camera that glides from one shot to the next, or back to the game's camera.
	Camera3D *blend_camera = nullptr;
	ObjectID blend_from;
	ObjectID blend_to;
	ObjectID blend_still;
	double blend_elapsed = 0.0;
	double blend_time = 0.0;
	double blend_curve = -2.0;
	bool blending = false;

	CanvasLayer *subtitle_canvas = nullptr;
	Label *subtitle_label = nullptr;

	Node *_get_context() const;
	Node *_get_element(const StringName &p_name) const;
	Node *_resolve_element(const Dictionary &p_element, Node *p_context);
	Node *_make_owned(const Dictionary &p_element, Node *p_context);
	NodePath _rewrite_path(const NodePath &p_path, Node *p_context, bool *r_missing) const;
	void _remember(RestoreKind p_kind, Object *p_object, const Vector<StringName> &p_property = Vector<StringName>(), int p_index = -1);
	void _remember_track(int p_track, Node *p_context);
	void _restore_all(bool p_values);

	void _apply_shot(bool p_allow_blend);
	void _start_blend(Camera3D *p_from, Camera3D *p_to, double p_time, double p_curve);
	void _update_blend(double p_delta);
	void _update_sounds();
	void _free_sounds();
	void _update_subtitle();
	void _update_switches();
	void _update_lanes(bool p_allow_blend);
	void _emit_markers(double p_from, double p_to, bool p_inclusive_from);
	void _fire_skip_events(double p_from, double p_to);

	void _begin(Node *p_context, double p_from, State p_state);
	void _process_frame(double p_delta);
	void _end(bool p_skipped);
	void _finish_now(bool p_skipped);
	void _cleanup(bool p_restore_camera);
	void _set_processing(bool p_enable);

protected:
	void _notification(int p_what);
	virtual void input(const Ref<InputEvent> &p_event) override;
	static void _bind_methods();

public:
	void set_motion(const Ref<MotionAnimation> &p_motion);
	Ref<MotionAnimation> get_motion() const;
	void set_context(const NodePath &p_context);
	NodePath get_context() const;
	void set_autoplay(bool p_autoplay);
	bool is_autoplay() const;
	void set_speed_scale(double p_scale);
	double get_speed_scale() const;
	void set_process_callback(ProcessCallback p_callback);
	ProcessCallback get_process_callback() const;
	void set_skippable(bool p_skippable);
	bool is_skippable() const;
	void set_skip_action(const StringName &p_action);
	StringName get_skip_action() const;
	void set_skip_hold_time(double p_time);
	double get_skip_hold_time() const;
	void set_restore_camera(bool p_restore);
	bool is_restoring_camera() const;
	void set_camera_blend_out(double p_time);
	double get_camera_blend_out() const;
	void set_show_subtitles(bool p_show);
	bool is_showing_subtitles() const;
	void set_subtitle_settings(const Ref<LabelSettings> &p_settings);
	Ref<LabelSettings> get_subtitle_settings() const;
	void set_subtitle_layer(int p_layer);
	int get_subtitle_layer() const;
	void set_free_when_finished(bool p_free);
	bool is_freeing_when_finished() const;

	void bind(const StringName &p_element, Node *p_node);
	void unbind(const StringName &p_element);
	void clear_bindings();
	Dictionary get_bindings() const;

	void play(double p_from = -1.0);
	void pause();
	void stop();
	void seek(double p_time);
	void skip();

	bool is_playing() const;
	bool is_active() const;
	State get_state() const;
	double get_time() const;
	double get_length() const;
	int get_current_shot() const;
	Camera3D *get_shot_camera() const;
	Node *get_element_node(const StringName &p_element) const;
	PackedStringArray get_missing_elements() const;
	AnimationPlayer *get_animation_player() const;

	// The Motion tab's preview. Not for games.
	void set_editor_preview(bool p_preview);
	bool is_editor_preview() const { return editor_preview; }
	// Starts or rebuilds the preview, paused at p_time, after the cutscene changed.
	void preview_rebuild(double p_time);
	// Puts the scene back and frees what the cutscene made.
	void preview_end();
	// The animated values at another time, for motion paths and onion skins: nothing else moves
	// (no sounds, shots, subtitles). preview_sample_done() puts the values back at the playhead.
	void preview_sample(double p_time);
	void preview_sample_done();
	// The value something had before the preview changed it, or an empty Variant if the preview
	// doesn't know it. p_property is "position", "rotation" or "scale" for a Node3D's transform
	// or (with p_index) a bone's pose, "blend_shape" (with p_index) for a mesh's blend shape, and
	// a property path otherwise.
	Variant preview_get_original(Object *p_object, const Vector<StringName> &p_property, int p_index = -1) const;
	int get_current_subtitle() const { return current_subtitle; }

	static MotionPlayer *play_motion(const Ref<MotionAnimation> &p_motion, Node *p_context, const Dictionary &p_bindings = Dictionary());
	static MotionPlayer *play_file(const String &p_path, Node *p_context, const Dictionary &p_bindings = Dictionary());

	MotionPlayer();
	~MotionPlayer();
};

VARIANT_ENUM_CAST(MotionPlayer::ProcessCallback);
VARIANT_ENUM_CAST(MotionPlayer::State);

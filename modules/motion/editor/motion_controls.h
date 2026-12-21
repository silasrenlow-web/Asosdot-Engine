/**************************************************************************/
/*  motion_controls.h                                                     */
/**************************************************************************/
/*  Asosdot: rig controls, motion paths and onion skins in the Motion tab. */
/**************************************************************************/

#pragma once

#include "motion_rig.h"

#include "editor/scene/3d/skeleton_3d_editor_plugin.h"
#include "scene/gui/box_container.h"

class Button;
class Camera3D;
class Label;
class LineEdit;
class MotionWorkspace;
class StandardMaterial3D;
class Tree;
class TreeItem;

// The character being posed (an actor element): its rig controls in a list, as handles in the
// viewer, its blend shapes as sliders. Also the motion path of what is selected and the onion
// skin of the character's pose before and after the playhead.
class MotionControls : public VBoxContainer, public SkeletonRigDisplay {
	GDCLASS(MotionControls, VBoxContainer);

	MotionWorkspace *workspace = nullptr;
	bool active = false;
	MotionRig rig;
	StringName actor;

	Label *header = nullptr;
	LocalVector<Button *> part_buttons; // All, then each part.
	int part_filter = -1;
	LineEdit *filter = nullptr;
	Tree *tree = nullptr;
	Label *hint = nullptr;
	bool updating = false;
	uint32_t listed_hash = 0;
	uint32_t selection_hash = 0;
	// The skeleton editor shows a skeleton a moment after it is selected: its gizmo is put on the
	// selected bones once it does.
	ObjectID refreshed_skeleton;
	// get_skeleton() is asked once per track when the timeline lists them: the search is kept.
	mutable ObjectID cached_actor_node;
	mutable ObjectID cached_skeleton;

	struct Slider {
		ObjectID mesh;
		int shape = -1;
		String name;
	};
	LocalVector<Slider> sliders;
	bool slider_editing = false;
	String slider_name;

	Ref<StandardMaterial3D> handle_material;
	static constexpr int ROW_ACTOR = -1000000;

	// The motion path and onion skin, drawn in the scene while the tab is open.
	bool show_path = true;
	bool show_onion = false;
	int onion_count = 3;
	int onion_step = 4; // Frames between ghosts.
	struct PathTarget {
		ObjectID skeleton;
		int bone = -1;
		ObjectID node;
		Color color;
		LocalVector<Vector3> points;
		LocalVector<double> key_times;
	};
	LocalVector<PathTarget> path_targets;
	double path_step = 1.0 / 30.0;
	// The path is sampled over a few frames: the next point, of how many.
	int path_next = 0;
	int path_count = 0;
	uint32_t path_hash = 0;
	uint64_t path_version = 0;
	struct Ghost {
		double offset = 0.0;
		LocalVector<Vector3> lines;
	};
	LocalVector<Ghost> ghosts;
	double onion_time = -1.0;
	uint64_t onion_version = 0;
	uint64_t onion_msec = 0;
	uint64_t path_msec = 0;
	double drawn_playhead = -1.0;

	Skeleton3D *_find_skeleton(Node *p_actor) const;
	void _update_list(bool p_force);
	void _select_rows();
	void _tree_selected();
	void _tree_edited();
	void _part_pressed(int p_part);
	void _filter_changed(const String &p_text);
	bool _passes_filter(const String &p_name, MotionRig::BodyPart p_part) const;
	Color _control_color(const MotionRig::Control &p_control, bool p_selected) const;
	float _bone_size(Skeleton3D *p_skeleton, int p_bone) const;

	void _set_ik(int p_control, bool p_on);
	void _key_influence(SkeletonModifier3D *p_modifier, float p_from, float p_to);
	void _slider_changed(int p_slider, float p_value);

	void _collect_path_targets(LocalVector<PathTarget> &r_targets) const;
	void _sample_paths();
	bool _continue_paths();
	void _sample_onion();
	void _redraw_overlay();

protected:
	void _notification(int p_what);
	static void _bind_methods();

public:
	void set_workspace(MotionWorkspace *p_workspace) { workspace = p_workspace; }
	void set_active(bool p_active);

	// The actor element being posed.
	void set_actor(const StringName &p_element);
	StringName get_actor() const { return actor; }
	Skeleton3D *get_skeleton() const;
	// The actor element around a node, or an empty name.
	StringName find_actor_of(Node *p_node) const;

	// Once a frame while the tab is open.
	void update();
	// The cutscene or the playhead changed: the path and the ghosts follow.
	void queue_path_update();
	void free_path_view();
	// Draws the motion paths and the onion skin over a viewer.
	void draw_overlay(Control *p_overlay, Camera3D *p_camera);

	// The tracks the timeline shows for the posed actor: those of the selected controls, or
	// all when none is selected. Keys are track paths without their property.
	bool has_selected_controls() const;
	bool is_track_of_selected(const NodePath &p_track_path) const;

	void set_show_path(bool p_show);
	bool is_showing_path() const { return show_path; }
	void set_show_onion(bool p_show);
	bool is_showing_onion() const { return show_onion; }

	// For scripts and tests: each control as "name:kind:part".
	PackedStringArray get_control_names() const;
	void select_control(const String &p_name);
	void set_control_ik(const String &p_name, bool p_on);
	PackedVector3Array get_path_points(int p_target) const;
	PackedFloat64Array get_path_key_times(int p_target) const;
	int get_ghost_count() const { return ghosts.size(); }

	// SkeletonRigDisplay.
	virtual bool rig_display_covers(const Skeleton3D *p_skeleton) const override;
	virtual bool rig_is_control(const Skeleton3D *p_skeleton, int p_bone) const override;
	virtual void rig_draw(EditorNode3DGizmo *p_gizmo, Skeleton3D *p_skeleton) override;

	MotionControls();
	~MotionControls();
};

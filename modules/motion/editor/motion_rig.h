/**************************************************************************/
/*  motion_rig.h                                                          */
/**************************************************************************/
/*  Asosdot: the rig controls of a character, for the Motion tab.         */
/**************************************************************************/

#pragma once

#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"
#include "scene/3d/skeleton_modifier_3d.h"

class Node3D;
class Skeleton3D;

// What an animator poses on a character: the controls of its rig, found from what its
// skeleton's modifiers say (SkeletonModifier3D::get_rig_links). Bones a modifier drives are
// not controls; the bones and nodes that drive them are. A skeleton without modifiers is
// posed bone by bone, so every bone is a control.
class MotionRig {
public:
	enum ControlKind {
		CONTROL_IK, // Moves a chain (a hand, a foot).
		CONTROL_POLE, // Aims a chain's bend (an elbow, a knee).
		CONTROL_TARGET, // Copied or looked at by one bone (an eye target, a copied bone).
		CONTROL_FK, // A bone turned by hand.
	};

	enum BodyPart {
		PART_BODY,
		PART_ARMS,
		PART_HANDS,
		PART_LEGS,
		PART_FACE,
		PART_OTHER,
		PART_MAX,
	};

	enum Side {
		SIDE_CENTER,
		SIDE_LEFT,
		SIDE_RIGHT,
	};

	struct Control {
		String name;
		ControlKind kind = CONTROL_FK;
		BodyPart part = PART_OTHER;
		Side side = SIDE_CENTER;
		int bone = -1; // A bone of the skeleton, or -1 for a node control.
		ObjectID node; // A Node3D control (an IK target that isn't a bone).
		ObjectID modifier; // The modifier it drives, for IK and poles.
		Vector<int> chain; // The bones it drives.
	};

private:
	ObjectID skeleton_id;
	LocalVector<Control> controls;
	HashMap<int, int> bone_controls;
	HashMap<ObjectID, int> node_controls;
	HashSet<int> driven;
	uint32_t state_hash = 0;

	static uint32_t _state_hash(Skeleton3D *p_skeleton);
	void _add(const Control &p_control);

public:
	static BodyPart guess_part(const String &p_name);
	static Side guess_side(const String &p_name);
	static String get_part_name(BodyPart p_part);
	static String get_kind_name(ControlKind p_kind);
	// Mechanism bones of Blender and other rigs, not meant to be posed by hand.
	static bool is_mechanism_bone(const String &p_name);

	// Finds the controls again when the skeleton, its modifiers or which of them are on changed.
	// Returns true when the controls changed.
	bool update(Skeleton3D *p_skeleton);
	void clear();

	Skeleton3D *get_skeleton() const;
	int get_control_count() const { return controls.size(); }
	const Control &get_control(int p_index) const { return controls[p_index]; }
	int find_bone_control(int p_bone) const;
	int find_node_control(ObjectID p_node) const;
	bool is_driven(int p_bone) const { return driven.has(p_bone); }
	// The modifiers on this skeleton.
	static LocalVector<SkeletonModifier3D *> get_modifiers(Skeleton3D *p_skeleton);
};

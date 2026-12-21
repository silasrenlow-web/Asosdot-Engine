/**************************************************************************/
/*  motion_rig.cpp                                                        */
/**************************************************************************/
/*  Asosdot: the rig controls of a character, for the Motion tab.         */
/**************************************************************************/

#include "motion_rig.h"

#include "scene/3d/node_3d.h"
#include "scene/3d/skeleton_3d.h"

namespace {

// The words of a bone name: "mixamorig:LeftForeArm" is mixamorig, left, fore, arm; "hand_ik.L" is
// hand, ik, l.
Vector<String> name_words(const String &p_name) {
	Vector<String> words;
	String word;
	for (int i = 0; i < p_name.length(); i++) {
		const char32_t c = p_name[i];
		const bool letter = is_ascii_alphabet_char(c);
		const bool upper = is_ascii_upper_case(c);
		const bool prev_lower = i > 0 && is_ascii_lower_case(p_name[i - 1]);
		if (!letter || (upper && prev_lower)) {
			if (!word.is_empty()) {
				words.push_back(word);
				word = String();
			}
			if (!letter) {
				continue;
			}
		}
		word += String::chr(c).to_lower();
	}
	if (!word.is_empty()) {
		words.push_back(word);
	}
	return words;
}

// A word is one of these, or one of these with an ending (arms, eyes, toes, fingers).
bool has_word(const Vector<String> &p_words, const char *const *p_list) {
	for (const String &word : p_words) {
		for (int i = 0; p_list[i]; i++) {
			const String item = p_list[i];
			if (word == item || (word.begins_with(item) && word.length() <= item.length() + 2)) {
				return true;
			}
		}
	}
	return false;
}

} // namespace

MotionRig::BodyPart MotionRig::guess_part(const String &p_name) {
	const Vector<String> words = name_words(p_name);
	static const char *const face[] = { "head", "neck", "eye", "jaw", "brow", "eyebrow", "lip", "mouth", "tongue", "cheek", "ear", "nose", "teeth", "tooth", "lid", "eyelid", "chin", "face", nullptr };
	static const char *const fingers[] = { "finger", "thumb", "index", "middle", "ring", "pinky", "little", "palm", "metacarpal", nullptr };
	static const char *const arms[] = { "arm", "forearm", "upperarm", "lowerarm", "elbow", "shoulder", "clavicle", "clav", "hand", "wrist", nullptr };
	static const char *const legs[] = { "leg", "upleg", "thigh", "knee", "foot", "toe", "shin", "calf", "ankle", "heel", nullptr };
	static const char *const body[] = { "spine", "hip", "hips", "pelvis", "chest", "torso", "root", "body", "waist", "belly", "abdomen", "back", "cog", "master", "main", "torso", nullptr };
	if (has_word(words, fingers)) {
		return PART_HANDS;
	}
	if (has_word(words, face)) {
		return PART_FACE;
	}
	if (has_word(words, arms)) {
		return PART_ARMS;
	}
	if (has_word(words, legs)) {
		return PART_LEGS;
	}
	if (has_word(words, body)) {
		return PART_BODY;
	}
	return PART_OTHER;
}

MotionRig::Side MotionRig::guess_side(const String &p_name) {
	const Vector<String> words = name_words(p_name);
	for (int i = 0; i < words.size(); i++) {
		const String &word = words[i];
		// "l" and "r" only as a word of their own at the start or the end (hand.L, L_hand).
		const bool edge = i == 0 || i == words.size() - 1;
		if (word == "left" || (edge && word == "l")) {
			return SIDE_LEFT;
		}
		if (word == "right" || (edge && word == "r")) {
			return SIDE_RIGHT;
		}
	}
	return SIDE_CENTER;
}

String MotionRig::get_part_name(BodyPart p_part) {
	switch (p_part) {
		case PART_BODY:
			return TTR("Body");
		case PART_ARMS:
			return TTR("Arms");
		case PART_HANDS:
			return TTR("Hands");
		case PART_LEGS:
			return TTR("Legs");
		case PART_FACE:
			return TTR("Face");
		default:
			return TTR("Other");
	}
}

String MotionRig::get_kind_name(ControlKind p_kind) {
	switch (p_kind) {
		case CONTROL_IK:
			return "IK";
		case CONTROL_POLE:
			return TTR("pole");
		case CONTROL_TARGET:
			return TTR("target");
		default:
			return "FK";
	}
}

bool MotionRig::is_mechanism_bone(const String &p_name) {
	const Vector<String> words = name_words(p_name);
	static const char *const mechanism[] = { "mch", "org", "def", "vis", "tgt", "helper", "twist", nullptr };
	for (const String &word : words) {
		for (int i = 0; mechanism[i]; i++) {
			if (word == mechanism[i]) {
				return true;
			}
		}
	}
	return false;
}

LocalVector<SkeletonModifier3D *> MotionRig::get_modifiers(Skeleton3D *p_skeleton) {
	LocalVector<SkeletonModifier3D *> result;
	if (!p_skeleton) {
		return result;
	}
	for (int i = 0; i < p_skeleton->get_child_count(); i++) {
		SkeletonModifier3D *modifier = Object::cast_to<SkeletonModifier3D>(p_skeleton->get_child(i));
		if (modifier) {
			result.push_back(modifier);
		}
	}
	return result;
}

uint32_t MotionRig::_state_hash(Skeleton3D *p_skeleton) {
	uint32_t hash = hash_murmur3_one_64(uint64_t(p_skeleton->get_instance_id()));
	hash = hash_murmur3_one_32(p_skeleton->get_bone_count(), hash);
	for (SkeletonModifier3D *modifier : get_modifiers(p_skeleton)) {
		hash = hash_murmur3_one_64(uint64_t(modifier->get_instance_id()), hash);
		// Turned off (FK), a solver's bones are posed by hand.
		hash = hash_murmur3_one_32(modifier->is_active() && modifier->get_influence() > 0.001 ? 1 : 0, hash);
	}
	return hash;
}

void MotionRig::_add(const Control &p_control) {
	if (p_control.bone >= 0) {
		const int *existing = bone_controls.getptr(p_control.bone);
		if (existing) {
			// A bone that is both an IK target and a pole stays what it was first; an IK target
			// is more than an FK bone.
			Control &control = controls[*existing];
			if (control.kind == CONTROL_FK || (control.kind == CONTROL_TARGET && p_control.kind == CONTROL_IK)) {
				control.kind = p_control.kind;
				control.modifier = p_control.modifier;
				control.chain = p_control.chain;
			}
			return;
		}
		bone_controls[p_control.bone] = controls.size();
	} else if (p_control.node.is_valid()) {
		if (node_controls.has(p_control.node)) {
			return;
		}
		node_controls[p_control.node] = controls.size();
	} else {
		return;
	}
	controls.push_back(p_control);
}

void MotionRig::clear() {
	skeleton_id = ObjectID();
	controls.clear();
	bone_controls.clear();
	node_controls.clear();
	driven.clear();
	state_hash = 0;
}

bool MotionRig::update(Skeleton3D *p_skeleton) {
	if (!p_skeleton) {
		const bool had = skeleton_id.is_valid();
		clear();
		return had;
	}
	const uint32_t hash = _state_hash(p_skeleton);
	if (p_skeleton->get_instance_id() == skeleton_id && hash == state_hash) {
		return false;
	}
	clear();
	skeleton_id = p_skeleton->get_instance_id();
	state_hash = hash;

	struct Pending {
		SkeletonModifier3D::RigLink link;
		SkeletonModifier3D *modifier = nullptr;
	};
	LocalVector<Pending> pending;
	const LocalVector<SkeletonModifier3D *> modifiers = get_modifiers(p_skeleton);
	for (SkeletonModifier3D *modifier : modifiers) {
		LocalVector<SkeletonModifier3D::RigLink> links;
		modifier->get_rig_links(links);
		const bool on = modifier->is_active() && modifier->get_influence() > 0.001;
		for (const SkeletonModifier3D::RigLink &link : links) {
			if (link.role == SkeletonModifier3D::RIG_ROLE_FOLLOW) {
				continue;
			}
			if (on) {
				for (int bone : link.driven) {
					driven.insert(bone);
				}
			}
			pending.push_back({ link, modifier });
		}
	}

	// The controls: what drives the driven bones.
	for (const Pending &entry : pending) {
		const SkeletonModifier3D::RigLink &link = entry.link;
		Control control;
		control.modifier = entry.modifier->get_instance_id();
		control.chain = link.driven;
		if (link.role == SkeletonModifier3D::RIG_ROLE_POLE) {
			control.kind = CONTROL_POLE;
		} else {
			control.kind = link.driven.size() >= 2 ? CONTROL_IK : CONTROL_TARGET;
		}
		int bone = link.control_bone;
		Node3D *node = nullptr;
		if (bone < 0 && !link.control_node.is_empty()) {
			Node *target = entry.modifier->get_node_or_null(link.control_node);
			// A node that follows a bone (a ModifierBoneTarget3D): posing the bone moves it.
			SkeletonModifier3D *follower = Object::cast_to<SkeletonModifier3D>(target);
			if (follower && follower->get_skeleton() == p_skeleton) {
				LocalVector<SkeletonModifier3D::RigLink> follow_links;
				follower->get_rig_links(follow_links);
				for (const SkeletonModifier3D::RigLink &follow : follow_links) {
					if (follow.role == SkeletonModifier3D::RIG_ROLE_FOLLOW && follow.control_bone >= 0) {
						bone = follow.control_bone;
					}
				}
			}
			if (bone < 0) {
				node = Object::cast_to<Node3D>(target);
			}
		}
		if (bone >= 0 && bone < p_skeleton->get_bone_count()) {
			if (driven.has(bone)) {
				continue; // Driven itself: a mechanism between solvers.
			}
			control.bone = bone;
			control.name = p_skeleton->get_bone_name(bone);
		} else if (node && node != p_skeleton) {
			control.node = node->get_instance_id();
			control.name = node->get_name();
		} else {
			continue;
		}
		control.part = guess_part(control.name);
		control.side = guess_side(control.name);
		if (control.part == PART_OTHER && !control.chain.is_empty()) {
			// Named oddly: go by the bones it drives.
			control.part = guess_part(p_skeleton->get_bone_name(control.chain[control.chain.size() - 1]));
		}
		_add(control);
	}

	// Bones posed by hand: neither driven nor mechanism. Without any modifier every bone is one.
	const bool rigged = !pending.is_empty();
	for (int bone = 0; bone < p_skeleton->get_bone_count(); bone++) {
		if (driven.has(bone) || bone_controls.has(bone)) {
			continue;
		}
		const String name = p_skeleton->get_bone_name(bone);
		if (rigged && is_mechanism_bone(name)) {
			continue;
		}
		Control control;
		control.kind = CONTROL_FK;
		control.bone = bone;
		control.name = name;
		control.part = guess_part(name);
		control.side = guess_side(name);
		_add(control);
	}
	return true;
}

Skeleton3D *MotionRig::get_skeleton() const {
	return ObjectDB::get_instance<Skeleton3D>(skeleton_id);
}

int MotionRig::find_bone_control(int p_bone) const {
	const int *found = bone_controls.getptr(p_bone);
	return found ? *found : -1;
}

int MotionRig::find_node_control(ObjectID p_node) const {
	const int *found = node_controls.getptr(p_node);
	return found ? *found : -1;
}

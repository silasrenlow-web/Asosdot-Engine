/**************************************************************************/
/*  motion_controls.cpp                                                   */
/**************************************************************************/
/*  Asosdot: rig controls, motion paths and onion skins in the Motion tab. */
/**************************************************************************/

#include "motion_controls.h"

#include "../motion_player.h"
#include "motion_timeline.h"
#include "motion_workspace.h"

#include "core/input/input.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/os/os.h"
#include "editor/editor_node.h"
#include "editor/editor_string_names.h"
#include "editor/scene/3d/node_3d_editor_gizmos.h"
#include "editor/scene/3d/node_3d_editor_plugin.h"
#include "editor/themes/editor_scale.h"
#include "scene/3d/camera_3d.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/3d/skeleton_3d.h"
#include "scene/gui/button.h"
#include "scene/gui/flow_container.h"
#include "scene/gui/label.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/tree.h"
#include "scene/resources/material.h"

namespace {

Ref<StandardMaterial3D> make_overlay_material() {
	Ref<StandardMaterial3D> material;
	material.instantiate();
	material->set_shading_mode(BaseMaterial3D::SHADING_MODE_UNSHADED);
	material->set_transparency(BaseMaterial3D::TRANSPARENCY_ALPHA);
	material->set_flag(BaseMaterial3D::FLAG_DISABLE_DEPTH_TEST, true);
	material->set_flag(BaseMaterial3D::FLAG_ALBEDO_FROM_VERTEX_COLOR, true);
	material->set_flag(BaseMaterial3D::FLAG_SRGB_VERTEX_COLOR, true);
	material->set_render_priority(Material::RENDER_PRIORITY_MAX);
	return material;
}

void add_circle(Vector<Vector3> &r_lines, const Vector3 &p_center, const Vector3 &p_a, const Vector3 &p_b, float p_radius, int p_segments = 24) {
	for (int i = 0; i < p_segments; i++) {
		const float a0 = Math::TAU * i / p_segments;
		const float a1 = Math::TAU * (i + 1) / p_segments;
		r_lines.push_back(p_center + (p_a * Math::cos(a0) + p_b * Math::sin(a0)) * p_radius);
		r_lines.push_back(p_center + (p_a * Math::cos(a1) + p_b * Math::sin(a1)) * p_radius);
	}
}

void add_box(Vector<Vector3> &r_lines, const Transform3D &p_xform, float p_half) {
	Vector3 corners[8];
	for (int i = 0; i < 8; i++) {
		corners[i] = p_xform.xform(Vector3(i & 1 ? p_half : -p_half, i & 2 ? p_half : -p_half, i & 4 ? p_half : -p_half));
	}
	static const int edges[12][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
	for (int i = 0; i < 12; i++) {
		r_lines.push_back(corners[edges[i][0]]);
		r_lines.push_back(corners[edges[i][1]]);
	}
}

void add_diamond(Vector<Vector3> &r_lines, const Transform3D &p_xform, float p_size) {
	const Vector3 points[6] = {
		p_xform.xform(Vector3(p_size, 0, 0)), p_xform.xform(Vector3(-p_size, 0, 0)),
		p_xform.xform(Vector3(0, p_size, 0)), p_xform.xform(Vector3(0, -p_size, 0)),
		p_xform.xform(Vector3(0, 0, p_size)), p_xform.xform(Vector3(0, 0, -p_size))
	};
	for (int a = 0; a < 2; a++) {
		for (int b = 2; b < 6; b++) {
			r_lines.push_back(points[a]);
			r_lines.push_back(points[b]);
		}
	}
	for (int a = 2; a < 4; a++) {
		for (int b = 4; b < 6; b++) {
			r_lines.push_back(points[a]);
			r_lines.push_back(points[b]);
		}
	}
}

} // namespace

/// The posed actor.

Skeleton3D *MotionControls::_find_skeleton(Node *p_actor) const {
	if (!p_actor) {
		return nullptr;
	}
	if (Skeleton3D *own = Object::cast_to<Skeleton3D>(p_actor)) {
		return own;
	}
	// The biggest skeleton in it: a character, not the skeleton of a prop it holds.
	Skeleton3D *best = nullptr;
	for (const Variant &found : p_actor->find_children("*", "Skeleton3D", true, false)) {
		Skeleton3D *skeleton = Object::cast_to<Skeleton3D>(found.get_validated_object());
		if (skeleton && (!best || skeleton->get_bone_count() > best->get_bone_count())) {
			best = skeleton;
		}
	}
	return best;
}

Skeleton3D *MotionControls::get_skeleton() const {
	if (!workspace || String(actor).is_empty()) {
		return nullptr;
	}
	Node *node = workspace->get_element_node(actor);
	if (!node) {
		return nullptr;
	}
	if (cached_actor_node == node->get_instance_id()) {
		Skeleton3D *skeleton = ObjectDB::get_instance<Skeleton3D>(cached_skeleton);
		if (skeleton && (skeleton == node || node->is_ancestor_of(skeleton))) {
			return skeleton;
		}
	}
	Skeleton3D *skeleton = _find_skeleton(node);
	cached_actor_node = node->get_instance_id();
	cached_skeleton = skeleton ? skeleton->get_instance_id() : ObjectID();
	return skeleton;
}

StringName MotionControls::find_actor_of(Node *p_node) const {
	Ref<MotionAnimation> motion = workspace ? workspace->get_motion() : Ref<MotionAnimation>();
	if (motion.is_null() || !p_node) {
		return StringName();
	}
	// The nearest actor around the node: a character riding in another actor is its own.
	StringName found;
	Node *found_node = nullptr;
	for (int i = 0; i < motion->get_item_count(MotionAnimation::LIST_ELEMENTS); i++) {
		if (int(motion->get_item_field(MotionAnimation::LIST_ELEMENTS, i, "kind")) != MotionAnimation::KIND_ACTOR) {
			continue;
		}
		const StringName name = motion->get_item_field(MotionAnimation::LIST_ELEMENTS, i, "name");
		Node *node = workspace->get_element_node(name);
		if (node && (node == p_node || node->is_ancestor_of(p_node)) && (!found_node || found_node->is_ancestor_of(node))) {
			found = name;
			found_node = node;
		}
	}
	return found;
}

void MotionControls::set_actor(const StringName &p_element) {
	if (actor == p_element) {
		return;
	}
	Skeleton3D *old = get_skeleton();
	actor = p_element;
	rig.clear();
	listed_hash = 0;
	selection_hash = 0;
	path_hash = 0;
	onion_time = -1.0;
	if (old) {
		old->update_gizmos();
	}
	update();
	if (Skeleton3D *skeleton = get_skeleton()) {
		skeleton->update_gizmos();
	}
	if (Skeleton3DEditor::get_singleton()) {
		Skeleton3DEditor::get_singleton()->refresh_edit_mode();
	}
}

void MotionControls::set_active(bool p_active) {
	active = p_active;
	Skeleton3DGizmoPlugin::set_rig_display(active ? this : nullptr);
	if (Skeleton3D *skeleton = get_skeleton()) {
		skeleton->update_gizmos();
	}
	if (Skeleton3DEditor::get_singleton()) {
		Skeleton3DEditor::get_singleton()->refresh_edit_mode();
	}
	if (!active) {
		free_path_view();
	}
}

/// The list.

bool MotionControls::_passes_filter(const String &p_name, MotionRig::BodyPart p_part) const {
	if (part_filter >= 0 && int(p_part) != part_filter) {
		return false;
	}
	const String text = filter->get_text().strip_edges();
	return text.is_empty() || p_name.containsn(text);
}

Color MotionControls::_control_color(const MotionRig::Control &p_control, bool p_selected) const {
	if (p_selected) {
		return Color(1.0, 1.0, 0.85);
	}
	switch (p_control.side) {
		case MotionRig::SIDE_LEFT:
			return Color(0.35, 0.65, 1.0);
		case MotionRig::SIDE_RIGHT:
			return Color(1.0, 0.4, 0.35);
		default:
			return Color(1.0, 0.82, 0.25);
	}
}

void MotionControls::_update_list(bool p_force) {
	Skeleton3D *skeleton = get_skeleton();
	uint32_t hash = hash_murmur3_one_64(skeleton ? uint64_t(skeleton->get_instance_id()) : 0);
	hash = hash_murmur3_one_32(rig.get_control_count(), hash);
	hash = hash_murmur3_one_32(part_filter + 7, hash);
	hash = hash_murmur3_one_32(filter->get_text().hash(), hash);
	for (int i = 0; i < rig.get_control_count(); i++) {
		const MotionRig::Control &control = rig.get_control(i);
		hash = hash_murmur3_one_32(control.name.hash(), hash);
		SkeletonModifier3D *modifier = ObjectDB::get_instance<SkeletonModifier3D>(control.modifier);
		hash = hash_murmur3_one_32(control.kind == MotionRig::CONTROL_IK && modifier && modifier->get_influence() > 0.5 ? 1 : 0, hash);
	}
	if (!p_force && hash == listed_hash) {
		// Sliders follow the playhead.
		for (TreeItem *item = tree->get_root() ? tree->get_root()->get_first_child() : nullptr; item; item = item->get_next()) {
			const int id = item->get_metadata(0);
			if (id < 0 && id != ROW_ACTOR && -id - 1 < int(sliders.size()) && !tree->is_editing()) {
				const Slider &slider = sliders[-id - 1];
				MeshInstance3D *mesh = ObjectDB::get_instance<MeshInstance3D>(slider.mesh);
				if (mesh && slider.shape < mesh->get_blend_shape_count() && !Math::is_equal_approx(item->get_range(1), double(mesh->get_blend_shape_value(slider.shape)))) {
					item->set_range(1, mesh->get_blend_shape_value(slider.shape));
				}
			}
		}
		return;
	}
	listed_hash = hash;
	selection_hash = 0;

	header->set_text(skeleton ? vformat(TTR("Controls: %s"), actor) : TTR("Controls"));
	hint->set_visible(!skeleton);
	hint->set_text(String(actor).is_empty() ? TTR("Select a character (an actor element) to pose its rig.") : TTR("This actor has no Skeleton3D."));

	// Blend shapes of the actor's meshes, as sliders.
	sliders.clear();
	Node *actor_node = workspace->get_element_node(actor);
	if (actor_node) {
		for (const Variant &found : actor_node->find_children("*", "MeshInstance3D", true, false)) {
			MeshInstance3D *mesh = Object::cast_to<MeshInstance3D>(found.get_validated_object());
			if (!mesh || mesh->get_mesh().is_null()) {
				continue;
			}
			for (int i = 0; i < mesh->get_blend_shape_count(); i++) {
				ArrayMesh *array_mesh = Object::cast_to<ArrayMesh>(mesh->get_mesh().ptr());
				const String name = array_mesh ? String(array_mesh->get_blend_shape_name(i)) : itos(i);
				sliders.push_back({ mesh->get_instance_id(), i, name });
			}
		}
	}

	updating = true;
	tree->clear();
	TreeItem *root = tree->create_item();
	const Color dim = get_theme_color(SceneStringName(font_color), SNAME("Label")) * Color(1, 1, 1, 0.5);
	// By part, then by name: no nesting, the chips narrow it.
	LocalVector<int> order;
	for (int i = 0; i < rig.get_control_count(); i++) {
		order.push_back(i);
	}
	for (uint32_t a = 1; a < order.size(); a++) {
		for (uint32_t b = a; b > 0; b--) {
			const MotionRig::Control &x = rig.get_control(order[b - 1]);
			const MotionRig::Control &y = rig.get_control(order[b]);
			if (x.part < y.part || (x.part == y.part && x.name.naturalnocasecmp_to(y.name) <= 0)) {
				break;
			}
			SWAP(order[b - 1], order[b]);
		}
	}
	if (skeleton && actor_node && part_filter < 0 && _passes_filter(String(actor), MotionRig::PART_OTHER)) {
		// The whole character, to move it about.
		TreeItem *item = tree->create_item(root);
		item->set_text(0, vformat(TTR("%s (whole)"), actor));
		item->set_icon(0, get_editor_theme_icon(SNAME("ToolMove")));
		item->set_metadata(0, ROW_ACTOR);
		item->set_text(1, TTR("root"));
		item->set_custom_color(1, dim);
		item->set_tooltip_text(0, TTR("The actor's own node: moves the whole character."));
	}
	for (int index : order) {
		const MotionRig::Control &control = rig.get_control(index);
		if (!_passes_filter(control.name, control.part)) {
			continue;
		}
		TreeItem *item = tree->create_item(root);
		item->set_text(0, control.name);
		item->set_metadata(0, index);
		item->set_custom_color(0, _control_color(control, false).lerp(get_theme_color(SceneStringName(font_color), SNAME("Label")), 0.45));
		item->set_tooltip_text(0, vformat("%s, %s", MotionRig::get_kind_name(control.kind), MotionRig::get_part_name(control.part)));
		SkeletonModifier3D *modifier = ObjectDB::get_instance<SkeletonModifier3D>(control.modifier);
		if (control.kind == MotionRig::CONTROL_IK && modifier) {
			item->set_cell_mode(1, TreeItem::CELL_MODE_CHECK);
			item->set_text(1, "IK");
			item->set_checked(1, modifier->get_influence() > 0.5);
			item->set_editable(1, true);
			item->set_tooltip_text(1, TTR("On: the chain follows this control (IK). Off: its bones are posed by hand (FK).\nSwitching keys the change at the playhead and matches the pose, so nothing jumps."));
		} else {
			item->set_text(1, MotionRig::get_kind_name(control.kind));
			item->set_custom_color(1, dim);
		}
	}
	for (uint32_t i = 0; i < sliders.size(); i++) {
		if (!_passes_filter(sliders[i].name, MotionRig::PART_FACE)) {
			continue;
		}
		MeshInstance3D *mesh = ObjectDB::get_instance<MeshInstance3D>(sliders[i].mesh);
		TreeItem *item = tree->create_item(root);
		item->set_text(0, sliders[i].name);
		item->set_metadata(0, -int(i) - 1);
		item->set_tooltip_text(0, vformat(TTR("Blend shape of %s. Dragging keys it at the playhead."), mesh ? String(mesh->get_name()) : String()));
		item->set_cell_mode(1, TreeItem::CELL_MODE_RANGE);
		item->set_range_config(1, 0.0, 1.0, 0.01);
		item->set_range(1, mesh ? mesh->get_blend_shape_value(sliders[i].shape) : 0.0);
		item->set_editable(1, true);
	}
	updating = false;
	_select_rows();
}

void MotionControls::_select_rows() {
	Skeleton3D *skeleton = get_skeleton();
	if (!skeleton || !tree->get_root()) {
		return;
	}
	const Vector<int> bones = Skeleton3DEditor::get_selected_bones(skeleton);
	const List<Node *> nodes = EditorNode::get_singleton()->get_editor_selection()->get_top_selected_node_list();
	uint32_t hash = 17;
	for (int bone : bones) {
		hash = hash_murmur3_one_32(bone, hash);
	}
	for (Node *node : nodes) {
		hash = hash_murmur3_one_64(uint64_t(node->get_instance_id()), hash);
	}
	if (hash == selection_hash) {
		return;
	}
	selection_hash = hash;
	updating = true;
	TreeItem *first = nullptr;
	for (TreeItem *item = tree->get_root()->get_first_child(); item; item = item->get_next()) {
		const int id = item->get_metadata(0);
		bool on = false;
		if (id == ROW_ACTOR) {
			Node *actor_node = workspace->get_element_node(actor);
			on = actor_node && nodes.find(actor_node);
		} else if (id >= 0) {
			const MotionRig::Control &control = rig.get_control(id);
			on = control.bone >= 0 ? bones.has(control.bone) : (ObjectDB::get_instance<Node>(control.node) && nodes.find(ObjectDB::get_instance<Node>(control.node)));
		}
		if (on) {
			item->select(0);
			first = first ? first : item;
		} else {
			item->deselect(0);
		}
	}
	if (first) {
		tree->scroll_to_item(first);
	}
	updating = false;
	queue_path_update();
}

void MotionControls::_tree_selected() {
	if (updating) {
		return;
	}
	Skeleton3D *skeleton = get_skeleton();
	if (!skeleton) {
		return;
	}
	Vector<int> bones;
	Vector<Node *> nodes;
	int active_bone = -1;
	for (TreeItem *item = tree->get_root() ? tree->get_root()->get_first_child() : nullptr; item; item = item->get_next()) {
		if (!item->is_selected(0)) {
			continue;
		}
		const int id = item->get_metadata(0);
		if (id == ROW_ACTOR) {
			if (Node *actor_node = workspace->get_element_node(actor)) {
				nodes.push_back(actor_node);
			}
			continue;
		}
		if (id < 0) {
			continue;
		}
		const MotionRig::Control &control = rig.get_control(id);
		if (control.bone >= 0) {
			bones.push_back(control.bone);
			if (item == tree->get_selected()) {
				active_bone = control.bone;
			}
		} else if (Node *node = ObjectDB::get_instance<Node>(control.node)) {
			nodes.push_back(node);
		}
	}
	EditorSelection *selection = EditorNode::get_singleton()->get_editor_selection();
	if (!bones.is_empty()) {
		// Bones are moved through their skeleton: it is what the viewer edits.
		const List<Node *> top = selection->get_top_selected_node_list();
		if (top.size() != 1 || top.front()->get() != skeleton) {
			selection->clear();
			selection->add_node(skeleton);
			EditorNode::get_singleton()->push_item(skeleton);
		}
		Skeleton3DEditor::set_selected_bones(skeleton, bones, active_bone);
		refreshed_skeleton = ObjectID();
	} else if (!nodes.is_empty()) {
		selection->clear();
		for (Node *node : nodes) {
			selection->add_node(node);
		}
		EditorNode::get_singleton()->push_item(nodes[nodes.size() - 1]);
	}
	selection_hash = 0;
	workspace->get_timeline()->update_rows();
	queue_path_update();
}

void MotionControls::_tree_edited() {
	TreeItem *item = tree->get_edited();
	if (updating || !item || tree->get_edited_column() != 1) {
		return;
	}
	const int id = item->get_metadata(0);
	if (id >= 0) {
		_set_ik(id, item->is_checked(1));
	} else if (id != ROW_ACTOR && -id - 1 < int(sliders.size())) {
		_slider_changed(-id - 1, item->get_range(1));
	}
}

void MotionControls::_part_pressed(int p_part) {
	part_filter = p_part;
	for (uint32_t i = 0; i < part_buttons.size(); i++) {
		part_buttons[i]->set_pressed_no_signal(int(i) - 1 == p_part);
	}
	_update_list(true);
	if (Skeleton3D *skeleton = get_skeleton()) {
		skeleton->update_gizmos();
	}
}

void MotionControls::_filter_changed(const String &p_text) {
	_update_list(true);
}

/// Switching IK and FK, sliders.

void MotionControls::_key_influence(SkeletonModifier3D *p_modifier, float p_from, float p_to) {
	Ref<MotionAnimation> motion = workspace->get_motion();
	NodePath sub;
	const int element = workspace->_element_for_node(p_modifier, true, &sub);
	if (element < 0) {
		return;
	}
	const StringName name = motion->get_item_field(MotionAnimation::LIST_ELEMENTS, element, "name");
	Vector<StringName> property;
	property.push_back("influence");
	const NodePath path = workspace->_make_path(name, sub, property);
	Ref<Animation> animation = motion->get_animation();
	const double time = workspace->snap_time(workspace->get_playhead());
	const double frame = 1.0 / MAX(1.0, motion->get_fps());
	const bool had_track = animation->find_track(path, Animation::TYPE_VALUE) >= 0;
	const int track = workspace->_ensure_track(path, Animation::TYPE_VALUE, p_to);
	// The old value holds until the frame before, so the switch happens at the playhead.
	if (!had_track && time > 0.0) {
		animation->track_insert_key(track, 0.0, p_from);
	}
	if (time - frame > 0.0 && animation->track_find_key(track, time - frame, Animation::FIND_MODE_APPROX) < 0) {
		animation->track_insert_key(track, time - frame, p_from);
	}
	const int existing = animation->track_find_key(track, time, Animation::FIND_MODE_APPROX);
	if (existing >= 0) {
		animation->track_set_key_value(track, existing, p_to);
	} else {
		animation->track_insert_key(track, time, p_to);
	}
	p_modifier->set_influence(p_to);
}

void MotionControls::_set_ik(int p_control, bool p_on) {
	Skeleton3D *skeleton = get_skeleton();
	if (!skeleton || p_control < 0 || p_control >= rig.get_control_count()) {
		return;
	}
	const MotionRig::Control control = rig.get_control(p_control);
	SkeletonModifier3D *modifier = ObjectDB::get_instance<SkeletonModifier3D>(control.modifier);
	if (!modifier || control.chain.is_empty()) {
		return;
	}
	const float from = modifier->get_influence();
	const bool own = workspace->begin_edit();
	if (!p_on) {
		// To FK: the chain keeps the pose the solver gave it, as keys of its own.
		const Vector<Transform3D> posed = skeleton->get_modified_bone_global_poses();
		for (int bone : control.chain) {
			const int parent = skeleton->get_bone_parent(bone);
			const Transform3D local = (parent >= 0 ? posed[parent].affine_inverse() : Transform3D()) * posed[bone];
			skeleton->set_bone_pose_rotation(bone, local.basis.get_rotation_quaternion());
		}
		workspace->_key_bones(skeleton, control.chain, false, true, false, false);
	} else {
		// To IK: the control goes where the hand by hand posed chain ends.
		const int end = control.chain[control.chain.size() - 1];
		const Transform3D end_pose = skeleton->get_bone_global_pose(end);
		if (control.bone >= 0) {
			const int parent = skeleton->get_bone_parent(control.bone);
			const Vector3 local = (parent >= 0 ? skeleton->get_bone_global_pose(parent).affine_inverse() : Transform3D()).xform(end_pose.origin);
			skeleton->set_bone_pose_position(control.bone, local);
			Vector<int> bones;
			bones.push_back(control.bone);
			workspace->_key_bones(skeleton, bones, true, false, false, false);
		} else if (Node3D *node = ObjectDB::get_instance<Node3D>(control.node)) {
			node->set_global_position(skeleton->get_global_transform().xform(end_pose.origin));
			workspace->keying_insert_transform(node, node->get_transform());
		}
	}
	_key_influence(modifier, from, p_on ? 1.0 : 0.0);
	if (own) {
		workspace->commit_edit(p_on ? vformat(TTR("Switch %s to IK"), control.name) : vformat(TTR("Switch %s to FK"), control.name));
	}
	listed_hash = 0;
}

void MotionControls::_slider_changed(int p_slider, float p_value) {
	const Slider slider = sliders[p_slider];
	MeshInstance3D *mesh = ObjectDB::get_instance<MeshInstance3D>(slider.mesh);
	if (!mesh || slider.shape >= mesh->get_blend_shape_count()) {
		return;
	}
	// A drag is one undo step: it is committed when the mouse is let go (see update()).
	if (!slider_editing && workspace->begin_edit()) {
		slider_editing = true;
	}
	NodePath sub;
	const int element = workspace->_element_for_node(mesh, true, &sub);
	if (element < 0) {
		return;
	}
	mesh->set_blend_shape_value(slider.shape, p_value);
	Vector<StringName> shape;
	shape.push_back(slider.name);
	const StringName name = workspace->get_motion()->get_item_field(MotionAnimation::LIST_ELEMENTS, element, "name");
	workspace->_insert_key(workspace->_make_path(name, sub, shape), Animation::TYPE_BLEND_SHAPE, p_value);
	slider_name = slider.name;
	workspace->preview_changed();
}

/// What the timeline shows.

bool MotionControls::has_selected_controls() const {
	Skeleton3D *skeleton = get_skeleton();
	if (!skeleton) {
		return false;
	}
	if (!Skeleton3DEditor::get_selected_bones(skeleton).is_empty()) {
		return true;
	}
	for (Node *node : EditorNode::get_singleton()->get_editor_selection()->get_top_selected_node_list()) {
		if (rig.find_node_control(node->get_instance_id()) >= 0) {
			return true;
		}
	}
	return false;
}

bool MotionControls::is_track_of_selected(const NodePath &p_track_path) const {
	Skeleton3D *skeleton = get_skeleton();
	if (!skeleton) {
		return true;
	}
	NodePath sub;
	const int element = const_cast<MotionWorkspace *>(workspace)->_element_for_node(skeleton, false, &sub);
	if (element < 0) {
		return true;
	}
	const String track = String(p_track_path);
	for (int bone : Skeleton3DEditor::get_selected_bones(skeleton)) {
		Vector<StringName> subnames;
		subnames.push_back(skeleton->get_bone_name(bone));
		if (track == String(workspace->_make_path(actor, sub, subnames))) {
			return true;
		}
	}
	for (Node *node : EditorNode::get_singleton()->get_editor_selection()->get_top_selected_node_list()) {
		NodePath node_sub;
		if (rig.find_node_control(node->get_instance_id()) < 0 || const_cast<MotionWorkspace *>(workspace)->_element_for_node(node, false, &node_sub) < 0) {
			continue;
		}
		const String key = String(workspace->_make_path(actor, node_sub, Vector<StringName>()));
		if (track == key || track.begins_with(key + ":")) {
			return true;
		}
	}
	return false;
}

/// Handles in the viewer.

bool MotionControls::rig_display_covers(const Skeleton3D *p_skeleton) const {
	return active && p_skeleton && p_skeleton == get_skeleton();
}

bool MotionControls::rig_is_control(const Skeleton3D *p_skeleton, int p_bone) const {
	const int index = rig.find_bone_control(p_bone);
	return index >= 0 && (part_filter < 0 || int(rig.get_control(index).part) == part_filter);
}

float MotionControls::_bone_size(Skeleton3D *p_skeleton, int p_bone) const {
	const Vector3 origin = p_skeleton->get_bone_global_pose(p_bone).origin;
	float length = 0.0;
	const Vector<int> children = p_skeleton->get_bone_children(p_bone);
	if (!children.is_empty()) {
		length = origin.distance_to(p_skeleton->get_bone_global_pose(children[0]).origin);
	}
	if (length < 0.001 && p_skeleton->get_bone_parent(p_bone) >= 0) {
		length = 0.5 * origin.distance_to(p_skeleton->get_bone_global_pose(p_skeleton->get_bone_parent(p_bone)).origin);
	}
	return CLAMP(length * 0.35, 0.02, 0.3);
}

void MotionControls::rig_draw(EditorNode3DGizmo *p_gizmo, Skeleton3D *p_skeleton) {
	if (rig.get_skeleton() != p_skeleton) {
		rig.update(p_skeleton);
	}
	const Vector<int> selected = Skeleton3DEditor::get_selected_bones(p_skeleton);
	for (int i = 0; i < rig.get_control_count(); i++) {
		const MotionRig::Control &control = rig.get_control(i);
		if (control.bone < 0 || (part_filter >= 0 && int(control.part) != part_filter)) {
			continue;
		}
		const Transform3D pose = p_skeleton->get_bone_global_pose(control.bone);
		const Transform3D xform(pose.basis.orthonormalized(), pose.origin);
		const float size = _bone_size(p_skeleton, control.bone);
		Vector<Vector3> lines;
		switch (control.kind) {
			case MotionRig::CONTROL_IK:
				add_box(lines, xform, size * 0.6);
				break;
			case MotionRig::CONTROL_POLE: {
				add_diamond(lines, xform, size * 0.5);
				// A dashed line to the joint it bends.
				if (!control.chain.is_empty()) {
					const int joint = control.chain[MIN(1, control.chain.size() - 1)];
					const Vector3 to = p_skeleton->get_bone_global_pose(joint).origin;
					const int dashes = 10;
					for (int d = 0; d < dashes; d += 2) {
						lines.push_back(pose.origin.lerp(to, float(d) / dashes));
						lines.push_back(pose.origin.lerp(to, float(d + 1) / dashes));
					}
				}
			} break;
			case MotionRig::CONTROL_TARGET: {
				add_circle(lines, xform.origin, xform.basis.get_column(0), xform.basis.get_column(1), size * 0.4, 16);
				add_circle(lines, xform.origin, xform.basis.get_column(1), xform.basis.get_column(2), size * 0.4, 16);
				add_circle(lines, xform.origin, xform.basis.get_column(0), xform.basis.get_column(2), size * 0.4, 16);
			} break;
			default:
				// A ring round the bone, square to it (bones point along +Y).
				add_circle(lines, xform.origin, xform.basis.get_column(0), xform.basis.get_column(2), size);
				break;
		}
		p_gizmo->add_lines(lines, handle_material, false, _control_color(control, selected.has(control.bone)));
	}
}

/// Motion path and onion skin.

void MotionControls::set_show_path(bool p_show) {
	show_path = p_show;
	queue_path_update();
}

void MotionControls::set_show_onion(bool p_show) {
	show_onion = p_show;
	onion_time = -1.0;
	queue_path_update();
}

void MotionControls::queue_path_update() {
	path_hash = 0;
	onion_time = -1.0;
}

void MotionControls::free_path_view() {
	const bool had = !path_targets.is_empty() || !ghosts.is_empty();
	path_targets.clear();
	path_next = 0;
	path_count = 0;
	ghosts.clear();
	path_hash = 0;
	onion_time = -1.0;
	if (had) {
		_redraw_overlay();
	}
}

void MotionControls::_collect_path_targets(LocalVector<PathTarget> &r_targets) const {
	static const Color colors[] = { Color(1.0, 0.85, 0.3), Color(0.4, 0.8, 1.0), Color(1.0, 0.45, 0.6), Color(0.5, 1.0, 0.5), Color(0.9, 0.6, 1.0), Color(1.0, 0.65, 0.3) };
	const int max_targets = 6;
	Skeleton3D *skeleton = get_skeleton();
	if (skeleton) {
		for (int bone : Skeleton3DEditor::get_selected_bones(skeleton)) {
			if (int(r_targets.size()) >= max_targets) {
				break;
			}
			PathTarget target;
			target.skeleton = skeleton->get_instance_id();
			target.bone = bone;
			target.color = colors[r_targets.size() % 6];
			r_targets.push_back(target);
		}
	}
	// Selected nodes of the cutscene's elements (a camera, a prop, an IK target node).
	for (Node *node : EditorNode::get_singleton()->get_editor_selection()->get_top_selected_node_list()) {
		Node3D *node_3d = Object::cast_to<Node3D>(node);
		NodePath sub;
		if (!node_3d || node == skeleton || int(r_targets.size()) >= max_targets || const_cast<MotionWorkspace *>(workspace)->_element_for_node(node, false, &sub) < 0) {
			continue;
		}
		PathTarget target;
		target.node = node->get_instance_id();
		target.color = colors[r_targets.size() % 6];
		r_targets.push_back(target);
	}
}

void MotionControls::_sample_paths() {
	path_targets.clear();
	path_next = 0;
	path_count = 0;
	_collect_path_targets(path_targets);
	MotionPlayer *preview = workspace->_get_preview();
	Ref<MotionAnimation> motion = workspace->get_motion();
	if (path_targets.is_empty() || !preview || !preview->is_active() || motion.is_null()) {
		path_targets.clear();
		return;
	}
	const double length = motion->get_length();
	const double fps = MAX(1.0, motion->get_fps());
	// A point each frame, up to 150 points.
	path_count = CLAMP(int(Math::ceil(length * fps)) + 1, 2, 150);
	path_step = length / (path_count - 1);

	// Where the keys are: bigger dots.
	const Ref<Animation> animation = motion->get_animation();
	for (PathTarget &target : path_targets) {
		Node *node = target.bone >= 0 ? (Node *)ObjectDB::get_instance<Node>(target.skeleton) : ObjectDB::get_instance<Node>(target.node);
		NodePath sub;
		const int element = workspace->_element_for_node(node, false, &sub);
		if (element < 0) {
			continue;
		}
		const StringName name = motion->get_item_field(MotionAnimation::LIST_ELEMENTS, element, "name");
		Vector<StringName> subnames;
		if (target.bone >= 0) {
			subnames.push_back(Object::cast_to<Skeleton3D>(node)->get_bone_name(target.bone));
		}
		const NodePath path = workspace->_make_path(name, sub, subnames);
		for (int t = 0; t < animation->get_track_count(); t++) {
			if (animation->track_get_path(t) != path) {
				continue;
			}
			for (int k = 0; k < animation->track_get_key_count(t); k++) {
				const double time = animation->track_get_key_time(t, k);
				if (!target.key_times.has(time)) {
					target.key_times.push_back(time);
				}
			}
		}
	}
	// The points come a few at a time, from update().
}

// Each point plays the whole cutscene at its time (the rig and its solvers included), so the
// path is sampled a few milliseconds a frame, and clicking stays quick on a big rig.
bool MotionControls::_continue_paths() {
	MotionPlayer *preview = workspace->_get_preview();
	if (path_next >= path_count || !preview || !preview->is_active() || workspace->editing) {
		return false;
	}
	// Bones under a solver's bones (fingers of an IK arm) are where the solver puts them.
	Skeleton3D *skeleton = get_skeleton();
	bool solved = false;
	for (const PathTarget &target : path_targets) {
		solved = solved || (target.bone >= 0 && skeleton && ObjectID(target.skeleton) == skeleton->get_instance_id() && rig.get_control_count() > 0);
	}
	const uint64_t start = OS::get_singleton()->get_ticks_usec();
	workspace->begin_sampling();
	while (path_next < path_count && (path_next == 0 || OS::get_singleton()->get_ticks_usec() - start < 5000)) {
		preview->preview_sample(path_next * path_step);
		const Vector<Transform3D> solved_poses = solved ? skeleton->get_modified_bone_global_poses() : Vector<Transform3D>();
		for (PathTarget &target : path_targets) {
			Vector3 point;
			if (target.bone >= 0) {
				Skeleton3D *owner = ObjectDB::get_instance<Skeleton3D>(target.skeleton);
				if (owner && target.bone < owner->get_bone_count()) {
					const Transform3D pose = owner == skeleton && target.bone < solved_poses.size() ? solved_poses[target.bone] : owner->get_bone_global_pose(target.bone);
					point = owner->get_global_transform().xform(pose.origin);
				}
			} else if (Node3D *node = ObjectDB::get_instance<Node3D>(target.node)) {
				point = node->get_global_position();
			}
			target.points.push_back(point);
		}
		path_next++;
	}
	preview->preview_sample_done();
	workspace->end_sampling();
	return true;
}

void MotionControls::_sample_onion() {
	ghosts.clear();
	Skeleton3D *skeleton = get_skeleton();
	MotionPlayer *preview = workspace->_get_preview();
	Ref<MotionAnimation> motion = workspace->get_motion();
	if (!skeleton || !preview || !preview->is_active() || motion.is_null()) {
		return;
	}
	const double fps = MAX(1.0, motion->get_fps());
	const double playhead = workspace->get_playhead();
	// The figure without the controls floating round it.
	LocalVector<bool> shown;
	shown.resize(skeleton->get_bone_count());
	for (int bone = 0; bone < skeleton->get_bone_count(); bone++) {
		const int control = rig.find_bone_control(bone);
		shown[bone] = control < 0 || rig.get_control(control).kind == MotionRig::CONTROL_FK;
	}
	workspace->begin_sampling();
	for (int side = -1; side <= 1; side += 2) {
		for (int k = 1; k <= onion_count; k++) {
			const double offset = side * k * onion_step / fps;
			const double time = playhead + offset;
			if (time < -CMP_EPSILON || time > motion->get_length() + CMP_EPSILON) {
				continue;
			}
			preview->preview_sample(time);
			const Vector<Transform3D> poses = skeleton->get_modified_bone_global_poses();
			const Transform3D global = skeleton->get_global_transform();
			Ghost ghost;
			ghost.offset = offset;
			for (int bone = 0; bone < poses.size(); bone++) {
				const int parent = skeleton->get_bone_parent(bone);
				if (parent < 0 || !shown[bone] || !shown[parent]) {
					continue;
				}
				const Vector3 a = global.xform(poses[parent].origin);
				const Vector3 b = global.xform(poses[bone].origin);
				if (a.distance_squared_to(b) > 1e-8) {
					ghost.lines.push_back(a);
					ghost.lines.push_back(b);
				}
			}
			ghosts.push_back(ghost);
		}
	}
	preview->preview_sample_done();
	workspace->end_sampling();
}

void MotionControls::_redraw_overlay() {
	if (Node3DEditor::get_singleton()) {
		for (int i = 0; i < Node3DEditor::VIEWPORTS_COUNT; i++) {
			Node3DEditor::get_singleton()->get_editor_viewport(i)->update_surface();
		}
	}
}

void MotionControls::draw_overlay(Control *p_overlay, Camera3D *p_camera) {
	if (!active || !p_camera || (path_targets.is_empty() && ghosts.is_empty())) {
		return;
	}
	Ref<MotionAnimation> motion = workspace->get_motion();
	if (motion.is_null()) {
		return;
	}
	const double fps = MAX(1.0, motion->get_fps());
	const double playhead = workspace->get_playhead();
	const float scale = EDSCALE;
	const Rect2 view(Vector2(), p_overlay->get_size());
	auto project = [&](const Vector3 &p_point, Vector2 &r_screen) {
		if (p_camera->is_position_behind(p_point)) {
			return false;
		}
		r_screen = p_camera->unproject_position(p_point);
		return true;
	};

	// The ghosts: orange before the playhead, green after, fainter further away.
	const double max_offset = (onion_count + 1) * onion_step / fps;
	for (const Ghost &ghost : ghosts) {
		const float alpha = 0.7 * (1.0 - Math::abs(ghost.offset) / max_offset);
		const Color color = ghost.offset < 0.0 ? Color(1.0, 0.55, 0.2, alpha) : Color(0.3, 0.9, 0.65, alpha);
		Vector<Vector2> segments;
		for (uint32_t i = 0; i + 1 < ghost.lines.size(); i += 2) {
			Vector2 a, b;
			if (project(ghost.lines[i], a) && project(ghost.lines[i + 1], b)) {
				segments.push_back(a);
				segments.push_back(b);
			}
		}
		if (!segments.is_empty()) {
			p_overlay->draw_multiline(segments, color, 1.5 * scale, true);
		}
	}

	// The paths: a line, a dot each frame, a bigger dot on each key, a ring at the playhead.
	for (const PathTarget &target : path_targets) {
		const int count = target.points.size();
		if (count == 0) {
			continue;
		}
		LocalVector<Vector2> screen;
		LocalVector<bool> seen;
		screen.resize(count);
		seen.resize(count);
		for (int i = 0; i < count; i++) {
			seen[i] = project(target.points[i], screen[i]);
		}
		Vector<Vector2> segments;
		Vector<Color> colors;
		for (int i = 1; i < count; i++) {
			if (!seen[i - 1] || !seen[i]) {
				continue;
			}
			// Brighter near the playhead.
			const double distance = Math::abs(i * path_step - playhead);
			const float alpha = CLAMP(1.0 - distance / 4.0, 0.35, 0.95);
			segments.push_back(screen[i - 1]);
			segments.push_back(screen[i]);
			colors.push_back(Color(target.color, alpha));
		}
		if (!segments.is_empty()) {
			p_overlay->draw_multiline_colors(segments, colors, 1.5 * scale, true);
		}
		// Too many dots on a long path at this zoom make a smear: thin them by screen distance.
		Vector2 last_dot(-1e9, -1e9);
		for (int i = 0; i < count; i++) {
			if (seen[i] && view.grow(8).has_point(screen[i]) && screen[i].distance_squared_to(last_dot) > 9.0 * scale * scale) {
				p_overlay->draw_circle(screen[i], 2.0 * scale, Color(target.color, 0.75), true, -1.0, true);
				last_dot = screen[i];
			}
		}
		for (double time : target.key_times) {
			const int index = MAX(0, int(Math::round(time / path_step)));
			if (index < count && seen[index]) {
				p_overlay->draw_circle(screen[index], 4.5 * scale, Color(0, 0, 0, 0.6), true, -1.0, true);
				p_overlay->draw_circle(screen[index], 3.5 * scale, target.color, true, -1.0, true);
			}
		}
		const int now = MAX(0, int(Math::round(playhead / path_step)));
		if (now < count && seen[now]) {
			p_overlay->draw_circle(screen[now], 6.0 * scale, Color(1, 1, 1, 0.95), false, 1.5 * scale, true);
		}
	}
}

void MotionControls::update() {
	if (!workspace) {
		return;
	}
	if (slider_editing && !Input::get_singleton()->is_mouse_button_pressed(MouseButton::LEFT)) {
		slider_editing = false;
		workspace->commit_edit(vformat(TTR("Key %s"), slider_name));
	}
	Skeleton3D *skeleton = get_skeleton();
	if (rig.update(skeleton)) {
		listed_hash = 0;
		if (skeleton) {
			skeleton->update_gizmos();
		}
	}
	_update_list(false);
	_select_rows();

	if (!active) {
		return;
	}
	Skeleton3DEditor *skeleton_editor = Skeleton3DEditor::get_singleton();
	if (skeleton && skeleton_editor && skeleton_editor->get_skeleton() == skeleton && refreshed_skeleton != skeleton->get_instance_id()) {
		refreshed_skeleton = skeleton->get_instance_id();
		skeleton_editor->refresh_edit_mode();
	}
	MotionPlayer *preview = workspace->_get_preview();
	const bool ready = preview && preview->is_active() && !workspace->editing;
	if (!ready) {
		return;
	}
	bool redraw = false;
	// The path: again when the cutscene or what is selected changed.
	LocalVector<PathTarget> wanted;
	if (show_path) {
		_collect_path_targets(wanted);
	}
	uint32_t hash = hash_murmur3_one_32(wanted.size() + 1);
	for (const PathTarget &target : wanted) {
		hash = hash_murmur3_one_64(uint64_t(target.skeleton), hash);
		hash = hash_murmur3_one_32(target.bone + 1, hash);
		hash = hash_murmur3_one_64(uint64_t(target.node), hash);
	}
	// A change of the cutscene during a drag (a key moved in the timeline, a curve, a slider)
	// redraws the path once it's let go, and at most five times a second.
	const uint64_t now_msec = OS::get_singleton()->get_ticks_msec();
	const bool busy = Input::get_singleton()->is_mouse_button_pressed(MouseButton::LEFT) || now_msec - path_msec < 200;
	if (hash != path_hash || (path_version != workspace->change_count && !busy)) {
		path_msec = now_msec;
		path_hash = hash;
		path_version = workspace->change_count;
		if (show_path) {
			_sample_paths();
		} else {
			path_targets.clear();
			path_next = 0;
			path_count = 0;
		}
		redraw = true;
	}
	// The rest of the path, a little each frame.
	if (path_next < path_count && !workspace->is_playing() && _continue_paths()) {
		redraw = true;
	}
	// The ghosts: again when the playhead moved (not while playing), at most 20 times a second.
	const bool playing = workspace->is_playing();
	if (show_onion && !playing && skeleton) {
		const uint64_t now = OS::get_singleton()->get_ticks_msec();
		const bool dragging = Input::get_singleton()->is_mouse_button_pressed(MouseButton::LEFT) && onion_version != workspace->change_count && onion_time == workspace->get_playhead();
		if ((onion_time != workspace->get_playhead() || onion_version != workspace->change_count) && now - onion_msec > 50 && !dragging) {
			onion_time = workspace->get_playhead();
			onion_version = workspace->change_count;
			onion_msec = now;
			_sample_onion();
			redraw = true;
		}
	} else if (!ghosts.is_empty()) {
		ghosts.clear();
		redraw = true;
	}
	// The ring at the playhead follows it.
	if (redraw || (!path_targets.is_empty() && drawn_playhead != workspace->get_playhead())) {
		drawn_playhead = workspace->get_playhead();
		_redraw_overlay();
	}
}

PackedStringArray MotionControls::get_control_names() const {
	PackedStringArray names;
	for (int i = 0; i < rig.get_control_count(); i++) {
		const MotionRig::Control &control = rig.get_control(i);
		names.push_back(control.name + ":" + MotionRig::get_kind_name(control.kind) + ":" + MotionRig::get_part_name(control.part));
	}
	return names;
}

void MotionControls::select_control(const String &p_name) {
	update();
	if (!tree->get_root()) {
		return;
	}
	for (TreeItem *item = tree->get_root()->get_first_child(); item; item = item->get_next()) {
		const int id = item->get_metadata(0);
		if (id >= 0 && rig.get_control(id).name == p_name) {
			item->select(0);
		} else {
			item->deselect(0);
		}
	}
	_tree_selected();
}

void MotionControls::set_control_ik(const String &p_name, bool p_on) {
	for (int i = 0; i < rig.get_control_count(); i++) {
		if (rig.get_control(i).name == p_name) {
			_set_ik(i, p_on);
			return;
		}
	}
}

PackedVector3Array MotionControls::get_path_points(int p_target) const {
	PackedVector3Array points;
	if (p_target >= 0 && p_target < int(path_targets.size())) {
		for (const Vector3 &point : path_targets[p_target].points) {
			points.push_back(point);
		}
	}
	return points;
}

PackedFloat64Array MotionControls::get_path_key_times(int p_target) const {
	PackedFloat64Array times;
	if (p_target >= 0 && p_target < int(path_targets.size())) {
		for (double time : path_targets[p_target].key_times) {
			times.push_back(time);
		}
	}
	times.sort();
	return times;
}

void MotionControls::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_actor", "element"), &MotionControls::set_actor);
	ClassDB::bind_method(D_METHOD("get_actor"), &MotionControls::get_actor);
	ClassDB::bind_method(D_METHOD("get_control_names"), &MotionControls::get_control_names);
	ClassDB::bind_method(D_METHOD("select_control", "name"), &MotionControls::select_control);
	ClassDB::bind_method(D_METHOD("set_control_ik", "name", "on"), &MotionControls::set_control_ik);
	ClassDB::bind_method(D_METHOD("get_path_points", "target"), &MotionControls::get_path_points);
	ClassDB::bind_method(D_METHOD("get_path_key_times", "target"), &MotionControls::get_path_key_times);
	ClassDB::bind_method(D_METHOD("get_ghost_count"), &MotionControls::get_ghost_count);
	ClassDB::bind_method(D_METHOD("set_show_path", "show"), &MotionControls::set_show_path);
	ClassDB::bind_method(D_METHOD("set_show_onion", "show"), &MotionControls::set_show_onion);
}

void MotionControls::_notification(int p_what) {
	if (p_what == NOTIFICATION_THEME_CHANGED) {
		tree->add_theme_constant_override("h_separation", 2 * EDSCALE);
	}
}

MotionControls::MotionControls() {
	handle_material = make_overlay_material();

	header = memnew(Label);
	header->set_theme_type_variation("HeaderSmall");
	header->set_text(TTRC("Controls"));
	add_child(header);

	HFlowContainer *chips = memnew(HFlowContainer);
	const char *names[] = { TTRC("All"), TTRC("Body"), TTRC("Arms"), TTRC("Hands"), TTRC("Legs"), TTRC("Face") };
	for (int i = 0; i < 6; i++) {
		Button *chip = memnew(Button);
		chip->set_text(names[i]);
		chip->set_toggle_mode(true);
		chip->set_theme_type_variation("FlatButton");
		chip->set_pressed_no_signal(i == 0);
		chip->set_tooltip_text(i == 0 ? TTRC("Every control.") : TTRC("Only this part of the body, in the list and in the viewer."));
		chip->connect(SceneStringName(pressed), callable_mp(this, &MotionControls::_part_pressed).bind(i - 1));
		chips->add_child(chip);
		part_buttons.push_back(chip);
	}
	add_child(chips);

	filter = memnew(LineEdit);
	filter->set_placeholder(TTRC("Filter Controls"));
	filter->set_clear_button_enabled(true);
	filter->connect(SceneStringName(text_changed), callable_mp(this, &MotionControls::_filter_changed));
	add_child(filter);

	tree = memnew(Tree);
	tree->set_columns(2);
	tree->set_column_expand(1, false);
	tree->set_column_custom_minimum_width(1, 70 * EDSCALE);
	tree->set_hide_root(true);
	tree->set_select_mode(Tree::SELECT_MULTI);
	tree->set_v_size_flags(SIZE_EXPAND_FILL);
	tree->set_theme_type_variation("TreeSecondary");
	tree->connect("multi_selected", callable_mp(this, &MotionControls::_tree_selected).unbind(3));
	tree->connect("item_edited", callable_mp(this, &MotionControls::_tree_edited));
	add_child(tree);

	hint = memnew(Label);
	hint->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
	hint->set_custom_minimum_size(Size2(100 * EDSCALE, 0));
	hint->set_theme_type_variation("EditorHelpBitContent");
	add_child(hint);
}

MotionControls::~MotionControls() {
	if (active) {
		Skeleton3DGizmoPlugin::set_rig_display(nullptr);
	}
}

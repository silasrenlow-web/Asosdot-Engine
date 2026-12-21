/**************************************************************************/
/*  motion_player.cpp                                                     */
/**************************************************************************/
/*  Asosdot: plays a MotionAnimation (.maa cutscene) in a level.          */
/**************************************************************************/

#include "motion_player.h"

#include "core/config/engine.h"
#include "core/input/input.h"
#include "core/input/input_map.h"
#include "core/io/resource_loader.h"
#include "core/object/class_db.h"
#include "scene/3d/audio_stream_player_3d.h"
#include "scene/3d/camera_3d.h"
#include "scene/3d/marker_3d.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/3d/skeleton_3d.h"
#include "scene/animation/animation_player.h"
#include "scene/audio/audio_stream_player.h"
#include "scene/gui/label.h"
#include "scene/main/canvas_layer.h"
#include "scene/main/global_transmit.h"
#include "scene/main/scene_tree.h"
#include "scene/main/viewport.h"
#include "scene/resources/animation_library.h"
#include "scene/resources/label_settings.h"
#include "scene/resources/packed_scene.h"
#include "servers/audio/audio_stream.h"

namespace {

const StringName &motion_animation_name() {
	static const StringName name = "motion";
	return name;
}

} // namespace

// Settings.

void MotionPlayer::set_motion(const Ref<MotionAnimation> &p_motion) {
	if (state != STATE_STOPPED) {
		stop();
	}
	motion = p_motion;
	update_configuration_warnings();
}

Ref<MotionAnimation> MotionPlayer::get_motion() const {
	return motion;
}

void MotionPlayer::set_context(const NodePath &p_context) {
	context = p_context;
}

NodePath MotionPlayer::get_context() const {
	return context;
}

void MotionPlayer::set_autoplay(bool p_autoplay) {
	autoplay = p_autoplay;
}

bool MotionPlayer::is_autoplay() const {
	return autoplay;
}

void MotionPlayer::set_speed_scale(double p_scale) {
	speed_scale = MAX(0.0, p_scale);
}

double MotionPlayer::get_speed_scale() const {
	return speed_scale;
}

void MotionPlayer::set_process_callback(ProcessCallback p_callback) {
	const bool was = state != STATE_STOPPED;
	_set_processing(false);
	process_callback = p_callback;
	_set_processing(was);
}

MotionPlayer::ProcessCallback MotionPlayer::get_process_callback() const {
	return process_callback;
}

void MotionPlayer::set_skippable(bool p_skippable) {
	skippable = p_skippable;
}

bool MotionPlayer::is_skippable() const {
	return skippable;
}

void MotionPlayer::set_skip_action(const StringName &p_action) {
	skip_action = p_action;
}

StringName MotionPlayer::get_skip_action() const {
	return skip_action;
}

void MotionPlayer::set_skip_hold_time(double p_time) {
	skip_hold_time = MAX(0.0, p_time);
}

double MotionPlayer::get_skip_hold_time() const {
	return skip_hold_time;
}

void MotionPlayer::set_restore_camera(bool p_restore) {
	restore_camera = p_restore;
}

bool MotionPlayer::is_restoring_camera() const {
	return restore_camera;
}

void MotionPlayer::set_camera_blend_out(double p_time) {
	camera_blend_out = MAX(0.0, p_time);
}

double MotionPlayer::get_camera_blend_out() const {
	return camera_blend_out;
}

void MotionPlayer::set_show_subtitles(bool p_show) {
	show_subtitles = p_show;
	if (subtitle_canvas) {
		subtitle_canvas->set_visible(show_subtitles);
	}
}

bool MotionPlayer::is_showing_subtitles() const {
	return show_subtitles;
}

void MotionPlayer::set_subtitle_settings(const Ref<LabelSettings> &p_settings) {
	subtitle_settings = p_settings;
	if (subtitle_label && subtitle_settings.is_valid()) {
		subtitle_label->set_label_settings(subtitle_settings);
	}
}

Ref<LabelSettings> MotionPlayer::get_subtitle_settings() const {
	return subtitle_settings;
}

void MotionPlayer::set_subtitle_layer(int p_layer) {
	subtitle_layer = p_layer;
	if (subtitle_canvas) {
		subtitle_canvas->set_layer(subtitle_layer);
	}
}

int MotionPlayer::get_subtitle_layer() const {
	return subtitle_layer;
}

void MotionPlayer::set_free_when_finished(bool p_free) {
	free_when_finished = p_free;
}

bool MotionPlayer::is_freeing_when_finished() const {
	return free_when_finished;
}

// Bindings.

void MotionPlayer::bind(const StringName &p_element, Node *p_node) {
	if (p_node) {
		bindings[p_element] = p_node->get_instance_id();
	} else {
		bindings.erase(p_element);
	}
}

void MotionPlayer::unbind(const StringName &p_element) {
	bindings.erase(p_element);
}

void MotionPlayer::clear_bindings() {
	bindings.clear();
}

Dictionary MotionPlayer::get_bindings() const {
	Dictionary result;
	for (const KeyValue<StringName, ObjectID> &E : bindings) {
		Object *object = ObjectDB::get_instance(E.value);
		if (object) {
			result[E.key] = object;
		}
	}
	return result;
}

// Elements.

Node *MotionPlayer::_get_context() const {
	if (state != STATE_STOPPED) {
		return ObjectDB::get_instance<Node>(context_id);
	}
	return is_inside_tree() ? get_node_or_null(context) : nullptr;
}

Node *MotionPlayer::_get_element(const StringName &p_name) const {
	const int *index = element_index.getptr(p_name);
	return index ? ObjectDB::get_instance<Node>(elements[*index].node) : nullptr;
}

Node *MotionPlayer::_resolve_element(const Dictionary &p_element, Node *p_context) {
	const StringName name = p_element["name"];
	if (const ObjectID *bound = bindings.getptr(name)) {
		Node *node = ObjectDB::get_instance<Node>(*bound);
		if (node && node->is_inside_tree()) {
			return node;
		}
	}
	const NodePath path = p_element["path"];
	if (!path.is_empty()) {
		Node *node = p_context->get_node_or_null(path);
		if (node) {
			return node;
		}
	}
	const StringName group = p_element["group"];
	if (!String(group).is_empty() && p_context->is_inside_tree()) {
		Node *node = p_context->get_tree()->get_first_node_in_group(group);
		if (node) {
			return node;
		}
	}
	return nullptr;
}

Node *MotionPlayer::_make_owned(const Dictionary &p_element, Node *p_context) {
	const MotionAnimation::ElementKind kind = MotionAnimation::ElementKind(int(p_element["kind"]));
	const Ref<PackedScene> owned_scene = p_element["scene"];
	const String signature = itos(kind) + "|" + (owned_scene.is_valid() ? owned_scene->get_path() : String()) + "|" + String(StringName(p_element["parent"]));
	if (editor_preview) {
		// The preview keeps its nodes between rebuilds while they stay the same kind of thing.
		const StringName kept_name = p_element["name"];
		const ObjectID *kept = kept_owned.getptr(kept_name);
		Node *node = kept ? ObjectDB::get_instance<Node>(*kept) : nullptr;
		if (node && String(node->get_meta(SNAME("_motion_signature"), String())) == signature) {
			kept_owned.erase(kept_name);
			if (Node3D *node_3d = Object::cast_to<Node3D>(node)) {
				node_3d->set_transform(p_element["transform"]);
			}
			return node;
		}
	}
	Node *node = nullptr;
	if (kind == MotionAnimation::KIND_CAMERA) {
		node = memnew(Camera3D);
	} else if (kind == MotionAnimation::KIND_POINT) {
		node = memnew(Marker3D);
	} else {
		const Ref<PackedScene> scene = p_element["scene"];
		if (scene.is_valid()) {
			node = scene->instantiate();
		}
		if (!node) {
			node = memnew(Node3D);
		}
	}
	node->set_name(String(StringName(p_element["name"])));
	Node *parent = stage;
	const StringName parent_name = p_element["parent"];
	if (!String(parent_name).is_empty()) {
		Node *element_parent = _get_element(parent_name);
		if (element_parent) {
			parent = element_parent;
		} else {
			WARN_PRINT(vformat("MotionPlayer: the parent \"%s\" of \"%s\" isn't known yet (put it before it in the elements); it is placed in the cutscene's stage.", parent_name, node->get_name()));
		}
	}
	parent->add_child(node, false, INTERNAL_MODE_BACK);
	if (Node3D *node_3d = Object::cast_to<Node3D>(node)) {
		node_3d->set_transform(p_element["transform"]);
		node_3d->reset_physics_interpolation();
	}
	if (editor_preview) {
		node->set_meta(SNAME("_motion_signature"), signature);
		// An owner inside the scene gives it gizmos in the viewer. It isn't the scene's root, so a
		// save of the scene leaves it out.
		node->set_owner(parent);
	}
	return node;
}

NodePath MotionPlayer::_rewrite_path(const NodePath &p_path, Node *p_context, bool *r_missing) const {
	*r_missing = false;
	if (p_path.get_name_count() == 0) {
		return p_path;
	}
	const StringName first = p_path.get_name(0);
	if (!motion.is_valid() || motion->find_element(first) < 0) {
		// Not an element: a path from the context, as it is.
		return p_path;
	}
	Node *node = _get_element(first);
	if (!node) {
		*r_missing = true;
		return p_path;
	}
	const NodePath base = p_context->get_path_to(node);
	Vector<StringName> names;
	for (int i = 0; i < base.get_name_count(); i++) {
		names.push_back(base.get_name(i));
	}
	for (int i = 1; i < p_path.get_name_count(); i++) {
		names.push_back(p_path.get_name(i));
	}
	if (names.is_empty()) {
		names.push_back(".");
	}
	return NodePath(names, p_path.get_subnames(), false);
}

// Remembering what the cutscene changes.

void MotionPlayer::_remember(RestoreKind p_kind, Object *p_object, const Vector<StringName> &p_property, int p_index) {
	if (!p_object) {
		return;
	}
	String key = itos(int64_t(p_object->get_instance_id())) + "|" + itos(p_kind) + "|" + itos(p_index);
	for (const StringName &part : p_property) {
		key += "|" + String(part);
	}
	if (restore_keys.has(key)) {
		return;
	}
	restore_keys.insert(key);

	Restore restore;
	restore.kind = p_kind;
	restore.object = p_object->get_instance_id();
	restore.property = p_property;
	restore.index = p_index;
	switch (p_kind) {
		case RESTORE_PROPERTY: {
			bool valid = false;
			restore.a = p_object->get_indexed(p_property, &valid);
			if (!valid) {
				return;
			}
		} break;
		case RESTORE_TRANSFORM: {
			Node3D *node = Object::cast_to<Node3D>(p_object);
			ERR_FAIL_NULL(node);
			restore.a = node->get_transform();
		} break;
		case RESTORE_BONE: {
			Skeleton3D *skeleton = Object::cast_to<Skeleton3D>(p_object);
			ERR_FAIL_NULL(skeleton);
			ERR_FAIL_INDEX(p_index, skeleton->get_bone_count());
			restore.a = skeleton->get_bone_pose_position(p_index);
			restore.b = skeleton->get_bone_pose_rotation(p_index);
			restore.c = skeleton->get_bone_pose_scale(p_index);
		} break;
		case RESTORE_BLEND_SHAPE: {
			MeshInstance3D *mesh = Object::cast_to<MeshInstance3D>(p_object);
			ERR_FAIL_NULL(mesh);
			restore.a = mesh->get_blend_shape_value(p_index);
		} break;
		case RESTORE_PROCESS_MODE: {
			Node *node = Object::cast_to<Node>(p_object);
			ERR_FAIL_NULL(node);
			restore.a = int(node->get_process_mode());
		} break;
		case RESTORE_MIXER: {
			AnimationMixer *other = Object::cast_to<AnimationMixer>(p_object);
			ERR_FAIL_NULL(other);
			restore.a = other->is_active();
		} break;
		case RESTORE_CAMERA: {
			Camera3D *camera = Object::cast_to<Camera3D>(p_object);
			ERR_FAIL_NULL(camera);
			restore.a = camera->is_current();
		} break;
	}
	restores.push_back(restore);
}

Variant MotionPlayer::preview_get_original(Object *p_object, const Vector<StringName> &p_property, int p_index) const {
	if (!p_object || p_property.is_empty()) {
		return Variant();
	}
	const ObjectID id = p_object->get_instance_id();
	const StringName part = p_property[0];
	for (const Restore &restore : restores) {
		if (restore.object != id) {
			continue;
		}
		switch (restore.kind) {
			case RESTORE_TRANSFORM: {
				if (p_index >= 0) {
					break;
				}
				const Transform3D transform = restore.a;
				if (part == SNAME("position")) {
					return transform.origin;
				} else if (part == SNAME("rotation")) {
					return transform.basis.get_rotation_quaternion();
				} else if (part == SNAME("scale")) {
					return transform.basis.get_scale();
				}
			} break;
			case RESTORE_BONE: {
				if (restore.index != p_index) {
					break;
				}
				if (part == SNAME("position")) {
					return restore.a;
				} else if (part == SNAME("rotation")) {
					return restore.b;
				} else if (part == SNAME("scale")) {
					return restore.c;
				}
			} break;
			case RESTORE_BLEND_SHAPE: {
				if (restore.index == p_index && part == SNAME("blend_shape")) {
					return restore.a;
				}
			} break;
			case RESTORE_PROPERTY: {
				if (restore.property == p_property) {
					return restore.a;
				}
			} break;
			default:
				break;
		}
	}
	return Variant();
}

void MotionPlayer::_remember_track(int p_track, Node *p_context) {
	const NodePath path = playback->track_get_path(p_track);
	Node *node = p_context->get_node_or_null(NodePath(path.get_names(), false));
	if (!node) {
		return;
	}
	switch (playback->track_get_type(p_track)) {
		case Animation::TYPE_POSITION_3D:
		case Animation::TYPE_ROTATION_3D:
		case Animation::TYPE_SCALE_3D: {
			Skeleton3D *skeleton = Object::cast_to<Skeleton3D>(node);
			if (skeleton && path.get_subname_count() == 1) {
				_remember(RESTORE_BONE, skeleton, Vector<StringName>(), skeleton->find_bone(path.get_subname(0)));
			} else if (Object::cast_to<Node3D>(node)) {
				_remember(RESTORE_TRANSFORM, node);
			}
		} break;
		case Animation::TYPE_BLEND_SHAPE: {
			MeshInstance3D *mesh = Object::cast_to<MeshInstance3D>(node);
			if (mesh && path.get_subname_count() == 1) {
				const int shape = mesh->find_blend_shape_by_name(path.get_subname(0));
				if (shape >= 0) {
					_remember(RESTORE_BLEND_SHAPE, mesh, Vector<StringName>(), shape);
				}
			}
		} break;
		case Animation::TYPE_VALUE:
		case Animation::TYPE_BEZIER: {
			if (path.get_subname_count() > 0) {
				_remember(RESTORE_PROPERTY, node, path.get_subnames());
			}
		} break;
		default:
			break;
	}
}

void MotionPlayer::_restore_all(bool p_values) {
	for (int i = int(restores.size()) - 1; i >= 0; i--) {
		const Restore &restore = restores[i];
		Object *object = ObjectDB::get_instance(restore.object);
		if (!object) {
			continue;
		}
		switch (restore.kind) {
			case RESTORE_PROPERTY:
				if (p_values || (restore.property.size() == 1 && restore.property[0] == SNAME("visible"))) {
					object->set_indexed(restore.property, restore.a);
				}
				break;
			case RESTORE_TRANSFORM:
				if (p_values) {
					Node3D *node = Object::cast_to<Node3D>(object);
					node->set_transform(restore.a);
					node->reset_physics_interpolation();
				}
				break;
			case RESTORE_BONE:
				if (p_values) {
					Skeleton3D *skeleton = Object::cast_to<Skeleton3D>(object);
					if (restore.index < skeleton->get_bone_count()) {
						skeleton->set_bone_pose_position(restore.index, restore.a);
						skeleton->set_bone_pose_rotation(restore.index, restore.b);
						skeleton->set_bone_pose_scale(restore.index, restore.c);
					}
				}
				break;
			case RESTORE_BLEND_SHAPE:
				if (p_values) {
					Object::cast_to<MeshInstance3D>(object)->set_blend_shape_value(restore.index, restore.a);
				}
				break;
			case RESTORE_PROCESS_MODE:
				Object::cast_to<Node>(object)->set_process_mode(Node::ProcessMode(int(restore.a)));
				break;
			case RESTORE_MIXER:
				Object::cast_to<AnimationMixer>(object)->set_active(restore.a);
				break;
			case RESTORE_CAMERA: {
				Camera3D *camera = Object::cast_to<Camera3D>(object);
				if (bool(restore.a)) {
					camera->make_current();
				} else if (camera->is_current()) {
					// Not handed to the next camera: that would make another camera current in the scene.
					camera->clear_current(false);
				}
			} break;
		}
	}
	restores.clear();
	restore_keys.clear();
}

// Shots.

void MotionPlayer::_start_blend(Camera3D *p_from, Camera3D *p_to, double p_time, double p_curve) {
	if (!stage || !p_from || !p_to || p_time <= 0.0) {
		blending = false;
		if (p_to && p_to->is_inside_tree()) {
			p_to->make_current();
		}
		return;
	}
	if (!blend_camera) {
		blend_camera = memnew(Camera3D);
		blend_camera->set_name("BlendCamera");
		stage->add_child(blend_camera, false, INTERNAL_MODE_BACK);
	}
	blend_from = p_from->get_instance_id();
	if (p_from == blend_camera) {
		// A glide that starts mid-glide starts from where the view is, held still.
		Camera3D *still = ObjectDB::get_instance<Camera3D>(blend_still);
		if (!still) {
			still = memnew(Camera3D);
			still->set_name("BlendFrom");
			stage->add_child(still, false, INTERNAL_MODE_BACK);
			blend_still = still->get_instance_id();
		}
		still->set_global_transform(blend_camera->get_global_transform());
		still->set_fov(blend_camera->get_fov());
		still->set_near(blend_camera->get_near());
		still->set_far(blend_camera->get_far());
		still->set_h_offset(blend_camera->get_h_offset());
		still->set_v_offset(blend_camera->get_v_offset());
		blend_from = still->get_instance_id();
	}
	blend_to = p_to->get_instance_id();
	blend_elapsed = 0.0;
	blend_time = p_time;
	blend_curve = p_curve;
	blending = true;
	_update_blend(0.0);
	blend_camera->make_current();
}

void MotionPlayer::_update_blend(double p_delta) {
	if (!blending || !blend_camera) {
		return;
	}
	Camera3D *from = ObjectDB::get_instance<Camera3D>(blend_from);
	Camera3D *to = ObjectDB::get_instance<Camera3D>(blend_to);
	if (!to || !to->is_inside_tree()) {
		blending = false;
		return;
	}
	blend_elapsed += p_delta;
	const double t = blend_time > 0.0 ? CLAMP(blend_elapsed / blend_time, 0.0, 1.0) : 1.0;
	if (!from || !from->is_inside_tree() || t >= 1.0) {
		blending = false;
		to->make_current();
		return;
	}
	const real_t w = Math::ease(t, blend_curve);
	const Transform3D a = from->get_global_transform().orthonormalized();
	const Transform3D b = to->get_global_transform().orthonormalized();
	Transform3D xf;
	xf.origin = a.origin.lerp(b.origin, w);
	xf.basis = Basis(a.basis.get_rotation_quaternion().slerp(b.basis.get_rotation_quaternion(), w));
	blend_camera->set_global_transform(xf);
	blend_camera->set_fov(Math::lerp(from->get_fov(), to->get_fov(), w));
	blend_camera->set_near(Math::lerp(from->get_near(), to->get_near(), w));
	blend_camera->set_far(Math::lerp(from->get_far(), to->get_far(), w));
	blend_camera->set_h_offset(Math::lerp(from->get_h_offset(), to->get_h_offset(), w));
	blend_camera->set_v_offset(Math::lerp(from->get_v_offset(), to->get_v_offset(), w));
	Camera3D *look = w < 0.5 ? from : to;
	blend_camera->set_environment(look->get_environment());
	blend_camera->set_attributes(look->get_attributes());
	blend_camera->set_compositor(look->get_compositor());
	blend_camera->set_cull_mask(look->get_cull_mask());
	blend_camera->set_keep_aspect_mode(to->get_keep_aspect_mode());
}

void MotionPlayer::_apply_shot(bool p_allow_blend) {
	int shot = -1;
	for (uint32_t i = 0; i < shots.size(); i++) {
		if (shots[i].start <= time + CMP_EPSILON) {
			shot = i;
		}
	}
	if (shot == current_shot) {
		return;
	}
	const int old_shot = current_shot;
	current_shot = shot;
	Camera3D *camera = nullptr;
	if (shot >= 0) {
		camera = Object::cast_to<Camera3D>(_get_element(shots[shot].camera));
		if (!camera) {
			WARN_PRINT_ONCE(vformat("MotionPlayer: the shot at %.2f s looks through \"%s\", which is not a Camera3D the cutscene has.", shots[shot].start, shots[shot].camera));
		}
	} else {
		// Before the first shot: the game's camera.
		camera = ObjectDB::get_instance<Camera3D>(previous_camera);
	}
	if (camera && camera->is_inside_tree()) {
		Viewport *viewport = camera->get_viewport();
		Camera3D *live = viewport ? viewport->get_camera_3d() : nullptr;
		if (editor_preview) {
			// A camera made current in the editor would be saved as current with the scene.
			if (live) {
				_remember(RESTORE_CAMERA, live);
			}
			_remember(RESTORE_CAMERA, camera);
		}
		const double blend = shot >= 0 ? shots[shot].blend : 0.0;
		if (p_allow_blend && old_shot >= -1 && blend > 0.0 && live && live != camera) {
			const double room = (shot + 1 < int(shots.size()) ? shots[shot + 1].start : get_length()) - shots[shot].start;
			_start_blend(live, camera, MIN(blend, MAX(0.0, room)), shots[shot].blend_curve);
		} else {
			blending = false;
			camera->make_current();
		}
	}
	emit_signal(SNAME("shot_changed"), shot, camera);
}

// Sounds.

void MotionPlayer::_free_sounds() {
	for (SoundClip &clip : sounds) {
		Node *player = ObjectDB::get_instance<Node>(clip.player);
		if (player) {
			if (AudioStreamPlayer3D *player_3d = Object::cast_to<AudioStreamPlayer3D>(player)) {
				player_3d->stop();
			} else if (AudioStreamPlayer *player_2d = Object::cast_to<AudioStreamPlayer>(player)) {
				player_2d->stop();
			}
			player->queue_free();
		}
		clip.player = ObjectID();
	}
}

void MotionPlayer::_update_sounds() {
	const bool running = state == STATE_PLAYING || (state == STATE_PAUSED && !editor_preview);
	for (SoundClip &clip : sounds) {
		const bool active = running && time >= clip.start - CMP_EPSILON && time < clip.end;
		Node *player = ObjectDB::get_instance<Node>(clip.player);
		if (active && !player && clip.stream.is_valid() && stage) {
			const double from = clip.clip_in + MAX(0.0, time - clip.start) * clip.pitch_scale;
			if (clip.positional) {
				AudioStreamPlayer3D *player_3d = memnew(AudioStreamPlayer3D);
				player_3d->set_stream(clip.stream);
				player_3d->set_unit_size(clip.unit_size);
				player_3d->set_max_distance(clip.max_distance);
				player_3d->set_pitch_scale(clip.pitch_scale);
				player_3d->set_bus(clip.bus);
				Node *parent = stage;
				Node3D *attach = Object::cast_to<Node3D>(_get_element(clip.attach));
				if (attach) {
					parent = attach;
				}
				player_3d->set_name("MotionSound");
				parent->add_child(player_3d, true, INTERNAL_MODE_BACK);
				player_3d->set_position(clip.offset);
				player = player_3d;
				player_3d->set_volume_db(clip.volume_db);
				player_3d->play(from);
				player_3d->set_stream_paused(state == STATE_PAUSED);
			} else {
				AudioStreamPlayer *player_2d = memnew(AudioStreamPlayer);
				player_2d->set_stream(clip.stream);
				player_2d->set_pitch_scale(clip.pitch_scale);
				player_2d->set_bus(clip.bus);
				player_2d->set_name("MotionSound");
				stage->add_child(player_2d, true, INTERNAL_MODE_BACK);
				player = player_2d;
				player_2d->set_volume_db(clip.volume_db);
				player_2d->play(from);
				player_2d->set_stream_paused(state == STATE_PAUSED);
			}
			clip.player = player->get_instance_id();
		} else if (!active && player) {
			if (AudioStreamPlayer3D *player_3d = Object::cast_to<AudioStreamPlayer3D>(player)) {
				player_3d->stop();
			} else if (AudioStreamPlayer *player_2d = Object::cast_to<AudioStreamPlayer>(player)) {
				player_2d->stop();
			}
			player->queue_free();
			clip.player = ObjectID();
			player = nullptr;
		}
		if (player) {
			double fade = 1.0;
			if (clip.fade_in > 0.0) {
				fade *= CLAMP((time - clip.start) / clip.fade_in, 0.0, 1.0);
			}
			if (clip.fade_out > 0.0) {
				fade *= CLAMP((clip.end - time) / clip.fade_out, 0.0, 1.0);
			}
			const float volume = clip.volume_db + (fade < 1.0 ? Math::linear_to_db(MAX(fade, 0.00001)) : 0.0);
			if (AudioStreamPlayer3D *player_3d = Object::cast_to<AudioStreamPlayer3D>(player)) {
				player_3d->set_volume_db(volume);
				player_3d->set_stream_paused(state == STATE_PAUSED);
			} else if (AudioStreamPlayer *player_2d = Object::cast_to<AudioStreamPlayer>(player)) {
				player_2d->set_volume_db(volume);
				player_2d->set_stream_paused(state == STATE_PAUSED);
			}
		}
	}
}

// Subtitles.

void MotionPlayer::_update_subtitle() {
	const int line = (state == STATE_PLAYING || state == STATE_PAUSED) && motion.is_valid() ? motion->get_subtitle_at(time) : -1;
	if (line == current_subtitle) {
		return;
	}
	if (current_subtitle >= 0) {
		emit_signal(SNAME("subtitle_hidden"));
	}
	current_subtitle = line;
	if (line < 0) {
		if (subtitle_label) {
			subtitle_label->set_text(String());
		}
		return;
	}
	const String text = motion->get_item_field(MotionAnimation::LIST_SUBTITLES, line, "text");
	const String speaker = motion->get_item_field(MotionAnimation::LIST_SUBTITLES, line, "speaker");
	const double start = motion->get_item_field(MotionAnimation::LIST_SUBTITLES, line, "start");
	const double duration = motion->get_item_field(MotionAnimation::LIST_SUBTITLES, line, "duration");
	if (show_subtitles && stage) {
		if (!subtitle_canvas) {
			subtitle_canvas = memnew(CanvasLayer);
			subtitle_canvas->set_name("Subtitles");
			subtitle_canvas->set_layer(subtitle_layer);
			stage->add_child(subtitle_canvas, false, INTERNAL_MODE_BACK);
			subtitle_label = memnew(Label);
			subtitle_label->set_anchor(SIDE_LEFT, 0.1);
			subtitle_label->set_anchor(SIDE_RIGHT, 0.9);
			subtitle_label->set_anchor(SIDE_TOP, 1.0);
			subtitle_label->set_anchor(SIDE_BOTTOM, 1.0);
			subtitle_label->set_offset(SIDE_TOP, -160);
			subtitle_label->set_offset(SIDE_BOTTOM, -48);
			subtitle_label->set_horizontal_alignment(HORIZONTAL_ALIGNMENT_CENTER);
			subtitle_label->set_vertical_alignment(VERTICAL_ALIGNMENT_BOTTOM);
			subtitle_label->set_autowrap_mode(TextServer::AUTOWRAP_WORD_SMART);
			subtitle_label->set_mouse_filter(Control::MOUSE_FILTER_IGNORE);
			Ref<LabelSettings> settings = subtitle_settings;
			if (settings.is_null()) {
				settings.instantiate();
				settings->set_font_size(26);
				settings->set_outline_size(8);
				settings->set_outline_color(Color(0, 0, 0, 0.9));
			}
			subtitle_label->set_label_settings(settings);
			subtitle_canvas->add_child(subtitle_label);
		}
		subtitle_label->set_text(speaker.is_empty() ? text : speaker + ": " + text);
	}
	emit_signal(SNAME("subtitle_shown"), text, speaker, MAX(0.0, start + duration - time));
}

// Switches.

void MotionPlayer::_update_switches() {
	if (motion.is_null()) {
		return;
	}
	const int count = motion->get_item_count(MotionAnimation::LIST_SWITCHES);
	if (int(switch_states.size()) != count) {
		switch_states.resize(count);
		for (int &value : switch_states) {
			value = -2;
		}
	}
	for (int i = 0; i < count; i++) {
		const int value = motion->get_switch_state(i, time);
		if (value == switch_states[i]) {
			continue;
		}
		switch_states[i] = value;
		Node *node = _get_element(motion->get_item_field(MotionAnimation::LIST_SWITCHES, i, "element"));
		if (!node) {
			continue;
		}
		const MotionAnimation::SwitchMode mode = MotionAnimation::SwitchMode(int(motion->get_item_field(MotionAnimation::LIST_SWITCHES, i, "mode")));
		Vector<StringName> visible_property;
		visible_property.push_back(SNAME("visible"));
		const bool has_visible = node->has_method(SNAME("set_visible"));
		if (mode != MotionAnimation::SWITCH_PROCESS && has_visible) {
			_remember(RESTORE_PROPERTY, node, visible_property);
		}
		if (mode != MotionAnimation::SWITCH_VISIBLE) {
			_remember(RESTORE_PROCESS_MODE, node);
		}
		if (value < 0) {
			// Before the first key: as it was.
			for (const Restore &restore : restores) {
				if (restore.object != node->get_instance_id()) {
					continue;
				}
				if (restore.kind == RESTORE_PROPERTY && mode != MotionAnimation::SWITCH_PROCESS && restore.property == visible_property) {
					node->set("visible", restore.a);
				} else if (restore.kind == RESTORE_PROCESS_MODE && mode != MotionAnimation::SWITCH_VISIBLE) {
					node->set_process_mode(Node::ProcessMode(int(restore.a)));
				}
			}
			continue;
		}
		if (mode != MotionAnimation::SWITCH_PROCESS && has_visible) {
			node->set("visible", value == 1);
		}
		if (mode != MotionAnimation::SWITCH_VISIBLE) {
			if (value == 1) {
				int original = int(Node::PROCESS_MODE_INHERIT);
				for (const Restore &restore : restores) {
					if (restore.object == node->get_instance_id() && restore.kind == RESTORE_PROCESS_MODE) {
						original = restore.a;
					}
				}
				node->set_process_mode(original == int(Node::PROCESS_MODE_DISABLED) ? Node::PROCESS_MODE_INHERIT : Node::ProcessMode(original));
			} else {
				node->set_process_mode(Node::PROCESS_MODE_DISABLED);
			}
		}
	}
}

void MotionPlayer::_update_lanes(bool p_allow_blend) {
	_apply_shot(p_allow_blend);
	_update_switches();
	_update_sounds();
	_update_subtitle();
}

void MotionPlayer::_emit_markers(double p_from, double p_to, bool p_inclusive_from) {
	if (playback.is_null()) {
		return;
	}
	const PackedStringArray names = playback->get_marker_names();
	for (const String &marker : names) {
		const double at = playback->get_marker_time(marker);
		if ((at > p_from || (p_inclusive_from && at >= p_from)) && at <= p_to) {
			emit_signal(SNAME("marker_reached"), StringName(marker));
		}
	}
}

void MotionPlayer::_fire_skip_events(double p_from, double p_to) {
	Node *ctx = _get_context();
	if (!ctx || playback.is_null()) {
		return;
	}
	const bool to_end = p_to >= get_length() - CMP_EPSILON;
	for (int track = 0; track < playback->get_track_count(); track++) {
		const Animation::TrackType type = playback->track_get_type(track);
		if (type != Animation::TYPE_METHOD && type != Animation::TYPE_TRANSMIT) {
			continue;
		}
		const bool flagged = skip_tracks.has(track);
		for (int k = 0; k < playback->track_get_key_count(track); k++) {
			const double at = playback->track_get_key_time(track, k);
			// Keys of a "fire on skip" track fire as the skip passes them; keys at the very end
			// always fire when a skip lands there, as the cutscene would have ended on them.
			const bool passed = flagged && at > p_from && at < p_to - CMP_EPSILON;
			const bool at_end = to_end && at >= p_to - CMP_EPSILON && at > p_from;
			if (!passed && !at_end) {
				continue;
			}
			if (type == Animation::TYPE_METHOD) {
				const NodePath path = playback->track_get_path(track);
				Node *node = ctx->get_node_or_null(NodePath(path.get_names(), false));
				if (!node) {
					continue;
				}
				const StringName method = playback->method_track_get_name(track, k);
				const Vector<Variant> params = playback->method_track_get_params(track, k);
				Array args;
				for (const Variant &param : params) {
					args.push_back(param);
				}
				node->callv(method, args);
			} else if (type == Animation::TYPE_TRANSMIT && GlobalTransmit::get_singleton()) {
				GlobalTransmit::get_singleton()->transmit_array(playback->transmit_track_get_channel(track, k), playback->transmit_track_get_arguments(track, k));
			}
		}
	}
}

// Playing.

void MotionPlayer::_set_processing(bool p_enable) {
	set_process_internal(p_enable && process_callback == PROCESS_IDLE);
	set_physics_process_internal(p_enable && process_callback == PROCESS_PHYSICS);
	set_process_input(p_enable && !Engine::get_singleton()->is_editor_hint());
}

void MotionPlayer::play(double p_from) {
	ERR_FAIL_COND_MSG(!is_inside_tree(), "MotionPlayer: add it to the scene tree before playing.");
	ERR_FAIL_COND_MSG(motion.is_null(), "MotionPlayer: there is no cutscene (motion) to play.");
	if (state == STATE_PAUSED && p_from < 0.0) {
		state = STATE_PLAYING;
		_update_sounds();
		return;
	}
	if (state == STATE_PLAYING || state == STATE_PAUSED) {
		state = STATE_PLAYING;
		seek(MAX(0.0, p_from));
		return;
	}
	if (state == STATE_BLENDING_OUT) {
		_finish_now(skipped_end);
	}

	Node *ctx = get_node_or_null(context);
	ERR_FAIL_NULL_MSG(ctx, vformat("MotionPlayer: the context \"%s\" isn't a node; it is where the cutscene's elements are found from.", String(context)));
	_begin(ctx, p_from, STATE_PLAYING);
	_set_processing(true);
	emit_signal(SNAME("started"));
}

void MotionPlayer::_begin(Node *ctx, double p_from, State p_state) {
	context_id = ctx->get_instance_id();

	// The stage: what the cutscene owns lives here, in the level, and goes when it ends.
	stage = ObjectDB::get_instance<Node3D>(stage_id);
	if (!stage) {
		stage = memnew(Node3D);
		stage->set_name("MotionStage");
		ctx->add_child(stage, true, INTERNAL_MODE_BACK);
		stage_id = stage->get_instance_id();
	}

	Viewport *viewport = ctx->get_viewport();
	Camera3D *live = viewport ? viewport->get_camera_3d() : nullptr;
	previous_camera = live ? live->get_instance_id() : ObjectID();

	// Elements: found ones first, so owned ones can hang under them.
	elements.clear();
	element_index.clear();
	missing.clear();
	const int element_count = motion->get_item_count(MotionAnimation::LIST_ELEMENTS);
	elements.resize(element_count);
	for (int i = 0; i < element_count; i++) {
		const Dictionary element = motion->get_item(MotionAnimation::LIST_ELEMENTS, i);
		elements[i].name = element["name"];
		elements[i].restore = element["restore"];
		element_index[elements[i].name] = i;
	}
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < element_count; i++) {
			const Dictionary element = motion->get_item(MotionAnimation::LIST_ELEMENTS, i);
			const bool owned = int(element["source"]) == MotionAnimation::SOURCE_OWNED && !bindings.has(elements[i].name);
			if (owned != (pass == 1)) {
				continue;
			}
			Node *node = owned ? _make_owned(element, ctx) : _resolve_element(element, ctx);
			if (!node) {
				missing.push_back(elements[i].name);
				continue;
			}
			elements[i].node = node->get_instance_id();
			elements[i].owned = owned;
			if (owned) {
				continue;
			}
			if (editor_preview && elements[i].restore) {
				// Moving an element in the viewer to key it never changes the level: each rebuild
				// puts back what it was, and the keys say where it goes.
				if (Object::cast_to<Node3D>(node)) {
					_remember(RESTORE_TRANSFORM, node);
				}
				LocalVector<Skeleton3D *> skeletons;
				if (Skeleton3D *own_skeleton = Object::cast_to<Skeleton3D>(node)) {
					skeletons.push_back(own_skeleton);
				}
				for (const Variant &found : node->find_children("*", "Skeleton3D", true, false)) {
					skeletons.push_back(Object::cast_to<Skeleton3D>(found.get_validated_object()));
				}
				for (Skeleton3D *skeleton : skeletons) {
					for (int bone = 0; skeleton && bone < skeleton->get_bone_count(); bone++) {
						_remember(RESTORE_BONE, skeleton, Vector<StringName>(), bone);
					}
				}
			}
			if (bool(element["take_over"])) {
				// The element's own animations would fight the cutscene for its bones and properties.
				LocalVector<Node *> mixers;
				if (Object::cast_to<AnimationMixer>(node)) {
					mixers.push_back(node);
				}
				for (const Variant &found : node->find_children("*", "AnimationMixer", true, false)) {
					mixers.push_back(Object::cast_to<Node>(found));
				}
				for (Node *found : mixers) {
					AnimationMixer *other = Object::cast_to<AnimationMixer>(found);
					if (other && other != mixer && other->is_active()) {
						_remember(RESTORE_MIXER, other);
						other->set_active(false);
					}
				}
			}
			if (bool(element["hide"]) && node->has_method(SNAME("set_visible"))) {
				Vector<StringName> property;
				property.push_back(SNAME("visible"));
				_remember(RESTORE_PROPERTY, node, property);
				node->set("visible", false);
			}
			if (bool(element["stop_processing"])) {
				_remember(RESTORE_PROCESS_MODE, node);
				node->set_process_mode(Node::PROCESS_MODE_DISABLED);
			}
		}
	}
	if (!missing.is_empty()) {
		const String file = motion->get_path().get_file();
		WARN_PRINT(vformat("MotionPlayer: %s plays without %s (not found from \"%s\"); their tracks and clips are left out.", file.is_empty() ? String("the cutscene") : "\"" + file + "\"", String(", ").join(missing), String(ctx->get_name())));
	}

	// The animation, with element names turned into real paths.
	const Ref<Animation> source = motion->get_animation();
	playback.instantiate();
	playback->set_length(motion->get_length());
	playback->set_step(1.0 / motion->get_fps());
	playback->set_loop_mode(Animation::LOOP_NONE);
	skip_tracks.clear();
	HashSet<String> fire_on_skip;
	for (const String &path : motion->get_fire_on_skip()) {
		fire_on_skip.insert(path);
	}
	if (source.is_valid()) {
		for (int t = 0; t < source->get_track_count(); t++) {
			bool element_missing = false;
			const NodePath path = _rewrite_path(source->track_get_path(t), ctx, &element_missing);
			if (element_missing) {
				continue;
			}
			source->copy_track(t, playback);
			const int track = playback->get_track_count() - 1;
			playback->track_set_path(track, path);
			const Animation::TrackType type = playback->track_get_type(track);
			if ((type == Animation::TYPE_METHOD || type == Animation::TYPE_TRANSMIT) && fire_on_skip.has(String(source->track_get_path(t)))) {
				skip_tracks.push_back(track);
			}
		}
		for (const String &marker : source->get_marker_names()) {
			playback->add_marker(marker, source->get_marker_time(marker));
		}
	}
	for (int t = 0; t < playback->get_track_count(); t++) {
		// Whether the track's element is put back: look it up by the node the track starts at.
		bool restore = true;
		const NodePath path = playback->track_get_path(t);
		Node *node = ctx->get_node_or_null(NodePath(path.get_names(), false));
		for (const ElementState &element_state : elements) {
			Node *element_node = ObjectDB::get_instance<Node>(element_state.node);
			if (element_node && node && (element_node == node || element_node->is_ancestor_of(node))) {
				restore = element_state.restore && !element_state.owned;
				break;
			}
		}
		if (restore) {
			_remember_track(t, ctx);
		}
	}

	Ref<AnimationLibrary> library;
	library.instantiate();
	library->add_animation(motion_animation_name(), playback);
	if (mixer->has_animation_library(StringName())) {
		mixer->remove_animation_library(StringName());
	}
	mixer->add_animation_library(StringName(), library);
	mixer->set_root_node(mixer->get_path_to(ctx));
	mixer->set_active(true);

	// Lanes.
	shots.clear();
	for (int i = 0; i < motion->get_item_count(MotionAnimation::LIST_SHOTS); i++) {
		const Dictionary item = motion->get_item(MotionAnimation::LIST_SHOTS, i);
		Shot shot;
		shot.start = item["start"];
		shot.camera = item["camera"];
		shot.blend = item["blend"];
		shot.blend_curve = item["blend_curve"];
		uint32_t at = shots.size();
		while (at > 0 && shots[at - 1].start > shot.start) {
			at--;
		}
		shots.insert(at, shot);
	}
	sounds.clear();
	for (int i = 0; i < motion->get_item_count(MotionAnimation::LIST_SOUNDS); i++) {
		const Dictionary item = motion->get_item(MotionAnimation::LIST_SOUNDS, i);
		SoundClip clip;
		clip.start = item["start"];
		clip.end = MIN(motion->get_sound_end(i), motion->get_length());
		clip.clip_in = item["clip_in"];
		clip.stream = item["stream"];
		clip.attach = item["attach"];
		clip.positional = item["positional"];
		clip.offset = item["offset"];
		clip.volume_db = item["volume_db"];
		clip.pitch_scale = MAX(0.01, double(item["pitch_scale"]));
		clip.unit_size = item["unit_size"];
		clip.max_distance = item["max_distance"];
		clip.bus = item["bus"];
		clip.fade_in = item["fade_in"];
		clip.fade_out = item["fade_out"];
		if (!String(clip.attach).is_empty() && motion->find_element(clip.attach) >= 0 && !_get_element(clip.attach)) {
			continue; // Attached to an element this level doesn't have.
		}
		sounds.push_back(clip);
	}
	switch_states.clear();
	current_shot = -2;
	current_subtitle = -1;
	time = CLAMP(p_from, 0.0, motion->get_length());
	skip_held = 0.0;
	skipped_end = false;
	blending = false;
	state = p_state;

	mixer->play(motion_animation_name());
	if (time > 0.0 || editor_preview) {
		mixer->seek(time, true, true);
	} else {
		mixer->advance(0.0);
	}
	// The first shot cuts in: a cutscene starts on its shot, it doesn't glide to it. Before its
	// first shot the game's camera stays.
	_update_lanes(false);
	if (!editor_preview) {
		_emit_markers(time, time, true);
	}
}

void MotionPlayer::pause() {
	if (state != STATE_PLAYING) {
		return;
	}
	state = STATE_PAUSED;
	_update_sounds();
}

void MotionPlayer::seek(double p_time) {
	if (state != STATE_PLAYING && state != STATE_PAUSED) {
		return;
	}
	time = CLAMP(p_time, 0.0, get_length());
	_free_sounds();
	// Values only: a seek never calls methods or transmits.
	mixer->seek(time, true, true);
	_update_lanes(false);
}

void MotionPlayer::preview_sample(double p_time) {
	ERR_FAIL_COND(!editor_preview || state == STATE_STOPPED || !mixer);
	mixer->seek(CLAMP(p_time, 0.0, get_length()), true, true);
}

void MotionPlayer::preview_sample_done() {
	ERR_FAIL_COND(!editor_preview || state == STATE_STOPPED || !mixer);
	mixer->seek(time, true, true);
}

void MotionPlayer::skip() {
	if (state != STATE_PLAYING && state != STATE_PAUSED) {
		return;
	}
	double target = get_length();
	if (playback.is_valid() && playback->has_marker(SNAME("skip"))) {
		const double marker = playback->get_marker_time(SNAME("skip"));
		if (marker > time + CMP_EPSILON) {
			target = marker;
		}
	}
	_fire_skip_events(time, target);
	if (state == STATE_STOPPED) {
		return; // An event stopped the cutscene.
	}
	_free_sounds();
	time = target;
	// Values only: the mixer would otherwise fire the method key before the new time.
	mixer->seek(time, true, true);
	if (state == STATE_STOPPED) {
		return;
	}
	if (target >= get_length() - CMP_EPSILON) {
		_update_switches();
		_finish_now(true);
		return;
	}
	state = STATE_PLAYING;
	_update_lanes(false);
}

void MotionPlayer::stop() {
	if (state == STATE_STOPPED) {
		return;
	}
	_cleanup(true);
	emit_signal(SNAME("stopped"));
	if (free_when_finished && is_inside_tree()) {
		queue_free();
	}
}

// Editor preview.

void MotionPlayer::set_editor_preview(bool p_preview) {
	ERR_FAIL_COND_MSG(state != STATE_STOPPED, "MotionPlayer: stop it before changing the editor preview.");
	editor_preview = p_preview;
}

void MotionPlayer::preview_rebuild(double p_time) {
	ERR_FAIL_COND(!editor_preview);
	Node *ctx = is_inside_tree() ? get_node_or_null(context) : nullptr;
	if (!ctx || motion.is_null()) {
		preview_end();
		return;
	}
	const bool was_playing = state == STATE_PLAYING;
	if (state != STATE_STOPPED) {
		// Put the scene back, but keep the cutscene's own nodes for the next build.
		kept_owned.clear();
		for (const ElementState &element : elements) {
			if (element.owned && ObjectDB::get_instance(element.node)) {
				kept_owned[element.name] = element.node;
			}
		}
		_free_sounds();
		blending = false;
		mixer->stop();
		_restore_all(true);
		if (blend_camera) {
			blend_camera->queue_free();
			blend_camera = nullptr;
		}
		Node *still = ObjectDB::get_instance<Node>(blend_still);
		if (still) {
			still->queue_free();
		}
		blend_still = ObjectID();
		state = STATE_STOPPED;
	}
	_begin(ctx, p_time, was_playing ? STATE_PLAYING : STATE_PAUSED);
	// Nodes of elements that went away or changed kind.
	for (const KeyValue<StringName, ObjectID> &E : kept_owned) {
		Node *node = ObjectDB::get_instance<Node>(E.value);
		if (node) {
			if (node->get_parent()) {
				node->get_parent()->remove_child(node);
			}
			node->queue_free();
		}
	}
	kept_owned.clear();
	_set_processing(true);
}

void MotionPlayer::preview_end() {
	if (state != STATE_STOPPED) {
		_cleanup(true);
	}
	for (const KeyValue<StringName, ObjectID> &E : kept_owned) {
		Node *node = ObjectDB::get_instance<Node>(E.value);
		if (node) {
			node->queue_free();
		}
	}
	kept_owned.clear();
}

void MotionPlayer::_process_frame(double p_delta) {
	if (state == STATE_BLENDING_OUT) {
		_update_blend(p_delta);
		if (!blending) {
			_finish_now(skipped_end);
		}
		return;
	}
	if (state != STATE_PLAYING) {
		return;
	}
	if (skippable && skip_hold_time > 0.0 && !Engine::get_singleton()->is_editor_hint() && InputMap::get_singleton()->has_action(skip_action)) {
		const double before = skip_held;
		skip_held = Input::get_singleton()->is_action_pressed(skip_action) ? skip_held + p_delta : 0.0;
		if (skip_held != before) {
			emit_signal(SNAME("skip_hold_changed"), MIN(1.0, skip_held / skip_hold_time));
		}
		if (skip_held >= skip_hold_time) {
			skip_held = 0.0;
			skip();
			return;
		}
	}
	const double length = get_length();
	const double next = MIN(time + p_delta * speed_scale, length);
	const double step = next - time;
	const double from = time;
	time = next;
	mixer->advance(step);
	if (state != STATE_PLAYING) {
		return; // A key stopped, skipped or paused the cutscene.
	}
	_update_blend(p_delta);
	_emit_markers(from, next, false);
	if (state != STATE_PLAYING) {
		return;
	}
	_update_lanes(true);
	if (time >= length - CMP_EPSILON) {
		if (editor_preview) {
			pause(); // The preview waits at the end.
			return;
		}
		_end(false);
	}
}

void MotionPlayer::_end(bool p_skipped) {
	_free_sounds();
	if (current_subtitle >= 0) {
		current_subtitle = -1;
		if (subtitle_label) {
			subtitle_label->set_text(String());
		}
		emit_signal(SNAME("subtitle_hidden"));
	}
	Camera3D *back = ObjectDB::get_instance<Camera3D>(previous_camera);
	Viewport *viewport = is_inside_tree() ? get_viewport() : nullptr;
	Camera3D *live = viewport ? viewport->get_camera_3d() : nullptr;
	if (restore_camera && camera_blend_out > 0.0 && back && back->is_inside_tree() && live && live != back) {
		skipped_end = p_skipped;
		state = STATE_BLENDING_OUT;
		_start_blend(live, back, camera_blend_out, -2.0);
		if (state == STATE_BLENDING_OUT && blending) {
			return;
		}
	}
	_finish_now(p_skipped);
}

void MotionPlayer::_finish_now(bool p_skipped) {
	_cleanup(true);
	emit_signal(SNAME("finished"), p_skipped);
	if (free_when_finished && is_inside_tree()) {
		queue_free();
	}
}

void MotionPlayer::_cleanup(bool p_restore_camera) {
	state = STATE_STOPPED;
	_set_processing(false);
	_free_sounds();
	if (current_subtitle >= 0) {
		current_subtitle = -1;
		emit_signal(SNAME("subtitle_hidden"));
	}
	blending = false;
	if (mixer) {
		mixer->stop();
		mixer->set_active(false);
	}
	// The screen goes back first, so freeing the cutscene's cameras never leaves it to chance.
	if (p_restore_camera && restore_camera) {
		Camera3D *back = ObjectDB::get_instance<Camera3D>(previous_camera);
		if (back && back->is_inside_tree()) {
			back->make_current();
		}
	}
	_restore_all(true);
	for (ElementState &element : elements) {
		if (element.owned) {
			Node *node = ObjectDB::get_instance<Node>(element.node);
			if (node) {
				node->queue_free();
			}
		}
	}
	Node *stage_node = ObjectDB::get_instance<Node>(stage_id);
	if (stage_node) {
		// Leaving the tree, the level is busy with its children and frees the stage itself.
		if (stage_node->get_parent() && !exiting_tree) {
			stage_node->get_parent()->remove_child(stage_node);
		}
		stage_node->queue_free();
	}
	stage = nullptr;
	stage_id = ObjectID();
	blend_camera = nullptr;
	blend_still = ObjectID();
	subtitle_canvas = nullptr;
	subtitle_label = nullptr;
	elements.clear();
	element_index.clear();
	shots.clear();
	sounds.clear();
	switch_states.clear();
	skip_tracks.clear();
	current_shot = -1;
}

// Queries.

bool MotionPlayer::is_playing() const {
	return state == STATE_PLAYING || state == STATE_BLENDING_OUT;
}

bool MotionPlayer::is_active() const {
	return state != STATE_STOPPED;
}

MotionPlayer::State MotionPlayer::get_state() const {
	return state;
}

double MotionPlayer::get_time() const {
	return time;
}

double MotionPlayer::get_length() const {
	return motion.is_valid() ? motion->get_length() : 0.0;
}

int MotionPlayer::get_current_shot() const {
	return current_shot < 0 ? -1 : current_shot;
}

Camera3D *MotionPlayer::get_shot_camera() const {
	if (current_shot < 0 || current_shot >= int(shots.size())) {
		return nullptr;
	}
	return Object::cast_to<Camera3D>(_get_element(shots[current_shot].camera));
}

Node *MotionPlayer::get_element_node(const StringName &p_element) const {
	return _get_element(p_element);
}

PackedStringArray MotionPlayer::get_missing_elements() const {
	return missing;
}

AnimationPlayer *MotionPlayer::get_animation_player() const {
	return mixer;
}

// One line from code.

MotionPlayer *MotionPlayer::play_motion(const Ref<MotionAnimation> &p_motion, Node *p_context, const Dictionary &p_bindings) {
	ERR_FAIL_COND_V_MSG(p_motion.is_null(), nullptr, "MotionPlayer.play_motion(): there is no cutscene to play.");
	ERR_FAIL_NULL_V_MSG(p_context, nullptr, "MotionPlayer.play_motion(): give the node the cutscene plays in (its context), such as the level.");
	MotionPlayer *player = memnew(MotionPlayer);
	player->set_motion(p_motion);
	player->set_free_when_finished(true);
	player->play_on_ready = true;
	const String file = p_motion->get_path().get_file().get_basename();
	player->set_name(file.is_empty() ? String("MotionPlayer") : ("MotionPlayer_" + file).validate_node_name());
	for (const KeyValue<Variant, Variant> &E : p_bindings) {
		Node *node = Object::cast_to<Node>(E.value.get_validated_object());
		ERR_CONTINUE_MSG(!node, vformat("MotionPlayer.play_motion(): the binding \"%s\" isn't a node.", String(E.key)));
		player->bind(E.key, node);
	}
	// Deferred: this is often called from a signal (a trigger) while the tree is busy.
	p_context->call_deferred(SNAME("add_child"), player, true);
	return player;
}

MotionPlayer *MotionPlayer::play_file(const String &p_path, Node *p_context, const Dictionary &p_bindings) {
	const Ref<MotionAnimation> loaded = ResourceLoader::load(p_path);
	ERR_FAIL_COND_V_MSG(loaded.is_null(), nullptr, vformat("MotionPlayer.play_file(): \"%s\" is not a cutscene (.maa) that can be loaded.", p_path));
	return play_motion(loaded, p_context, p_bindings);
}

// Node.

void MotionPlayer::input(const Ref<InputEvent> &p_event) {
	if (state != STATE_PLAYING || !skippable || skip_hold_time > 0.0 || p_event.is_null()) {
		return;
	}
	if (!InputMap::get_singleton()->has_action(skip_action)) {
		return;
	}
	if (p_event->is_action_pressed(skip_action, false, false)) {
		if (is_inside_tree()) {
			get_viewport()->set_input_as_handled();
		}
		skip();
	}
}

void MotionPlayer::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_READY: {
			if ((autoplay || play_on_ready) && !Engine::get_singleton()->is_editor_hint() && motion.is_valid()) {
				play_on_ready = false;
				play();
			}
		} break;
		case NOTIFICATION_INTERNAL_PROCESS: {
			if (process_callback == PROCESS_IDLE) {
				_process_frame(get_process_delta_time());
			}
		} break;
		case NOTIFICATION_INTERNAL_PHYSICS_PROCESS: {
			if (process_callback == PROCESS_PHYSICS) {
				_process_frame(get_physics_process_delta_time());
			}
		} break;
		case NOTIFICATION_EXIT_TREE: {
			if (state != STATE_STOPPED) {
				// The level is going (a scene change from a key, say): put things back quietly.
				exiting_tree = true;
				_cleanup(false);
				exiting_tree = false;
			}
		} break;
	}
}

void MotionPlayer::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_motion", "motion"), &MotionPlayer::set_motion);
	ClassDB::bind_method(D_METHOD("get_motion"), &MotionPlayer::get_motion);
	ClassDB::bind_method(D_METHOD("set_context", "context"), &MotionPlayer::set_context);
	ClassDB::bind_method(D_METHOD("get_context"), &MotionPlayer::get_context);
	ClassDB::bind_method(D_METHOD("set_autoplay", "autoplay"), &MotionPlayer::set_autoplay);
	ClassDB::bind_method(D_METHOD("is_autoplay"), &MotionPlayer::is_autoplay);
	ClassDB::bind_method(D_METHOD("set_speed_scale", "scale"), &MotionPlayer::set_speed_scale);
	ClassDB::bind_method(D_METHOD("get_speed_scale"), &MotionPlayer::get_speed_scale);
	ClassDB::bind_method(D_METHOD("set_process_callback", "callback"), &MotionPlayer::set_process_callback);
	ClassDB::bind_method(D_METHOD("get_process_callback"), &MotionPlayer::get_process_callback);
	ClassDB::bind_method(D_METHOD("set_skippable", "skippable"), &MotionPlayer::set_skippable);
	ClassDB::bind_method(D_METHOD("is_skippable"), &MotionPlayer::is_skippable);
	ClassDB::bind_method(D_METHOD("set_skip_action", "action"), &MotionPlayer::set_skip_action);
	ClassDB::bind_method(D_METHOD("get_skip_action"), &MotionPlayer::get_skip_action);
	ClassDB::bind_method(D_METHOD("set_skip_hold_time", "time"), &MotionPlayer::set_skip_hold_time);
	ClassDB::bind_method(D_METHOD("get_skip_hold_time"), &MotionPlayer::get_skip_hold_time);
	ClassDB::bind_method(D_METHOD("set_restore_camera", "restore"), &MotionPlayer::set_restore_camera);
	ClassDB::bind_method(D_METHOD("is_restoring_camera"), &MotionPlayer::is_restoring_camera);
	ClassDB::bind_method(D_METHOD("set_camera_blend_out", "time"), &MotionPlayer::set_camera_blend_out);
	ClassDB::bind_method(D_METHOD("get_camera_blend_out"), &MotionPlayer::get_camera_blend_out);
	ClassDB::bind_method(D_METHOD("set_show_subtitles", "show"), &MotionPlayer::set_show_subtitles);
	ClassDB::bind_method(D_METHOD("is_showing_subtitles"), &MotionPlayer::is_showing_subtitles);
	ClassDB::bind_method(D_METHOD("set_subtitle_settings", "settings"), &MotionPlayer::set_subtitle_settings);
	ClassDB::bind_method(D_METHOD("get_subtitle_settings"), &MotionPlayer::get_subtitle_settings);
	ClassDB::bind_method(D_METHOD("set_subtitle_layer", "layer"), &MotionPlayer::set_subtitle_layer);
	ClassDB::bind_method(D_METHOD("get_subtitle_layer"), &MotionPlayer::get_subtitle_layer);
	ClassDB::bind_method(D_METHOD("set_free_when_finished", "free"), &MotionPlayer::set_free_when_finished);
	ClassDB::bind_method(D_METHOD("is_freeing_when_finished"), &MotionPlayer::is_freeing_when_finished);

	ClassDB::bind_method(D_METHOD("bind", "element", "node"), &MotionPlayer::bind);
	ClassDB::bind_method(D_METHOD("unbind", "element"), &MotionPlayer::unbind);
	ClassDB::bind_method(D_METHOD("clear_bindings"), &MotionPlayer::clear_bindings);
	ClassDB::bind_method(D_METHOD("get_bindings"), &MotionPlayer::get_bindings);

	ClassDB::bind_method(D_METHOD("play", "from"), &MotionPlayer::play, DEFVAL(-1.0));
	ClassDB::bind_method(D_METHOD("pause"), &MotionPlayer::pause);
	ClassDB::bind_method(D_METHOD("stop"), &MotionPlayer::stop);
	ClassDB::bind_method(D_METHOD("seek", "time"), &MotionPlayer::seek);
	ClassDB::bind_method(D_METHOD("skip"), &MotionPlayer::skip);

	ClassDB::bind_method(D_METHOD("is_playing"), &MotionPlayer::is_playing);
	ClassDB::bind_method(D_METHOD("is_active"), &MotionPlayer::is_active);
	ClassDB::bind_method(D_METHOD("get_state"), &MotionPlayer::get_state);
	ClassDB::bind_method(D_METHOD("get_time"), &MotionPlayer::get_time);
	ClassDB::bind_method(D_METHOD("get_length"), &MotionPlayer::get_length);
	ClassDB::bind_method(D_METHOD("get_current_shot"), &MotionPlayer::get_current_shot);
	ClassDB::bind_method(D_METHOD("get_shot_camera"), &MotionPlayer::get_shot_camera);
	ClassDB::bind_method(D_METHOD("get_element_node", "element"), &MotionPlayer::get_element_node);
	ClassDB::bind_method(D_METHOD("get_missing_elements"), &MotionPlayer::get_missing_elements);
	ClassDB::bind_method(D_METHOD("get_animation_player"), &MotionPlayer::get_animation_player);

	ClassDB::bind_static_method("MotionPlayer", D_METHOD("play_motion", "motion", "context", "bindings"), &MotionPlayer::play_motion, DEFVAL(Dictionary()));
	ClassDB::bind_static_method("MotionPlayer", D_METHOD("play_file", "path", "context", "bindings"), &MotionPlayer::play_file, DEFVAL(Dictionary()));

	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "motion", PROPERTY_HINT_RESOURCE_TYPE, "MotionAnimation"), "set_motion", "get_motion");
	ADD_PROPERTY(PropertyInfo(Variant::NODE_PATH, "context"), "set_context", "get_context");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "autoplay"), "set_autoplay", "is_autoplay");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "speed_scale", PROPERTY_HINT_RANGE, "0,4,0.01,or_greater"), "set_speed_scale", "get_speed_scale");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "process_callback", PROPERTY_HINT_ENUM, "Idle,Physics"), "set_process_callback", "get_process_callback");

	ADD_GROUP("Skip", "skip");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "skippable"), "set_skippable", "is_skippable");
	ADD_PROPERTY(PropertyInfo(Variant::STRING_NAME, "skip_action", PROPERTY_HINT_INPUT_NAME), "set_skip_action", "get_skip_action");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "skip_hold_time", PROPERTY_HINT_RANGE, "0,5,0.05,or_greater,suffix:s"), "set_skip_hold_time", "get_skip_hold_time");

	ADD_GROUP("Camera", "");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "restore_camera"), "set_restore_camera", "is_restoring_camera");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "camera_blend_out", PROPERTY_HINT_RANGE, "0,5,0.01,or_greater,suffix:s"), "set_camera_blend_out", "get_camera_blend_out");

	ADD_GROUP("Subtitles", "subtitle");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "show_subtitles"), "set_show_subtitles", "is_showing_subtitles");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "subtitle_settings", PROPERTY_HINT_RESOURCE_TYPE, "LabelSettings"), "set_subtitle_settings", "get_subtitle_settings");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "subtitle_layer", PROPERTY_HINT_RANGE, "-128,128,1"), "set_subtitle_layer", "get_subtitle_layer");

	ADD_GROUP("", "");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "free_when_finished"), "set_free_when_finished", "is_freeing_when_finished");

	ADD_SIGNAL(MethodInfo("started"));
	ADD_SIGNAL(MethodInfo("finished", PropertyInfo(Variant::BOOL, "skipped")));
	ADD_SIGNAL(MethodInfo("stopped"));
	ADD_SIGNAL(MethodInfo("shot_changed", PropertyInfo(Variant::INT, "index"), PropertyInfo(Variant::OBJECT, "camera", PROPERTY_HINT_RESOURCE_TYPE, "Camera3D")));
	ADD_SIGNAL(MethodInfo("subtitle_shown", PropertyInfo(Variant::STRING, "text"), PropertyInfo(Variant::STRING, "speaker"), PropertyInfo(Variant::FLOAT, "duration")));
	ADD_SIGNAL(MethodInfo("subtitle_hidden"));
	ADD_SIGNAL(MethodInfo("marker_reached", PropertyInfo(Variant::STRING_NAME, "marker")));
	ADD_SIGNAL(MethodInfo("skip_hold_changed", PropertyInfo(Variant::FLOAT, "progress")));

	BIND_ENUM_CONSTANT(PROCESS_IDLE);
	BIND_ENUM_CONSTANT(PROCESS_PHYSICS);

	BIND_ENUM_CONSTANT(STATE_STOPPED);
	BIND_ENUM_CONSTANT(STATE_PLAYING);
	BIND_ENUM_CONSTANT(STATE_PAUSED);
	BIND_ENUM_CONSTANT(STATE_BLENDING_OUT);
}

MotionPlayer::MotionPlayer() {
	mixer = memnew(AnimationPlayer);
	mixer->set_name("MotionMixer");
	mixer->set_callback_mode_process(AnimationMixer::ANIMATION_CALLBACK_MODE_PROCESS_MANUAL);
	mixer->set_callback_mode_method(AnimationMixer::ANIMATION_CALLBACK_MODE_METHOD_IMMEDIATE);
	mixer->set_active(false);
	add_child(mixer, false, INTERNAL_MODE_FRONT);
}

MotionPlayer::~MotionPlayer() {
}

/**************************************************************************/
/*  fracture_3d.cpp                                                       */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "fracture_3d.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "scene/3d/physics/animatable_body_3d.h"
#include "scene/3d/physics/collision_polygon_3d.h"
#include "scene/3d/physics/collision_shape_3d.h"
#include "scene/resources/3d/concave_polygon_shape_3d.h"
#include "scene/resources/3d/convex_polygon_shape_3d.h"
#include "scene/resources/3d/world_3d.h"
#include "scene/resources/physics_material.h"
#include "servers/physics_3d/physics_server_3d.h"
#include "servers/rendering/rendering_server.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_undo_redo_manager.h"
#endif

SelfList<Fracture3D::Debris>::List Fracture3D::all_debris;
int Fracture3D::all_debris_count = 0;
uint64_t Fracture3D::busy_frame = 0;
int Fracture3D::busy_pieces = 0;

// A piece's body is a little smaller than the piece. Neighbours would otherwise start
// inside each other, and be thrown apart.
static constexpr float BODY_SHRINK = 0.93f;
static constexpr float VANISH_TIME = 0.7f;
static constexpr float LONGEST_FALL = 20.0f;
// When one blast breaks many objects, the next ones wait a frame once this many pieces have
// been made. Nobody can see the wait, but everybody would see one very long frame.
static constexpr int PIECES_PER_FRAME = 40;

static bool _is_editing() {
	return Engine::get_singleton()->is_editor_hint();
}

// ---------------------------------------------------------------------------
// Cutting
// ---------------------------------------------------------------------------

FractureSettings Fracture3D::_get_settings() const {
	FractureSettings settings;
	settings.pattern = pattern;
	settings.pieces = piece_count;
	settings.seed = seed;
	settings.jaggedness = pattern == PATTERN_GLASS ? 0.0f : jaggedness;
	settings.hollow = hollow;
	settings.thickness = thickness;
	settings.grain = grain;
	settings.splinter_length = splinter_length;
	return settings;
}

uint32_t Fracture3D::_hash_settings() const {
	const FractureSettings settings = _get_settings();
	uint32_t h = hash_murmur3_one_32(settings.pattern);
	h = hash_murmur3_one_32(settings.pieces, h);
	h = hash_murmur3_one_32(settings.seed, h);
	h = hash_murmur3_one_float(settings.jaggedness, h);
	h = hash_murmur3_one_32(settings.hollow, h);
	h = hash_murmur3_one_float(settings.thickness, h);
	if (pattern == PATTERN_SPLINTERS) {
		h = hash_murmur3_one_float(settings.grain.x, h);
		h = hash_murmur3_one_float(settings.grain.y, h);
		h = hash_murmur3_one_float(settings.grain.z, h);
		h = hash_murmur3_one_float(settings.splinter_length, h);
	}
	return hash_fmix32(h);
}

void Fracture3D::_run_job(void *p_job) {
	CutJob *cut = static_cast<CutJob *>(p_job);
	cut->pieces = FractureCutter::cut(cut->source, cut->settings, &cut->message);
}

void Fracture3D::_start_job(const FractureSource &p_source, const FractureSettings &p_settings, bool p_keep) {
	_cancel_job();
	job = memnew(CutJob);
	job->source = p_source;
	job->settings = p_settings;
	job->settings_hash = _hash_settings();
	job->keep = p_keep;
	job->task = WorkerThreadPool::get_singleton()->add_native_task(&Fracture3D::_run_job, job, true, SNAME("Fracture3D"));
	_update_processing();
}

void Fracture3D::_cancel_job() {
	if (job) {
		WorkerThreadPool::get_singleton()->wait_for_task_completion(job->task);
		memdelete(job);
		job = nullptr;
	}
}

void Fracture3D::_finish_job() {
	WorkerThreadPool::get_singleton()->wait_for_task_completion(job->task);
	CutJob *done = job;
	job = nullptr;

	Ref<FractureData3D> made;
	if (!done->pieces.is_empty()) {
		made.instantiate();
		made->setup(done->source, done->pieces, done->settings_hash);
	}
	cut_message = done->message;
	if (done->keep) {
		if (made.is_valid()) {
			set_data(made);
		}
	} else if (made.is_valid()) {
		recut_center = done->settings.focus;
		_set_live(made);
		live_is_recut = true;
	} else {
		live_is_recut = true; // Break along the cuts that were made before.
	}
	memdelete(done);
	update_configuration_warnings();
	if (!pending_hits.is_empty()) {
		if (live.is_valid()) {
			_apply_hits();
		} else {
			pending_hits.clear();
			impactors.clear();
		}
	}
	_update_processing();
}

bool Fracture3D::fracture() {
	_cancel_job();
	recut_delay = -1.0f;
	const FractureSource source = FractureSource::from_mesh(mesh);
	String message;
	const Vector<FracturePiece> pieces = FractureCutter::cut(source, _get_settings(), &message);
	cut_message = message;
	if (pieces.is_empty()) {
		update_configuration_warnings();
		ERR_FAIL_V_MSG(false, vformat("%s could not be fractured. %s", is_inside_tree() ? String(get_path()) : String(get_name()), message));
	}
	Ref<FractureData3D> made;
	made.instantiate();
	made->setup(source, pieces, _hash_settings());
	set_data(made);
	return true;
}

void Fracture3D::_pattern_changed() {
	update_configuration_warnings();
	// In the editor, an object that was cut before follows its settings by itself.
	if (_is_editing() && is_ready() && data.is_valid() && mesh.is_valid()) {
		recut_delay = 0.25f;
		_update_processing();
	}
}

void Fracture3D::_mesh_changed() {
	surface_override_materials.resize(mesh.is_valid() ? mesh->get_surface_count() : 0);
	_show_standing();
	notify_property_list_changed();
	_pattern_changed();
}

void Fracture3D::_editor_fracture() {
#ifdef TOOLS_ENABLED
	const Ref<FractureData3D> before = data;
	if (!fracture()) {
		return;
	}
	const Ref<FractureData3D> after = data;
	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	undo_redo->create_action(TTR("Fracture Mesh"), UndoRedo::MERGE_DISABLE, this);
	undo_redo->add_do_property(this, "data", after);
	undo_redo->add_undo_property(this, "data", before);
	undo_redo->commit_action(false);
#endif
}

void Fracture3D::_editor_clear() {
#ifdef TOOLS_ENABLED
	EditorUndoRedoManager *undo_redo = EditorUndoRedoManager::get_singleton();
	undo_redo->create_action(TTR("Clear Fracture"), UndoRedo::MERGE_DISABLE, this);
	undo_redo->add_do_property(this, "data", Variant());
	undo_redo->add_undo_property(this, "data", data);
	undo_redo->commit_action();
#endif
}

Callable Fracture3D::_get_fracture_button() {
	return callable_mp(this, &Fracture3D::_editor_fracture);
}

Callable Fracture3D::_get_clear_button() {
	return callable_mp(this, &Fracture3D::_editor_clear);
}

// ---------------------------------------------------------------------------
// What is standing
// ---------------------------------------------------------------------------

Ref<Material> Fracture3D::_get_slot_material(int p_slot) const {
	if (p_slot == FractureCutter::SLOT_INSIDE) {
		if (inside_material.is_valid()) {
			return inside_material;
		}
		p_slot = 0;
	}
	if (p_slot < surface_override_materials.size() && surface_override_materials[p_slot].is_valid()) {
		return surface_override_materials[p_slot];
	}
	return mesh.is_valid() && p_slot < mesh->get_surface_count() ? mesh->surface_get_material(p_slot) : Ref<Material>();
}

void Fracture3D::_set_live(const Ref<FractureData3D> &p_data) {
	// Data without pieces (damaged, or from another version) counts as not cut.
	live = p_data.is_valid() && p_data->get_piece_count() > 0 ? p_data : Ref<FractureData3D>();
	const int count = live.is_valid() ? live->get_piece_count() : 0;
	attached.resize(count);
	anchored.resize(count);
	damage.resize(count);
	toughness.resize(count);
	attached_count = count;
	broken = false;
	random.seed(uint32_t(seed) * 2654435761u + 1);
	if (count == 0) {
		return;
	}

	AABB whole = live->get_pieces()[0].aabb;
	for (const FracturePiece &piece : live->get_pieces()) {
		whole.merge_with(piece.aabb);
	}
	const Vector3 near = whole.size * 0.01f + Vector3(1e-4f, 1e-4f, 1e-4f);
	for (int p = 0; p < count; p++) {
		const FracturePiece &piece = live->get_pieces()[p];
		attached[p] = 1;
		damage[p] = 0.0f;
		// Shards of glass hang on or let go as they please, which keeps the hole from being round.
		toughness[p] = pattern == PATTERN_GLASS ? random.random(0.6f, 2.2f) : random.random(0.75f, 1.35f);
		bool held = false;
		for (int axis = 0; axis < 3; axis++) {
			held = held || ((anchors & (1u << (axis * 2))) && piece.aabb.position[axis] < whole.position[axis] + near[axis]);
			held = held || ((anchors & (2u << (axis * 2))) && piece.aabb.get_end()[axis] > whole.get_end()[axis] - near[axis]);
		}
		anchored[p] = held;
	}
}

void Fracture3D::_show_standing() {
	if (!broken && (!_is_editing() || preview_spread <= 0.0f || live.is_null())) {
		standing_mesh->set_mesh(mesh);
		for (int s = 0; s < surface_override_materials.size() && s < standing_mesh->get_surface_override_material_count(); s++) {
			standing_mesh->set_surface_override_material(s, surface_override_materials[s]);
		}
		return;
	}
	if (live.is_null()) {
		return;
	}

	LocalVector<int> pieces;
	LocalVector<Transform3D> offsets;
	const bool previewing = _is_editing() && preview_spread > 0.0f;
	AABB whole = live->get_pieces()[0].aabb;
	for (const FracturePiece &piece : live->get_pieces()) {
		whole.merge_with(piece.aabb);
	}
	for (uint32_t p = 0; p < attached.size(); p++) {
		if (attached[p]) {
			pieces.push_back(p);
			offsets.push_back(Transform3D(Basis(), (live->get_pieces()[p].center - whole.get_center()) * preview_spread));
		}
	}
	if (pieces.is_empty()) {
		standing_mesh->set_mesh(Ref<Mesh>());
		return;
	}
	const LocalVector<Array> surfaces = live->build_arrays(pieces, previewing ? nullptr : &attached, previewing ? &offsets : nullptr);
	Ref<ArrayMesh> shown;
	shown.instantiate();
	for (uint32_t s = 0; s < surfaces.size(); s++) {
		if (!surfaces[s].is_empty()) {
			shown->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, surfaces[s]);
			shown->surface_set_material(shown->get_surface_count() - 1, _get_slot_material(int(s) - 1));
		}
	}
	standing_mesh->set_mesh(shown);
}

void Fracture3D::_find_own_shapes(Node *p_node, LocalVector<ObjectID> &r_shapes) {
	for (int i = 0; i < p_node->get_child_count(false); i++) {
		Node *child = p_node->get_child(i, false);
		const CollisionShape3D *shape = Object::cast_to<CollisionShape3D>(child);
		const CollisionPolygon3D *polygon = Object::cast_to<CollisionPolygon3D>(child);
		if ((shape && !shape->is_disabled() && shape->get_shape().is_valid()) || (polygon && !polygon->is_disabled())) {
			r_shapes.push_back(child->get_instance_id());
		} else if (StaticBody3D *body = Object::cast_to<StaticBody3D>(child)) {
			if (!Object::cast_to<AnimatableBody3D>(body) && !Object::cast_to<Fracture3D>(body)) {
				child_bodies.insert(body->get_rid());
				_find_own_shapes(body, r_shapes);
			}
		}
	}
}

void Fracture3D::_make_collision() {
	if (!is_inside_tree()) {
		return;
	}
	bool own_shapes = false;
	if (!_is_editing()) {
		const auto set_disabled = [](ObjectID p_shape, bool p_disabled) {
			if (CollisionShape3D *shape = ObjectDB::get_instance<CollisionShape3D>(p_shape)) {
				shape->set_disabled(p_disabled);
			} else if (CollisionPolygon3D *polygon = ObjectDB::get_instance<CollisionPolygon3D>(p_shape)) {
				polygon->set_disabled(p_disabled);
			}
		};
		if (!broken) {
			for (const ObjectID &shape : switched_off_shapes) {
				set_disabled(shape, false);
			}
			switched_off_shapes.clear();
		}
		LocalVector<ObjectID> shapes;
		child_bodies.clear();
		_find_own_shapes(this, shapes);
		for (const ObjectID &shape : shapes) {
			if (broken) {
				set_disabled(shape, true);
				switched_off_shapes.push_back(shape);
			} else if (ObjectDB::get_instance<Node>(shape)->get_parent() == this) {
				own_shapes = true;
			}
		}
	}
	// Outside a space the body does not rebuild itself after every single shape.
	PhysicsServer3D *physics = PhysicsServer3D::get_singleton();
	const RID space = physics->body_get_space(get_rid());
	physics->body_set_space(get_rid(), RID());

	if (has_shape_owner) {
		remove_shape_owner(shape_owner);
		has_shape_owner = false;
	}
	// As long as it is whole, shapes made by the user take the place of the mesh.
	if (live.is_valid() && attached_count > 0 && !(own_shapes && !broken)) {
		shape_owner = create_shape_owner(this);
		has_shape_owner = true;
		if (!broken) {
			Ref<ConcavePolygonShape3D> shape;
			shape.instantiate();
			shape->set_faces(live->get_surface_faces());
			shape_owner_add_shape(shape_owner, shape);
		} else {
			for (uint32_t p = 0; p < attached.size(); p++) {
				if (attached[p]) {
					Ref<ConvexPolygonShape3D> shape;
					shape.instantiate();
					shape->set_points(live->get_pieces()[p].hull);
					shape_owner_add_shape(shape_owner, shape);
				}
			}
		}
	}
	physics->body_set_space(get_rid(), space);
}

void Fracture3D::_update_standing_flags() {
	standing_mesh->set_layer_mask(render_layers);
	standing_mesh->set_cast_shadows_setting(cast_shadow);
}

void Fracture3D::_update_processing() {
	const bool playing = is_inside_tree() && !_is_editing();
	const bool listening = playing && break_on_impact && attached_count > 0 && (!only_allowed || _has_allowed());
	PhysicsServer3D::get_singleton()->body_set_max_contacts_reported(get_rid(), listening ? 8 : 0);
	set_physics_process_internal(listening || moving_count > 0);
	set_process_internal(is_inside_tree() && (job || recut_delay >= 0.0f || !debris.is_empty() || !pending_hits.is_empty()));
}

// ---------------------------------------------------------------------------
// Hits
// ---------------------------------------------------------------------------

void Fracture3D::_add_hit(const Hit &p_hit) {
	if (_is_editing() || !is_inside_tree()) {
		return;
	}
	pending_hits.push_back(p_hit);
	// Shotgun pellets, or one blast that calls this many times, are worked out together. This
	// also keeps bodies from changing in the middle of a physics callback.
	if (!flush_queued) {
		flush_queued = true;
		callable_mp(this, &Fracture3D::_flush_hits).call_deferred();
	}
}

void Fracture3D::break_at(const Vector3 &p_position, float p_force, const Vector3 &p_direction, Object *p_source) {
	ERR_FAIL_COND(!p_position.is_finite() || !p_direction.is_finite());
	if (!_is_allowed(p_source)) {
		return;
	}
	Hit hit;
	hit.position = p_position;
	hit.force = p_force;
	hit.direction = p_direction.normalized();
	hit.radius = break_radius;
	_add_hit(hit);
}

void Fracture3D::explode(const Vector3 &p_position, float p_radius, float p_force, Object *p_source) {
	ERR_FAIL_COND(!p_position.is_finite());
	if (!_is_allowed(p_source)) {
		return;
	}
	Hit hit;
	hit.position = p_position;
	hit.force = p_force;
	hit.radius = MAX(p_radius, 0.001f);
	_add_hit(hit);
}

void Fracture3D::shatter(const Vector3 &p_direction) {
	ERR_FAIL_COND(!p_direction.is_finite());
	Hit hit;
	hit.position = is_inside_tree() && live.is_valid() ? get_global_transform().xform(standing_mesh->get_aabb().get_center()) : Vector3();
	hit.direction = p_direction.normalized();
	hit.force = strength * 1.5f;
	hit.everywhere = true;
	_add_hit(hit);
}

void Fracture3D::_flush_hits() {
	flush_queued = false;
	if (pending_hits.is_empty() || !is_inside_tree() || job) {
		return; // If cutting is under way, its result picks the hits up.
	}
	if (live.is_null()) {
		if (mesh.is_null()) {
			pending_hits.clear();
			return;
		}
		_start_job(FractureSource::from_mesh(mesh), _get_settings(), true);
		return;
	}
	if (cut_at_impact && !broken && !live_is_recut) {
		const Hit *strongest = &pending_hits[0];
		float force = early_damage;
		for (const Hit &hit : pending_hits) {
			force += hit.force;
			if (hit.force > strongest->force) {
				strongest = &hit;
			}
		}
		if (force < strength) {
			early_damage = force;
			pending_hits.clear();
			impactors.clear();
			return;
		}
		FractureSettings settings = _get_settings();
		settings.has_focus = true;
		settings.focus = to_local(strongest->position);
		_start_job(live->get_source(), settings, false);
		return;
	}
	const uint64_t frame = Engine::get_singleton()->get_process_frames();
	if (busy_frame != frame) {
		busy_frame = frame;
		busy_pieces = 0;
	}
	if (busy_pieces >= PIECES_PER_FRAME) {
		_update_processing(); // Comes back here from the next frame.
		return;
	}
	const int before = debris.size();
	_apply_hits();
	busy_pieces += MAX(int(debris.size()) - before, 0);
}

void Fracture3D::_find_unsupported(LocalVector<LocalVector<int>> &r_groups) const {
	const Vector<FracturePiece> &pieces = live->get_pieces();
	LocalVector<uint8_t> seen;
	seen.resize(attached.size());
	for (uint8_t &s : seen) {
		s = 0;
	}
	LocalVector<int> queue;
	for (uint32_t p = 0; p < attached.size(); p++) {
		if (attached[p] && anchored[p]) {
			seen[p] = 1;
			queue.push_back(p);
		}
	}
	const auto spread = [&]() {
		for (uint32_t at = 0; at < queue.size(); at++) {
			for (int next : pieces[queue[at]].neighbors) {
				if (attached[next] && !seen[next]) {
					seen[next] = 1;
					queue.push_back(next);
				}
			}
		}
	};
	spread();
	for (uint32_t p = 0; p < attached.size(); p++) {
		if (attached[p] && !seen[p]) {
			queue.clear();
			queue.push_back(p);
			seen[p] = 1;
			spread();
			r_groups.push_back(LocalVector<int>(queue));
		}
	}
}

void Fracture3D::_apply_hits() {
	const LocalVector<Hit> hits(pending_hits);
	pending_hits.clear();
	const LocalVector<Impactor> hitters(impactors);
	impactors.clear();
	const float early = early_damage;
	early_damage = 0.0f;

	const Vector<FracturePiece> &pieces = live->get_pieces();
	const Transform3D transform = get_global_transform();
	const Basis turned = transform.basis.orthonormalized();
	piece_scale = turned.transposed() * transform.basis;

	struct Loose {
		int piece;
		Vector3 velocity;
	};
	LocalVector<Loose> loose;
	LocalVector<Vector3> kicks;
	LocalVector<float> best_share;
	kicks.resize(pieces.size());
	best_share.resize(pieces.size());
	for (int p = 0; p < pieces.size(); p++) {
		kicks[p] = Vector3();
		best_share[p] = 0.0f;
		if (attached[p]) {
			damage[p] += early;
		}
	}

	Vector3 first_position;
	for (const Hit &hit : hits) {
		// Distances are measured in a space that is as big as the world.
		const Vector3 local = turned.xform_inv(hit.position - transform.origin);
		LocalVector<float> distances;
		distances.resize(pieces.size());
		float nearest = Math::INF;
		for (int p = 0; p < pieces.size(); p++) {
			if (!attached[p]) {
				continue;
			}
			const AABB box = Transform3D(piece_scale).xform(pieces[p].aabb);
			distances[p] = local.distance_to(local.clamp(box.position, box.get_end()));
			nearest = MIN(nearest, distances[p]);
		}
		// Forgive a point that is a little off the surface.
		const float slack = hit.everywhere ? 0.0f : MIN(nearest, hit.radius * 0.25f);
		for (int p = 0; p < pieces.size(); p++) {
			if (!attached[p]) {
				continue;
			}
			const float share = hit.everywhere ? 1.0f : 1.0f - (distances[p] - slack) / MAX(hit.radius, 0.001f);
			if (share <= 0.0f) {
				continue;
			}
			damage[p] += hit.force * share;
			if (share > best_share[p]) {
				best_share[p] = share;
				Vector3 away = turned.xform(piece_scale.xform(pieces[p].center) - local);
				away = away.is_zero_approx() ? Vector3(0, 1, 0) : away.normalized();
				const float mass = MAX(pieces[p].volume * Math::abs(piece_scale.determinant()) * density, 0.02f);
				const float power = CLAMP(Math::sqrt(hit.force / MAX(strength, 0.001f)), 0.5f, 3.0f);
				kicks[p] = away * push_speed * power * share * random.random(0.6f, 1.4f);
				kicks[p] += hit.direction * MIN(hit.force * share / mass, 9.0f) * random.random(0.5f, 1.0f);
			}
		}
		if (&hit == &hits[0]) {
			first_position = hit.position;
		}
		// Things that came off earlier are pushed as well.
		for (uint32_t i = 0; i < debris.size(); i++) {
			Debris *d = debris[i];
			if (d->body.is_null() || d->state == Debris::VANISHING) {
				continue;
			}
			const Vector3 offset = d->current.origin - hit.position;
			const float share = hit.everywhere ? 0.0f : 1.0f - offset.length() / MAX(hit.radius, 0.001f);
			if (share <= 0.0f) {
				continue;
			}
			const Vector3 kick = (offset.normalized() + hit.direction) * MIN(hit.force * share / MAX(d->volume * density, 0.02f), 6.0f);
			if (d->pieces.size() > 1 && hit.force * share >= strength) {
				_split(d, kick);
			} else {
				PhysicsServer3D::get_singleton()->body_set_state(d->body, PhysicsServer3D::BODY_STATE_SLEEPING, false);
				PhysicsServer3D::get_singleton()->body_set_state(d->body, PhysicsServer3D::BODY_STATE_LINEAR_VELOCITY, d->velocity + kick);
			}
		}
	}

	AABB changed;
	for (int p = 0; p < pieces.size(); p++) {
		if (attached[p] && damage[p] >= strength * (best_share[p] >= 0.999f ? 1.0f : toughness[p])) {
			const AABB box = transform.xform(pieces[p].aabb);
			changed = loose.is_empty() ? box : changed.merge(box);
			loose.push_back({ p, kicks[p] });
			attached[p] = 0;
		}
	}
	if (loose.is_empty()) {
		_update_processing();
		return;
	}

	broken = true;
	LocalVector<LocalVector<int>> falling;
	_find_unsupported(falling);
	for (const LocalVector<int> &group : falling) {
		for (int p : group) {
			attached[p] = 0;
			changed.merge_with(transform.xform(pieces[p].aabb));
		}
	}
	attached_count = 0;
	for (uint8_t standing : attached) {
		attached_count += standing;
	}
	_show_standing();
	_make_collision();

	// Keep the biggest bits when there are too many: nobody misses the crumbs.
	int wanted = loose.size();
	for (const LocalVector<int> &group : falling) {
		wanted += fall_in_chunks ? 1 : group.size();
	}
	const float smallest = _make_room(wanted);
	for (const LocalVector<int> &group : falling) {
		const Vector3 spin(random.random(-0.4f, 0.4f), random.random(-0.4f, 0.4f), random.random(-0.4f, 0.4f));
		if (fall_in_chunks) {
			_spawn(group, Vector3(), spin);
			continue;
		}
		for (int p : group) {
			if (pieces[p].volume >= smallest) {
				LocalVector<int> one;
				one.push_back(p);
				_spawn(one, Vector3(), spin);
			}
		}
	}
	for (const Loose &l : loose) {
		if (pieces[l.piece].volume < smallest) {
			continue;
		}
		LocalVector<int> one;
		one.push_back(l.piece);
		const float turn = MIN(l.velocity.length() / MAX(piece_scale.xform(pieces[l.piece].aabb.size).length() * 0.5f, 0.05f), 10.0f);
		_spawn(one, l.velocity, Vector3(random.random(-turn, turn), random.random(-turn, turn), random.random(-turn, turn)));
	}

	// Whatever broke it was stopped by the solver as if it had hit a wall. It goes on, slower.
	for (const Impactor &hitter : hitters) {
		const Object *hitting = ObjectDB::get_instance(hitter.object);
		const Fracture3D *other = Object::cast_to<Fracture3D>(hitting);
		if (!hitting || (other && !other->_owns_body(hitter.body))) {
			continue; // Gone by now.
		}
		const float kept = CLAMP(1.0f - strength / MAX(hitter.force, 0.001f), 0.15f, 0.9f);
		PhysicsServer3D::get_singleton()->body_set_state(hitter.body, PhysicsServer3D::BODY_STATE_LINEAR_VELOCITY, hitter.velocity * kept);
	}
	_wake_bodies(changed);
	_wake_settled(changed);
	_update_processing();
	emit_signal(SNAME("broke"), first_position, int(loose.size()));
	if (attached_count == 0) {
		emit_signal(SNAME("destroyed"));
	}
}

void Fracture3D::_read_contacts() {
	PhysicsServer3D *physics = PhysicsServer3D::get_singleton();
	PhysicsDirectBodyState3D *state = physics->body_get_direct_state(get_rid());
	if (!state || state->get_contact_count() == 0) {
		return;
	}
	for (int i = 0; i < state->get_contact_count(); i++) {
		if (state->get_contact_collider_id(i) == get_instance_id()) {
			continue; // One of our own pieces.
		}
		const RID body = state->get_contact_collider(i);
		const Fracture3D *other = Object::cast_to<Fracture3D>(state->get_contact_collider_object(i));
		if (other && !other->_owns_body(body)) {
			continue; // A piece of something else, already gone.
		}
		if (physics->body_get_mode(body) < PhysicsServer3D::BODY_MODE_RIGID) {
			continue;
		}
		Object *hitting = state->get_contact_collider_object(i);
		if (!_is_allowed(hitting)) {
			continue;
		}
		// The velocities are the ones from before the bounce.
		const Vector3 velocity = state->get_contact_collider_velocity_at_position(i);
		const float speed = Math::abs(velocity.dot(state->get_contact_local_normal(i)));
		if (speed < 0.5f) {
			continue;
		}
		const float force = speed * float(physics->body_get_param(body, PhysicsServer3D::BODY_PARAM_MASS));
		bool known = false;
		for (Impactor &impactor : impactors) {
			known = known || impactor.body == body;
		}
		if (known) {
			continue; // One hit per body, however many points it touches with.
		}
		impactors.push_back({ body, state->get_contact_collider_id(i), velocity, force });
		break_at(state->get_contact_collider_position(i), force, velocity, hitting);
	}
	// A static body never forgets its contacts by itself.
	physics->body_set_max_contacts_reported(get_rid(), 0);
	physics->body_set_max_contacts_reported(get_rid(), 8);
	if (!flush_queued && !job && pending_hits.is_empty()) {
		impactors.clear();
	}
}

void Fracture3D::_wake_bodies(const AABB &p_area) {
	// Things that rested on what just gave way would otherwise hang in the air.
	PhysicsServer3D *physics = PhysicsServer3D::get_singleton();
	PhysicsDirectSpaceState3D *space = get_world_3d()->get_direct_space_state();
	if (!space) {
		return;
	}
	const RID box = physics->box_shape_create();
	physics->shape_set_data(box, p_area.size * 0.5f + Vector3(0.1f, 0.1f, 0.1f));
	PhysicsDirectSpaceState3D::ShapeParameters query;
	query.shape_rid = box;
	query.transform.origin = p_area.get_center();
	PhysicsDirectSpaceState3D::ShapeResult found[32];
	const int count = space->intersect_shape(query, found, 32);
	for (int i = 0; i < count; i++) {
		if (physics->body_get_mode(found[i].rid) >= PhysicsServer3D::BODY_MODE_RIGID) {
			physics->body_set_state(found[i].rid, PhysicsServer3D::BODY_STATE_SLEEPING, false);
		}
	}
	physics->free_rid(box);
}

// ---------------------------------------------------------------------------
// What came off
// ---------------------------------------------------------------------------

RID Fracture3D::_build_mesh(const LocalVector<int> &p_pieces, const LocalVector<Transform3D> *p_transforms) const {
	RenderingServer *rendering = RenderingServer::get_singleton();
	LocalVector<uint8_t> together;
	if (p_pieces.size() > 1 && !p_transforms) {
		together.resize(live->get_piece_count());
		for (uint8_t &t : together) {
			t = 0;
		}
		for (int p : p_pieces) {
			together[p] = 1;
		}
	}
	const LocalVector<Array> surfaces = live->build_arrays(p_pieces, together.is_empty() ? nullptr : &together, p_transforms);
	const RID made = rendering->mesh_create();
	int surface = 0;
	for (uint32_t s = 0; s < surfaces.size(); s++) {
		if (surfaces[s].is_empty()) {
			continue;
		}
		rendering->mesh_add_surface_from_arrays(made, RSE::PRIMITIVE_TRIANGLES, surfaces[s]);
		const Ref<Material> material = _get_slot_material(int(s) - 1);
		if (material.is_valid()) {
			rendering->mesh_surface_set_material(made, surface, material->get_rid());
		}
		surface++;
	}
	return made;
}

float Fracture3D::_make_room(int p_wanted) {
	// Older pieces go first, of this object and then of any. If even that is not enough, the
	// smallest new ones are left out: returns the least volume worth making.
	const int world_max = MAX(int(GLOBAL_GET("physics/addestruct/max_pieces")), 1);
	const int allowed = MIN(max_pieces, world_max);
	int own = 0;
	for (const Debris *d : debris) {
		own += d->in_world.in_list();
	}
	for (uint32_t i = 0; i < debris.size() && own + MIN(p_wanted, allowed) > allowed; i++) {
		if (debris[i]->in_world.in_list()) {
			_vanish(debris[i], 0.25f);
			own--;
		}
	}
	while (all_debris.first() && all_debris_count + MIN(p_wanted, allowed) > world_max) {
		Debris *oldest = all_debris.first()->self();
		oldest->owner->_vanish(oldest, 0.25f);
	}
	if (p_wanted <= allowed) {
		return 0.0f;
	}
	LocalVector<float> volumes;
	for (const FracturePiece &piece : live->get_pieces()) {
		volumes.push_back(piece.volume);
	}
	volumes.sort();
	const int skip = MIN(p_wanted - allowed, int(volumes.size()) - 1);
	return volumes[skip];
}

Fracture3D::Debris *Fracture3D::_spawn(const LocalVector<int> &p_pieces, const Vector3 &p_velocity, const Vector3 &p_spin) {
	PhysicsServer3D *physics = PhysicsServer3D::get_singleton();
	RenderingServer *rendering = RenderingServer::get_singleton();
	const Vector<FracturePiece> &pieces = live->get_pieces();

	Debris *d = memnew(Debris);
	d->owner = this;
	d->pieces = p_pieces;
	AABB bounds = pieces[p_pieces[0]].aabb;
	for (int p : p_pieces) {
		d->center += pieces[p].center * pieces[p].volume;
		d->volume += pieces[p].volume;
		bounds.merge_with(pieces[p].aabb);
	}
	d->center /= MAX(d->volume, 1e-12f);
	d->volume *= Math::abs(piece_scale.determinant());

	const Transform3D transform = get_global_transform();
	d->current = Transform3D(transform.basis.orthonormalized(), transform.xform(d->center));
	d->previous = d->current;
	d->resting = d->current;
	d->velocity = p_velocity;

	d->body = physics->body_create();
	physics->body_set_mode(d->body, PhysicsServer3D::BODY_MODE_RIGID);
	physics->body_attach_object_instance_id(d->body, get_instance_id());
	physics->body_set_collision_layer(d->body, piece_collision_layer);
	physics->body_set_collision_mask(d->body, piece_collision_mask);
	for (int p : p_pieces) {
		const Vector3 middle = pieces[p].center;
		PackedVector3Array points;
		points.resize(pieces[p].hull.size());
		Vector3 *w = points.ptrw();
		for (int i = 0; i < points.size(); i++) {
			w[i] = piece_scale.xform(middle + (pieces[p].hull[i] - middle) * BODY_SHRINK - d->center);
		}
		const RID shape = physics->convex_polygon_shape_create();
		physics->shape_set_data(shape, points);
		physics->body_add_shape(d->body, shape);
		d->shapes.push_back(shape);
	}
	if (piece_scale.xform(bounds.size).abs()[bounds.size.min_axis_index()] < 0.2f) {
		// Thin enough to be on the other side of a floor one step later.
		physics->body_set_enable_continuous_collision_detection(d->body, true);
	}
	physics->body_set_param(d->body, PhysicsServer3D::BODY_PARAM_MASS, MAX(d->volume * density, 0.02f));
	physics->body_set_param(d->body, PhysicsServer3D::BODY_PARAM_ANGULAR_DAMP, 0.4f);
	const Ref<PhysicsMaterial> material = get_physics_material_override();
	physics->body_set_param(d->body, PhysicsServer3D::BODY_PARAM_FRICTION, material.is_valid() ? material->computed_friction() : 0.8f);
	physics->body_set_param(d->body, PhysicsServer3D::BODY_PARAM_BOUNCE, material.is_valid() ? material->computed_bounce() : 0.05f);
	physics->body_set_state(d->body, PhysicsServer3D::BODY_STATE_TRANSFORM, d->current);
	physics->body_set_state(d->body, PhysicsServer3D::BODY_STATE_LINEAR_VELOCITY, p_velocity);
	physics->body_set_state(d->body, PhysicsServer3D::BODY_STATE_ANGULAR_VELOCITY, p_spin);
	physics->body_set_space(d->body, get_world_3d()->get_space());

	d->mesh = _build_mesh(p_pieces, nullptr);
	d->instance = rendering->instance_create2(d->mesh, get_world_3d()->get_scenario());
	rendering->instance_set_layer_mask(d->instance, render_layers);
	const float size = piece_scale.xform(bounds.size).length();
	const bool shadow = size >= shadow_min_size;
	rendering->instance_geometry_set_cast_shadows_setting(d->instance, shadow ? RSE::ShadowCastingSetting(cast_shadow) : RSE::SHADOW_CASTING_SETTING_OFF);
	rendering->instance_set_visible(d->instance, is_visible_in_tree());
	_place_instance(d, d->current);

	debris.push_back(d);
	all_debris.add_last(&d->in_world);
	all_debris_count++;
	moving_count++;
	return d;
}

void Fracture3D::_place_instance(const Debris *p_debris, const Transform3D &p_transform, float p_scale) const {
	const Basis scaled = piece_scale * Basis::from_scale(Vector3(p_scale, p_scale, p_scale));
	RenderingServer::get_singleton()->instance_set_transform(p_debris->instance, p_transform * Transform3D(scaled, scaled.xform(-p_debris->center)));
}

void Fracture3D::_free_body(Debris *p_debris) {
	if (p_debris->body.is_null()) {
		return;
	}
	PhysicsServer3D *physics = PhysicsServer3D::get_singleton();
	physics->free_rid(p_debris->body);
	p_debris->body = RID();
	for (const RID &shape : p_debris->shapes) {
		physics->free_rid(shape);
	}
	p_debris->shapes.clear();
}

void Fracture3D::_free_debris(Debris *p_debris) {
	moving_count -= p_debris->state == Debris::MOVING;
	_free_body(p_debris);
	if (p_debris->in_world.in_list()) {
		all_debris.remove(&p_debris->in_world);
		all_debris_count--;
	}
	RenderingServer *rendering = RenderingServer::get_singleton();
	rendering->free_rid(p_debris->instance);
	rendering->free_rid(p_debris->mesh);
	debris.erase(p_debris);
	memdelete(p_debris);
}

void Fracture3D::_vanish(Debris *p_debris, float p_time) {
	if (p_debris->state == Debris::VANISHING) {
		return;
	}
	moving_count -= p_debris->state == Debris::MOVING;
	p_debris->state = Debris::VANISHING;
	p_debris->age = 0.0f;
	p_debris->vanish_time = p_time;
	_free_body(p_debris);
	if (p_debris->in_world.in_list()) {
		all_debris.remove(&p_debris->in_world);
		all_debris_count--;
	}
	_update_processing();
}

void Fracture3D::_clear_debris() {
	while (!debris.is_empty()) {
		_free_debris(debris[debris.size() - 1]);
	}
	if (settled_instance.is_valid()) {
		RenderingServer::get_singleton()->free_rid(settled_instance);
		RenderingServer::get_singleton()->free_rid(settled_mesh);
		settled_instance = RID();
		settled_mesh = RID();
	}
	settled_pieces.clear();
	settled_transforms.clear();
	moving_count = 0;
}

void Fracture3D::_split(Debris *p_debris, const Vector3 &p_kick) {
	const LocalVector<int> parts(p_debris->pieces);
	const Transform3D at = p_debris->current;
	const Vector3 velocity = p_debris->velocity + p_kick;
	const Vector3 center = p_debris->center;
	_free_debris(p_debris);
	const float smallest = _make_room(parts.size());
	for (int p : parts) {
		const FracturePiece &piece = live->get_pieces()[p];
		if (piece.volume < smallest) {
			continue;
		}
		const Vector3 offset = piece_scale.xform(piece.center - center);
		const Vector3 out = at.basis.xform(offset).normalized() * push_speed * random.random(0.2f, 0.7f);
		const float turn = 2.0f;
		LocalVector<int> one;
		one.push_back(p);
		Debris *made = _spawn(one, velocity + out, Vector3(random.random(-turn, turn), random.random(-turn, turn), random.random(-turn, turn)));
		made->current = Transform3D(at.basis, at.xform(offset));
		made->previous = made->current;
		PhysicsServer3D::get_singleton()->body_set_state(made->body, PhysicsServer3D::BODY_STATE_TRANSFORM, made->current);
		_place_instance(made, made->current);
	}
}

void Fracture3D::_step_debris(float p_delta) {
	PhysicsServer3D *physics = PhysicsServer3D::get_singleton();
	struct Landing {
		Vector3 position;
		float speed;
	};
	LocalVector<Landing> landings;
	LocalVector<Pair<Debris *, Vector3>> splitting;
	LocalVector<Debris *> lost;
	for (Debris *d : debris) {
		if (d->state != Debris::MOVING && d->state != Debris::LYING) {
			continue;
		}
		PhysicsDirectBodyState3D *state = physics->body_get_direct_state(d->body);
		if (!state) {
			continue;
		}
		const bool asleep = state->is_sleeping();
		if (d->state == Debris::LYING) {
			if (!asleep) { // Something bumped into it.
				d->state = Debris::MOVING;
				d->age = 0.0f;
				d->still = 0.0f;
				moving_count++;
			}
			continue;
		}
		d->previous = d->current;
		d->current = state->get_transform();
		const Vector3 velocity = state->get_linear_velocity();
		const float jolt = (velocity - d->velocity).length();
		if (jolt > 1.5f && d->age > 0.0f && landings.size() < 4) {
			landings.push_back({ d->current.origin, jolt });
		}
		if (d->pieces.size() > 1 && chunk_break_speed > 0.0f && jolt > chunk_break_speed && d->age > 0.0f) {
			// What is left of the speed after hitting the ground, plus some of what was lost.
			splitting.push_back(Pair<Debris *, Vector3>(d, (d->velocity - velocity) * 0.1f));
		}
		d->velocity = velocity;
		d->age += p_delta;
		// By how far it got, not by its speed: a piece that trembles in a corner is at rest too.
		const bool moved = d->current.origin.distance_squared_to(d->resting.origin) > 0.0001f || (d->current.basis.get_column(0) - d->resting.basis.get_column(0)).length_squared() + (d->current.basis.get_column(1) - d->resting.basis.get_column(1)).length_squared() > 0.002f;
		if (moved) {
			d->resting = d->current;
			d->still = 0.0f;
		} else {
			d->still += p_delta;
		}
		// Fallen out of the world, or thrown out of it.
		if (d->current.origin.y < get_global_position().y - 60.0f || velocity.y < -35.0f || !d->current.is_finite()) {
			lost.push_back(d);
			continue;
		}
		if (asleep || d->still > 0.6f || d->age > LONGEST_FALL) {
			moving_count--;
			d->state = freeze_settled ? Debris::SETTLED : Debris::LYING;
			d->age = 0.0f;
			d->previous = d->current;
			_place_instance(d, d->current);
			if (freeze_settled) {
				_free_body(d);
			}
		}
	}
	for (Debris *d : lost) {
		_free_debris(d);
	}
	for (const Pair<Debris *, Vector3> &split : splitting) {
		if (debris.has(split.first)) {
			_split(split.first, split.second);
		}
	}
	if (moving_count == 0) {
		_merge_settled();
		_update_processing();
	}
	for (const Landing &landing : landings) {
		emit_signal(SNAME("piece_landed"), landing.position, landing.speed);
	}
}

void Fracture3D::_merge_settled() {
	// Pieces that stay for good are drawn as one mesh.
	if (piece_lifetime > 0.0f || !freeze_settled) {
		return;
	}
	LocalVector<Debris *> done;
	for (Debris *d : debris) {
		if (d->state == Debris::SETTLED) {
			done.push_back(d);
		}
	}
	if (done.is_empty()) {
		return;
	}
	const Transform3D to_node = Transform3D(get_global_transform().basis.orthonormalized(), get_global_position()).affine_inverse();
	for (Debris *d : done) {
		const Transform3D placed = to_node * d->current * Transform3D(piece_scale, piece_scale.xform(-d->center));
		for (int p : d->pieces) {
			settled_pieces.push_back(p);
			settled_transforms.push_back(placed);
		}
		_free_debris(d);
	}
	_draw_settled();
}

void Fracture3D::_draw_settled() {
	const Transform3D node(get_global_transform().basis.orthonormalized(), get_global_position());
	RenderingServer *rendering = RenderingServer::get_singleton();
	if (settled_instance.is_valid()) {
		rendering->free_rid(settled_instance);
		rendering->free_rid(settled_mesh);
		settled_instance = RID();
		settled_mesh = RID();
	}
	if (settled_pieces.is_empty()) {
		return;
	}
	settled_mesh = _build_mesh(settled_pieces, &settled_transforms);
	settled_instance = rendering->instance_create2(settled_mesh, get_world_3d()->get_scenario());
	rendering->instance_set_layer_mask(settled_instance, render_layers);
	rendering->instance_geometry_set_cast_shadows_setting(settled_instance, RSE::ShadowCastingSetting(cast_shadow));
	rendering->instance_set_transform(settled_instance, node);
	rendering->instance_set_visible(settled_instance, is_visible_in_tree());
}

bool Fracture3D::_owns_body(const RID &p_body) const {
	for (const Debris *d : debris) {
		if (d->body == p_body) {
			return true;
		}
	}
	return false;
}

void Fracture3D::_wake_settled(const AABB &p_area) {
	// Settled pieces are only pictures. Those that lay on what just broke are made real again.
	const AABB area = p_area.grow(0.05f);
	LocalVector<Debris *> woken;
	for (Debris *d : debris) {
		if (d->state == Debris::SETTLED && area.has_point(d->current.origin)) {
			woken.push_back(d);
		}
	}
	const auto wake = [&](const LocalVector<int> &p_pieces, const Transform3D &p_at) {
		Debris *made = _spawn(p_pieces, Vector3(), Vector3());
		made->current = p_at;
		made->previous = p_at;
		made->resting = p_at;
		PhysicsServer3D::get_singleton()->body_set_state(made->body, PhysicsServer3D::BODY_STATE_TRANSFORM, p_at);
		_place_instance(made, p_at);
	};
	for (Debris *d : woken) {
		const LocalVector<int> pieces(d->pieces);
		const Transform3D at = d->current;
		_free_debris(d);
		wake(pieces, at);
	}
	if (settled_pieces.is_empty()) {
		return;
	}
	const Transform3D node(get_global_transform().basis.orthonormalized(), get_global_position());
	const Basis unscale = piece_scale.inverse();
	bool changed = false;
	for (uint32_t i = 0; i < settled_pieces.size();) {
		// Undo the drawing transform: it moves the piece's own center onto the body.
		const Transform3D placed = node * settled_transforms[i];
		const Transform3D at(placed.basis * unscale, placed.xform(live->get_pieces()[settled_pieces[i]].center));
		if (!area.has_point(at.origin)) {
			i++;
			continue;
		}
		LocalVector<int> one;
		one.push_back(settled_pieces[i]);
		settled_pieces.remove_at(i);
		settled_transforms.remove_at(i);
		changed = true;
		wake(one, at);
	}
	if (changed) {
		_draw_settled();
	}
}

void Fracture3D::_draw_debris(float p_delta) {
	const bool between = is_physics_interpolated_and_enabled();
	const float fraction = between ? Engine::get_singleton()->get_physics_interpolation_fraction() : 1.0f;
	LocalVector<Debris *> gone;
	for (Debris *d : debris) {
		switch (d->state) {
			case Debris::MOVING: {
				_place_instance(d, between ? d->previous.interpolate_with(d->current, fraction) : d->current);
			} break;
			case Debris::LYING:
			case Debris::SETTLED: {
				d->age += p_delta;
				// Not all on the same frame.
				const float lifetime = piece_lifetime * (0.8f + 0.4f * (float(d->pieces[0] % 16) / 15.0f));
				if (piece_lifetime > 0.0f && d->age > lifetime) {
					_vanish(d, VANISH_TIME);
				}
			} break;
			case Debris::VANISHING: {
				d->age += p_delta;
				const float left = 1.0f - d->age / d->vanish_time;
				if (left <= 0.0f) {
					gone.push_back(d);
				} else if (vanish_mode == VANISH_FADE) {
					RenderingServer::get_singleton()->instance_geometry_set_transparency(d->instance, 1.0f - left);
				} else {
					_place_instance(d, d->current, left);
				}
			} break;
		}
	}
	for (Debris *d : gone) {
		_free_debris(d);
	}
	if (debris.is_empty()) {
		_update_processing();
	}
}

void Fracture3D::clear_pieces() {
	_clear_debris();
	_update_processing();
}

int Fracture3D::get_loose_piece_count() const {
	int count = settled_pieces.size();
	for (const Debris *d : debris) {
		count += d->state != Debris::VANISHING ? int(d->pieces.size()) : 0;
	}
	return count;
}

void Fracture3D::restore() {
	_cancel_job();
	pending_hits.clear();
	impactors.clear();
	early_damage = 0.0f;
	live_is_recut = false;
	shattered = false;
	_clear_debris();
	_set_live(data);
	_show_standing();
	_make_collision();
	_update_processing();
}

Dictionary Fracture3D::get_break_state() const {
	Dictionary state;
	if (!broken) {
		return state;
	}
	PackedInt32Array standing;
	for (uint32_t p = 0; p < attached.size(); p++) {
		if (attached[p]) {
			standing.push_back(p);
		}
	}
	state["standing"] = standing;
	if (live_is_recut && live != data) {
		state["center"] = recut_center;
	}
	return state;
}

void Fracture3D::set_break_state(const Dictionary &p_state) {
	restore();
	if (p_state.is_empty()) {
		return;
	}
	ERR_FAIL_COND_MSG(live.is_null(), "This Fracture3D has not been cut, so it cannot be put back in a broken state.");
	if (p_state.has("center")) {
		FractureSettings settings = _get_settings();
		settings.has_focus = true;
		settings.focus = p_state["center"];
		const FractureSource source = live->get_source();
		const Vector<FracturePiece> pieces = FractureCutter::cut(source, settings);
		if (!pieces.is_empty()) {
			Ref<FractureData3D> made;
			made.instantiate();
			made->setup(source, pieces, _hash_settings());
			_set_live(made);
			live_is_recut = true;
			recut_center = settings.focus;
		}
	}
	for (uint8_t &standing : attached) {
		standing = 0;
	}
	attached_count = 0;
	const PackedInt32Array standing = p_state.get("standing", PackedInt32Array());
	for (int p : standing) {
		if (p >= 0 && p < int(attached.size()) && !attached[p]) {
			attached[p] = 1;
			attached_count++;
		}
	}
	broken = true;
	_show_standing();
	_make_collision();
	_update_processing();
}

PackedInt32Array Fracture3D::get_anchored_pieces() const {
	PackedInt32Array held;
	for (uint32_t p = 0; p < anchored.size(); p++) {
		if (anchored[p]) {
			held.push_back(p);
		}
	}
	return held;
}

// ---------------------------------------------------------------------------
// Properties
// ---------------------------------------------------------------------------

void Fracture3D::set_mesh(const Ref<Mesh> &p_mesh) {
	if (mesh == p_mesh) {
		return;
	}
	const Callable changed = callable_mp(this, &Fracture3D::_mesh_changed);
	if (mesh.is_valid()) {
		mesh->disconnect_changed(changed);
	}
	mesh = p_mesh;
	if (mesh.is_valid()) {
		mesh->connect_changed(changed);
	}
	_mesh_changed();
	update_gizmos();
}

void Fracture3D::set_surface_override_material(int p_surface, const Ref<Material> &p_material) {
	ERR_FAIL_INDEX(p_surface, surface_override_materials.size());
	surface_override_materials.write[p_surface] = p_material;
	_show_standing();
}

Ref<Material> Fracture3D::get_surface_override_material(int p_surface) const {
	ERR_FAIL_INDEX_V(p_surface, surface_override_materials.size(), Ref<Material>());
	return surface_override_materials[p_surface];
}

void Fracture3D::set_inside_material(const Ref<Material> &p_material) {
	inside_material = p_material;
	if (preview_spread > 0.0f || broken) {
		_show_standing();
	}
}

void Fracture3D::set_data(const Ref<FractureData3D> &p_data) {
	data = p_data;
	live_is_recut = false;
	if (is_inside_tree()) {
		_clear_debris();
	}
	_set_live(data);
	_show_standing();
	_make_collision();
	_update_processing();
	update_configuration_warnings();
	update_gizmos();
}

#define FRACTURE_PATTERN_SETTER(m_type, m_name) \
	void Fracture3D::set_##m_name(m_type p_value) { \
		if (m_name == p_value) { \
			return; \
		} \
		m_name = p_value; \
		_pattern_changed(); \
	}
FRACTURE_PATTERN_SETTER(int, seed)
FRACTURE_PATTERN_SETTER(float, jaggedness)
FRACTURE_PATTERN_SETTER(float, thickness)
FRACTURE_PATTERN_SETTER(const Vector3 &, grain)
FRACTURE_PATTERN_SETTER(float, splinter_length)
#undef FRACTURE_PATTERN_SETTER

void Fracture3D::set_pattern(Pattern p_pattern) {
	if (pattern == p_pattern) {
		return;
	}
	pattern = p_pattern;
	notify_property_list_changed();
	_pattern_changed();
}

void Fracture3D::set_piece_count(int p_count) {
	p_count = CLAMP(p_count, 2, 512);
	if (piece_count == p_count) {
		return;
	}
	piece_count = p_count;
	_pattern_changed();
}

void Fracture3D::set_hollow(bool p_hollow) {
	if (hollow == p_hollow) {
		return;
	}
	hollow = p_hollow;
	_pattern_changed();
}

void Fracture3D::set_cut_at_impact(bool p_cut) {
	cut_at_impact = p_cut;
}

void Fracture3D::set_strength(float p_strength) {
	strength = MAX(p_strength, 0.0f);
}

void Fracture3D::set_break_radius(float p_radius) {
	break_radius = MAX(p_radius, 0.001f);
}

void Fracture3D::set_break_on_impact(bool p_break) {
	break_on_impact = p_break;
	_update_processing();
}

void Fracture3D::set_anchors(uint32_t p_anchors) {
	anchors = p_anchors;
	if (!broken) {
		_set_live(live);
	}
	update_gizmos();
}

void Fracture3D::set_fall_in_chunks(bool p_chunks) {
	fall_in_chunks = p_chunks;
}

void Fracture3D::set_chunk_break_speed(float p_speed) {
	chunk_break_speed = p_speed;
}

void Fracture3D::set_density(float p_density) {
	density = MAX(p_density, 0.1f);
}

void Fracture3D::set_push_speed(float p_speed) {
	push_speed = MAX(p_speed, 0.0f);
}

void Fracture3D::set_piece_collision_layer(uint32_t p_layer) {
	piece_collision_layer = p_layer;
}

void Fracture3D::set_piece_collision_mask(uint32_t p_mask) {
	piece_collision_mask = p_mask;
}

void Fracture3D::set_piece_lifetime(float p_lifetime) {
	piece_lifetime = MAX(p_lifetime, 0.0f);
}

void Fracture3D::set_vanish_mode(VanishMode p_mode) {
	vanish_mode = p_mode;
}

void Fracture3D::set_freeze_settled(bool p_freeze) {
	freeze_settled = p_freeze;
}

void Fracture3D::set_max_pieces(int p_max) {
	max_pieces = MAX(p_max, 1);
}

void Fracture3D::set_shadow_min_size(float p_size) {
	shadow_min_size = MAX(p_size, 0.0f);
}

void Fracture3D::set_render_layers(uint32_t p_layers) {
	render_layers = p_layers;
	_update_standing_flags();
}

void Fracture3D::set_cast_shadow(GeometryInstance3D::ShadowCastingSetting p_setting) {
	cast_shadow = p_setting;
	_update_standing_flags();
}

void Fracture3D::set_preview_spread(float p_spread) {
	preview_spread = CLAMP(p_spread, 0.0f, 2.0f);
	if (_is_editing()) {
		_show_standing();
		update_gizmos();
	}
}

bool Fracture3D::_set(const StringName &p_name, const Variant &p_value) {
	const String name = p_name;
	if (name.begins_with("surface_material_override/")) {
		const int surface = name.get_slicec('/', 1).to_int();
		if (surface < 0 || surface >= surface_override_materials.size()) {
			return false;
		}
		set_surface_override_material(surface, p_value);
		return true;
	}
	return false;
}

bool Fracture3D::_get(const StringName &p_name, Variant &r_ret) const {
	const String name = p_name;
	if (name.begins_with("surface_material_override/")) {
		const int surface = name.get_slicec('/', 1).to_int();
		if (surface < 0 || surface >= surface_override_materials.size()) {
			return false;
		}
		r_ret = surface_override_materials[surface];
		return true;
	}
	return false;
}

void Fracture3D::_get_property_list(List<PropertyInfo> *p_list) const {
	for (int s = 0; s < surface_override_materials.size(); s++) {
		p_list->push_back(PropertyInfo(Variant::OBJECT, vformat("%s/%d", PNAME("surface_material_override"), s), PROPERTY_HINT_RESOURCE_TYPE, "BaseMaterial3D,ShaderMaterial", PROPERTY_USAGE_DEFAULT));
	}
}

void Fracture3D::_validate_property(PropertyInfo &p_property) const {
	const bool splinters = pattern == PATTERN_SPLINTERS;
	if ((p_property.name == "grain" || p_property.name == "splinter_length") && !splinters) {
		p_property.usage = PROPERTY_USAGE_NO_EDITOR;
	} else if (p_property.name == "jaggedness" && pattern == PATTERN_GLASS) {
		p_property.usage = PROPERTY_USAGE_NO_EDITOR;
	}
}

PackedStringArray Fracture3D::get_configuration_warnings() const {
	PackedStringArray warnings = Node3D::get_configuration_warnings();
	if (mesh.is_null()) {
		warnings.push_back(RTR("Give this node a mesh to break."));
	} else if (live.is_null()) {
		warnings.push_back(RTR("The mesh has not been cut yet. Press Fracture in the Inspector. Otherwise it is cut when the game starts, which makes the game load slower."));
	} else if (data.is_valid() && data->get_settings_hash() != _hash_settings() && recut_delay < 0.0f && !job) {
		warnings.push_back(RTR("The settings changed after the mesh was cut. Press Fracture to cut it again."));
	}
	for (int i = 0; i < allowed_nodes.size(); i++) {
		if (is_inside_tree() && !get_node_or_null(allowed_nodes[i])) {
			warnings.push_back(vformat(RTR("Entry %d of Allowed Nodes is empty or its node is gone."), i));
		}
	}
	if (!cut_message.is_empty()) {
		warnings.push_back(cut_message);
	}
	return warnings;
}

void Fracture3D::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_WORLD: {
			_make_collision();
			_update_processing();
			_update_channel(true);
		} break;

		case NOTIFICATION_READY: {
			if (!_is_editing() && live.is_null() && mesh.is_valid() && !job) {
				_start_job(FractureSource::from_mesh(mesh), _get_settings(), true);
			}
			if (shattered) {
				shatter();
			}
		} break;

		case NOTIFICATION_EXIT_WORLD: {
			_update_channel(false);
			followed.clear();
			followed_age = 1.0f;
			_cancel_job();
			_clear_debris();
			pending_hits.clear();
			impactors.clear();
			set_process_internal(false);
			set_physics_process_internal(false);
		} break;

		case NOTIFICATION_VISIBILITY_CHANGED: {
			const bool shown = is_visible_in_tree();
			for (const Debris *d : debris) {
				RenderingServer::get_singleton()->instance_set_visible(d->instance, shown);
			}
			if (settled_instance.is_valid()) {
				RenderingServer::get_singleton()->instance_set_visible(settled_instance, shown);
			}
		} break;

		case NOTIFICATION_INTERNAL_PHYSICS_PROCESS: {
			if (break_on_impact && attached_count > 0) {
				_read_contacts();
				if (_has_allowed()) {
					_follow_allowed(get_physics_process_delta_time());
				}
			}
			if (moving_count > 0 || !freeze_settled) {
				_step_debris(get_physics_process_delta_time());
			}
		} break;

		case NOTIFICATION_INTERNAL_PROCESS: {
			if (job && WorkerThreadPool::get_singleton()->is_task_completed(job->task)) {
				_finish_job();
			}
			if (recut_delay >= 0.0f && !job) {
				recut_delay -= get_process_delta_time();
				if (recut_delay < 0.0f) {
					recut_delay = -1.0f;
					_start_job(FractureSource::from_mesh(mesh), _get_settings(), true);
				}
			}
			if (!pending_hits.is_empty() && !flush_queued && !job) {
				_flush_hits();
				_update_processing();
			}
			if (!debris.is_empty()) {
				_draw_debris(get_process_delta_time());
			}
		} break;
	}
}

void Fracture3D::_bind_methods() {
	ClassDB::bind_method(D_METHOD("fracture"), &Fracture3D::fracture);
	ClassDB::bind_method(D_METHOD("break_at", "position", "force", "direction", "source"), &Fracture3D::break_at, DEFVAL(Vector3()), DEFVAL(Variant()));
	ClassDB::bind_method(D_METHOD("explode", "position", "radius", "force", "source"), &Fracture3D::explode, DEFVAL(Variant()));
	ClassDB::bind_method(D_METHOD("shatter", "direction"), &Fracture3D::shatter, DEFVAL(Vector3()));
	ClassDB::bind_method(D_METHOD("restore"), &Fracture3D::restore);
	ClassDB::bind_method(D_METHOD("clear_pieces"), &Fracture3D::clear_pieces);
	ClassDB::bind_method(D_METHOD("is_broken"), &Fracture3D::is_broken);
	ClassDB::bind_method(D_METHOD("get_standing_piece_count"), &Fracture3D::get_standing_piece_count);
	ClassDB::bind_method(D_METHOD("get_loose_piece_count"), &Fracture3D::get_loose_piece_count);
	ClassDB::bind_method(D_METHOD("get_moving_piece_count"), &Fracture3D::get_moving_piece_count);
	ClassDB::bind_static_method("Fracture3D", D_METHOD("get_world_piece_count"), &Fracture3D::get_world_piece_count);
	ClassDB::bind_method(D_METHOD("get_break_state"), &Fracture3D::get_break_state);
	ClassDB::bind_method(D_METHOD("set_break_state", "state"), &Fracture3D::set_break_state);
	ClassDB::bind_method(D_METHOD("set_surface_override_material", "surface", "material"), &Fracture3D::set_surface_override_material);
	ClassDB::bind_method(D_METHOD("get_surface_override_material", "surface"), &Fracture3D::get_surface_override_material);
	ClassDB::bind_method(D_METHOD("get_surface_override_material_count"), &Fracture3D::get_surface_override_material_count);
	ClassDB::bind_method(D_METHOD("_get_fracture_button"), &Fracture3D::_get_fracture_button);
	ClassDB::bind_method(D_METHOD("_get_clear_button"), &Fracture3D::_get_clear_button);

#define FRACTURE_BIND(m_name, m_getter) \
	ClassDB::bind_method(D_METHOD("set_" #m_name, #m_name), &Fracture3D::set_##m_name); \
	ClassDB::bind_method(D_METHOD(#m_getter), &Fracture3D::m_getter)
#define FRACTURE_PROPERTY(m_type, m_name, m_getter, m_hint, m_hint_string) \
	FRACTURE_BIND(m_name, m_getter); \
	ADD_PROPERTY(PropertyInfo(Variant::m_type, #m_name, m_hint, m_hint_string), "set_" #m_name, #m_getter)

	FRACTURE_PROPERTY(OBJECT, mesh, get_mesh, PROPERTY_HINT_RESOURCE_TYPE, "Mesh");
	FRACTURE_PROPERTY(OBJECT, inside_material, get_inside_material, PROPERTY_HINT_RESOURCE_TYPE, "BaseMaterial3D,ShaderMaterial");
	ADD_PROPERTY(PropertyInfo(Variant::CALLABLE, "fracture_button", PROPERTY_HINT_TOOL_BUTTON, "Fracture,Fracture3D", PROPERTY_USAGE_EDITOR), "", "_get_fracture_button");
	ADD_PROPERTY(PropertyInfo(Variant::CALLABLE, "clear_button", PROPERTY_HINT_TOOL_BUTTON, "Clear Cuts,Remove", PROPERTY_USAGE_EDITOR), "", "_get_clear_button");
	FRACTURE_BIND(preview_spread, get_preview_spread);
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "preview_spread", PROPERTY_HINT_RANGE, "0,2,0.01", PROPERTY_USAGE_EDITOR), "set_preview_spread", "get_preview_spread");

	ADD_GROUP("Pattern", "");
	FRACTURE_PROPERTY(INT, pattern, get_pattern, PROPERTY_HINT_ENUM, "Chunks,Glass,Splinters,Plates");
	FRACTURE_PROPERTY(INT, piece_count, get_piece_count, PROPERTY_HINT_RANGE, "2,200,1,or_greater");
	FRACTURE_PROPERTY(INT, seed, get_seed, PROPERTY_HINT_RANGE, "0,1000,1,or_greater");
	FRACTURE_PROPERTY(FLOAT, jaggedness, get_jaggedness, PROPERTY_HINT_RANGE, "0,1,0.01");
	FRACTURE_PROPERTY(BOOL, hollow, is_hollow, PROPERTY_HINT_NONE, "");
	FRACTURE_PROPERTY(FLOAT, thickness, get_thickness, PROPERTY_HINT_RANGE, "0.001,1,0.001,or_greater,suffix:m");
	FRACTURE_PROPERTY(VECTOR3, grain, get_grain, PROPERTY_HINT_NONE, "");
	FRACTURE_PROPERTY(FLOAT, splinter_length, get_splinter_length, PROPERTY_HINT_RANGE, "1,20,0.1,or_greater");
	FRACTURE_PROPERTY(BOOL, cut_at_impact, is_cut_at_impact, PROPERTY_HINT_NONE, "");

	ADD_GROUP("Breaking", "");
	FRACTURE_PROPERTY(FLOAT, strength, get_strength, PROPERTY_HINT_RANGE, "0,500,0.1,or_greater,suffix:kg\u22C5m/s");
	FRACTURE_PROPERTY(FLOAT, break_radius, get_break_radius, PROPERTY_HINT_RANGE, "0.01,10,0.01,or_greater,suffix:m");
	FRACTURE_PROPERTY(BOOL, break_on_impact, is_breaking_on_impact, PROPERTY_HINT_NONE, "");
	FRACTURE_PROPERTY(INT, anchors, get_anchors, PROPERTY_HINT_FLAGS, "Left (-X):1,Right (+X):2,Bottom (-Y):4,Top (+Y):8,Back (-Z):16,Front (+Z):32");
	FRACTURE_PROPERTY(BOOL, fall_in_chunks, is_falling_in_chunks, PROPERTY_HINT_NONE, "");
	FRACTURE_PROPERTY(FLOAT, chunk_break_speed, get_chunk_break_speed, PROPERTY_HINT_RANGE, "0,20,0.1,or_greater,suffix:m/s");

	ADD_GROUP("Who Can Break It", "");
	FRACTURE_PROPERTY(BOOL, only_allowed, is_only_allowed, PROPERTY_HINT_NONE, "");
	FRACTURE_PROPERTY(ARRAY, allowed_nodes, get_allowed_nodes, PROPERTY_HINT_ARRAY_TYPE, vformat("%d/%d:%s", Variant::NODE_PATH, PROPERTY_HINT_NODE_PATH_VALID_TYPES, "Node3D"));
	FRACTURE_PROPERTY(PACKED_STRING_ARRAY, allowed_groups, get_allowed_groups, PROPERTY_HINT_NONE, "");
	FRACTURE_PROPERTY(BOOL, bump_to_break, is_bumping_to_break, PROPERTY_HINT_NONE, "");
	FRACTURE_PROPERTY(FLOAT, animated_weight, get_animated_weight, PROPERTY_HINT_RANGE, "0,1000,0.1,or_greater,suffix:kg");
	FRACTURE_PROPERTY(FLOAT, animated_min_speed, get_animated_min_speed, PROPERTY_HINT_RANGE, "0.1,20,0.1,or_greater,suffix:m/s");
	FRACTURE_PROPERTY(FLOAT, animated_reach, get_animated_reach, PROPERTY_HINT_RANGE, "0,2,0.01,or_greater,suffix:m");

	ADD_GROUP("Break On Command", "");
	FRACTURE_PROPERTY(BOOL, shattered, is_shattered, PROPERTY_HINT_NONE, "");
	FRACTURE_PROPERTY(STRING, break_channel, get_break_channel, PROPERTY_HINT_PLACEHOLDER_TEXT, "Transmit channel");

	ADD_GROUP("Pieces", "");
	FRACTURE_PROPERTY(FLOAT, density, get_density, PROPERTY_HINT_RANGE, "1,8000,1,or_greater,suffix:kg/m\u00B3");
	FRACTURE_PROPERTY(FLOAT, push_speed, get_push_speed, PROPERTY_HINT_RANGE, "0,20,0.1,or_greater,suffix:m/s");
	FRACTURE_PROPERTY(INT, piece_collision_layer, get_piece_collision_layer, PROPERTY_HINT_LAYERS_3D_PHYSICS, "");
	FRACTURE_PROPERTY(INT, piece_collision_mask, get_piece_collision_mask, PROPERTY_HINT_LAYERS_3D_PHYSICS, "");
	FRACTURE_PROPERTY(FLOAT, piece_lifetime, get_piece_lifetime, PROPERTY_HINT_RANGE, "0,120,0.1,or_greater,suffix:s");
	FRACTURE_PROPERTY(INT, vanish_mode, get_vanish_mode, PROPERTY_HINT_ENUM, "Fade,Shrink");
	FRACTURE_PROPERTY(BOOL, freeze_settled, is_freezing_settled, PROPERTY_HINT_NONE, "");
	FRACTURE_PROPERTY(INT, max_pieces, get_max_pieces, PROPERTY_HINT_RANGE, "1,256,1,or_greater");
	FRACTURE_PROPERTY(FLOAT, shadow_min_size, get_shadow_min_size, PROPERTY_HINT_RANGE, "0,5,0.01,or_greater,suffix:m");

	ADD_GROUP("Rendering", "");
	FRACTURE_PROPERTY(INT, render_layers, get_render_layers, PROPERTY_HINT_LAYERS_3D_RENDER, "");
	FRACTURE_PROPERTY(INT, cast_shadow, get_cast_shadow, PROPERTY_HINT_ENUM, "Off,On,Double-Sided,Shadows Only");
#undef FRACTURE_PROPERTY

	// After everything it was made with, so that loading a scene does not cut it again.
	FRACTURE_BIND(data, get_data);
	ADD_GROUP("", "");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "data", PROPERTY_HINT_RESOURCE_TYPE, "FractureData3D"), "set_data", "get_data");
#undef FRACTURE_BIND

	ADD_SIGNAL(MethodInfo("broke", PropertyInfo(Variant::VECTOR3, "position"), PropertyInfo(Variant::INT, "pieces")));
	ADD_SIGNAL(MethodInfo("destroyed"));
	ADD_SIGNAL(MethodInfo("piece_landed", PropertyInfo(Variant::VECTOR3, "position"), PropertyInfo(Variant::FLOAT, "speed")));

	BIND_ENUM_CONSTANT(PATTERN_CHUNKS);
	BIND_ENUM_CONSTANT(PATTERN_GLASS);
	BIND_ENUM_CONSTANT(PATTERN_SPLINTERS);
	BIND_ENUM_CONSTANT(PATTERN_PLATES);
	BIND_ENUM_CONSTANT(ANCHOR_LEFT);
	BIND_ENUM_CONSTANT(ANCHOR_RIGHT);
	BIND_ENUM_CONSTANT(ANCHOR_BOTTOM);
	BIND_ENUM_CONSTANT(ANCHOR_TOP);
	BIND_ENUM_CONSTANT(ANCHOR_BACK);
	BIND_ENUM_CONSTANT(ANCHOR_FRONT);
	BIND_ENUM_CONSTANT(VANISH_FADE);
	BIND_ENUM_CONSTANT(VANISH_SHRINK);
}

Fracture3D::Fracture3D() {
	standing_mesh = memnew(MeshInstance3D);
	add_child(standing_mesh, false, INTERNAL_MODE_FRONT);
}

Fracture3D::~Fracture3D() {
	_cancel_job();
	_clear_debris();
}

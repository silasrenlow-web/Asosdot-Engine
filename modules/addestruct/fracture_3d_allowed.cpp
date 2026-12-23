/**************************************************************************/
/*  fracture_3d_allowed.cpp                                               */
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

// Who may break a Fracture3D, how animated characters do it, and how to break it on command.

#include "fracture_3d.h"

#include "core/config/engine.h"
#include "core/object/callable_mp.h"
#include "scene/3d/physics/area_3d.h"
#include "scene/3d/physics/character_body_3d.h"
#include "scene/3d/physics/collision_polygon_3d.h"
#include "scene/3d/physics/collision_shape_3d.h"
#include "scene/3d/skeleton_3d.h"
#include "scene/main/global_transmit.h"
#include "scene/main/scene_tree.h"
#include "scene/resources/3d/shape_3d.h"
#include "scene/resources/3d/world_3d.h"
#include "scene/resources/mesh.h"
#include "servers/physics_3d/physics_server_3d.h"

// Faster than this is a teleport, not a punch.
static constexpr float FASTEST_PUNCH = 80.0f;
static constexpr float PAUSE_AFTER_HIT = 0.3f;

bool Fracture3D::_is_allowed(const Object *p_object) const {
	if (!only_allowed) {
		return true;
	}
	const Node *node = Object::cast_to<Node>(p_object);
	if (!node || !is_inside_tree()) {
		return false;
	}
	for (const Variant &path : allowed_nodes) {
		const Node *allowed = get_node_or_null(path);
		if (allowed && Object::cast_to<CollisionShape3D>(allowed) && allowed->get_parent()) {
			allowed = allowed->get_parent(); // Physics reports the body, not the shape.
		}
		if (allowed && (allowed == node || allowed->is_ancestor_of(node))) {
			return true;
		}
	}
	for (const String &group : allowed_groups) {
		for (const Node *at = node; at; at = at->get_parent()) {
			if (at->is_in_group(group)) {
				return true;
			}
		}
	}
	return false;
}

void Fracture3D::_add_shape_follower(Allowed &r_allowed, CollisionObject3D *p_body, uint32_t p_owner, ObjectID p_walker) const {
	AABB bounds;
	bool any = false;
	for (int i = 0; i < p_body->shape_owner_get_shape_count(p_owner); i++) {
		const Ref<Shape3D> shape = p_body->shape_owner_get_shape(p_owner, i);
		const Ref<ArrayMesh> drawn = shape.is_valid() ? shape->get_debug_mesh() : Ref<ArrayMesh>();
		if (drawn.is_valid()) {
			bounds = any ? bounds.merge(drawn->get_aabb()) : drawn->get_aabb();
			any = true;
		}
	}
	if (any) {
		Follower follower;
		follower.node = p_body->get_instance_id();
		follower.walker = p_walker;
		follower.shape_owner = p_owner;
		follower.bounds = bounds;
		r_allowed.followers.push_back(follower);
	}
}

void Fracture3D::_find_followers(Allowed &r_allowed, Node *p_node, ObjectID p_walker) const {
	if (Object::cast_to<Fracture3D>(p_node)) {
		return;
	}
	const bool listed = p_node->get_instance_id() == r_allowed.node;
	if (CharacterBody3D *character = Object::cast_to<CharacterBody3D>(p_node)) {
		p_walker = character->get_instance_id();
		r_allowed.own_bodies.insert(character->get_rid());
		Follower follower;
		follower.node = p_walker;
		follower.walker = p_walker;
		follower.character = true;
		r_allowed.followers.push_back(follower);
	} else if (CollisionObject3D *body = Object::cast_to<CollisionObject3D>(p_node)) {
		// Characters carry areas that only look around. One that is to hit is listed itself.
		const bool area = Object::cast_to<Area3D>(body) != nullptr;
		if (!area) {
			r_allowed.own_bodies.insert(body->get_rid());
		}
		if (!area || listed) {
			List<uint32_t> owners;
			body->get_shape_owners(&owners);
			for (uint32_t owner : owners) {
				_add_shape_follower(r_allowed, body, owner, p_walker);
			}
		}
	} else if (listed && (Object::cast_to<CollisionShape3D>(p_node) || Object::cast_to<CollisionPolygon3D>(p_node))) {
		CollisionObject3D *owning = Object::cast_to<CollisionObject3D>(p_node->get_parent());
		if (Object::cast_to<CharacterBody3D>(owning)) {
			// Listing its own shape asks for bumping, whatever the setting.
			Follower follower;
			follower.node = owning->get_instance_id();
			follower.character = true;
			r_allowed.followers.push_back(follower);
		} else if (owning) {
			List<uint32_t> owners;
			owning->get_shape_owners(&owners);
			for (uint32_t owner : owners) {
				if (owning->shape_owner_get_owner(owner) == p_node) {
					_add_shape_follower(r_allowed, owning, owner, p_walker);
				}
			}
		}
	}
	if (const Skeleton3D *skeleton = Object::cast_to<Skeleton3D>(p_node)) {
		for (int bone = 0; bone < skeleton->get_bone_count(); bone++) {
			Follower follower;
			follower.node = skeleton->get_instance_id();
			follower.bone = bone;
			r_allowed.followers.push_back(follower);
		}
	}
	for (int i = 0; i < p_node->get_child_count(true); i++) {
		_find_followers(r_allowed, p_node->get_child(i, true), p_walker);
	}
}

void Fracture3D::_find_allowed() {
	LocalVector<Node *> nodes;
	for (const Variant &path : allowed_nodes) {
		Node *node = get_node_or_null(path);
		if (node && nodes.find(node) < 0) {
			nodes.push_back(node);
		}
	}
	for (const String &group : allowed_groups) {
		for (Node *node : get_tree()->get_nodes_in_group(group)) {
			if (nodes.find(node) < 0) {
				nodes.push_back(node);
			}
		}
	}

	LocalVector<Allowed> found;
	for (Node *node : nodes) {
		bool kept = false;
		for (Allowed &before : followed) {
			// Looked through again now and then: it may hold something else by now.
			if (before.node == node->get_instance_id() && before.age < 2.0f) {
				found.push_back(before);
				kept = true;
				break;
			}
		}
		if (kept) {
			continue;
		}
		Allowed allowed;
		allowed.node = node->get_instance_id();
		ObjectID walker;
		for (Node *at = node->get_parent(); at; at = at->get_parent()) {
			if (const CollisionObject3D *body = Object::cast_to<CollisionObject3D>(at)) {
				allowed.own_bodies.insert(body->get_rid()); // Not in the way of its own hand.
			}
			if (walker.is_null() && Object::cast_to<CharacterBody3D>(at)) {
				walker = at->get_instance_id();
			}
		}
		_find_followers(allowed, node, walker);
		if (allowed.followers.is_empty() && Object::cast_to<Node3D>(node)) {
			Follower follower;
			follower.node = allowed.node;
			follower.walker = walker;
			allowed.followers.push_back(follower);
		}
		for (Allowed &before : followed) {
			if (before.node == allowed.node) {
				allowed.rest = before.rest;
				allowed.last_hit = before.last_hit;
				if (before.followers.size() == allowed.followers.size()) {
					for (uint32_t i = 0; i < before.followers.size(); i++) {
						if (before.followers[i].node == allowed.followers[i].node && before.followers[i].bone == allowed.followers[i].bone) {
							allowed.followers[i].last = before.followers[i].last;
							allowed.followers[i].waited = before.followers[i].waited;
							allowed.followers[i].known = before.followers[i].known;
						}
					}
				}
			}
		}
		found.push_back(allowed);
	}
	followed = found;
}

void Fracture3D::_follow_allowed(float p_delta) {
	followed_age += p_delta;
	if (followed_age > 0.5f) {
		followed_age = 0.0f;
		_find_allowed();
	}
	if (followed.is_empty() || !is_visible_in_tree()) {
		return;
	}
	PhysicsDirectSpaceState3D *space = get_world_3d()->get_direct_space_state();
	if (!space) {
		return;
	}
	PhysicsServer3D *physics = PhysicsServer3D::get_singleton();
	const AABB area = get_global_transform().xform(standing_mesh->get_aabb());
	const float near = area.size.length() * 0.5f + 3.0f;

	for (Allowed &allowed : followed) {
		allowed.age += p_delta;
		allowed.rest = MAX(allowed.rest - p_delta, 0.0f);

		// The strongest of all its bones and bodies counts: a fist is a dozen bones.
		float best_force = 0.0f;
		Vector3 best_at;
		Vector3 best_velocity;
		const Skeleton3D *skeleton = nullptr;
		bool skeleton_near = false;
		for (Follower &follower : allowed.followers) {
			const Node3D *node = ObjectDB::get_instance<Node3D>(follower.node);
			if (!node || !node->is_inside_tree()) {
				follower.known = false;
				continue;
			}
			Transform3D frame; // What its movement is measured against.
			Vector3 at;
			AABB bounds = follower.bounds;
			Transform3D shape_transform;
			if (follower.bone >= 0) {
				if (node != skeleton) {
					skeleton = static_cast<const Skeleton3D *>(node);
					const float reach = near + skeleton->get_global_transform().basis.get_scale_abs()[Vector3::AXIS_Y];
					skeleton_near = false;
					if (skeleton->is_visible_in_tree()) {
						// Its size is not known here, so ask the bones, a few at a time.
						const int bones = skeleton->get_bone_count();
						for (int b = 0; b < bones && !skeleton_near; b += MAX(bones / 8, 1)) {
							skeleton_near = area.get_center().distance_to(skeleton->get_global_transform().xform(skeleton->get_bone_global_pose(b).origin)) < reach;
						}
					}
				}
				if (!skeleton_near || follower.bone >= skeleton->get_bone_count()) {
					follower.known = false;
					continue;
				}
				frame = skeleton->get_global_transform();
				at = frame.xform(skeleton->get_bone_global_pose(follower.bone).origin);
			} else {
				const Node3D *walker = bump_to_break ? nullptr : ObjectDB::get_instance<Node3D>(follower.walker);
				if (walker) {
					frame = walker->get_global_transform();
				}
				if (follower.character) {
					if (!bump_to_break && follower.walker.is_valid()) {
						continue;
					}
					at = node->get_global_position();
				} else if (const CollisionObject3D *body = Object::cast_to<CollisionObject3D>(node)) {
					// Bodies moved by physics report their own hits.
					if ((!Object::cast_to<Area3D>(body) && physics->body_get_mode(body->get_rid()) >= PhysicsServer3D::BODY_MODE_RIGID) || body->is_shape_owner_disabled(follower.shape_owner)) {
						follower.known = false;
						continue;
					}
					shape_transform = body->get_global_transform() * body->shape_owner_get_transform(follower.shape_owner);
					at = shape_transform.xform(bounds.get_center());
				} else {
					at = node->get_global_position();
				}
				if (area.grow(3.0f + bounds.size.length()).has_point(at) == false) {
					follower.known = false;
					continue;
				}
			}

			const Vector3 inside_frame = frame.affine_inverse().xform(at);
			if (!follower.known) {
				follower.last = inside_frame;
				follower.waited = 0.0f;
				follower.known = true;
				continue;
			}
			follower.waited += p_delta;
			const Vector3 moved = frame.basis.xform(inside_frame - follower.last);
			const float distance = moved.length();
			if (distance < 0.0001f) {
				follower.waited = MIN(follower.waited, 0.1f);
				continue;
			}
			const float speed = distance / follower.waited;
			follower.last = inside_frame;
			follower.waited = 0.0f;
			if (speed < animated_min_speed || speed > FASTEST_PUNCH) {
				continue;
			}
			if (allowed.rest > 0.0f && at.distance_to(allowed.last_hit) < break_radius) {
				continue;
			}

			const Vector3 direction = moved / distance;
			if (follower.character) {
				// Look a little ahead. Once it touches, it has been stopped, and how fast it was is lost.
				PhysicsServer3D::MotionParameters motion(node->get_global_transform(), direction * speed * p_delta * 1.5f);
				motion.max_collisions = 8;
				motion.recovery_as_collision = true;
				PhysicsServer3D::MotionResult result;
				if (!physics->body_test_motion(static_cast<const CharacterBody3D *>(node)->get_rid(), motion, &result)) {
					continue;
				}
				for (int c = 0; c < result.collision_count; c++) {
					const float into = -direction.dot(result.collisions[c].normal) * speed;
					if (_is_own_body(result.collisions[c].collider) && into >= animated_min_speed && into * animated_weight > best_force) {
						best_force = into * animated_weight;
						best_at = result.collisions[c].position;
						best_velocity = direction * speed;
					}
				}
				continue;
			}
			float reach = animated_reach;
			if (bounds.has_surface()) {
				// From the middle of the shape to its front.
				const Vector3 local = shape_transform.basis.transposed().xform(direction);
				reach = (local.abs() * bounds.size * 0.5f).dot(Vector3(1, 1, 1));
			}
			PhysicsDirectSpaceState3D::RayParameters ray;
			ray.from = at - moved;
			ray.to = at + direction * reach;
			if (!area.grow(0.01f).intersects_segment(ray.from, ray.to) && !area.has_point(ray.from)) {
				continue;
			}
			ray.exclude = allowed.own_bodies;
			ray.collision_mask = get_collision_layer();
			PhysicsDirectSpaceState3D::RayResult hit;
			bool found = false;
			for (int tries = 0; tries < 6 && space->intersect_ray(ray, hit); tries++) {
				if (_is_own_body(hit.rid)) {
					found = true;
					break;
				}
				ray.exclude.insert(hit.rid);
			}
			if (!found) {
				continue;
			}
			// An arm that brushes along the wall does not count.
			const float into = Math::abs(direction.dot(hit.normal)) * speed;
			if (into < animated_min_speed || into * animated_weight <= best_force) {
				continue;
			}
			best_force = into * animated_weight;
			best_at = hit.position;
			best_velocity = direction * speed;
		}
		if (best_force > 0.0f) {
			allowed.rest = PAUSE_AFTER_HIT;
			allowed.last_hit = best_at;
			break_at(best_at, best_force, best_velocity, ObjectDB::get_instance(allowed.node));
		}
	}
}

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------

void Fracture3D::_update_channel(bool p_listen) {
	GlobalTransmit *transmit = GlobalTransmit::get_singleton();
	if (!transmit || break_channel.is_empty() || Engine::get_singleton()->is_editor_hint()) {
		return;
	}
	const Callable called = callable_mp(this, &Fracture3D::_channel_called);
	if (p_listen) {
		transmit->listen(break_channel, called);
	} else {
		transmit->stop_listening(break_channel, called);
	}
}

void Fracture3D::_channel_called() {
	shatter();
}

void Fracture3D::set_break_channel(const String &p_channel) {
	if (break_channel == p_channel) {
		return;
	}
	if (is_inside_tree()) {
		_update_channel(false);
	}
	break_channel = p_channel;
	if (is_inside_tree()) {
		_update_channel(true);
	}
}

void Fracture3D::set_shattered(bool p_shattered) {
	// Animations set this again and again: only a change does something.
	if (shattered == p_shattered) {
		return;
	}
	if (Engine::get_singleton()->is_editor_hint() || !is_inside_tree() || !is_ready()) {
		shattered = p_shattered;
	} else if (p_shattered) {
		shattered = true;
		shatter();
	} else {
		restore();
	}
}

// ---------------------------------------------------------------------------
// Properties
// ---------------------------------------------------------------------------

void Fracture3D::set_only_allowed(bool p_only) {
	only_allowed = p_only;
	_update_processing();
}

void Fracture3D::set_allowed_nodes(const TypedArray<NodePath> &p_nodes) {
	allowed_nodes = p_nodes;
	followed_age = 1.0f; // Look again right away.
	_update_processing();
	update_configuration_warnings();
}

void Fracture3D::set_allowed_groups(const PackedStringArray &p_groups) {
	allowed_groups = p_groups;
	followed_age = 1.0f;
	_update_processing();
}

void Fracture3D::set_bump_to_break(bool p_bump) {
	bump_to_break = p_bump;
}

void Fracture3D::set_animated_weight(float p_weight) {
	animated_weight = MAX(p_weight, 0.0f);
}

void Fracture3D::set_animated_min_speed(float p_speed) {
	animated_min_speed = MAX(p_speed, 0.1f);
}

void Fracture3D::set_animated_reach(float p_reach) {
	animated_reach = MAX(p_reach, 0.0f);
}

/**************************************************************************/
/*  fracture_3d.h                                                         */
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

#pragma once

#include "fracture_data_3d.h"

#include "core/math/random_pcg.h"
#include "core/object/worker_thread_pool.h"
#include "core/templates/safe_refcount.h"
#include "core/templates/self_list.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/3d/physics/static_body_3d.h"

// ADDestruct: a mesh that breaks into pieces. The pieces are cut in the editor. Until
// something hits it, the node is one static body showing the mesh as it is. After that,
// what still stands is redrawn as a single mesh, and only the pieces that came off are
// bodies of their own. They stop costing anything once they lie still.
class Fracture3D : public StaticBody3D {
	GDCLASS(Fracture3D, StaticBody3D);

public:
	enum Pattern {
		PATTERN_CHUNKS = FractureSettings::PATTERN_CHUNKS,
		PATTERN_GLASS = FractureSettings::PATTERN_GLASS,
		PATTERN_SPLINTERS = FractureSettings::PATTERN_SPLINTERS,
		PATTERN_PLATES = FractureSettings::PATTERN_PLATES,
	};

	enum AnchorFlags {
		ANCHOR_LEFT = 1,
		ANCHOR_RIGHT = 2,
		ANCHOR_BOTTOM = 4,
		ANCHOR_TOP = 8,
		ANCHOR_BACK = 16,
		ANCHOR_FRONT = 32,
	};

	enum VanishMode {
		VANISH_FADE,
		VANISH_SHRINK,
	};

private:
	Ref<Mesh> mesh;
	Vector<Ref<Material>> surface_override_materials;
	Ref<Material> inside_material;
	Ref<FractureData3D> data;

	Pattern pattern = PATTERN_CHUNKS;
	int piece_count = 24;
	int seed = 1;
	float jaggedness = 0.35f;
	bool hollow = false;
	float thickness = 0.03f;
	Vector3 grain;
	float splinter_length = 6.0f;
	bool cut_at_impact = false;

	float strength = 20.0f;
	float break_radius = 0.6f;
	bool break_on_impact = true;
	uint32_t anchors = ANCHOR_BOTTOM;

	bool only_allowed = false;
	TypedArray<NodePath> allowed_nodes;
	PackedStringArray allowed_groups;
	bool bump_to_break = true;
	float animated_weight = 30.0f;
	float animated_min_speed = 2.0f;
	float animated_reach = 0.2f;

	String break_channel;
	bool shattered = false;
	bool fall_in_chunks = true;
	float chunk_break_speed = 3.0f;

	float density = 800.0f;
	float push_speed = 1.5f;
	uint32_t piece_collision_layer = 1u << 31;
	uint32_t piece_collision_mask = 1u | (1u << 31);
	float piece_lifetime = 12.0f;
	VanishMode vanish_mode = VANISH_SHRINK;
	bool freeze_settled = true;
	int max_pieces = 64;
	float shadow_min_size = 0.25f;

	uint32_t render_layers = 1;
	GeometryInstance3D::ShadowCastingSetting cast_shadow = GeometryInstance3D::SHADOW_CASTING_SETTING_ON;
	float preview_spread = 0.0f;

	// ---- What is standing ----
	MeshInstance3D *standing_mesh = nullptr;
	uint32_t shape_owner = 0;
	bool has_shape_owner = false;
	// Shapes the user added, here or in static bodies below this. They go when it breaks.
	LocalVector<ObjectID> switched_off_shapes;
	HashSet<RID> child_bodies;
	Ref<FractureData3D> live; // `data`, or what was cut for this very hit.
	bool live_is_recut = false;
	Vector3 recut_center;
	LocalVector<uint8_t> attached;
	LocalVector<uint8_t> anchored;
	LocalVector<float> damage;
	LocalVector<float> toughness;
	float early_damage = 0.0f;
	int attached_count = 0;
	bool broken = false;

	// ---- What came off ----
	struct Debris {
		enum State {
			MOVING,
			LYING, // Asleep, but still a body.
			SETTLED, // Only a picture.
			VANISHING,
		};
		Fracture3D *owner = nullptr;
		RID body;
		RID mesh;
		RID instance;
		LocalVector<RID> shapes;
		LocalVector<int> pieces;
		Vector3 center; // Of the pieces, in this node's space.
		Transform3D previous;
		Transform3D current;
		Vector3 velocity;
		State state = MOVING;
		float age = 0.0f; // Since the last change of state.
		Transform3D resting; // Where it was when it last really moved.
		float still = 0.0f;
		float vanish_time = 0.7f;
		float volume = 0.0f;
		SelfList<Debris> in_world;

		Debris() :
				in_world(this) {}
	};
	LocalVector<Debris *> debris;
	RID settled_mesh; // Everything that lies still for good, in one draw.
	RID settled_instance;
	LocalVector<int> settled_pieces;
	LocalVector<Transform3D> settled_transforms;
	int moving_count = 0;
	Basis piece_scale; // The node's scale, which bodies cannot have.
	static SelfList<Debris>::List all_debris;
	static int all_debris_count;

	// ---- Hits ----
	struct Hit {
		Vector3 position;
		Vector3 direction;
		float force = 0.0f;
		float radius = 0.0f;
		bool everywhere = false;
	};
	struct Impactor {
		RID body;
		ObjectID object;
		Vector3 velocity;
		float force = 0.0f;
	};
	// ---- Animated things on the allowed list ----
	// Animation moves things without physics, so nothing reports their hits. The few that are
	// listed are followed instead, and only while they are close.
	struct Follower { // One bone, one shape of a body, a whole character, or a plain node.
		ObjectID node;
		ObjectID walker; // Unless bumping counts, what moves with this character stands still.
		bool character = false;
		int bone = -1;
		uint32_t shape_owner = 0;
		AABB bounds; // Of the shape.
		Vector3 last;
		float waited = 0.0f; // Animation may move less often than physics.
		bool known = false;
	};
	struct Allowed {
		ObjectID node;
		LocalVector<Follower> followers;
		HashSet<RID> own_bodies;
		float age = 0.0f;
		float rest = 0.0f; // Pause after a hit, so that one punch is one hit.
		Vector3 last_hit;
	};
	LocalVector<Allowed> followed;
	float followed_age = 1.0f;

	LocalVector<Hit> pending_hits;
	LocalVector<Impactor> impactors;
	bool flush_queued = false;
	static uint64_t busy_frame; // Shared by all: see PIECES_PER_FRAME.
	static int busy_pieces;
	RandomPCG random;

	// ---- Cutting in the background ----
	struct CutJob {
		FractureSource source;
		FractureSettings settings;
		uint32_t settings_hash = 0;
		Vector<FracturePiece> pieces;
		String message;
		bool keep = false; // The result becomes `data`, not only `live`.
		WorkerThreadPool::TaskID task = WorkerThreadPool::INVALID_TASK_ID;
	};
	CutJob *job = nullptr;
	String cut_message;
	float recut_delay = -1.0f;

	static void _run_job(void *p_job);
	FractureSettings _get_settings() const;
	uint32_t _hash_settings() const;
	void _start_job(const FractureSource &p_source, const FractureSettings &p_settings, bool p_keep);
	void _finish_job();
	void _cancel_job();
	void _pattern_changed();

	Ref<Material> _get_slot_material(int p_slot) const;
	void _set_live(const Ref<FractureData3D> &p_data);
	void _show_standing();
	void _make_collision();
	void _find_own_shapes(Node *p_node, LocalVector<ObjectID> &r_shapes);
	bool _is_own_body(const RID &p_body) const { return p_body == get_rid() || child_bodies.has(p_body); }
	void _update_standing_flags();
	void _update_processing();

	void _add_hit(const Hit &p_hit);
	void _flush_hits();
	void _apply_hits();
	void _find_unsupported(LocalVector<LocalVector<int>> &r_groups) const;
	void _read_contacts();
	void _wake_bodies(const AABB &p_area);

	bool _is_allowed(const Object *p_object) const;
	bool _has_allowed() const { return !allowed_nodes.is_empty() || !allowed_groups.is_empty(); }
	void _find_allowed();
	void _find_followers(Allowed &r_allowed, Node *p_node, ObjectID p_walker) const;
	void _add_shape_follower(Allowed &r_allowed, CollisionObject3D *p_body, uint32_t p_owner, ObjectID p_walker) const;
	void _follow_allowed(float p_delta);
	void _update_channel(bool p_listen);
	void _channel_called();

	float _make_room(int p_wanted);
	Debris *_spawn(const LocalVector<int> &p_pieces, const Vector3 &p_velocity, const Vector3 &p_spin);
	void _split(Debris *p_debris, const Vector3 &p_kick);
	void _free_body(Debris *p_debris);
	void _free_debris(Debris *p_debris);
	void _vanish(Debris *p_debris, float p_time);
	void _clear_debris();
	void _step_debris(float p_delta);
	void _draw_debris(float p_delta);
	void _merge_settled();
	void _draw_settled();
	void _wake_settled(const AABB &p_area);
	bool _owns_body(const RID &p_body) const;
	void _place_instance(const Debris *p_debris, const Transform3D &p_transform, float p_scale = 1.0f) const;
	RID _build_mesh(const LocalVector<int> &p_pieces, const LocalVector<Transform3D> *p_transforms) const;

	Callable _get_fracture_button();
	Callable _get_clear_button();
	void _editor_fracture();
	void _editor_clear();
	void _mesh_changed();

protected:
	bool _set(const StringName &p_name, const Variant &p_value);
	bool _get(const StringName &p_name, Variant &r_ret) const;
	void _get_property_list(List<PropertyInfo> *p_list) const;
	void _validate_property(PropertyInfo &p_property) const;
	void _notification(int p_what);
	static void _bind_methods();

public:
	bool fracture();
	void break_at(const Vector3 &p_position, float p_force, const Vector3 &p_direction = Vector3(), Object *p_source = nullptr);
	void explode(const Vector3 &p_position, float p_radius, float p_force, Object *p_source = nullptr);
	void shatter(const Vector3 &p_direction = Vector3());
	void restore();
	void clear_pieces();

	bool is_broken() const { return broken; }
	int get_standing_piece_count() const { return attached_count; }
	int get_loose_piece_count() const;
	int get_moving_piece_count() const { return moving_count; }
	static int get_world_piece_count() { return all_debris_count; }
	Dictionary get_break_state() const;
	void set_break_state(const Dictionary &p_state);
	PackedInt32Array get_anchored_pieces() const;

	void set_mesh(const Ref<Mesh> &p_mesh);
	Ref<Mesh> get_mesh() const { return mesh; }
	void set_surface_override_material(int p_surface, const Ref<Material> &p_material);
	Ref<Material> get_surface_override_material(int p_surface) const;
	int get_surface_override_material_count() const { return surface_override_materials.size(); }
	void set_inside_material(const Ref<Material> &p_material);
	Ref<Material> get_inside_material() const { return inside_material; }
	void set_data(const Ref<FractureData3D> &p_data);
	Ref<FractureData3D> get_data() const { return data; }

	void set_pattern(Pattern p_pattern);
	Pattern get_pattern() const { return pattern; }
	void set_piece_count(int p_count);
	int get_piece_count() const { return piece_count; }
	void set_seed(int p_seed);
	int get_seed() const { return seed; }
	void set_jaggedness(float p_jaggedness);
	float get_jaggedness() const { return jaggedness; }
	void set_hollow(bool p_hollow);
	bool is_hollow() const { return hollow; }
	void set_thickness(float p_thickness);
	float get_thickness() const { return thickness; }
	void set_grain(const Vector3 &p_grain);
	Vector3 get_grain() const { return grain; }
	void set_splinter_length(float p_length);
	float get_splinter_length() const { return splinter_length; }
	void set_cut_at_impact(bool p_cut);
	bool is_cut_at_impact() const { return cut_at_impact; }

	void set_strength(float p_strength);
	float get_strength() const { return strength; }
	void set_break_radius(float p_radius);
	float get_break_radius() const { return break_radius; }
	void set_break_on_impact(bool p_break);
	bool is_breaking_on_impact() const { return break_on_impact; }
	void set_anchors(uint32_t p_anchors);
	uint32_t get_anchors() const { return anchors; }
	void set_fall_in_chunks(bool p_chunks);
	bool is_falling_in_chunks() const { return fall_in_chunks; }
	void set_chunk_break_speed(float p_speed);
	float get_chunk_break_speed() const { return chunk_break_speed; }

	void set_only_allowed(bool p_only);
	bool is_only_allowed() const { return only_allowed; }
	void set_allowed_nodes(const TypedArray<NodePath> &p_nodes);
	TypedArray<NodePath> get_allowed_nodes() const { return allowed_nodes; }
	void set_allowed_groups(const PackedStringArray &p_groups);
	PackedStringArray get_allowed_groups() const { return allowed_groups; }
	void set_bump_to_break(bool p_bump);
	bool is_bumping_to_break() const { return bump_to_break; }
	void set_animated_weight(float p_weight);
	float get_animated_weight() const { return animated_weight; }
	void set_animated_min_speed(float p_speed);
	float get_animated_min_speed() const { return animated_min_speed; }
	void set_animated_reach(float p_reach);
	float get_animated_reach() const { return animated_reach; }
	void set_break_channel(const String &p_channel);
	String get_break_channel() const { return break_channel; }
	void set_shattered(bool p_shattered);
	bool is_shattered() const { return shattered; }

	void set_density(float p_density);
	float get_density() const { return density; }
	void set_push_speed(float p_speed);
	float get_push_speed() const { return push_speed; }
	void set_piece_collision_layer(uint32_t p_layer);
	uint32_t get_piece_collision_layer() const { return piece_collision_layer; }
	void set_piece_collision_mask(uint32_t p_mask);
	uint32_t get_piece_collision_mask() const { return piece_collision_mask; }
	void set_piece_lifetime(float p_lifetime);
	float get_piece_lifetime() const { return piece_lifetime; }
	void set_vanish_mode(VanishMode p_mode);
	VanishMode get_vanish_mode() const { return vanish_mode; }
	void set_freeze_settled(bool p_freeze);
	bool is_freezing_settled() const { return freeze_settled; }
	void set_max_pieces(int p_max);
	int get_max_pieces() const { return max_pieces; }
	void set_shadow_min_size(float p_size);
	float get_shadow_min_size() const { return shadow_min_size; }

	void set_render_layers(uint32_t p_layers);
	uint32_t get_render_layers() const { return render_layers; }
	void set_cast_shadow(GeometryInstance3D::ShadowCastingSetting p_setting);
	GeometryInstance3D::ShadowCastingSetting get_cast_shadow() const { return cast_shadow; }
	void set_preview_spread(float p_spread);
	float get_preview_spread() const { return preview_spread; }

	PackedStringArray get_configuration_warnings() const override;

	Fracture3D();
	~Fracture3D();
};

VARIANT_ENUM_CAST(Fracture3D::Pattern);
VARIANT_ENUM_CAST(Fracture3D::AnchorFlags);
VARIANT_ENUM_CAST(Fracture3D::VanishMode);

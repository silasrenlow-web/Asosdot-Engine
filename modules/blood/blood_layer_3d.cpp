/**************************************************************************/
/*  blood_layer_3d.cpp                                                    */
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

#include "blood_layer_3d.h"

#include "blood_3d.h"
#include "blood_shader.h"
#include "blood_textures.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/math/random_pcg.h"
#include "core/object/class_db.h"
#include "scene/3d/decal.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/3d/multimesh_instance_3d.h"
#include "scene/3d/physics/animatable_body_3d.h"
#include "scene/3d/physics/physics_body_3d.h"
#include "scene/3d/physics/static_body_3d.h"
#include "scene/main/viewport.h"
#include "scene/resources/3d/primitive_meshes.h"
#include "scene/resources/3d/world_3d.h"
#include "scene/resources/mesh.h"
#include "scene/resources/multimesh.h"
#include "servers/physics_3d/physics_server_3d.h"
#include "servers/rendering/rendering_server.h"

static constexpr float SPLAT_TIME = 0.09f;
static const char *STAIN_META = "_blood_stain";

Ref<Shader> BloodLayer3D::drop_shader;

static Ref<PlaneMesh> stain_quad;

static RandomPCG &_random() {
	static RandomPCG random(0x8100d);
	return random;
}

void BloodLayer3D::free_shared() {
	drop_shader = Ref<Shader>();
	stain_quad = Ref<PlaneMesh>();
	blood_free_maps();
}

BloodLayer3D *BloodLayer3D::find(const Node *p_from, bool p_create) {
	ERR_FAIL_NULL_V(p_from, nullptr);
	if (!p_from->is_inside_tree()) {
		return nullptr;
	}
	// The top of the scene p_from is in.
	Node *root = const_cast<Node *>(p_from);
	while (root->get_parent() && !Object::cast_to<Viewport>(root->get_parent())) {
		root = root->get_parent();
	}
	for (int i = root->get_child_count() - 1; i >= 0; i--) {
		if (BloodLayer3D *layer = Object::cast_to<BloodLayer3D>(root->get_child(i))) {
			return layer->is_queued_for_deletion() ? nullptr : layer;
		}
	}
	// A scene that is still being readied cannot take children yet.
	if (!p_create || !root->is_ready()) {
		return nullptr;
	}
	BloodLayer3D *layer = memnew(BloodLayer3D);
	layer->set_name("_Blood");
	// Internal, so it never moves the index of the user's own children.
	root->add_child(layer, false, INTERNAL_MODE_BACK);
	return layer;
}

void BloodLayer3D::_build_drawer() {
	if (drop_shader.is_null()) {
		drop_shader.instantiate();
		drop_shader->set_code(BLOOD_DROP_SHADER);
	}
	Ref<ShaderMaterial> material;
	material.instantiate();
	material->set_shader(drop_shader);

	// Four corners at one point; the shader spreads them.
	PackedVector3Array vertices;
	PackedVector2Array uvs;
	const Vector2 corners[6] = { Vector2(-1, 0), Vector2(1, 0), Vector2(1, 1), Vector2(-1, 0), Vector2(1, 1), Vector2(-1, 1) };
	for (const Vector2 &corner : corners) {
		vertices.push_back(Vector3());
		uvs.push_back(corner);
	}
	Array arrays;
	arrays.resize(Mesh::ARRAY_MAX);
	arrays[Mesh::ARRAY_VERTEX] = vertices;
	arrays[Mesh::ARRAY_TEX_UV] = uvs;
	Ref<ArrayMesh> mesh;
	mesh.instantiate();
	mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, arrays);
	mesh->surface_set_material(0, material);

	multimesh.instantiate();
	multimesh->set_transform_format(MultiMesh::TRANSFORM_3D);
	multimesh->set_use_colors(true);
	multimesh->set_use_custom_data(true);
	multimesh->set_mesh(mesh);

	drawer = memnew(MultiMeshInstance3D);
	drawer->set_multimesh(multimesh);
	drawer->set_cast_shadows_setting(GeometryInstance3D::SHADOW_CASTING_SETTING_OFF);
	drawer->set_gi_mode(GeometryInstance3D::GI_MODE_DISABLED);
	drawer->set_visible(false);
	add_child(drawer, false, INTERNAL_MODE_BACK);
}

void BloodLayer3D::add_drop(const Ref<BloodSettings> &p_settings, const Vector3 &p_position, const Vector3 &p_velocity, float p_size) {
	ERR_FAIL_COND(p_settings.is_null());
	Drop drop;
	drop.position = p_position;
	drop.previous = p_position;
	drop.velocity = p_velocity;
	drop.size = p_size;
	drop.settings = p_settings;
	drops.push_back(drop);
	drops_dirty = true;
	_update_processing();
}

void BloodLayer3D::_update_processing() {
	set_physics_process_internal(is_inside_tree() && !drops.is_empty());
	set_process_internal(is_inside_tree() && (drops_dirty || !stains.is_empty()));
}

void BloodLayer3D::_simulate(double p_delta) {
	const Ref<World3D> world = get_world_3d();
	if (world.is_null()) {
		return;
	}
	PhysicsDirectSpaceState3D *space = world->get_direct_space_state();
	const float delta = float(p_delta);

	// Handled after the loop: a drop_landed callback may squirt or clear.
	struct Landing {
		Drop drop;
		Vector3 position;
		Vector3 normal;
		ObjectID collider;
	};
	LocalVector<Landing> landings;

	uint32_t kept = 0;
	for (uint32_t i = 0; i < drops.size(); i++) {
		Drop &drop = drops[i];
		const BloodSettings &settings = **drop.settings;
		drop.age += delta;
		drop.previous = drop.position;
		drop.velocity += settings.gravity * delta;
		drop.velocity *= Math::exp(-settings.drag * delta);
		const Vector3 next = drop.position + drop.velocity * delta;

		bool alive = drop.age < settings.lifetime;
		if (alive && space) {
			PhysicsDirectSpaceState3D::RayParameters ray;
			ray.from = drop.position;
			ray.to = next;
			ray.collision_mask = settings.collision_mask;
			ray.exclude = settings.excluded;
			ray.hit_back_faces = false;
			PhysicsDirectSpaceState3D::RayResult hit;
			if (space->intersect_ray(ray, hit)) {
				landings.push_back({ drop, hit.position, hit.normal, hit.collider ? hit.collider->get_instance_id() : ObjectID() });
				alive = false;
			}
		}
		if (alive) {
			drop.position = next;
			if (kept != i) {
				drops[kept] = drop;
			}
			kept++;
		}
	}
	drops.resize(kept);
	drops_dirty = true;

	for (const Landing &landing : landings) {
		_land(landing.drop, landing.position, landing.normal, ObjectDB::get_instance(landing.collider));
	}
}

void BloodLayer3D::_land(const Drop &p_drop, const Vector3 &p_position, const Vector3 &p_normal, Object *p_collider) {
	const Ref<BloodSettings> settings = p_drop.settings;
	Node *emitter = Object::cast_to<Node>(ObjectDB::get_instance(settings->emitter));
	if (emitter) {
		emitter->emit_signal(SNAME("drop_landed"), p_position, p_normal, p_collider);
	}
	if (settings->textures.is_empty() || _random().randf() > settings->stain_chance) {
		return;
	}
	// Bigger drops leave bigger stains.
	const float relative = Math::sqrt(MAX(p_drop.size, 0.0001f) / MAX(settings->drop_size, 0.0001f));
	const float spread = 1.0f + settings->stain_size_randomness * float(_random().random(-1.0, 1.0));
	const float size = MAX(settings->stain_size * relative * spread, 0.01f);
	add_stain(settings, p_position, p_normal, size, Ref<Texture2D>(), p_drop.velocity, p_collider);
}

bool BloodLayer3D::_pool(const Ref<BloodSettings> &p_settings, const Vector3 &p_position, const Vector3 &p_normal, ObjectID p_carrier, float p_size) {
	if (p_settings->pool_distance <= 0.0f) {
		return false;
	}
	for (int i = int(stains.size()) - 1; i >= 0; i--) {
		Stain &stain = stains[i];
		if (stain.fading >= 0.0f || stain.carrier != p_carrier || stain.normal.dot(p_normal) < 0.95f) {
			continue;
		}
		Vector3 position = stain.position;
		if (stain.carrier.is_valid()) {
			const Node3D *node = Object::cast_to<Node3D>(ObjectDB::get_instance(stain.node));
			if (!node) {
				continue;
			}
			position = node->get_global_position();
		}
		if (position.distance_to(p_position) > p_settings->pool_distance) {
			continue;
		}
		// The blood adds up: the stain grows by the new drop's area.
		stain.from_size = stain.size;
		stain.size = MIN(Math::sqrt(stain.size * stain.size + p_size * p_size * 0.3f), stain.max_size);
		stain.since_hit = 0.0f;
		stain.age = 0.0f;
		return true;
	}
	return false;
}

// A flat stain must not hang in the air over an edge: shrink it until its
// corners still have a surface under them.
float BloodLayer3D::_fit_on_surface(const Vector3 &p_position, const Basis &p_basis, float p_size, const Ref<BloodSettings> &p_settings) const {
	const Ref<World3D> world = get_world_3d();
	PhysicsDirectSpaceState3D *space = world.is_valid() ? world->get_direct_space_state() : nullptr;
	if (!space) {
		return p_size;
	}
	const Vector3 up = p_basis.get_column(1);
	float size = p_size;
	for (int attempt = 0; attempt < 3; attempt++) {
		bool fits = true;
		for (int corner = 0; corner < 4 && fits; corner++) {
			const float half = size * 0.35f;
			const Vector3 point = p_position + p_basis.get_column(0) * (corner & 1 ? half : -half) + p_basis.get_column(2) * (corner & 2 ? half : -half);
			PhysicsDirectSpaceState3D::RayParameters ray;
			ray.from = point + up * 0.03f;
			ray.to = point - up * 0.03f;
			ray.collision_mask = p_settings->collision_mask;
			ray.exclude = p_settings->excluded;
			PhysicsDirectSpaceState3D::RayResult hit;
			fits = space->intersect_ray(ray, hit);
		}
		if (fits) {
			break;
		}
		size *= 0.65f;
	}
	return size;
}

Dictionary BloodLayer3D::add_stain(const Ref<BloodSettings> &p_settings, const Vector3 &p_position, const Vector3 &p_normal, float p_size, const Ref<Texture2D> &p_texture, const Vector3 &p_travel, Object *p_collider) {
	Dictionary result;
	ERR_FAIL_COND_V(p_settings.is_null(), result);
	const Vector3 normal = p_normal.normalized();
	ERR_FAIL_COND_V_MSG(normal.is_zero_approx(), result, "A stain needs a surface normal.");
	const int cap = MIN(p_settings->max_stains, int(GLOBAL_GET_CACHED(int, "rendering/blood/max_stains")));
	if (cap <= 0) {
		return result;
	}

	Ref<Texture2D> texture = p_texture;
	if (texture.is_null()) {
		if (p_settings->textures.is_empty()) {
			return result;
		}
		texture = p_settings->textures[_random().rand() % p_settings->textures.size()];
	}
	if (texture.is_null()) {
		return result;
	}
	float size = p_size > 0.0f ? p_size : p_settings->stain_size;

	// Things that can move take their stain with them.
	Node3D *carrier = nullptr;
	if (CollisionObject3D *body = Object::cast_to<CollisionObject3D>(p_collider)) {
		if (!Object::cast_to<StaticBody3D>(body) || Object::cast_to<AnimatableBody3D>(body)) {
			carrier = body;
		}
	}
	const ObjectID carrier_id = carrier ? carrier->get_instance_id() : ObjectID();
	// Only drops that hit something pool; a stain asked for by hand is its own.
	if (p_size > 0.0f && p_travel != Vector3() && _pool(p_settings, p_position, normal, carrier_id, size)) {
		_update_processing();
		return result;
	}

	// Lying in the surface, turned at random; a drop that came in at a flat angle
	// is drawn out the way it travelled.
	Vector3 tangent = p_travel - normal * p_travel.dot(normal);
	float stretch = 1.0f;
	const float speed = p_travel.length();
	if (speed > 0.1f && tangent.length() > speed * 0.6f) {
		stretch = 1.0f + (tangent.length() / speed - 0.6f) * 1.5f;
		tangent.normalize();
	} else {
		tangent = Math::abs(normal.y) < 0.9f ? Vector3(0, 1, 0).cross(normal).normalized() : Vector3(1, 0, 0).cross(normal).normalized();
		tangent = tangent.rotated(normal, float(_random().randf() * Math::TAU));
	}
	const Vector3 bitangent = tangent.cross(normal).normalized();
	const Basis basis(tangent, normal, bitangent);

	Stain stain;
	stain.decal = p_settings->use_decals;
	if (!stain.decal) {
		size = _fit_on_surface(p_position, basis, size, p_settings);
	}
	stain.emitter = p_settings->emitter;
	stain.carrier = carrier_id;
	stain.texture = texture;
	stain.color = p_settings->stain_color;
	stain.position = p_position;
	stain.normal = normal;
	stain.size = size;
	stain.from_size = size * 0.55f;
	stain.max_size = MAX(size, p_settings->stain_size * 2.5f);
	stain.depth = p_settings->stain_depth;
	stain.lifetime = p_settings->stain_lifetime;
	stain.fade_time = p_settings->fade_time;

	const BloodMaps maps = blood_get_maps(texture, p_settings->stain_wetness, p_settings->stain_bump);
	Node3D *node = nullptr;
	if (stain.decal) {
		Decal *decal = memnew(Decal);
		decal->set_texture(Decal::TEXTURE_ALBEDO, texture);
		if (maps.normal.is_valid()) {
			decal->set_texture(Decal::TEXTURE_NORMAL, maps.normal);
			decal->set_texture(Decal::TEXTURE_ORM, maps.orm);
		}
		decal->set_modulate(stain.color);
		decal->set_cull_mask(p_settings->cull_mask);
		decal->set_upper_fade(0.3);
		decal->set_lower_fade(0.3);
		// Keeps it from smearing down the sides of what it landed on.
		decal->set_normal_fade(0.5);
		// Newer stains lie over older ones.
		static int order = 0;
		order = (order + 1) % 4096;
		decal->set_sorting_offset(order * 0.001f);
		node = decal;
	} else {
		if (stain_quad.is_null()) {
			stain_quad.instantiate();
			stain_quad->set_size(Size2(1, 1));
		}
		stain.material.instantiate();
		stain.material->set_transparency(BaseMaterial3D::TRANSPARENCY_ALPHA);
		stain.material->set_depth_draw_mode(BaseMaterial3D::DEPTH_DRAW_DISABLED);
		stain.material->set_texture(BaseMaterial3D::TEXTURE_ALBEDO, texture);
		if (maps.normal.is_valid()) {
			stain.material->set_feature(BaseMaterial3D::FEATURE_NORMAL_MAPPING, true);
			stain.material->set_texture(BaseMaterial3D::TEXTURE_NORMAL, maps.normal);
			stain.material->set_texture(BaseMaterial3D::TEXTURE_ROUGHNESS, maps.orm);
			stain.material->set_roughness_texture_channel(BaseMaterial3D::TEXTURE_CHANNEL_GREEN);
			stain.material->set_roughness(1.0);
		} else {
			stain.material->set_roughness(Math::lerp(0.7f, 0.04f, p_settings->stain_wetness));
		}
		stain.material->set_albedo(stain.color);
		MeshInstance3D *quad = memnew(MeshInstance3D);
		quad->set_mesh(stain_quad);
		quad->set_material_override(stain.material);
		quad->set_cast_shadows_setting(GeometryInstance3D::SHADOW_CASTING_SETTING_OFF);
		quad->set_gi_mode(GeometryInstance3D::GI_MODE_DISABLED);
		node = quad;
	}
	node->set_meta(STAIN_META, true);

	Vector3 position = p_position;
	if (!stain.decal) {
		// Just off the surface, with each a hair apart from the others.
		position += normal * (0.003f + float(_random().randf()) * 0.003f);
	}
	// Length along the travel is stretched through the basis, so size stays one number.
	const Transform3D transform(Basis(tangent * stretch, normal, bitangent), position);
	Node *parent = carrier ? static_cast<Node *>(carrier) : static_cast<Node *>(this);
	node->set_as_top_level(!carrier);
	parent->add_child(node, false, INTERNAL_MODE_BACK);
	node->set_global_transform(transform);
	if (carrier && stain.decal) {
		// Or it would also paint the floor the carrier is standing on.
		Decal *decal = Object::cast_to<Decal>(node);
		decal->add_affected_node(carrier);
	}
	stain.node = node->get_instance_id();
	_show_stain(stain, stain.from_size, stain.color.a);
	stains.push_back(stain);
	_enforce_caps(stain.emitter, p_settings->max_stains);
	_update_processing();

	result["position"] = p_position;
	result["normal"] = normal;
	result["size"] = size;
	result["texture"] = texture;
	result["node"] = node;
	return result;
}

void BloodLayer3D::_show_stain(Stain &p_stain, float p_size, float p_alpha) {
	Object *object = ObjectDB::get_instance(p_stain.node);
	if (!object) {
		return;
	}
	Color color = p_stain.color;
	color.a = p_alpha;
	if (p_stain.decal) {
		Decal *decal = Object::cast_to<Decal>(object);
		decal->set_size(Vector3(p_size, p_stain.depth, p_size));
		decal->set_modulate(color);
	} else {
		MeshInstance3D *quad = Object::cast_to<MeshInstance3D>(object);
		// The mesh is one meter; scaled here, on top of the node's stretch.
		Transform3D transform = quad->get_transform();
		const Vector3 scale = transform.basis.get_scale_abs();
		const float stretch = scale.z > 0.0f ? scale.x / scale.z : 1.0f;
		transform.basis.orthonormalize();
		transform.basis.scale_local(Vector3(p_size * stretch, 1.0f, p_size));
		quad->set_transform(transform);
		p_stain.material->set_albedo(color);
	}
}

void BloodLayer3D::_free_stain(Stain &p_stain) {
	if (Node *node = Object::cast_to<Node>(ObjectDB::get_instance(p_stain.node))) {
		node->queue_free();
	}
}

void BloodLayer3D::_enforce_caps(ObjectID p_emitter, int p_max_stains) {
	const int global_cap = GLOBAL_GET_CACHED(int, "rendering/blood/max_stains");
	int total = 0;
	int own = 0;
	for (const Stain &stain : stains) {
		if (stain.fading < 0.0f) {
			total++;
			own += stain.emitter == p_emitter ? 1 : 0;
		}
	}
	// The oldest give way, quickly fading rather than vanishing.
	for (uint32_t i = 0; i < stains.size() && (total > global_cap || own > p_max_stains); i++) {
		Stain &stain = stains[i];
		if (stain.fading >= 0.0f || !(total > global_cap || stain.emitter == p_emitter)) {
			continue;
		}
		stain.fading = 0.0f;
		stain.fade_time = 0.4f;
		total--;
		own -= stain.emitter == p_emitter ? 1 : 0;
	}
}

void BloodLayer3D::_update_stains(double p_delta) {
	const float delta = float(p_delta);
	uint32_t kept = 0;
	for (uint32_t i = 0; i < stains.size(); i++) {
		Stain &stain = stains[i];
		// Freed with what carried it, or by the user.
		if (!ObjectDB::get_instance(stain.node)) {
			continue;
		}
		stain.age += delta;
		bool show = false;
		if (stain.since_hit < SPLAT_TIME) {
			stain.since_hit += delta;
			show = true;
		}
		if (stain.fading < 0.0f && stain.lifetime > 0.0f && stain.age >= stain.lifetime) {
			stain.fading = 0.0f;
		}
		float alpha = stain.color.a;
		if (stain.fading >= 0.0f) {
			stain.fading += delta;
			if (stain.fading >= stain.fade_time) {
				_free_stain(stain);
				continue;
			}
			alpha *= 1.0f - stain.fading / stain.fade_time;
			show = true;
		}
		if (show) {
			const float grow = CLAMP(stain.since_hit / SPLAT_TIME, 0.0f, 1.0f);
			_show_stain(stain, Math::lerp(stain.from_size, stain.size, 1.0f - (1.0f - grow) * (1.0f - grow)), alpha);
		}
		if (kept != i) {
			stains[kept] = stain;
		}
		kept++;
	}
	stains.resize(kept);
}

void BloodLayer3D::_draw_drops() {
	const int count = drops.size();
	if (count > multimesh->get_instance_count()) {
		multimesh->set_instance_count(Math::next_power_of_2(uint32_t(MAX(count, 64))));
	}
	const int capacity = multimesh->get_instance_count();
	drawer->set_visible(count > 0);
	drops_dirty = false;
	if (count == 0) {
		return;
	}

	// Between the last two physics steps.
	const float fraction = Engine::get_singleton()->is_in_physics_frame() ? 1.0f : float(Engine::get_singleton()->get_physics_interpolation_fraction());
	Vector<float> buffer;
	buffer.resize_initialized(capacity * 20);
	float *w = buffer.ptrw();
	AABB bounds;
	// Compatibility shaders take colors as they are; the others want them linear.
	const bool linear = RS::get_singleton()->get_current_rendering_method() != "gl_compatibility";
	for (int i = 0; i < count; i++) {
		const Drop &drop = drops[i];
		const BloodSettings &settings = **drop.settings;
		const Vector3 position = drop.previous.lerp(drop.position, fraction);
		float *to = w + i * 20;
		to[0] = 1.0f;
		to[3] = position.x;
		to[5] = 1.0f;
		to[7] = position.y;
		to[10] = 1.0f;
		to[11] = position.z;
		const Color color = linear ? settings.drop_color.srgb_to_linear() : settings.drop_color;
		to[12] = color.r;
		to[13] = color.g;
		to[14] = color.b;
		to[15] = settings.drop_roughness;
		// Never longer than the way it has come.
		const Vector3 stretch = drop.velocity * MIN(settings.streak, drop.age);
		to[16] = stretch.x;
		to[17] = stretch.y;
		to[18] = stretch.z;
		to[19] = drop.size;
		if (i == 0) {
			bounds = AABB(position, Vector3());
		} else {
			bounds.expand_to(position);
		}
		bounds.expand_to(position - stretch);
	}
	// MultiMesh::set_buffer() is not public.
	RS::get_singleton()->multimesh_set_buffer(multimesh->get_rid(), buffer);
	multimesh->set_visible_instance_count(count);
	drawer->set_custom_aabb(bounds.grow(0.2));
}

void BloodLayer3D::clear(ObjectID p_emitter) {
	uint32_t kept = 0;
	for (uint32_t i = 0; i < drops.size(); i++) {
		if (drops[i].settings->emitter != p_emitter) {
			drops[kept++] = drops[i];
		}
	}
	drops.resize(kept);
	kept = 0;
	for (uint32_t i = 0; i < stains.size(); i++) {
		if (stains[i].emitter != p_emitter) {
			stains[kept++] = stains[i];
		} else {
			_free_stain(stains[i]);
		}
	}
	stains.resize(kept);
	drops_dirty = true;
	_update_processing();
}

void BloodLayer3D::clear_all() {
	drops.clear();
	for (Stain &stain : stains) {
		_free_stain(stain);
	}
	stains.clear();
	drops_dirty = true;
	_update_processing();
}

int BloodLayer3D::get_drop_count(ObjectID p_emitter) const {
	int count = 0;
	for (const Drop &drop : drops) {
		count += drop.settings->emitter == p_emitter ? 1 : 0;
	}
	return count;
}

int BloodLayer3D::get_stain_count(ObjectID p_emitter) const {
	int count = 0;
	for (const Stain &stain : stains) {
		count += stain.emitter == p_emitter && stain.fading < 0.0f && ObjectDB::get_instance(stain.node) ? 1 : 0;
	}
	return count;
}

TypedArray<Dictionary> BloodLayer3D::get_stains(ObjectID p_emitter) const {
	TypedArray<Dictionary> result;
	for (const Stain &stain : stains) {
		Node3D *node = Object::cast_to<Node3D>(ObjectDB::get_instance(stain.node));
		if (stain.emitter != p_emitter || stain.fading >= 0.0f || !node) {
			continue;
		}
		Dictionary entry;
		entry["position"] = stain.carrier.is_valid() ? node->get_global_position() : stain.position;
		entry["normal"] = stain.carrier.is_valid() ? node->get_global_basis().get_column(1).normalized() : stain.normal;
		entry["size"] = stain.size;
		entry["texture"] = stain.texture;
		entry["node"] = node;
		result.push_back(entry);
	}
	return result;
}

void BloodLayer3D::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE: {
			add_to_group(SNAME("_blood_layers"));
			drops_dirty = true;
			_update_processing();
		} break;
		case NOTIFICATION_INTERNAL_PHYSICS_PROCESS: {
			_simulate(get_physics_process_delta_time());
			_update_processing();
		} break;
		case NOTIFICATION_INTERNAL_PROCESS: {
			_update_stains(get_process_delta_time());
			_draw_drops();
			_update_processing();
		} break;
	}
}

BloodLayer3D::BloodLayer3D() {
	set_as_top_level(true);
	_build_drawer();
}

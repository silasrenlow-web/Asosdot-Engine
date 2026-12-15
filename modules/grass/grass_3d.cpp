/**************************************************************************/
/*  grass_3d.cpp                                                          */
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

#include "grass_3d.h"

#include "grass_exclusion.h"
#include "grass_interactor_3d.h"
#include "grass_shader.h"

#include "core/config/engine.h"
#include "core/math/random_pcg.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/worker_thread_pool.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "scene/3d/camera_3d.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/main/viewport.h"
#include "scene/resources/3d/world_3d.h"
#include "scene/resources/shader.h"
#include "servers/rendering/rendering_server.h"

#ifdef TOOLS_ENABLED
#include "editor/scene/3d/node_3d_editor_plugin.h"
#endif

// Twelve floats of transform, four of colour, four of custom data.
static constexpr int CLUMP_FLOATS = 20;
// A thinned clump starts to shrink this far in rank before it is dropped, as
// in the shader.
static constexpr float THIN_FADE = 0.08f;

enum {
	VARIANT_ALBEDO = 1,
	VARIANT_NORMAL = 2,
	VARIANT_COUNT = 4,
};

static Ref<Shader> shared_shaders[VARIANT_COUNT];

static Ref<Shader> get_grass_shader(int p_variant) {
	if (shared_shaders[p_variant].is_null()) {
		String code = "shader_type spatial;\n";
		if (p_variant & VARIANT_ALBEDO) {
			code += "#define ALBEDO_TEXTURE\n";
		}
		if (p_variant & VARIANT_NORMAL) {
			code += "#define NORMAL_TEXTURE\n";
		}
		code += GRASS_3D_SHADER;
		shared_shaders[p_variant].instantiate();
		shared_shaders[p_variant]->set_code(code);
	}
	return shared_shaders[p_variant];
}

void Grass3D::free_shared() {
	for (Ref<Shader> &shader : shared_shaders) {
		shader.unref();
	}
}

/* -------------------------------------------------------------------------- */
/*                                   Helpers                                  */
/* -------------------------------------------------------------------------- */

static float lattice(int p_x, int p_y, int p_z, uint32_t p_seed) {
	uint32_t h = p_seed * 0x27d4eb2dU + uint32_t(p_x) * 0x8da6b343U + uint32_t(p_y) * 0xd8163841U + uint32_t(p_z) * 0xcb1ab31fU;
	h ^= h >> 15;
	h *= 0x2c1b3c6dU;
	h ^= h >> 12;
	h *= 0x297a2d39U;
	h ^= h >> 15;
	return float(h & 0xffffffU) / float(0xffffffU);
}

static float value_noise(const Vector3 &p_point, uint32_t p_seed) {
	const Vector3 floor = p_point.floor();
	const int x = int(floor.x);
	const int y = int(floor.y);
	const int z = int(floor.z);
	Vector3 f = p_point - floor;
	f = Vector3(f.x * f.x * (3.0f - 2.0f * f.x), f.y * f.y * (3.0f - 2.0f * f.y), f.z * f.z * (3.0f - 2.0f * f.z));
	float planes[2];
	for (int k = 0; k < 2; k++) {
		const float near_row = Math::lerp(lattice(x, y, z + k, p_seed), lattice(x + 1, y, z + k, p_seed), float(f.x));
		const float far_row = Math::lerp(lattice(x, y + 1, z + k, p_seed), lattice(x + 1, y + 1, z + k, p_seed), float(f.x));
		planes[k] = Math::lerp(near_row, far_row, float(f.y));
	}
	return Math::lerp(planes[0], planes[1], float(f.z));
}

static Ref<Image> readable_image(const Ref<Texture2D> &p_texture) {
	if (p_texture.is_null()) {
		return Ref<Image>();
	}
	Ref<Image> image = p_texture->get_image();
	if (image.is_null() || image->is_empty()) {
		return Ref<Image>();
	}
	if (image->is_compressed()) {
		image = image->duplicate();
		if (image->decompress() != OK) {
			return Ref<Image>();
		}
	}
	return image;
}

// Bilinear, at a repeating UV.
static Color sample_image(const Ref<Image> &p_image, const Vector2 &p_uv) {
	const int w = p_image->get_width();
	const int h = p_image->get_height();
	const float x = Math::fposmod(float(p_uv.x), 1.0f) * w - 0.5f;
	const float y = Math::fposmod(float(p_uv.y), 1.0f) * h - 0.5f;
	const int x0 = int(Math::floor(x));
	const int y0 = int(Math::floor(y));
	const float fx = x - x0;
	const float fy = y - y0;
	// The edge pixels are held, so one side of a map never bleeds into the other.
	const int ax = CLAMP(x0, 0, w - 1);
	const int ay = CLAMP(y0, 0, h - 1);
	const int bx = CLAMP(x0 + 1, 0, w - 1);
	const int by = CLAMP(y0 + 1, 0, h - 1);
	return p_image->get_pixel(ax, ay).lerp(p_image->get_pixel(bx, ay), fx).lerp(p_image->get_pixel(ax, by).lerp(p_image->get_pixel(bx, by), fx), fy);
}

/* -------------------------------------------------------------------------- */
/*                                    State                                   */
/* -------------------------------------------------------------------------- */

void Grass3D::_mark(int p_dirty) {
	dirty |= p_dirty;
}

void Grass3D::_resource_changed(int p_dirty) {
	images_stale = true;
	_mark(p_dirty);
}

void Grass3D::_set_resource(Ref<Resource> p_old, const Ref<Resource> &p_new, int p_dirty) {
	const Callable changed = callable_mp(this, &Grass3D::_resource_changed);
	// The same resource can sit in two slots, so connections are counted.
	if (p_old.is_valid() && p_old->is_connected(CoreStringName(changed), changed)) {
		p_old->disconnect(CoreStringName(changed), changed);
	}
	if (p_new.is_valid()) {
		p_new->connect(CoreStringName(changed), changed.bind(p_dirty), CONNECT_REFERENCE_COUNTED);
	}
	_mark(p_dirty);
}

void Grass3D::set_density_map(const Ref<Texture2D> &p_texture) {
	if (density_map == p_texture) {
		return;
	}
	_set_resource(density_map, p_texture, DIRTY_LAYOUT);
	density_map = p_texture;
	images_stale = true;
}

void Grass3D::set_color_map(const Ref<Texture2D> &p_texture) {
	if (color_map == p_texture) {
		return;
	}
	_set_resource(color_map, p_texture, DIRTY_LAYOUT | DIRTY_MATERIAL);
	color_map = p_texture;
	images_stale = true;
}

void Grass3D::set_blade_texture(const Ref<Texture2D> &p_texture) {
	if (blade_texture == p_texture) {
		return;
	}
	_set_resource(blade_texture, p_texture, DIRTY_MATERIAL);
	blade_texture = p_texture;
}

void Grass3D::set_normal_texture(const Ref<Texture2D> &p_texture) {
	if (normal_texture == p_texture) {
		return;
	}
	_set_resource(normal_texture, p_texture, DIRTY_MATERIAL);
	normal_texture = p_texture;
}

void Grass3D::set_blade_mesh(const Ref<Mesh> &p_mesh) {
	if (blade_mesh == p_mesh) {
		return;
	}
	_set_resource(blade_mesh, p_mesh, DIRTY_ALL);
	blade_mesh = p_mesh;
	notify_property_list_changed();
}

void Grass3D::set_material_override(const Ref<Material> &p_material) {
	if (material_override == p_material) {
		return;
	}
	material_override = p_material;
	_mark(DIRTY_MATERIAL);
}

MeshInstance3D *Grass3D::_get_mesh_instance() const {
	return Object::cast_to<MeshInstance3D>(get_parent());
}

// The parent's place in the world without its scale, which is applied to the
// mesh instead so that blades keep their size.
Transform3D Grass3D::_get_placement_transform() const {
	const MeshInstance3D *instance = _get_mesh_instance();
	if (!instance || !instance->is_inside_tree()) {
		return Transform3D();
	}
	const Transform3D global = instance->get_global_transform();
	Transform3D placement;
	placement.origin = global.origin;
	for (int i = 0; i < 3; i++) {
		placement.basis.set_column(i, global.basis.get_column(i).normalized());
	}
	return placement;
}

Camera3D *Grass3D::_get_camera() const {
#ifdef TOOLS_ENABLED
	if (Engine::get_singleton()->is_editor_hint() && Node3DEditor::get_singleton()) {
		Node3DEditorViewport *viewport = Node3DEditor::get_singleton()->get_editor_viewport(0);
		if (viewport) {
			return viewport->get_camera_3d();
		}
	}
#endif
	Viewport *viewport = get_viewport();
	return viewport ? viewport->get_camera_3d() : nullptr;
}

/* -------------------------------------------------------------------------- */
/*                                 Clump mesh                                 */
/* -------------------------------------------------------------------------- */

Ref<ArrayMesh> Grass3D::_build_clump_mesh(int p_lod) const {
	PackedVector3Array vertices;
	PackedVector3Array normals;
	PackedFloat32Array tangents;
	PackedVector2Array uvs;
	PackedFloat32Array roots;
	PackedFloat32Array sides;
	PackedInt32Array indices;

	// Each level of detail draws the same blades from the same numbers, with
	// fewer segments, and the furthest only a third of them but as much wider.
	RandomPCG rng(uint64_t(seed) * 977 + 13);
	const int segments = p_lod == 0 ? blade_segments : (p_lod == 1 ? MIN(blade_segments, 2) : 1);
	const int drawn = p_lod == 2 ? (blades_per_clump + 2) / 3 : blades_per_clump;
	const float widen = float(blades_per_clump) / drawn;
	const Vector3 up(0, 1, 0);

	for (int b = 0; b < blades_per_clump; b++) {
		const float r_radius = rng.randf();
		const float r_around = rng.randf();
		const float r_yaw = rng.randf();
		const float r_height = rng.randf();
		const float r_curve = rng.randf();
		const float r_lean = rng.randf();
		const float r_width = rng.randf();
		const float r_twist = rng.randf();
		const float r_id = rng.randf();
		if (b >= drawn) {
			continue;
		}

		const float around = r_around * Math::TAU;
		const Vector3 outward(Math::cos(around), 0.0, Math::sin(around));
		const Vector3 root = outward * (Math::sqrt(r_radius) * clump_radius);
		// Blades fall mostly out from the middle of the clump.
		const Vector3 random_dir(Math::cos(r_yaw * Math::TAU), 0.0, Math::sin(r_yaw * Math::TAU));
		const Vector3 dir = (outward * 0.7f + random_dir).normalized();
		const float height = blade_height * (0.55f + 0.45f * r_height);
		const float lean = blade_lean * (0.2f + 1.3f * r_lean);
		const float curve = blade_curve * (0.4f + 1.2f * r_curve);
		const Vector3 across = up.cross(dir).normalized().rotated(up, (r_twist - 0.5f) * 1.4f);
		const float width = blade_width * (0.75f + 0.5f * r_width) * widen;

		Vector3 point = root;
		int previous[2] = { -1, -1 };
		for (int s = 0; s <= segments; s++) {
			const float t = float(s) / segments;
			if (s > 0) {
				const float middle = (s - 0.5f) / segments;
				const float angle = MIN(lean + curve * middle * middle * 1.5f, 2.6f);
				point += (up * Math::cos(angle) + dir * Math::sin(angle)) * (height / segments);
			}
			const float angle = MIN(lean + curve * t * t * 1.5f, 2.6f);
			const Vector3 spine = up * Math::cos(angle) + dir * Math::sin(angle);
			const Vector3 normal = across.cross(spine).normalized();
			// Narrow at the sheath, then tapering to the tip.
			// The furthest blades are single triangles.
			const float taper = p_lod == 2 && blade_taper > 0.5f ? 1.0f : blade_taper;
			const float half = width * 0.5f * Math::lerp(0.75f, 1.0f, MIN(t * 4.0f, 1.0f)) * (1.0f - taper * Math::pow(t, 2.2f));
			const float handed = normal.cross(across).dot(spine) < 0.0f ? -1.0f : 1.0f;
			const int count = (s == segments && half < 0.00001f) ? 1 : 2;

			int current[2] = { -1, -1 };
			for (int v = 0; v < count; v++) {
				const float side = count == 1 ? 0.0f : (v == 0 ? -1.0f : 1.0f);
				const Vector3 offset = across * (half * side);
				current[v] = vertices.size();
				vertices.push_back(point + offset);
				// Normals splay to the edges, so the flat strip shades as a
				// folded blade.
				normals.push_back((normal + across * (side * 0.55f)).normalized());
				const Vector3 tangent = across;
				tangents.push_back(tangent.x);
				tangents.push_back(tangent.y);
				tangents.push_back(tangent.z);
				tangents.push_back(handed);
				uvs.push_back(Vector2(count == 1 ? 0.5f : float(v), 1.0f - t));
				roots.push_back(root.x);
				roots.push_back(root.y);
				roots.push_back(root.z);
				roots.push_back(r_id);
				sides.push_back(offset.x);
				sides.push_back(offset.y);
				sides.push_back(offset.z);
				sides.push_back(t);
			}
			if (s > 0) {
				indices.push_back(previous[0]);
				indices.push_back(current[0]);
				indices.push_back(previous[1]);
				if (count == 2) {
					indices.push_back(previous[1]);
					indices.push_back(current[0]);
					indices.push_back(current[1]);
				}
			}
			previous[0] = current[0];
			previous[1] = current[1];
		}
	}

	Array arrays;
	arrays.resize(Mesh::ARRAY_MAX);
	arrays[Mesh::ARRAY_VERTEX] = vertices;
	arrays[Mesh::ARRAY_NORMAL] = normals;
	arrays[Mesh::ARRAY_TANGENT] = tangents;
	arrays[Mesh::ARRAY_TEX_UV] = uvs;
	arrays[Mesh::ARRAY_CUSTOM0] = roots;
	arrays[Mesh::ARRAY_CUSTOM1] = sides;
	arrays[Mesh::ARRAY_INDEX] = indices;

	Ref<ArrayMesh> mesh;
	mesh.instantiate();
	const uint64_t format = (uint64_t(Mesh::ARRAY_CUSTOM_RGBA_FLOAT) << Mesh::ARRAY_FORMAT_CUSTOM0_SHIFT) | (uint64_t(Mesh::ARRAY_CUSTOM_RGBA_FLOAT) << Mesh::ARRAY_FORMAT_CUSTOM1_SHIFT);
	mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, arrays, TypedArray<Array>(), Dictionary(), format);
	return mesh;
}

void Grass3D::_rebuild_meshes() {
	for (int i = 0; i < LOD_COUNT; i++) {
		lod_meshes[i] = blade_mesh.is_valid() ? Ref<ArrayMesh>() : _build_clump_mesh(i);
	}
}

Ref<Mesh> Grass3D::_get_lod_mesh(int p_lod) const {
	if (blade_mesh.is_valid()) {
		return blade_mesh;
	}
	return lod_meshes[p_lod];
}

/* -------------------------------------------------------------------------- */
/*                                  Material                                  */
/* -------------------------------------------------------------------------- */

void Grass3D::_update_material() {
	if (material_override.is_valid()) {
		for (const uint32_t index : resident) {
			RS::get_singleton()->instance_geometry_set_material_override(chunks[index].instance, material_override->get_rid());
		}
		return;
	}

	// A blade mesh of the user's own brings the textures of its material along.
	Ref<Texture2D> albedo = blade_texture;
	Ref<Texture2D> normal = normal_texture;
	if (blade_mesh.is_valid() && blade_mesh->get_surface_count() > 0) {
		const Ref<BaseMaterial3D> own = blade_mesh->surface_get_material(0);
		if (own.is_valid()) {
			if (albedo.is_null()) {
				albedo = own->get_texture(BaseMaterial3D::TEXTURE_ALBEDO);
			}
			if (normal.is_null() && own->get_feature(BaseMaterial3D::FEATURE_NORMAL_MAPPING)) {
				normal = own->get_texture(BaseMaterial3D::TEXTURE_NORMAL);
			}
		}
	}

	const int variant = (albedo.is_valid() ? VARIANT_ALBEDO : 0) | (normal.is_valid() ? VARIANT_NORMAL : 0);
	if (material.is_null()) {
		material.instantiate();
	}
	if (variant != material_variant) {
		material->set_shader(get_grass_shader(variant));
		material_variant = variant;
	}

	material->set_shader_parameter(SNAME("color_base"), base_color);
	material->set_shader_parameter(SNAME("color_tip"), tip_color);
	material->set_shader_parameter(SNAME("color_dry"), dry_color);
	material->set_shader_parameter(SNAME("dry_amount"), dry_amount);
	material->set_shader_parameter(SNAME("color_variation"), color_variation);
	material->set_shader_parameter(SNAME("ground_tint"), color_map.is_valid() ? color_map_strength : 0.0f);
	material->set_shader_parameter(SNAME("roughness_value"), roughness);
	material->set_shader_parameter(SNAME("specular_value"), specular);
	material->set_shader_parameter(SNAME("translucency"), translucency);
	material->set_shader_parameter(SNAME("translucency_color"), translucency_color);
	material->set_shader_parameter(SNAME("ao_strength"), ambient_occlusion);
	material->set_shader_parameter(SNAME("ground_normal_blend"), ground_normal_blend);
	material->set_shader_parameter(SNAME("blade_data"), blade_mesh.is_null());
	material->set_shader_parameter(SNAME("mesh_height"), blade_mesh.is_valid() ? MAX(float(blade_mesh->get_aabb().get_end().y), 0.001f) : blade_height);
	material->set_shader_parameter(SNAME("view_distance"), view_distance);
	material->set_shader_parameter(SNAME("thinning_start"), MAX(MIN(thinning_start, view_distance - 0.5f), 0.01f));
	material->set_shader_parameter(SNAME("far_density"), far_density);
	const float heading = Math::deg_to_rad(wind_direction);
	material->set_shader_parameter(SNAME("wind_dir"), Vector2(Math::cos(heading), Math::sin(heading)));
	material->set_shader_parameter(SNAME("wind_strength"), wind_enabled ? wind_strength : 0.0f);
	material->set_shader_parameter(SNAME("wind_speed"), wind_speed);
	material->set_shader_parameter(SNAME("wind_gusts"), wind_gusts);
	material->set_shader_parameter(SNAME("gust_size"), gust_size);
	material->set_shader_parameter(SNAME("wind_flutter"), wind_flutter);
	if (albedo.is_valid()) {
		material->set_shader_parameter(SNAME("albedo_texture"), albedo);
		material->set_shader_parameter(SNAME("texture_tint"), texture_tint);
		material->set_shader_parameter(SNAME("alpha_threshold"), alpha_threshold);
	}
	if (normal.is_valid()) {
		material->set_shader_parameter(SNAME("normal_texture"), normal);
	}
	if (!interaction_enabled) {
		_hide_field();
		field.clear();
	}

	for (const uint32_t index : resident) {
		RS::get_singleton()->instance_geometry_set_material_override(chunks[index].instance, material->get_rid());
	}
}

/* -------------------------------------------------------------------------- */
/*                               Excluded meshes                              */
/* -------------------------------------------------------------------------- */

void Grass3D::set_exclude_meshes(const TypedArray<NodePath> &p_paths) {
	exclude_meshes = p_paths.duplicate();
	_mark(DIRTY_LAYOUT);
}

static void gather_meshes(Node *p_node, const Node *p_ground, HashSet<MeshInstance3D *> &r_seen, LocalVector<MeshInstance3D *> &r_meshes) {
	MeshInstance3D *mesh_instance = Object::cast_to<MeshInstance3D>(p_node);
	// The ground the grass grows on is never excluded.
	if (mesh_instance && mesh_instance != p_ground && mesh_instance->get_mesh().is_valid() && !r_seen.has(mesh_instance)) {
		r_seen.insert(mesh_instance);
		r_meshes.push_back(mesh_instance);
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		gather_meshes(p_node->get_child(i), p_ground, r_seen, r_meshes);
	}
}

// The meshes named by Exclude Meshes: each node and every mesh under it.
void Grass3D::_collect_excluded(LocalVector<MeshInstance3D *> &r_meshes) const {
	r_meshes.clear();
	if (!is_inside_tree()) {
		return;
	}
	HashSet<MeshInstance3D *> seen;
	const Node *ground = _get_mesh_instance();
	for (int i = 0; i < exclude_meshes.size(); i++) {
		Node *node = get_node_or_null(exclude_meshes[i]);
		if (node) {
			gather_meshes(node, ground, seen, r_meshes);
		}
	}
}

// Changes when an excluded mesh is added, removed, reshaped or moved against
// the ground.
uint32_t Grass3D::_get_exclude_signature() const {
	LocalVector<MeshInstance3D *> meshes;
	_collect_excluded(meshes);
	const Transform3D to_grass = _get_placement_transform().affine_inverse();
	uint32_t signature = hash_murmur3_one_32(meshes.size());
	for (const MeshInstance3D *mesh_instance : meshes) {
		const Transform3D relative = to_grass * mesh_instance->get_global_transform();
		const AABB bounds = mesh_instance->get_mesh()->get_aabb();
		signature = hash_murmur3_one_64(uint64_t(mesh_instance->get_mesh()->get_instance_id()), signature);
		const Vector3 values[7] = { relative.origin, relative.basis.rows[0], relative.basis.rows[1], relative.basis.rows[2], bounds.position, bounds.size, Vector3() };
		for (const Vector3 &value : values) {
			// To the centimetre, so that rounding noise is not a change.
			for (int axis = 0; axis < 3; axis++) {
				signature = hash_murmur3_one_32(uint32_t(int32_t(Math::round(value[axis] * 100.0f))), signature);
			}
		}
	}
	return hash_fmix32(signature);
}

void Grass3D::_update_excluded(float p_delta) {
	if (exclude_meshes.is_empty()) {
		return;
	}
	exclude_timer += p_delta;
	if (exclude_timer < 0.25f) {
		return;
	}
	exclude_timer = 0.0f;
	const uint32_t signature = _get_exclude_signature();
	// Only once it has held still, so dragging a mesh about (or one that never
	// stops moving in the game) does not regrow the field every frame.
	if (signature != exclude_signature && signature == exclude_seen) {
		_mark(DIRTY_LAYOUT);
	}
	exclude_seen = signature;
}

/* -------------------------------------------------------------------------- */
/*                                   Growing                                  */
/* -------------------------------------------------------------------------- */

void Grass3D::_free_chunks() {
	_unload_all();
	chunks.clear();
	triangles.clear();
	grass_bounds = AABB();
	clumps_capped = false;
}

void Grass3D::_load_chunk(Chunk &r_chunk) {
	RenderingServer *rs = RS::get_singleton();
	const Ref<Mesh> mesh = _get_lod_mesh(0);
	if (mesh.is_null()) {
		return;
	}
	r_chunk.multimesh = rs->multimesh_create();
	rs->multimesh_set_mesh(r_chunk.multimesh, mesh->get_rid());
	rs->multimesh_allocate_data(r_chunk.multimesh, r_chunk.count, RSE::MULTIMESH_TRANSFORM_3D, true, true);
	rs->multimesh_set_custom_aabb(r_chunk.multimesh, AABB(r_chunk.bounds.position - r_chunk.origin, r_chunk.bounds.size));
	rs->multimesh_set_buffer(r_chunk.multimesh, r_chunk.buffer);

	r_chunk.instance = rs->instance_create2(r_chunk.multimesh, get_world_3d()->get_scenario());
	rs->instance_set_transform(r_chunk.instance, _get_placement_transform() * Transform3D(Basis(), r_chunk.origin));
	rs->instance_set_layer_mask(r_chunk.instance, render_layers);
	rs->instance_attach_object_instance_id(r_chunk.instance, get_instance_id());
	const Ref<Material> drawn = material_override.is_valid() ? material_override : Ref<Material>(material);
	if (drawn.is_valid()) {
		rs->instance_geometry_set_material_override(r_chunk.instance, drawn->get_rid());
	}
	r_chunk.visible = -1;
	r_chunk.lod = -1;
	r_chunk.shadows = -1;
}

void Grass3D::_unload_chunk(Chunk &r_chunk) {
	if (r_chunk.instance.is_valid()) {
		RS::get_singleton()->free_rid(r_chunk.instance);
		RS::get_singleton()->free_rid(r_chunk.multimesh);
		r_chunk.instance = RID();
		r_chunk.multimesh = RID();
	}
}

void Grass3D::_unload_all() {
	for (const uint32_t index : resident) {
		_unload_chunk(chunks[index]);
	}
	resident.clear();
}

void Grass3D::_generate() {
	_free_chunks();

	MeshInstance3D *mesh_instance = _get_mesh_instance();
	if (!mesh_instance || !is_inside_world()) {
		return;
	}
	const Ref<Mesh> mesh = mesh_instance->get_mesh();
	if (mesh.is_null() || density <= 0.0f || max_clumps <= 0) {
		return;
	}

	const Basis global_basis = mesh_instance->get_global_transform().basis;
	const Vector3 scale(global_basis.get_column(0).length(), global_basis.get_column(1).length(), global_basis.get_column(2).length());
	if (scale.x < CMP_EPSILON || scale.y < CMP_EPSILON || scale.z < CMP_EPSILON) {
		return;
	}
	const float min_up = Math::cos(Math::deg_to_rad(max_slope)) - 0.001f;

	double total_area = 0.0;
	for (int s = 0; s < mesh->get_surface_count(); s++) {
		if ((surface >= 0 && s != surface) || mesh->surface_get_primitive_type(s) != Mesh::PRIMITIVE_TRIANGLES) {
			continue;
		}
		const Array arrays = mesh->surface_get_arrays(s);
		if (arrays.size() != Mesh::ARRAY_MAX) {
			continue;
		}
		const PackedVector3Array vertices = arrays[Mesh::ARRAY_VERTEX];
		const PackedVector3Array normals = arrays[Mesh::ARRAY_NORMAL];
		const PackedVector2Array uvs = arrays[Mesh::ARRAY_TEX_UV];
		const PackedInt32Array indices = arrays[Mesh::ARRAY_INDEX];
		const int count = (indices.is_empty() ? vertices.size() : indices.size()) / 3;
		for (int i = 0; i < count; i++) {
			Triangle triangle;
			int corner[3];
			bool valid = true;
			for (int c = 0; c < 3; c++) {
				corner[c] = indices.is_empty() ? i * 3 + c : indices[i * 3 + c];
				valid = valid && corner[c] >= 0 && corner[c] < vertices.size();
			}
			if (!valid) {
				continue;
			}
			for (int c = 0; c < 3; c++) {
				triangle.point[c] = vertices[corner[c]] * scale;
				triangle.uv[c] = corner[c] < uvs.size() ? uvs[corner[c]] : Vector2();
			}
			const Vector3 cross = (triangle.point[0] - triangle.point[2]).cross(triangle.point[0] - triangle.point[1]);
			const float area = cross.length() * 0.5f;
			if (area < 0.000001f) {
				continue;
			}
			Vector3 face = cross.normalized();
			const bool smooth = corner[0] < normals.size() && corner[1] < normals.size() && corner[2] < normals.size();
			for (int c = 0; c < 3; c++) {
				triangle.normal[c] = smooth ? (normals[corner[c]] / scale).normalized() : face;
			}
			// The mesh's own normals settle which side is up.
			if (smooth && face.dot(triangle.normal[0] + triangle.normal[1] + triangle.normal[2]) < 0.0f) {
				face = -face;
			}
			if (face.y < min_up) {
				continue;
			}
			total_area += area;
			const Vector3 size = face.abs();
			triangle.axis = size.y >= size.x && size.y >= size.z ? 1 : (size.x >= size.z ? 0 : 2);
			triangle.facing = MAX(float(size[triangle.axis]), 0.57f);
			triangles.push_back(triangle);
		}
	}

	if (triangles.is_empty()) {
		return;
	}

	per_area = density;
	if (total_area * per_area > double(max_clumps)) {
		per_area = double(max_clumps) / total_area;
		clumps_capped = true;
	}

	exclusion.setup(Rect2(), 0.0f);
	if (!exclude_meshes.is_empty()) {
		Rect2 ground(triangles[0].point[0].x, triangles[0].point[0].z, 0, 0);
		for (const Triangle &triangle : triangles) {
			for (int k = 0; k < 3; k++) {
				ground.expand_to(Vector2(triangle.point[k].x, triangle.point[k].z));
			}
		}
		exclusion.setup(ground.grow(0.01), exclude_margin);
		LocalVector<MeshInstance3D *> meshes;
		_collect_excluded(meshes);
		const Transform3D to_grass = _get_placement_transform().affine_inverse();
		for (const MeshInstance3D *excluded : meshes) {
			const Transform3D transform = to_grass * excluded->get_global_transform();
			for (const Face3 &face : excluded->get_mesh()->get_faces()) {
				exclusion.add_triangle(transform.xform(face.vertex[0]), transform.xform(face.vertex[1]), transform.xform(face.vertex[2]));
			}
		}
		exclude_signature = _get_exclude_signature();
		exclude_seen = exclude_signature;
	}

	if (images_stale) {
		density_image = readable_image(density_map);
		color_image = readable_image(color_map);
		images_stale = false;
	}

	// Which chunks each face reaches into. The clumps themselves wait until the
	// camera is near.
	HashMap<Vector3i, uint32_t> cells;
	for (uint32_t t = 0; t < triangles.size(); t++) {
		const Triangle &triangle = triangles[t];
		AABB around(triangle.point[0], Vector3());
		around.expand_to(triangle.point[1]);
		around.expand_to(triangle.point[2]);
		const Vector3 plane = (triangle.point[1] - triangle.point[0]).cross(triangle.point[2] - triangle.point[0]).normalized();
		const int u = triangle.axis == 0 ? 2 : 0;
		const int v = triangle.axis == 1 ? 2 : 1;
		const Vector2 flat[3] = { Vector2(triangle.point[0][u], triangle.point[0][v]), Vector2(triangle.point[1][u], triangle.point[1][v]), Vector2(triangle.point[2][u], triangle.point[2][v]) };
		const float winding = (flat[1] - flat[0]).cross(flat[2] - flat[0]) < 0.0f ? -1.0f : 1.0f;
		const Vector3i from = _cell_of(around.position);
		const Vector3i to = _cell_of(around.get_end());
		for (int z = from.z; z <= to.z; z++) {
			for (int y = from.y; y <= to.y; y++) {
				for (int x = from.x; x <= to.x; x++) {
					const Vector3i key(x, y, z);
					const AABB box = _cell_box(key);
					// Passed over if the face's plane misses the chunk, or all of
					// the chunk is beyond one of its edges.
					const Vector3 half = box.size * 0.5f;
					if (Math::abs(plane.dot(box.position + half - triangle.point[0])) > half.dot(plane.abs()) + 0.001f) {
						continue;
					}
					bool outside = false;
					for (int e = 0; e < 3 && !outside; e++) {
						const Vector2 along = (flat[(e + 1) % 3] - flat[e]) * winding;
						const Vector2 inward(-along.y, along.x);
						const Vector2 corner(inward.x > 0.0f ? box.position[u] + box.size[u] : box.position[u], inward.y > 0.0f ? box.position[v] + box.size[v] : box.position[v]);
						outside = inward.dot(corner - flat[e]) < 0.0f;
					}
					if (outside) {
						continue;
					}

					const Vector3 low = around.position.max(box.position);
					const Vector3 high = around.get_end().min(box.get_end()).max(low);
					const AABB part(low, high - low);
					const uint32_t *found = cells.getptr(key);
					if (found) {
						Chunk &chunk = chunks[*found];
						chunk.bounds.merge_with(part);
						chunk.triangles.push_back(t);
					} else {
						cells.insert(key, chunks.size());
						chunks.push_back(Chunk());
						Chunk &chunk = chunks[chunks.size() - 1];
						chunk.cell = key;
						chunk.origin = box.get_center();
						chunk.bounds = part;
						chunk.triangles.push_back(t);
					}
				}
			}
		}
	}

	// How far the blades reach from their root, for culling.
	float reach = blade_height * (1.0f + height_variation) * 1.25f + clump_radius * (1.0f + width_variation) + blade_width;
	if (blade_mesh.is_valid()) {
		const AABB bounds = blade_mesh->get_aabb();
		const float far_corner = MAX(bounds.position.length(), bounds.get_end().length());
		reach = far_corner * (1.0f + MAX(height_variation, width_variation));
	}
	reach += Math::abs(ground_offset);
	for (uint32_t i = 0; i < chunks.size(); i++) {
		chunks[i].bounds.grow_by(reach);
		grass_bounds = i == 0 ? chunks[i].bounds : grass_bounds.merge(chunks[i].bounds);
	}
}

// Chunks are squares on the ground and four times as tall, so that gently
// uneven ground stays in one layer of them.
Vector3i Grass3D::_cell_of(const Vector3 &p_point) const {
	return Vector3i(int(Math::floor(p_point.x / chunk_size)), int(Math::floor(p_point.y / (chunk_size * 4.0f) + 0.5f)), int(Math::floor(p_point.z / chunk_size)));
}

AABB Grass3D::_cell_box(const Vector3i &p_cell) const {
	const Vector3 size(chunk_size, chunk_size * 4.0f, chunk_size);
	return AABB((Vector3(p_cell) - Vector3(0.0, 0.5, 0.0)) * size, size);
}

// Lays one clump in each square of a grid across the ground, jittered within
// it: even, with no holes or knots. The grid belongs to the space, not to the
// faces, so it runs on unbroken from one face to the next, and a square's clump
// is the same whenever and in whatever order its chunk is grown. Called from
// several threads at once, each with its own chunk.
void Grass3D::_grow_chunk(Chunk &r_chunk) const {
	struct Clump {
		Basis basis;
		Vector3 position;
		Vector3 ground;
		Color tint;
	};
	LocalVector<Clump> clumps;

	const Vector3 up(0, 1, 0);
	const uint32_t noise_seed = uint32_t(seed) * 2654435761U;
	const float spacing = 1.0f / Math::sqrt(float(per_area));
	const AABB box = _cell_box(r_chunk.cell);

	for (const uint32_t t : r_chunk.triangles) {
		const Triangle &triangle = triangles[t];
		const int u = triangle.axis == 0 ? 2 : 0;
		const int v = triangle.axis == 1 ? 2 : 1;
		const Vector2 flat[3] = { Vector2(triangle.point[0][u], triangle.point[0][v]), Vector2(triangle.point[1][u], triangle.point[1][v]), Vector2(triangle.point[2][u], triangle.point[2][v]) };
		const Vector2 first = flat[1] - flat[0];
		const Vector2 second = flat[2] - flat[0];
		const float area = first.cross(second);
		if (Math::abs(area) < 0.000001f) {
			continue;
		}
		// The part of the grid over both this face and this chunk.
		const float u_from = MAX(MIN(flat[0].x, MIN(flat[1].x, flat[2].x)), float(box.position[u]));
		const float u_to = MIN(MAX(flat[0].x, MAX(flat[1].x, flat[2].x)), float(box.position[u] + box.size[u]));
		const float v_from = MAX(MIN(flat[0].y, MIN(flat[1].y, flat[2].y)), float(box.position[v]));
		const float v_to = MIN(MAX(flat[0].y, MAX(flat[1].y, flat[2].y)), float(box.position[v] + box.size[v]));
		if (u_from > u_to || v_from > v_to) {
			continue;
		}
		// A tilted face has more ground under each square, so some squares over
		// it take a second clump.
		const float spare = 1.0f / triangle.facing - 1.0f;

		for (int gv = int(Math::floor(v_from / spacing)); gv <= int(Math::floor(v_to / spacing)); gv++) {
			for (int gu = int(Math::floor(u_from / spacing)); gu <= int(Math::floor(u_to / spacing)); gu++) {
				uint32_t hash = hash_murmur3_one_32(uint32_t(seed), uint32_t(triangle.axis));
				hash = hash_murmur3_one_32(uint32_t(gu), hash);
				hash = hash_fmix32(hash_murmur3_one_32(uint32_t(gv), hash));
				RandomPCG rng((uint64_t(hash) << 32) | hash);
				const int points = rng.randf() < spare ? 2 : 1;
				for (int i = 0; i < points; i++) {
					// All numbers are drawn whether or not the clump grows, so
					// painting the density map never reshuffles the rest.
					const float spot_u = (gu + 0.05f + 0.9f * rng.randf()) * spacing;
					const float spot_v = (gv + 0.05f + 0.9f * rng.randf()) * spacing;
					const float r_grow = rng.randf();
					const float r_yaw = rng.randf();
					const float r_height = rng.randf();
					const float r_width = rng.randf();
					const float r_dry = rng.randf();

					const Vector2 spot = Vector2(spot_u, spot_v) - flat[0];
					const float b = spot.cross(second) / area;
					const float w = first.cross(spot) / area;
					if (b < 0.0f || w < 0.0f || b + w > 1.0f) {
						continue;
					}
					const float a = 1.0f - b - w;
					const Vector3 point = triangle.point[0] * a + triangle.point[1] * b + triangle.point[2] * w;
					if (_cell_of(point) != r_chunk.cell) {
						continue;
					}
					const Vector2 uv = triangle.uv[0] * a + triangle.uv[1] * b + triangle.uv[2] * w;

					float grown = 1.0f;
					if (density_image.is_valid()) {
						grown = sample_image(density_image, uv).r;
						if (r_grow >= grown) {
							continue;
						}
					}
					if (!exclusion.is_empty() && exclusion.covers(point, 0.1f, exclude_height)) {
						continue;
					}

					const Vector3 normal = (triangle.normal[0] * a + triangle.normal[1] * b + triangle.normal[2] * w).normalized();
					const float noise = value_noise(point / patch_size, noise_seed) * 0.68f + value_noise(point / (patch_size * 0.37f), noise_seed + 1) * 0.32f;
					const float patch = Math::smoothstep(0.3f, 0.72f, noise);

					const float height_scale = (1.0f + (r_height * 2.0f - 1.0f) * height_variation) * (1.0f - patch_variation * patch) * (0.6f + 0.4f * grown);
					const float width_scale = 1.0f + (r_width * 2.0f - 1.0f) * width_variation * 0.5f;

					Vector3 axis = up.lerp(normal, align_to_ground);
					axis = axis.length_squared() > 0.0001f ? axis.normalized() : normal;
					const Basis basis = Basis(Quaternion(up, axis)) * Basis(up, r_yaw * Math::TAU) * Basis::from_scale(Vector3(width_scale, height_scale, width_scale));

					Clump clump;
					clump.basis = basis;
					clump.position = point + normal * ground_offset;
					clump.ground = basis.inverse().xform(normal);
					Color tint(1, 1, 1);
					if (color_image.is_valid()) {
						tint = sample_image(color_image, uv).srgb_to_linear();
					}
					tint.a = CLAMP(patch + (r_dry - 0.5f) * 0.35f, 0.0f, 1.0f);
					clump.tint = tint;
					clumps.push_back(clump);
				}
			}
		}
	}

	// Shuffled, so that drawing only the first of them thins evenly.
	RandomPCG rng(uint64_t(HashMapHasherDefault::hash(r_chunk.cell)) ^ (uint64_t(uint32_t(seed)) << 32));
	for (int i = int(clumps.size()) - 1; i > 0; i--) {
		SWAP(clumps[i], clumps[rng.rand(i + 1)]);
	}

	r_chunk.count = clumps.size();
	r_chunk.buffer.resize(r_chunk.count * CLUMP_FLOATS);
	float *write = r_chunk.buffer.ptrw();
	for (int i = 0; i < r_chunk.count; i++, write += CLUMP_FLOATS) {
		const Clump &clump = clumps[i];
		const Vector3 offset = clump.position - r_chunk.origin;
		for (int row = 0; row < 3; row++) {
			write[row * 4 + 0] = clump.basis.rows[row][0];
			write[row * 4 + 1] = clump.basis.rows[row][1];
			write[row * 4 + 2] = clump.basis.rows[row][2];
			write[row * 4 + 3] = offset[row];
		}
		write[12] = clump.tint.r;
		write[13] = clump.tint.g;
		write[14] = clump.tint.b;
		write[15] = clump.tint.a;
		write[16] = clump.ground.x;
		write[17] = clump.ground.y;
		write[18] = clump.ground.z;
		write[19] = (i + 0.5f) / r_chunk.count;
	}
	r_chunk.grown = true;
}

void Grass3D::_grow_task(uint32_t p_index, const uint32_t *p_which) {
	_grow_chunk(chunks[p_which[p_index]]);
}

// Grows chunks, on every core at once when there are several.
void Grass3D::_grow(const LocalVector<uint32_t> &p_which) {
	if (p_which.size() == 1) {
		_grow_chunk(chunks[p_which[0]]);
	} else if (p_which.size() > 1) {
		WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
		const WorkerThreadPool::GroupID group = pool->add_template_group_task(this, &Grass3D::_grow_task, p_which.ptr(), p_which.size(), -1, true, "Grass3D");
		pool->wait_for_group_task_completion(group);
	}
}

int Grass3D::get_clump_count() {
	LocalVector<uint32_t> waiting;
	for (uint32_t i = 0; i < chunks.size(); i++) {
		if (!chunks[i].grown) {
			waiting.push_back(i);
		}
	}
	_grow(waiting);
	int total = 0;
	for (const Chunk &chunk : chunks) {
		total += chunk.count;
	}
	return total;
}

void Grass3D::_update_chunk_transforms() {
	const Transform3D placement = _get_placement_transform();
	for (const uint32_t index : resident) {
		RS::get_singleton()->instance_set_transform(chunks[index].instance, placement * Transform3D(Basis(), chunks[index].origin));
	}
}

// Which chunks the renderer holds, and their level of detail, thinning and
// shadows.
void Grass3D::_update_chunk_visibility(bool p_all_at_once) {
	if (chunks.is_empty() || !is_inside_world()) {
		return;
	}
	if (!is_visible_in_tree()) {
		_unload_all();
		return;
	}
	RenderingServer *rs = RS::get_singleton();
	const Camera3D *camera = _get_camera();
	const bool has_camera = camera && camera->is_inside_tree();
	const Vector3 eye = has_camera ? _get_placement_transform().affine_inverse().xform(camera->get_global_position()) : Vector3();
	const auto distance_to = [&](const Chunk &p_chunk) {
		return has_camera ? float(eye.distance_to(eye.clamp(p_chunk.bounds.position, p_chunk.bounds.get_end()))) : 0.0f;
	};

	// Let go of what has been left behind, with a chunk's width of slack so a
	// chunk on the edge is not made and dropped over and over.
	for (uint32_t i = 0; i < resident.size();) {
		Chunk &chunk = chunks[resident[i]];
		if (distance_to(chunk) > view_distance + chunk_size) {
			_unload_chunk(chunk);
			resident.remove_at_unordered(i);
		} else {
			i++;
		}
	}

	// Take up what has come into range, nearest first. Those close by at once;
	// the rest, which are thin and far, a share each frame so that neither moving
	// fast nor changing a setting hitches.
	struct Wanted {
		float distance = 0.0f;
		uint32_t index = 0;
		bool operator<(const Wanted &p_other) const { return distance < p_other.distance; }
	};
	LocalVector<Wanted> wanted;
	for (uint32_t i = 0; i < chunks.size(); i++) {
		const Chunk &chunk = chunks[i];
		if (chunk.instance.is_valid() || (chunk.grown && chunk.count == 0)) {
			continue;
		}
		const float distance = distance_to(chunk);
		if (distance < view_distance) {
			wanted.push_back({ distance, i });
		}
	}
	if (!wanted.is_empty()) {
		wanted.sort();
		const float near_enough = MIN(view_distance * 0.4f, 12.0f);
		const int usual = int(chunk_size * chunk_size * per_area);
		int budget = 20000;
		uint32_t taken = 0;
		LocalVector<uint32_t> waiting;
		while (taken < wanted.size() && (p_all_at_once || budget > 0 || wanted[taken].distance <= near_enough)) {
			const Chunk &chunk = chunks[wanted[taken].index];
			budget -= chunk.grown ? chunk.count : usual;
			if (!chunk.grown) {
				waiting.push_back(wanted[taken].index);
			}
			taken++;
		}
		_grow(waiting);
		for (uint32_t i = 0; i < taken; i++) {
			Chunk &chunk = chunks[wanted[i].index];
			if (chunk.count > 0) {
				_load_chunk(chunk);
				if (chunk.instance.is_valid()) {
					resident.push_back(wanted[i].index);
				}
			}
		}
	}

	for (const uint32_t index : resident) {
		Chunk &chunk = chunks[index];
		const float distance = distance_to(chunk);

		const float start = MAX(MIN(thinning_start, view_distance - 0.5f), 0.01f);
		const float keep = MAX(far_density, Math::pow(start / MAX(distance, start), 1.5f));
		const int count = distance < view_distance ? MIN(chunk.count, int(Math::ceil((keep + THIN_FADE) * chunk.count))) : 0;
		if (count != chunk.visible) {
			chunk.visible = count;
			rs->multimesh_set_visible_instances(chunk.multimesh, count);
		}

		int lod = 0;
		if (lod_distance > 0.0f) {
			// A little slack, so a chunk on a boundary does not flicker.
			const float near_limit = lod_distance * (chunk.lod == 0 ? 1.1f : 1.0f);
			const float far_limit = lod_distance * 2.5f * (chunk.lod >= 0 && chunk.lod < 2 ? 1.1f : 1.0f);
			lod = distance < near_limit ? 0 : (distance < far_limit ? 1 : 2);
		}
		if (lod != chunk.lod) {
			chunk.lod = lod;
			const Ref<Mesh> mesh = _get_lod_mesh(lod);
			if (mesh.is_valid()) {
				rs->multimesh_set_mesh(chunk.multimesh, mesh->get_rid());
			}
		}

		const int shadows = cast_shadows && distance < shadow_distance ? 1 : 0;
		if (shadows != chunk.shadows) {
			chunk.shadows = shadows;
			rs->instance_geometry_set_cast_shadows_setting(chunk.instance, shadows == 1 ? RSE::SHADOW_CASTING_SETTING_ON : RSE::SHADOW_CASTING_SETTING_OFF);
		}
	}
}

// Notices a parent that has a different mesh or size than the grass was grown on.
void Grass3D::_update_parent() {
	const MeshInstance3D *mesh_instance = _get_mesh_instance();
	Ref<Mesh> mesh;
	Vector3 scale(1, 1, 1);
	if (mesh_instance) {
		mesh = mesh_instance->get_mesh();
		const Basis basis = mesh_instance->get_global_transform().basis;
		scale = Vector3(basis.get_column(0).length(), basis.get_column(1).length(), basis.get_column(2).length());
	}

	const ObjectID id = mesh.is_valid() ? mesh->get_instance_id() : ObjectID();
	if (id != source_mesh_id) {
		const Callable changed = callable_mp(this, &Grass3D::_resource_changed);
		Mesh *old = ObjectDB::get_instance<Mesh>(source_mesh_id);
		if (old && old->is_connected(CoreStringName(changed), changed)) {
			old->disconnect(CoreStringName(changed), changed);
		}
		if (mesh.is_valid()) {
			mesh->connect(CoreStringName(changed), changed.bind(DIRTY_LAYOUT), CONNECT_REFERENCE_COUNTED);
		}
		source_mesh_id = id;
		_mark(DIRTY_LAYOUT);
	}
	if (!scale.is_equal_approx(source_scale)) {
		source_scale = scale;
		_mark(DIRTY_LAYOUT);
	}
}

void Grass3D::regenerate() {
	_mark(DIRTY_ALL);
	_apply_changes(true);
}

// Remakes whatever has been marked as changed.
void Grass3D::_apply_changes(bool p_all_at_once) {
	if (!is_inside_world()) {
		return;
	}
	_update_parent();
	const int what = dirty;
	dirty = 0;

	// The old meshes are kept until no chunk draws them.
	Ref<ArrayMesh> old_meshes[LOD_COUNT];
	if (what & DIRTY_MESH) {
		for (int i = 0; i < LOD_COUNT; i++) {
			old_meshes[i] = lod_meshes[i];
		}
		_rebuild_meshes();
	}
	if (what & DIRTY_LAYOUT) {
		_generate();
	} else if (what & DIRTY_MESH) {
		for (const uint32_t index : resident) {
			RS::get_singleton()->multimesh_set_mesh(chunks[index].multimesh, _get_lod_mesh(0)->get_rid());
			chunks[index].lod = -1;
		}
	}
	if (what & (DIRTY_MATERIAL | DIRTY_LAYOUT)) {
		_update_material();
	}
	if (what & DIRTY_LAYOUT) {
		update_configuration_warnings();
	}
	_update_chunk_visibility(p_all_at_once);
}

/* -------------------------------------------------------------------------- */
/*                                 Interaction                                */
/* -------------------------------------------------------------------------- */

void Grass3D::_hide_field() {
	if (field_shown && material.is_valid()) {
		sent_field_rect = Vector4();
		material->set_shader_parameter(SNAME("field_rect"), sent_field_rect);
	}
	field_shown = false;
}

void Grass3D::_update_interaction(float p_delta) {
	if (!interaction_enabled || chunks.is_empty() || material.is_null() || !is_visible_in_tree()) {
		_hide_field();
		return;
	}

	// Only what is over this grass matters.
	const AABB bounds = _get_placement_transform().xform(grass_bounds).grow(1.5);

	LocalVector<const GrassInteractor3D *> pushers;
	const Ref<World3D> world = get_world_3d();
	for (const GrassInteractor3D *interactor : GrassInteractor3D::get_interactors()) {
		if (interactor->is_enabled() && interactor->is_inside_tree() && interactor->is_visible_in_tree() && interactor->get_world_3d() == world && bounds.grow(interactor->get_radius()).has_point(interactor->get_global_position())) {
			pushers.push_back(interactor);
		}
	}

	const Camera3D *camera = _get_camera();
	const bool camera_pushes = camera_push_radius > 0.0f && camera && !Engine::get_singleton()->is_editor_hint() && bounds.grow(camera_push_radius).has_point(camera->get_global_position());

	if (pushers.is_empty() && !camera_pushes && !field.is_active()) {
		_hide_field();
		return;
	}

	field.configure(interaction_area, interaction_cell_size);
	const Vector3 center = camera ? camera->get_global_position() : (pushers.is_empty() ? bounds.get_center() : pushers[0]->get_global_position());
	field.recenter(Vector2(center.x, center.z));

	for (const GrassInteractor3D *interactor : pushers) {
		const Vector3 position = interactor->get_global_position();
		field.push(Vector2(position.x, position.z), position.y, interactor->get_radius(), interactor->get_strength(), interactor->get_trample() * trample_amount, p_delta);
	}
	if (camera_pushes) {
		// The feet, taken to be a person's height below the eyes.
		const Vector3 position = camera->get_global_position() - Vector3(0, 1.5, 0);
		field.push(Vector2(position.x, position.z), position.y, camera_push_radius, 1.0f, 0.5f * trample_amount, p_delta);
	}

	GrassBendField::Settings settings;
	settings.stiffness = spring_stiffness;
	settings.damping = spring_damping;
	settings.spread = wave_spread;
	settings.recovery_time = recovery_time;
	field.step(p_delta, settings);

	const int size = field.get_size();
	if (field_image.is_null() || field_image->get_width() != size) {
		field_image = Image::create_empty(size, size, false, Image::FORMAT_RGBAH);
		field_texture.unref();
	}
	field.write_image(field_image);
	if (field_texture.is_null()) {
		field_texture = ImageTexture::create_from_image(field_image);
		// Only when it is a new texture: giving a material a texture, even the
		// same one, makes the renderer refresh everything drawn with it.
		material->set_shader_parameter(SNAME("bend_field"), field_texture);
	} else {
		field_texture->update(field_image);
	}

	const Vector2 origin = field.get_origin();
	const Vector4 rect(origin.x, origin.y, field.get_area(), 1.0);
	if (!field_shown || rect != sent_field_rect) {
		sent_field_rect = rect;
		material->set_shader_parameter(SNAME("field_rect"), rect);
	}
	const float reach = MAX(blade_height + 0.8f, 1.2f);
	if (reach != sent_field_reach) {
		sent_field_reach = reach;
		material->set_shader_parameter(SNAME("field_reach"), reach);
	}
	field_shown = true;
}

void Grass3D::add_impulse(const Vector3 &p_position, float p_radius, float p_strength) {
	if (!interaction_enabled || !is_inside_tree()) {
		return;
	}
	field.configure(interaction_area, interaction_cell_size);
	const Camera3D *camera = _get_camera();
	const Vector3 center = camera ? camera->get_global_position() : p_position;
	field.recenter(Vector2(center.x, center.z));
	field.impulse(Vector2(p_position.x, p_position.z), p_position.y, p_radius, p_strength);
}

Vector3 Grass3D::get_bend_at(const Vector3 &p_position) const {
	const Vector3 sample = field.sample(Vector2(p_position.x, p_position.z));
	return Vector3(sample.x, sample.z, sample.y);
}

int Grass3D::get_visible_clump_count() const {
	int total = 0;
	for (const uint32_t index : resident) {
		total += MAX(chunks[index].visible, 0);
	}
	return total;
}

/* -------------------------------------------------------------------------- */
/*                                    Node                                    */
/* -------------------------------------------------------------------------- */

void Grass3D::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE: {
			_mark(DIRTY_ALL);
			set_process_internal(true);
			set_notify_transform(true);
			update_configuration_warnings();
		} break;
		case NOTIFICATION_EXIT_TREE: {
			const Callable changed = callable_mp(this, &Grass3D::_resource_changed);
			Mesh *old = ObjectDB::get_instance<Mesh>(source_mesh_id);
			if (old && old->is_connected(CoreStringName(changed), changed)) {
				old->disconnect(CoreStringName(changed), changed);
			}
			source_mesh_id = ObjectID();
		} break;
		case NOTIFICATION_EXIT_WORLD: {
			_free_chunks();
			_hide_field();
			field.clear();
			_mark(DIRTY_LAYOUT);
		} break;
		case NOTIFICATION_TRANSFORM_CHANGED: {
			_update_chunk_transforms();
		} break;
		case NOTIFICATION_VISIBILITY_CHANGED: {
			_update_chunk_visibility();
		} break;
		case NOTIFICATION_INTERNAL_PROCESS: {
			_update_parent();
			_update_excluded(get_process_delta_time());
			if (dirty) {
				_apply_changes();
			} else {
				_update_chunk_visibility();
			}
			_update_interaction(get_process_delta_time());
		} break;
	}
}

PackedStringArray Grass3D::get_configuration_warnings() const {
	PackedStringArray warnings = Node3D::get_configuration_warnings();
	const MeshInstance3D *mesh_instance = _get_mesh_instance();
	if (!mesh_instance) {
		warnings.push_back(RTR("Grass3D grows over the mesh of its parent. Make it a child of a MeshInstance3D."));
	} else if (mesh_instance->get_mesh().is_null()) {
		warnings.push_back(RTR("The parent MeshInstance3D has no mesh for the grass to grow on."));
	} else if (!(dirty & DIRTY_LAYOUT) && chunks.is_empty() && density > 0.0f) {
		warnings.push_back(RTR("No grass can grow. Check that some faces of the mesh are within Max Slope of its up direction, and that Surface names a surface the mesh has."));
	}
	if (clumps_capped) {
		warnings.push_back(RTR("This mesh needs more clumps than Max Clumps allows, so the grass has been thinned to fit."));
	}
	return warnings;
}

void Grass3D::_validate_property(PropertyInfo &p_property) const {
	// A blade mesh of the user's own takes the place of the built in blades.
	if (blade_mesh.is_valid() && (p_property.name == "blades_per_clump" || p_property.name == "blade_width" || p_property.name == "blade_taper" || p_property.name == "blade_curve" || p_property.name == "blade_lean" || p_property.name == "blade_segments" || p_property.name == "clump_radius")) {
		p_property.usage = PROPERTY_USAGE_NO_EDITOR;
	}
}

#define GRASS_BIND(m_type, m_name, ...) \
	ClassDB::bind_method(D_METHOD("set_" #m_name, "value"), &Grass3D::set_##m_name); \
	ClassDB::bind_method(D_METHOD("get_" #m_name), &Grass3D::get_##m_name); \
	ADD_PROPERTY(PropertyInfo(m_type, #m_name, __VA_ARGS__), "set_" #m_name, "get_" #m_name)

#define GRASS_RANGE(m_type, m_name, m_range) GRASS_BIND(m_type, m_name, PROPERTY_HINT_RANGE, m_range)
#define GRASS_TEXTURE(m_name) GRASS_BIND(Variant::OBJECT, m_name, PROPERTY_HINT_RESOURCE_TYPE, Texture2D::get_class_static())

void Grass3D::_bind_methods() {
	ADD_GROUP("Distribution", "");
	GRASS_RANGE(Variant::FLOAT, density, "0,200,0.1,or_greater,suffix:clumps/m²");
	GRASS_RANGE(Variant::INT, seed, "0,9999,1,or_greater");
	GRASS_RANGE(Variant::FLOAT, max_slope, "0,180,0.5,degrees");
	GRASS_TEXTURE(density_map);
	GRASS_RANGE(Variant::INT, surface, "-1,31,1,or_greater");
	GRASS_RANGE(Variant::FLOAT, align_to_ground, "0,1,0.01");
	GRASS_RANGE(Variant::FLOAT, ground_offset, "-0.5,0.5,0.001,or_less,or_greater,suffix:m");
	GRASS_RANGE(Variant::INT, max_clumps, "0,1000000,1000,or_greater");

	ADD_GROUP("Exclude", "");
	GRASS_BIND(Variant::ARRAY, exclude_meshes, PROPERTY_HINT_ARRAY_TYPE, vformat("%d/%d:%s", Variant::NODE_PATH, PROPERTY_HINT_NODE_PATH_VALID_TYPES, "Node3D"));
	GRASS_RANGE(Variant::FLOAT, exclude_margin, "0,2,0.01,or_greater,suffix:m");
	GRASS_RANGE(Variant::FLOAT, exclude_height, "0,5,0.05,or_greater,suffix:m");

	ADD_GROUP("Blades", "");
	GRASS_RANGE(Variant::INT, blades_per_clump, "1,48,1");
	GRASS_RANGE(Variant::FLOAT, clump_radius, "0,0.5,0.001,or_greater,suffix:m");
	GRASS_RANGE(Variant::FLOAT, blade_height, "0.02,2,0.005,or_greater,suffix:m");
	GRASS_RANGE(Variant::FLOAT, height_variation, "0,0.9,0.01");
	GRASS_RANGE(Variant::FLOAT, blade_width, "0.001,0.1,0.0005,or_greater,suffix:m");
	GRASS_RANGE(Variant::FLOAT, width_variation, "0,0.9,0.01");
	GRASS_RANGE(Variant::FLOAT, blade_taper, "0,1,0.01");
	GRASS_RANGE(Variant::FLOAT, blade_curve, "0,3,0.01");
	GRASS_RANGE(Variant::FLOAT, blade_lean, "0,1.5,0.01");
	GRASS_RANGE(Variant::INT, blade_segments, "1,12,1");
	GRASS_BIND(Variant::OBJECT, blade_mesh, PROPERTY_HINT_RESOURCE_TYPE, Mesh::get_class_static());

	ADD_GROUP("Patches", "");
	GRASS_RANGE(Variant::FLOAT, patch_size, "0.1,30,0.1,or_greater,suffix:m");
	GRASS_RANGE(Variant::FLOAT, patch_variation, "0,0.9,0.01");
	GRASS_RANGE(Variant::FLOAT, dry_amount, "0,1,0.01");
	GRASS_BIND(Variant::COLOR, dry_color, PROPERTY_HINT_COLOR_NO_ALPHA);

	ADD_GROUP("Color", "");
	GRASS_BIND(Variant::COLOR, base_color, PROPERTY_HINT_COLOR_NO_ALPHA);
	GRASS_BIND(Variant::COLOR, tip_color, PROPERTY_HINT_COLOR_NO_ALPHA);
	GRASS_RANGE(Variant::FLOAT, color_variation, "0,1,0.01");
	GRASS_TEXTURE(color_map);
	GRASS_RANGE(Variant::FLOAT, color_map_strength, "0,1,0.01");

	ADD_GROUP("Textures and Material", "");
	GRASS_TEXTURE(blade_texture);
	GRASS_BIND(Variant::COLOR, texture_tint, PROPERTY_HINT_COLOR_NO_ALPHA);
	GRASS_RANGE(Variant::FLOAT, alpha_threshold, "0,1,0.01");
	GRASS_TEXTURE(normal_texture);
	GRASS_RANGE(Variant::FLOAT, roughness, "0,1,0.01");
	GRASS_RANGE(Variant::FLOAT, specular, "0,1,0.01");
	GRASS_RANGE(Variant::FLOAT, translucency, "0,2,0.01");
	GRASS_BIND(Variant::COLOR, translucency_color, PROPERTY_HINT_COLOR_NO_ALPHA);
	GRASS_RANGE(Variant::FLOAT, ambient_occlusion, "0,1,0.01");
	GRASS_RANGE(Variant::FLOAT, ground_normal_blend, "0,1,0.01");
	GRASS_BIND(Variant::OBJECT, material_override, PROPERTY_HINT_RESOURCE_TYPE, "BaseMaterial3D,ShaderMaterial");

	ADD_GROUP("Wind", "");
	GRASS_BIND(Variant::BOOL, wind_enabled, PROPERTY_HINT_NONE);
	GRASS_RANGE(Variant::FLOAT, wind_direction, "-180,180,1,degrees");
	GRASS_RANGE(Variant::FLOAT, wind_strength, "0,3,0.01");
	GRASS_RANGE(Variant::FLOAT, wind_speed, "0,5,0.01");
	GRASS_RANGE(Variant::FLOAT, wind_gusts, "0,1,0.01");
	GRASS_RANGE(Variant::FLOAT, gust_size, "0.5,50,0.1,or_greater,suffix:m");
	GRASS_RANGE(Variant::FLOAT, wind_flutter, "0,2,0.01");

	ADD_GROUP("Interaction", "");
	GRASS_BIND(Variant::BOOL, interaction_enabled, PROPERTY_HINT_NONE);
	GRASS_RANGE(Variant::FLOAT, spring_stiffness, "1,600,1,suffix:1/s²");
	GRASS_RANGE(Variant::FLOAT, spring_damping, "0,40,0.1,suffix:1/s");
	GRASS_RANGE(Variant::FLOAT, wave_spread, "0,1,0.01");
	GRASS_RANGE(Variant::FLOAT, trample_amount, "0,1,0.01");
	GRASS_RANGE(Variant::FLOAT, recovery_time, "0.05,60,0.05,or_greater,suffix:s");
	GRASS_RANGE(Variant::FLOAT, camera_push_radius, "0,3,0.01,or_greater,suffix:m");
	GRASS_RANGE(Variant::FLOAT, interaction_area, "4,128,1,suffix:m");
	GRASS_RANGE(Variant::FLOAT, interaction_cell_size, "0.05,1,0.01,suffix:m");

	ADD_GROUP("Performance", "");
	GRASS_RANGE(Variant::FLOAT, view_distance, "2,400,1,or_greater,suffix:m");
	GRASS_RANGE(Variant::FLOAT, thinning_start, "0,200,0.5,or_greater,suffix:m");
	GRASS_RANGE(Variant::FLOAT, far_density, "0.02,1,0.01");
	GRASS_RANGE(Variant::FLOAT, lod_distance, "0,100,0.5,or_greater,suffix:m");
	GRASS_BIND(Variant::BOOL, cast_shadows, PROPERTY_HINT_NONE);
	GRASS_RANGE(Variant::FLOAT, shadow_distance, "0,200,0.5,or_greater,suffix:m");
	GRASS_RANGE(Variant::FLOAT, chunk_size, "1,64,0.5,suffix:m");
	GRASS_BIND(Variant::INT, render_layers, PROPERTY_HINT_LAYERS_3D_RENDER);

	ClassDB::bind_method(D_METHOD("regenerate"), &Grass3D::regenerate);
	ClassDB::bind_method(D_METHOD("add_impulse", "position", "radius", "strength"), &Grass3D::add_impulse, DEFVAL(3.0), DEFVAL(1.0));
	ClassDB::bind_method(D_METHOD("get_bend_at", "position"), &Grass3D::get_bend_at);
	ClassDB::bind_method(D_METHOD("get_clump_count"), &Grass3D::get_clump_count);
	ClassDB::bind_method(D_METHOD("get_visible_clump_count"), &Grass3D::get_visible_clump_count);
}

#undef GRASS_TEXTURE
#undef GRASS_RANGE
#undef GRASS_BIND

Grass3D::Grass3D() {
}

Grass3D::~Grass3D() {
	_free_chunks();
}

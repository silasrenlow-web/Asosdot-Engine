/**************************************************************************/
/*  spinning_blades.cpp                                                   */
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

#include "spinning_blades.h"

#include "spinning_motion_shader.h"

#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/3d/multimesh_instance_3d.h"
#include "scene/resources/material.h"
#include "scene/resources/multimesh.h"
#include "scene/resources/shader.h"
#include "servers/rendering/rendering_server.h"

// Vertices closer than this count as one, so that texture seams do not cut a
// blade into pieces.
static constexpr float WELD = 0.005f;
// Loose parts of a rotor (tips, trim tabs, the head) within this of a blade turn
// with it.
static constexpr float TOUCH = 0.12f;
// Spin amount under which the blades are drawn whole.
static constexpr float SOLID_BELOW = 0.3f;

// Indexed by shaded (1) and two-sided (2).
static Ref<Shader> ghost_shaders[4];

// What is cut from each MeshInstance3D: by each rotor, one flag per triangle of
// each surface. A main and a tail rotor can share a mesh.
struct BladeCut {
	HashMap<const void *, LocalVector<Vector<uint8_t>>> rotors;
	Ref<ArrayMesh> trimmed; // The mesh without its blades.
};
static HashMap<ObjectID, BladeCut> cuts;

void SpinningBlades::free_shared() {
	for (Ref<Shader> &shader : ghost_shaders) {
		shader = Ref<Shader>();
	}
	cuts.clear();
}

struct BladeSurface {
	Array arrays;
	PackedVector3Array positions; // In the spinning node's space.
	PackedInt32Array indices;
	LocalVector<int> pieces; // Which piece each vertex belongs to.
};

struct BladePiece {
	float r_min = 1e20f;
	float r_max = 0.0f;
	float y_min = 1e20f;
	float y_max = -1e20f;
	bool inside = false;
	bool selected = false;
	LocalVector<Vector3> points;
};

static int _root(LocalVector<int> &r_parents, int p_index) {
	while (r_parents[p_index] != p_index) {
		r_parents[p_index] = r_parents[r_parents[p_index]];
		p_index = r_parents[p_index];
	}
	return p_index;
}

static void _join(LocalVector<int> &r_parents, int p_a, int p_b) {
	const int a = _root(r_parents, p_a);
	const int b = _root(r_parents, p_b);
	if (a != b) {
		r_parents[a] = b;
	}
}

static Vector3i _cell(const Vector3 &p_point, float p_size) {
	return Vector3i((p_point / p_size).floor());
}

void SpinningBlades::_apply_overrides(Node *p_mesh_instance) {
	// Swapping what an instance draws forgets its surface override materials.
	MeshInstance3D *mesh_instance = Object::cast_to<MeshInstance3D>(p_mesh_instance);
	for (int i = 0; i < mesh_instance->get_surface_override_material_count(); i++) {
		const Ref<Material> material = mesh_instance->get_surface_override_material(i);
		if (material.is_valid()) {
			RS::get_singleton()->instance_set_surface_override_material(mesh_instance->get_instance(), i, material->get_rid());
		}
	}
}

void SpinningBlades::_redraw(ObjectID p_mesh_instance) {
	BladeCut *cut = cuts.getptr(p_mesh_instance);
	if (!cut) {
		return;
	}
	MeshInstance3D *mesh_instance = Object::cast_to<MeshInstance3D>(ObjectDB::get_instance(p_mesh_instance));
	if (!mesh_instance) {
		cuts.erase(p_mesh_instance);
		return;
	}
	const Ref<Mesh> mesh = mesh_instance->get_mesh();
	if (cut->rotors.is_empty() || mesh.is_null()) {
		// The node never knew it was drawing anything else.
		RS::get_singleton()->instance_set_base(mesh_instance->get_instance(), mesh_instance->get_base());
		_apply_overrides(mesh_instance);
		cuts.erase(p_mesh_instance);
		return;
	}

	Ref<ArrayMesh> trimmed;
	trimmed.instantiate();
	for (int s = 0; s < mesh->get_surface_count(); s++) {
		Array arrays = mesh->surface_get_arrays(s);
		PackedInt32Array indices = arrays[Mesh::ARRAY_INDEX];
		if (indices.is_empty()) {
			const int count = PackedVector3Array(arrays[Mesh::ARRAY_VERTEX]).size();
			indices.resize(count);
			for (int i = 0; i < count; i++) {
				indices.write[i] = i;
			}
		}
		if (mesh->surface_get_primitive_type(s) == Mesh::PRIMITIVE_TRIANGLES) {
			PackedInt32Array kept;
			for (int t = 0; t + 2 < indices.size(); t += 3) {
				bool taken = false;
				for (const KeyValue<const void *, LocalVector<Vector<uint8_t>>> &rotor : cut->rotors) {
					const int triangle = t / 3;
					taken = taken || (uint32_t(s) < rotor.value.size() && triangle < rotor.value[s].size() && rotor.value[s][triangle]);
				}
				if (!taken) {
					kept.push_back(indices[t]);
					kept.push_back(indices[t + 1]);
					kept.push_back(indices[t + 2]);
				}
			}
			// A surface cannot be empty; keep its place with nothing to see.
			if (kept.is_empty()) {
				kept = { 0, 0, 0 };
			}
			arrays[Mesh::ARRAY_INDEX] = kept;
		}
		const uint64_t custom_formats = uint64_t(mesh->surface_get_format(s)) & (uint64_t(0xfff) << Mesh::ARRAY_FORMAT_CUSTOM0_SHIFT);
		trimmed->add_surface_from_arrays(mesh->surface_get_primitive_type(s), arrays, TypedArray<Array>(), Dictionary(), custom_formats);
		trimmed->surface_set_material(s, mesh->surface_get_material(s));
	}
	RS::get_singleton()->instance_set_base(mesh_instance->get_instance(), trimmed->get_rid());
	_apply_overrides(mesh_instance);
	cut->trimmed = trimmed;
}

void SpinningBlades::build(Node3D *p_owner, Node *p_source, float p_radius, float p_depth, float p_hub_radius) {
	clear();
	if (!p_source || !p_owner->is_inside_tree() || !p_source->is_inside_tree()) {
		return;
	}

	LocalVector<MeshInstance3D *> mesh_instances;
	if (MeshInstance3D *self = Object::cast_to<MeshInstance3D>(p_source)) {
		mesh_instances.push_back(self);
	}
	for (const Variant &found : p_source->find_children("*", "MeshInstance3D", true, false)) {
		MeshInstance3D *mesh_instance = Object::cast_to<MeshInstance3D>(found.operator Object *());
		if (mesh_instance) {
			mesh_instances.push_back(mesh_instance);
		}
	}

	// Blades droop, so allow a little more than a thin disc.
	const float half = MAX(p_depth * 0.5f, p_radius * 0.05f);
	const Transform3D to_owner = p_owner->get_global_transform().affine_inverse();

	// Every connected piece of geometry, and where it is around the axis.
	LocalVector<BladePiece> pieces;
	LocalVector<LocalVector<BladeSurface>> meshes;
	meshes.resize(mesh_instances.size());
	for (uint32_t m = 0; m < mesh_instances.size(); m++) {
		MeshInstance3D *mesh_instance = mesh_instances[m];
		const Ref<Mesh> mesh = mesh_instance->get_mesh();
		// Skinned and shape-keyed meshes move on their own; leave them be.
		if (mesh.is_null() || mesh_instance->get_skin().is_valid() || mesh->get_blend_shape_count() > 0) {
			continue;
		}
		const Transform3D transform = to_owner * mesh_instance->get_global_transform();
		meshes[m].resize(mesh->get_surface_count());
		for (int s = 0; s < mesh->get_surface_count(); s++) {
			BladeSurface &surface = meshes[m][s];
			surface.arrays = mesh->surface_get_arrays(s);
			if (surface.arrays.is_empty() || mesh->surface_get_primitive_type(s) != Mesh::PRIMITIVE_TRIANGLES) {
				continue;
			}
			surface.positions = surface.arrays[Mesh::ARRAY_VERTEX];
			surface.indices = surface.arrays[Mesh::ARRAY_INDEX];
			const int count = surface.positions.size();
			if (surface.indices.is_empty()) {
				surface.indices.resize(count);
				for (int i = 0; i < count; i++) {
					surface.indices.write[i] = i;
				}
			}
			Vector3 *positions = surface.positions.ptrw();
			LocalVector<int> parents;
			parents.resize(count);
			HashMap<Vector3i, int> welded;
			for (int i = 0; i < count; i++) {
				positions[i] = transform.xform(positions[i]);
				parents[i] = i;
				const Vector3i key = _cell(positions[i], WELD);
				if (const int *other = welded.getptr(key)) {
					_join(parents, i, *other);
				} else {
					welded.insert(key, i);
				}
			}
			const int32_t *indices = surface.indices.ptr();
			for (int t = 0; t + 2 < surface.indices.size(); t += 3) {
				_join(parents, indices[t], indices[t + 1]);
				_join(parents, indices[t], indices[t + 2]);
			}
			HashMap<int, int> numbers;
			surface.pieces.resize(count);
			for (int i = 0; i < count; i++) {
				const int root = _root(parents, i);
				const int *number = numbers.getptr(root);
				if (!number) {
					number = &numbers.insert(root, pieces.size())->value;
					pieces.push_back(BladePiece());
				}
				surface.pieces[i] = *number;
				BladePiece &piece = pieces[*number];
				const float r = Vector2(positions[i].x, positions[i].z).length();
				piece.r_min = MIN(piece.r_min, r);
				piece.r_max = MAX(piece.r_max, r);
				piece.y_min = MIN(piece.y_min, positions[i].y);
				piece.y_max = MAX(piece.y_max, positions[i].y);
				piece.points.push_back(positions[i]);
			}
		}
	}

	// A blade lies wholly inside the volume and runs from the inner half to the
	// outer one. That keeps out whatever of the airframe pokes into the rim.
	HashSet<Vector3i> blade_cells;
	auto select = [&](BladePiece &p_piece) {
		p_piece.selected = true;
		for (const Vector3 &point : p_piece.points) {
			blade_cells.insert(_cell(point, TOUCH));
		}
	};
	for (BladePiece &piece : pieces) {
		piece.inside = piece.r_max <= p_radius * 1.01f && piece.y_min >= -half && piece.y_max <= half && piece.r_max > p_hub_radius;
		if (piece.inside && piece.r_min < p_radius * 0.5f && piece.r_max > p_radius * 0.5f) {
			select(piece);
		}
	}
	bool grew = !blade_cells.is_empty();
	while (grew) {
		grew = false;
		for (BladePiece &piece : pieces) {
			if (!piece.inside || piece.selected) {
				continue;
			}
			bool touches = false;
			for (const Vector3 &point : piece.points) {
				const Vector3i cell = _cell(point, TOUCH);
				for (int i = 0; i < 27 && !touches; i++) {
					touches = blade_cells.has(cell + Vector3i(i % 3 - 1, (i / 3) % 3 - 1, i / 9 - 1));
				}
				if (touches) {
					break;
				}
			}
			if (touches) {
				select(piece);
				grew = true;
			}
		}
	}

	// Split every mesh into what stays and what spins.
	struct Spun {
		PackedVector3Array vertices;
		PackedVector3Array normals;
		PackedFloat32Array tangents;
		PackedVector2Array uvs;
		PackedColorArray colors;
	};
	HashMap<Ref<Material>, Spun> spun;
	for (uint32_t m = 0; m < mesh_instances.size(); m++) {
		MeshInstance3D *mesh_instance = mesh_instances[m];
		bool any = false;
		for (const BladeSurface &surface : meshes[m]) {
			for (int number : surface.pieces) {
				any = any || pieces[number].selected;
			}
		}
		if (!any) {
			continue;
		}
		const Ref<Mesh> mesh = mesh_instance->get_mesh();
		const Basis mesh_basis = (to_owner * mesh_instance->get_global_transform()).basis;
		const Basis normal_basis = mesh_basis.inverse().transposed();
		LocalVector<Vector<uint8_t>> taken;
		taken.resize(mesh->get_surface_count());
		for (int s = 0; s < mesh->get_surface_count(); s++) {
			const BladeSurface &surface = meshes[m][s];
			if (surface.pieces.is_empty()) {
				continue;
			}
			const PackedVector3Array normals = surface.arrays[Mesh::ARRAY_NORMAL];
			const PackedVector2Array uvs = surface.arrays[Mesh::ARRAY_TEX_UV];
			const PackedFloat32Array tangents = surface.arrays[Mesh::ARRAY_TANGENT];
			const PackedColorArray colors = surface.arrays[Mesh::ARRAY_COLOR];
			const int32_t *indices = surface.indices.ptr();
			taken[s].resize_initialized(surface.indices.size() / 3);
			Spun *to = nullptr;
			for (int t = 0; t + 2 < surface.indices.size(); t += 3) {
				if (!pieces[surface.pieces[indices[t]]].selected) {
					continue;
				}
				if (!to) {
					to = &spun[mesh_instance->get_active_material(s)];
				}
				for (int k = 0; k < 3; k++) {
					const int i = indices[t + k];
					to->vertices.push_back(surface.positions[i]);
					to->normals.push_back(normals.size() > i ? normal_basis.xform(normals[i]).normalized() : Vector3(0, 1, 0));
					to->uvs.push_back(uvs.size() > i ? uvs[i] : Vector2());
					to->colors.push_back(colors.size() > i ? colors[i] : Color(1, 1, 1));
					const bool has_tangent = tangents.size() >= (i + 1) * 4;
					const Vector3 tangent = has_tangent ? mesh_basis.xform(Vector3(tangents[i * 4], tangents[i * 4 + 1], tangents[i * 4 + 2])).normalized() : Vector3(1, 0, 0);
					to->tangents.push_back(tangent.x);
					to->tangents.push_back(tangent.y);
					to->tangents.push_back(tangent.z);
					to->tangents.push_back(has_tangent ? tangents[i * 4 + 3] : 1.0f);
				}
				taken[s].write[t / 3] = 1;
				triangle_count++;
			}
		}
		const ObjectID id = mesh_instance->get_instance_id();
		cuts[id].rotors[this] = taken;
		sources.push_back(id);
		_redraw(id);
	}
	if (triangle_count == 0) {
		return;
	}

	Ref<ArrayMesh> blade_mesh;
	blade_mesh.instantiate();
	LocalVector<Ref<Material>> originals;
	for (const KeyValue<Ref<Material>, Spun> &group : spun) {
		Array arrays;
		arrays.resize(Mesh::ARRAY_MAX);
		arrays[Mesh::ARRAY_VERTEX] = group.value.vertices;
		arrays[Mesh::ARRAY_NORMAL] = group.value.normals;
		arrays[Mesh::ARRAY_TANGENT] = group.value.tangents;
		arrays[Mesh::ARRAY_TEX_UV] = group.value.uvs;
		arrays[Mesh::ARRAY_COLOR] = group.value.colors;
		blade_mesh->add_surface_from_arrays(Mesh::PRIMITIVE_TRIANGLES, arrays);
		Ref<Material> original = group.key;
		if (original.is_null()) {
			Ref<StandardMaterial3D> plain;
			plain.instantiate();
			original = plain;
		}
		originals.push_back(original);

		// Only what a BaseMaterial3D says about its color carries over.
		Ref<ShaderMaterial> ghost;
		ghost.instantiate();
		const Ref<BaseMaterial3D> base = group.key;
		if (base.is_valid()) {
			const Ref<Texture2D> texture = base->get_texture(BaseMaterial3D::TEXTURE_ALBEDO);
			if (texture.is_valid()) {
				ghost->set_shader_parameter("albedo_texture", texture);
			}
			ghost->set_shader_parameter("albedo", base->get_albedo());
			ghost->set_shader_parameter("roughness", base->get_roughness());
			ghost->set_shader_parameter("metallic", base->get_metallic());
			ghost->set_shader_parameter("uv_scale", base->get_uv1_scale());
			ghost->set_shader_parameter("uv_offset", base->get_uv1_offset());
		}
		ghost->set_meta("two_sided", base.is_valid() && base->get_cull_mode() == BaseMaterial3D::CULL_DISABLED);
		blade_mesh->surface_set_material(blade_mesh->get_surface_count() - 1, ghost);
	}

	Ref<MultiMesh> multimesh;
	multimesh.instantiate();
	multimesh->set_transform_format(MultiMesh::TRANSFORM_3D);
	multimesh->set_use_custom_data(true);
	multimesh->set_mesh(blade_mesh);
	ghosts = memnew(MultiMeshInstance3D);
	ghosts->set_multimesh(multimesh);
	ghosts->set_cast_shadows_setting(GeometryInstance3D::SHADOW_CASTING_SETTING_OFF);
	ghosts->set_gi_mode(GeometryInstance3D::GI_MODE_DISABLED);
	p_owner->add_child(ghosts, false, Node::INTERNAL_MODE_BACK);

	solid = memnew(MeshInstance3D);
	solid->set_mesh(blade_mesh);
	for (uint32_t s = 0; s < originals.size(); s++) {
		solid->set_surface_override_material(s, originals[s]);
	}
	solid->set_visible(false);
	p_owner->add_child(solid, false, Node::INTERNAL_MODE_BACK);
}

void SpinningBlades::set_look(const Look &p_look) {
	if (!ghosts) {
		return;
	}
	ghosts->set_layer_mask(p_look.layers);
	solid->set_layer_mask(p_look.layers);
	// Slow enough to draw them whole; faster, only their smear.
	const bool whole = p_look.spool < SOLID_BELOW;
	ghosts->set_visible(p_look.spool > 0.0f);
	solid->set_visible(whole);
	const Ref<MultiMesh> multimesh = ghosts->get_multimesh();
	const Ref<Mesh> mesh = multimesh->get_mesh();
	for (int s = 0; s < mesh->get_surface_count(); s++) {
		const Ref<ShaderMaterial> material = mesh->surface_get_material(s);
		const int variant = (p_look.shaded ? 1 : 0) + (bool(material->get_meta("two_sided")) ? 2 : 0);
		if (ghost_shaders[variant].is_null()) {
			// Lit per vertex: many layers of a smear are no place for per-pixel light.
			String code = "shader_type spatial;\nrender_mode blend_mix, depth_draw_never, vertex_lighting, specular_disabled, shadows_disabled";
			code += variant & 2 ? ", cull_disabled" : ", cull_back";
			code += variant & 1 ? ";\n" : ", unshaded;\n";
			code += SPINNING_BLADE_SHADER;
			ghost_shaders[variant].instantiate();
			ghost_shaders[variant]->set_code(code);
		}
		if (material->get_shader() != ghost_shaders[variant]) {
			material->set_shader(ghost_shaders[variant]);
		}
	}

	// Copy 0 is the oldest and drawn first; the last is where the blades are now.
	const int count = MAX(p_look.samples, 2);
	if (multimesh->get_instance_count() != count) {
		multimesh->set_instance_count(count);
	}
	for (int i = 0; i < count; i++) {
		const float age = 1.0f - float(i) / (count - 1);
		const float angle = p_look.direction * p_look.sweep * age;
		multimesh->set_instance_transform(i, Transform3D(Basis(Vector3(0, 1, 0), angle), Vector3()));
		float alpha = p_look.opacity * 5.0f / count * (1.0f - 0.75f * age) * Math::smoothstep(0.0f, 0.6f, p_look.spool);
		if (i == count - 1) {
			// Takes over from the whole blades as solid as they were.
			const float front = Math::lerp(1.0f, p_look.sharpness, Math::smoothstep(SOLID_BELOW, 0.8f, p_look.spool));
			alpha = whole ? 0.0f : MAX(alpha, front);
		}
		multimesh->set_instance_custom_data(i, Color(CLAMP(alpha, 0.0f, 1.0f), 0, 0, 0));
	}
}

void SpinningBlades::set_turn(float p_angle) {
	if (ghosts) {
		ghosts->set_rotation(Vector3(0, p_angle, 0));
		solid->set_rotation(Vector3(0, p_angle, 0));
	}
}

void SpinningBlades::clear() {
	for (const ObjectID &source : sources) {
		if (BladeCut *cut = cuts.getptr(source)) {
			cut->rotors.erase(this);
			_redraw(source);
		}
	}
	sources.clear();
	if (ghosts) {
		ghosts->queue_free();
		ghosts = nullptr;
		solid->queue_free();
		solid = nullptr;
	}
	triangle_count = 0;
}

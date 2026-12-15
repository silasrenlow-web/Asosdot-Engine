/**************************************************************************/
/*  grass_3d.h                                                            */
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

#include "grass_bend_field.h"
#include "grass_exclusion.h"

#include "core/variant/typed_array.h"
#include "scene/3d/node_3d.h"
#include "scene/resources/image_texture.h"
#include "scene/resources/material.h"
#include "scene/resources/mesh.h"

class Camera3D;
class MeshInstance3D;
class Shader;

// A setter that stores a value and says what has to be remade because of it.
#define GRASS_PROPERTY(m_type, m_name, m_value, m_dirty) \
public: \
	void set_##m_name(m_type p_value) { \
		m_name = m_value; \
		_mark(m_dirty); \
	} \
	m_type get_##m_name() const { \
		return m_name; \
	} \
\
private:

// Asosdot grass: real blades grown over a mesh. Add a Grass3D as a child of a
// MeshInstance3D and it covers that mesh's upward faces.
//
// - Clumps of curved, tapered 3D blades, scattered evenly by area, in square
//   chunks that are culled, simplified and thinned with distance.
// - Wind that rolls across the field in gusts, and physics: anything with a
//   GrassInteractor3D (or add_impulse) pushes the blades aside, and they swing
//   back on damped springs that pass the wave on to their neighbours.
// - Chosen meshes (paths, floors, buildings) that the grass keeps off.
// - Lit like the rest of the scene, with sunlight coming through the blades,
//   darker roots, dry patches and blade to blade colour variation.
// - A user's own blade texture, normal map, blade mesh, density map, ground
//   colour map or whole material.
//
// Blades keep their size in metres whatever the scale of the parent. Nothing
// generated is saved: the layout comes back from the seed.
class Grass3D : public Node3D {
	GDCLASS(Grass3D, Node3D);

	enum {
		DIRTY_LAYOUT = 1,
		DIRTY_MESH = 2,
		DIRTY_MATERIAL = 4,
		DIRTY_ALL = 7,
	};

	static constexpr int LOD_COUNT = 3;

	// A face of the ground that grass grows on, in the grass's own space.
	struct Triangle {
		Vector3 point[3];
		Vector3 normal[3];
		Vector2 uv[3];
		int axis = 1; // The axis it faces most along, which its clumps are laid out across.
		float facing = 1.0f; // How squarely it faces along that axis, 0.57 to 1.
	};

	// A square of grass. It is grown when the camera first comes near, and the
	// renderer only holds those near the camera, so neither a frame nor a change
	// of settings costs more for a bigger ground.
	struct Chunk {
		LocalVector<uint32_t> triangles; // What it grows on.
		Vector3i cell;
		bool grown = false;
		Vector<float> buffer; // The clumps, as a multimesh takes them.
		RID multimesh; // Both invalid while the chunk is far away.
		RID instance;
		Vector3 origin; // In the grass's own space.
		AABB bounds; // Around the chunk, in the grass's own space.
		int count = 0;
		int visible = -1;
		int lod = -1;
		int shadows = -1;
	};

	// Distribution.
	int seed = 1;
	int surface = -1;
	float density = 60.0;
	int blades_per_clump = 7;
	float clump_radius = 0.11;
	float max_slope = 55.0;
	float align_to_ground = 0.3;
	float ground_offset = 0.0;
	Ref<Texture2D> density_map;
	int max_clumps = 600000;
	TypedArray<NodePath> exclude_meshes;
	float exclude_margin = 0.15;
	float exclude_height = 0.5;

	// Blades.
	float blade_height = 0.3;
	float height_variation = 0.3;
	float blade_width = 0.013;
	float width_variation = 0.3;
	float blade_taper = 0.95;
	float blade_curve = 0.9;
	float blade_lean = 0.25;
	int blade_segments = 5;
	Ref<Mesh> blade_mesh;

	// Patches.
	float patch_size = 3.0;
	float patch_variation = 0.4;
	float dry_amount = 0.25;
	Color dry_color = Color(0.62, 0.52, 0.24);

	// Look.
	Color base_color = Color(0.05, 0.11, 0.015);
	Color tip_color = Color(0.36, 0.53, 0.13);
	float color_variation = 0.35;
	Ref<Texture2D> color_map;
	float color_map_strength = 0.6;
	Ref<Texture2D> blade_texture;
	Color texture_tint = Color(1, 1, 1);
	float alpha_threshold = 0.5;
	Ref<Texture2D> normal_texture;
	float roughness = 0.55;
	float specular = 0.35;
	float translucency = 0.6;
	Color translucency_color = Color(0.75, 0.9, 0.3);
	float ambient_occlusion = 0.7;
	float ground_normal_blend = 0.35;
	Ref<Material> material_override;

	// Wind.
	bool wind_enabled = true;
	float wind_direction = 20.0;
	float wind_strength = 0.45;
	float wind_speed = 1.0;
	float wind_gusts = 0.7;
	float gust_size = 6.0;
	float wind_flutter = 0.35;

	// Interaction.
	bool interaction_enabled = true;
	float interaction_area = 32.0;
	float interaction_cell_size = 0.2;
	float spring_stiffness = 60.0;
	float spring_damping = 4.5;
	float wave_spread = 0.35;
	float trample_amount = 1.0;
	float recovery_time = 5.0;
	float camera_push_radius = 0.0;

	// Performance.
	float view_distance = 60.0;
	float thinning_start = 8.0;
	float far_density = 0.07;
	float lod_distance = 8.0;
	bool cast_shadows = true;
	float shadow_distance = 14.0;
	float chunk_size = 5.0;
	uint32_t render_layers = 1;

	GRASS_PROPERTY(int, seed, p_value, DIRTY_LAYOUT | DIRTY_MESH)
	GRASS_PROPERTY(int, surface, MAX(p_value, -1), DIRTY_LAYOUT)
	GRASS_PROPERTY(float, density, MAX(p_value, 0.0f), DIRTY_LAYOUT)
	GRASS_PROPERTY(int, blades_per_clump, CLAMP(p_value, 1, 48), DIRTY_MESH)
	GRASS_PROPERTY(float, clump_radius, MAX(p_value, 0.0f), DIRTY_LAYOUT | DIRTY_MESH)
	GRASS_PROPERTY(float, max_slope, CLAMP(p_value, 0.0f, 180.0f), DIRTY_LAYOUT)
	GRASS_PROPERTY(float, align_to_ground, CLAMP(p_value, 0.0f, 1.0f), DIRTY_LAYOUT)
	GRASS_PROPERTY(float, ground_offset, p_value, DIRTY_LAYOUT)
	GRASS_PROPERTY(int, max_clumps, CLAMP(p_value, 0, 4000000), DIRTY_LAYOUT)

	GRASS_PROPERTY(float, exclude_margin, CLAMP(p_value, 0.0f, 10.0f), DIRTY_LAYOUT)
	GRASS_PROPERTY(float, exclude_height, MAX(p_value, 0.0f), DIRTY_LAYOUT)

	GRASS_PROPERTY(float, blade_height, MAX(p_value, 0.01f), DIRTY_LAYOUT | DIRTY_MESH | DIRTY_MATERIAL)
	GRASS_PROPERTY(float, height_variation, CLAMP(p_value, 0.0f, 0.9f), DIRTY_LAYOUT)
	GRASS_PROPERTY(float, blade_width, MAX(p_value, 0.001f), DIRTY_MESH)
	GRASS_PROPERTY(float, width_variation, CLAMP(p_value, 0.0f, 0.9f), DIRTY_LAYOUT | DIRTY_MESH)
	GRASS_PROPERTY(float, blade_taper, CLAMP(p_value, 0.0f, 1.0f), DIRTY_MESH)
	GRASS_PROPERTY(float, blade_curve, CLAMP(p_value, 0.0f, 3.0f), DIRTY_MESH)
	GRASS_PROPERTY(float, blade_lean, CLAMP(p_value, 0.0f, 1.5f), DIRTY_MESH)
	GRASS_PROPERTY(int, blade_segments, CLAMP(p_value, 1, 12), DIRTY_MESH)

	GRASS_PROPERTY(float, patch_size, MAX(p_value, 0.1f), DIRTY_LAYOUT)
	GRASS_PROPERTY(float, patch_variation, CLAMP(p_value, 0.0f, 0.9f), DIRTY_LAYOUT)
	GRASS_PROPERTY(float, dry_amount, CLAMP(p_value, 0.0f, 1.0f), DIRTY_MATERIAL)
	GRASS_PROPERTY(Color, dry_color, p_value, DIRTY_MATERIAL)

	GRASS_PROPERTY(Color, base_color, p_value, DIRTY_MATERIAL)
	GRASS_PROPERTY(Color, tip_color, p_value, DIRTY_MATERIAL)
	GRASS_PROPERTY(float, color_variation, CLAMP(p_value, 0.0f, 1.0f), DIRTY_MATERIAL)
	GRASS_PROPERTY(float, color_map_strength, CLAMP(p_value, 0.0f, 1.0f), DIRTY_MATERIAL)
	GRASS_PROPERTY(Color, texture_tint, p_value, DIRTY_MATERIAL)
	GRASS_PROPERTY(float, alpha_threshold, CLAMP(p_value, 0.0f, 1.0f), DIRTY_MATERIAL)
	GRASS_PROPERTY(float, roughness, CLAMP(p_value, 0.0f, 1.0f), DIRTY_MATERIAL)
	GRASS_PROPERTY(float, specular, CLAMP(p_value, 0.0f, 1.0f), DIRTY_MATERIAL)
	GRASS_PROPERTY(float, translucency, CLAMP(p_value, 0.0f, 2.0f), DIRTY_MATERIAL)
	GRASS_PROPERTY(Color, translucency_color, p_value, DIRTY_MATERIAL)
	GRASS_PROPERTY(float, ambient_occlusion, CLAMP(p_value, 0.0f, 1.0f), DIRTY_MATERIAL)
	GRASS_PROPERTY(float, ground_normal_blend, CLAMP(p_value, 0.0f, 1.0f), DIRTY_MATERIAL)

	GRASS_PROPERTY(bool, wind_enabled, p_value, DIRTY_MATERIAL)
	GRASS_PROPERTY(float, wind_direction, p_value, DIRTY_MATERIAL)
	GRASS_PROPERTY(float, wind_strength, CLAMP(p_value, 0.0f, 3.0f), DIRTY_MATERIAL)
	GRASS_PROPERTY(float, wind_speed, CLAMP(p_value, 0.0f, 5.0f), DIRTY_MATERIAL)
	GRASS_PROPERTY(float, wind_gusts, CLAMP(p_value, 0.0f, 1.0f), DIRTY_MATERIAL)
	GRASS_PROPERTY(float, gust_size, MAX(p_value, 0.5f), DIRTY_MATERIAL)
	GRASS_PROPERTY(float, wind_flutter, CLAMP(p_value, 0.0f, 2.0f), DIRTY_MATERIAL)

	GRASS_PROPERTY(bool, interaction_enabled, p_value, DIRTY_MATERIAL)
	GRASS_PROPERTY(float, interaction_area, CLAMP(p_value, 4.0f, 128.0f), 0)
	GRASS_PROPERTY(float, interaction_cell_size, CLAMP(p_value, 0.05f, 1.0f), 0)
	GRASS_PROPERTY(float, spring_stiffness, CLAMP(p_value, 1.0f, 600.0f), 0)
	GRASS_PROPERTY(float, spring_damping, CLAMP(p_value, 0.0f, 40.0f), 0)
	GRASS_PROPERTY(float, wave_spread, CLAMP(p_value, 0.0f, 1.0f), 0)
	GRASS_PROPERTY(float, trample_amount, CLAMP(p_value, 0.0f, 1.0f), 0)
	GRASS_PROPERTY(float, recovery_time, MAX(p_value, 0.05f), 0)
	GRASS_PROPERTY(float, camera_push_radius, MAX(p_value, 0.0f), 0)

	GRASS_PROPERTY(float, view_distance, MAX(p_value, 2.0f), DIRTY_MATERIAL)
	GRASS_PROPERTY(float, thinning_start, MAX(p_value, 0.0f), DIRTY_MATERIAL)
	GRASS_PROPERTY(float, far_density, CLAMP(p_value, 0.02f, 1.0f), DIRTY_MATERIAL)
	GRASS_PROPERTY(float, lod_distance, MAX(p_value, 0.0f), 0)
	GRASS_PROPERTY(bool, cast_shadows, p_value, 0)
	GRASS_PROPERTY(float, shadow_distance, MAX(p_value, 0.0f), 0)
	GRASS_PROPERTY(float, chunk_size, CLAMP(p_value, 1.0f, 64.0f), DIRTY_LAYOUT)
	GRASS_PROPERTY(uint32_t, render_layers, p_value, DIRTY_LAYOUT)

private:
	int dirty = DIRTY_ALL;
	LocalVector<Chunk> chunks;
	// What the chunks are grown from.
	LocalVector<Triangle> triangles;
	GrassExclusion exclusion;
	Ref<Image> density_image;
	Ref<Image> color_image;
	bool images_stale = true;
	double per_area = 0.0; // Clumps per square meter, after Max Clumps.
	AABB grass_bounds; // Around every chunk, in the grass's own space.
	LocalVector<uint32_t> resident; // The chunks the renderer holds.
	bool clumps_capped = false;

	Ref<ArrayMesh> lod_meshes[LOD_COUNT];
	Ref<ShaderMaterial> material;
	int material_variant = -1;

	// What the parent was when the grass was grown.
	ObjectID source_mesh_id;
	Vector3 source_scale = Vector3(1, 1, 1);

	// Where the excluded meshes were when the grass was grown, and when last
	// looked at: it grows again once they have stopped somewhere new.
	uint32_t exclude_signature = 0;
	uint32_t exclude_seen = 0;
	float exclude_timer = 0.0;

	GrassBendField field;
	Ref<Image> field_image;
	Ref<ImageTexture> field_texture;
	bool field_shown = false;
	// What the material was last told, so it is only told about changes.
	Vector4 sent_field_rect;
	float sent_field_reach = -1.0;

	void _mark(int p_dirty);
	void _resource_changed(int p_dirty);
	void _set_resource(Ref<Resource> p_old, const Ref<Resource> &p_new, int p_dirty);

	MeshInstance3D *_get_mesh_instance() const;
	Transform3D _get_placement_transform() const;
	Camera3D *_get_camera() const;

	void _collect_excluded(LocalVector<MeshInstance3D *> &r_meshes) const;
	uint32_t _get_exclude_signature() const;
	void _update_excluded(float p_delta);
	void _free_chunks();
	void _load_chunk(Chunk &r_chunk);
	void _unload_chunk(Chunk &r_chunk);
	void _unload_all();
	void _hide_field();
	void _update_parent();
	void _rebuild_meshes();
	Ref<ArrayMesh> _build_clump_mesh(int p_lod) const;
	Ref<Mesh> _get_lod_mesh(int p_lod) const;
	void _update_material();
	void _apply_changes(bool p_all_at_once = false);
	void _generate();
	Vector3i _cell_of(const Vector3 &p_point) const;
	AABB _cell_box(const Vector3i &p_cell) const;
	void _grow_chunk(Chunk &r_chunk) const;
	void _grow_task(uint32_t p_index, const uint32_t *p_which);
	void _grow(const LocalVector<uint32_t> &p_which);
	void _update_chunk_transforms();
	void _update_chunk_visibility(bool p_all_at_once = false);
	void _update_interaction(float p_delta);

protected:
	void _notification(int p_what);
	static void _bind_methods();
	void _validate_property(PropertyInfo &p_property) const;

public:
	void set_exclude_meshes(const TypedArray<NodePath> &p_paths);
	TypedArray<NodePath> get_exclude_meshes() const { return exclude_meshes; }
	void set_density_map(const Ref<Texture2D> &p_texture);
	Ref<Texture2D> get_density_map() const { return density_map; }
	void set_color_map(const Ref<Texture2D> &p_texture);
	Ref<Texture2D> get_color_map() const { return color_map; }
	void set_blade_texture(const Ref<Texture2D> &p_texture);
	Ref<Texture2D> get_blade_texture() const { return blade_texture; }
	void set_normal_texture(const Ref<Texture2D> &p_texture);
	Ref<Texture2D> get_normal_texture() const { return normal_texture; }
	void set_blade_mesh(const Ref<Mesh> &p_mesh);
	Ref<Mesh> get_blade_mesh() const { return blade_mesh; }
	void set_material_override(const Ref<Material> &p_material);
	Ref<Material> get_material_override() const { return material_override; }

	// Grows the grass again now, rather than at the next frame.
	void regenerate();
	// A blast at a point, such as an explosion or a landing: a wave runs out
	// through the grass.
	void add_impulse(const Vector3 &p_position, float p_radius = 3.0, float p_strength = 1.0);
	// The lean (x, z) and trample (y) of the grass at a point.
	Vector3 get_bend_at(const Vector3 &p_position) const;
	// Grows whatever has not been grown yet to count it.
	int get_clump_count();
	int get_visible_clump_count() const;

	PackedStringArray get_configuration_warnings() const override;

	static void free_shared();

	Grass3D();
	~Grass3D();
};

#undef GRASS_PROPERTY

/**************************************************************************/
/*  blood_layer_3d.h                                                      */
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

#include "core/templates/local_vector.h"
#include "scene/3d/node_3d.h"
#include "scene/resources/material.h"
#include "scene/resources/texture.h"

class MultiMesh;
class MultiMeshInstance3D;
class Blood3D;

// What one squirt was set to, kept by its drops while they fly.
struct BloodSettings : public RefCounted {
	ObjectID emitter;
	Vector3 gravity;
	float drag = 0.0f;
	float lifetime = 1.0f;
	float streak = 0.0f;
	uint32_t collision_mask = 1;
	HashSet<RID> excluded;

	Color drop_color;
	float drop_roughness = 0.1f;
	float drop_size = 0.02f;

	Vector<Ref<Texture2D>> textures;
	Color stain_color;
	float stain_size = 0.16f;
	float stain_size_randomness = 0.5f;
	float stain_chance = 1.0f;
	float stain_wetness = 0.8f;
	float stain_bump = 1.0f;
	float stain_depth = 0.12f;
	float pool_distance = 0.0f;
	float stain_lifetime = 0.0f;
	float fade_time = 1.0f;
	int max_stains = 128;
	uint32_t cull_mask = 0xfffff;
	bool use_decals = true;
};

// One per scene, made by the first Blood3D that needs it: it flies every drop,
// draws them in one batch and keeps the stains they leave.
class BloodLayer3D : public Node3D {
	GDCLASS(BloodLayer3D, Node3D);

	struct Drop {
		Vector3 position;
		Vector3 previous;
		Vector3 velocity;
		float size = 0.0f;
		float age = 0.0f;
		Ref<BloodSettings> settings;
	};

	struct Stain {
		ObjectID node;
		ObjectID emitter;
		// What it is stuck to; null for things that never move.
		ObjectID carrier;
		Ref<Texture2D> texture;
		Ref<StandardMaterial3D> material;
		Color color;
		Vector3 position;
		Vector3 normal;
		float size = 0.0f;
		float max_size = 0.0f;
		float depth = 0.1f;
		float age = 0.0f;
		// Seconds since it last grew, for the splat-in animation.
		float since_hit = 0.0f;
		float from_size = 0.0f;
		float lifetime = 0.0f;
		float fade_time = 1.0f;
		float fading = -1.0f;
		bool decal = true;
	};

	LocalVector<Drop> drops;
	// Oldest first.
	LocalVector<Stain> stains;

	Ref<MultiMesh> multimesh;
	MultiMeshInstance3D *drawer = nullptr;
	bool drops_dirty = false;

	static Ref<Shader> drop_shader;

	void _build_drawer();
	void _simulate(double p_delta);
	void _draw_drops();
	void _update_stains(double p_delta);
	void _land(const Drop &p_drop, const Vector3 &p_position, const Vector3 &p_normal, Object *p_collider);
	bool _pool(const Ref<BloodSettings> &p_settings, const Vector3 &p_position, const Vector3 &p_normal, ObjectID p_carrier, float p_size);
	float _fit_on_surface(const Vector3 &p_position, const Basis &p_basis, float p_size, const Ref<BloodSettings> &p_settings) const;
	void _show_stain(Stain &p_stain, float p_size, float p_alpha);
	void _free_stain(Stain &p_stain);
	void _enforce_caps(ObjectID p_emitter, int p_max_stains);
	void _update_processing();

protected:
	void _notification(int p_what);

public:
	// The layer of the scene p_from is in.
	static BloodLayer3D *find(const Node *p_from, bool p_create);
	static void free_shared();

	void add_drop(const Ref<BloodSettings> &p_settings, const Vector3 &p_position, const Vector3 &p_velocity, float p_size);
	// Puts a stain on a surface. p_collider may be null; p_size of 0 takes the settings'.
	Dictionary add_stain(const Ref<BloodSettings> &p_settings, const Vector3 &p_position, const Vector3 &p_normal, float p_size, const Ref<Texture2D> &p_texture, const Vector3 &p_travel, Object *p_collider);
	void clear(ObjectID p_emitter);
	void clear_all();

	int get_drop_count(ObjectID p_emitter) const;
	int get_stain_count(ObjectID p_emitter) const;
	TypedArray<Dictionary> get_stains(ObjectID p_emitter) const;

	BloodLayer3D();
};

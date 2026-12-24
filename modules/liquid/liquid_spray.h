/**************************************************************************/
/*  liquid_spray.h                                                        */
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

#include "liquid_pool.h"

#include "core/math/random_pcg.h"
#include "core/math/vector3i.h"

// The liquid in the air: streams, splashes, and what runs down walls. Drops that fall next to each
// other pull on each other and are drawn as one surface, so a stream looks like a stream.
class LiquidSpray {
public:
	enum State : uint8_t {
		FALLING,
		RUNNING, // Down a wall.
		BEAD, // Stuck to a wall, drying.
	};

	struct Drop {
		Vector3 position;
		Vector3 velocity;
		Vector3 normal;
		Vector3 hit_position;
		Vector3 hit_normal;
		ObjectID hit_body;
		ObjectID ignore;
		float volume = 0.0f; // m^3.
		float radius = 0.0f;
		float value[6] = {};
		float age = 0.0f;
		float trail = 0.0f; // Meters until it leaves the next bead. Of a bead: how long it is.
		float stride = 0.0f;
		int look = 0; // Steps until the path has to be checked again.
		State state = FALLING;
		bool fine = false; // Too small to be part of a stream.
		bool will_hit = false;
		bool dead = false;
	};

	struct Hit {
		ObjectID body;
		Vector3 position;
		Vector3 velocity;
		float volume = 0.0f;
	};

	// For the material. One set per vertex of the stream surface.
	struct Surface {
		PackedVector3Array vertices;
		PackedVector3Array normals;
		PackedColorArray colors;
		PackedVector2Array uvs; // Heat, foam.
		PackedInt32Array indices;
		AABB bounds;
	};

	float gravity = 9.8f;
	float viscosity = 1e-6f;
	float stickiness = 0.5f; // How well drops hold together.
	float splash = 1.0f;
	float cling = 0.5f; // How much stays on a wall it hits.
	float foam = 0.5f; // How much a splash foams.
	float bead_time = 30.0f;
	int max_drops = 600;

	LocalVector<Drop> drops;
	LocalVector<Hit> hits;
	double landed = 0.0; // m^3 in the last step.
	Vector3 landed_at;
	double lost = 0.0; // m^3 that found no room, or fell out of the world.

	void clear();
	void add(const Vector3 &p_position, const Vector3 &p_velocity, float p_volume, const float *p_value, bool p_fine = false);
	void step(float p_delta, LiquidPool &r_pool, LiquidWorld *p_world);
	void scatter(const Vector3 &p_position, const Vector3 &p_push, float p_volume, int p_count, float p_spread, const float *p_value);
	double get_volume() const;
	bool has_stream() const { return streaming > 0; }
	int get_small_count() const { return small; }

	void build_surface(float p_ahead, const Vector3 &p_eye, Surface &r_surface);
	// 20 numbers each: transform, color, and heat, foam, hardness, wetness.
	int fill_small(float p_ahead, Vector<float> &r_buffer, AABB &r_bounds) const;

	static float radius_of(float p_volume) { return Math::pow(p_volume * 0.238732f, 1.0f / 3.0f); }

private:
	// A part of space around the stream, 8 samples wide. All of them are worked on at the same time.
	struct Block {
		Vector3i place;
		int touches = -1; // The first of the drops that reach into it.
		int first_vertex = 0;
		int first_index = 0;
		LocalVector<Vector3> vertices;
		LocalVector<Vector3> normals;
		LocalVector<Color> colors;
		LocalVector<Vector2> uvs;
		LocalVector<int> indices;
		float field[512];
	};
	struct Touch {
		int splat = 0;
		int next = -1;
	};
	// A drop as the surface sees it: an egg, in samples.
	struct Splat {
		Vector3 middle;
		Vector3 along;
		float inverse_across = 0.0f;
		float inverse_long = 0.0f;
		Vector3i from;
		Vector3i to;
		float value[5];
	};

	RandomPCG random;
	int streaming = 0;
	int small = 0;
	int bead_count = 0;
	LocalVector<int> grid_first;
	LocalVector<int> grid_next;
	HashMap<Vector3i, int> block_map;
	LocalVector<Block> blocks; // Kept for the next time, only the first `block_count` are in use.
	uint32_t block_count = 0;
	LocalVector<Touch> touches;
	LocalVector<Splat> splats;
	LocalVector<float> values; // What the samples carry, 5 numbers each. Only if the drops differ.
	bool mixed = false;
	float voxel = 0.01f;

	void _fill_block(uint32_t p_index, void *);
	void _cut_block(uint32_t p_index, void *);

	void _hold_together(float p_delta);
	void _land(Drop &r_drop, const Vector3 &p_position, const Vector3 &p_normal, LiquidPool &r_pool, LiquidWorld *p_world);
	void _run_down(Drop &r_drop, float p_delta, LiquidPool &r_pool, LiquidWorld *p_world);
	Vector3 _scattered();
};

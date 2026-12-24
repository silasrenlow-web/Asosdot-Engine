/**************************************************************************/
/*  liquid_pool.h                                                         */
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

#include "core/math/color.h"
#include "core/math/vector2.h"
#include "core/math/vector2i.h"
#include "core/math/vector3.h"
#include "core/object/object_id.h"
#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "core/variant/variant.h"

// The liquid that lies on things: a sparse grid of columns seen from above, each with the
// height of the ground under it and how deep the liquid is there.
//
// Columns are made as the liquid reaches them, by looking for the ground from the neighbour it
// comes from. That is all it needs to run down stairs, over curbs and ledges, through doors and
// onto several floors above each other, without anything being prepared.
//
// How it moves is the flow of a thin film: gravity pushes from high to low, and the floor holds it
// back by viscosity / depth^2. Water, oil and honey differ only in the numbers.

// How the pool looks for the ground. Hits must not include things that move about.
class LiquidWorld {
public:
	// A ray that starts inside of something solid hits only if r_inside is given, and says so there.
	virtual bool ray(const Vector3 &p_from, const Vector3 &p_to, Vector3 &r_position, Vector3 &r_normal, bool *r_inside = nullptr) = 0;
	// The same for drops in the air, which also hit what moves. r_body is null for ground and walls.
	virtual bool hit(const Vector3 &p_from, const Vector3 &p_to, ObjectID p_ignore, Vector3 &r_position, Vector3 &r_normal, ObjectID &r_body) = 0;
	virtual ~LiquidWorld() {}
};

struct LiquidFlow {
	float cell = 0.08f; // Meters.
	float gravity = 9.8f;
	float viscosity = 1e-6f; // Kinematic, m^2/s.
	float yield = 0.0f; // Yield stress / density, m^2/s^2. Below it the liquid holds its shape.
	float thickness = 0.004f; // How deep a puddle is where it stops spreading.
	float raggedness = 0.5f; // How uneven the edge of a puddle is.
	float evaporation = 0.0f; // Meters of depth per second.
	float soaking = 0.0f; // The same, only where the liquid is; leaves a stain.
	float stain = 0.0f; // How much stays to be seen where it has been.
	float stain_time = 60.0f; // Seconds until that has dried. 0 = never.
	float cooling = 0.0f; // Heat lost per second.
	float cold_viscosity = 1.0f; // How many times thicker when cold.
	float hardening = 0.0f; // Hardness gained per second when cold.
	float burn_rate = 0.0f; // Meters of depth per second.
	float burn_spread = 0.0f; // Meters per second.
	int max_cells = 20000;
};

class LiquidPool {
public:
	static constexpr int TILE = 16; // Columns along a side of a tile.
	static constexpr int BORDER = 2;
	static constexpr int TEXELS = TILE + BORDER * 2;
	static constexpr float EMPTY = 0.00002f; // Shallower than this is dry.
	static constexpr float LEDGE = 0.3f; // Liquid falls down more than this, and runs down less.

	enum {
		LINK_UNKNOWN = -1, // Nobody has looked yet.
		LINK_WALL = -2,
		LINK_LEDGE = -3,
	};

	// Everything the flow reads and writes in every step.
	struct Cell {
		float ground = 0.0f;
		float depth = 0.0f;
		float raised = 0.0f; // Pushed up by something standing in it.
		float hold = 0.0f; // Depth at which the edge stops here.
		float grip = 1.0f; // Less where the floor has been wet: liquid closes over it easily.
		float speed[2] = {}; // Over the +X and +Z side.
		float flux[2] = {}; // Depth that goes over them in this step.
		int tile = -1;
		float keep = 1.0f; // Less than 1 when more would leave than there is.
		float next_depth = 0.0f;
		float pull[2] = {}; // Change of velocity by what flowed in.
		float sill[2] = { -1e9f, -1e9f }; // Height to get over on the way to +X and +Z.
		int link[4] = { LINK_UNKNOWN, LINK_UNKNOWN, LINK_UNKNOWN, LINK_UNKNOWN }; // +X, +Z, -X, -Z.
	};

	// What the liquid carries.
	struct Load {
		float value[6] = {}; // Color (linear), heat, foam, hardness.
		float next[6] = {};
		float film = 0.0f; // The stain.
		float burning = 0.0f;
		float burn_clock = 0.0f;
		float spilled = 0.0f; // Went over a ledge, not yet enough for a drop. m^3.
		float blocked_at[4] = {}; // How high the liquid stood when a wall was found.
		int x = 0;
		int z = 0;
		int slot = 0;
		int below = -1; // Next column at the same place, on another floor.
		bool alive = false;
		uint8_t spill_side = 0;
	};
	enum { HEAT = 3,
		FOAM = 4,
		HARD = 5 };

	struct Tile {
		int x = 0;
		int z = 0;
		int count = 0;
		int awake = 0; // Steps until it falls asleep.
		float base = 0.0f; // Height the data is stored relative to.
		float lowest = 0.0f;
		float highest = 0.0f;
		float busiest = 0.0f;
		float unseen = 0.0f; // How much it changed since it was drawn.
		float deepest = 0.0f;
		float held = 0.0f; // Sum of the depths.
		bool alive = false;
		bool runs = false; // Takes part in this step.
		bool changed = true; // Has to be drawn again.
		bool wet = false;
		int slots[TILE * TILE];
	};

	struct Spill {
		Vector3 position;
		Vector3 velocity;
		float volume = 0.0f;
		float value[6] = {};
	};

	LiquidFlow flow;
	float saved_delta = 0.0f; // Calm liquid does not need every step.
	int saved_steps = 0;
	int stride = 1;

	LocalVector<Cell> cells;
	LocalVector<Load> loads;
	LocalVector<Tile> tiles;

	void clear();
	// The numbers that depend on the settings, for columns that are there already.
	void refresh();
	void step(float p_tick, LiquidWorld *p_world, float p_drop_volume, LocalVector<Spill> &r_spills);

	// The column with its ground at about this height, or -1.
	int find(const Vector3 &p_position, float p_above = 0.12f, float p_below = 0.12f) const;
	// The same, but looks for the ground and makes the column if it is not there yet.
	int reach(const Vector3 &p_position, LiquidWorld *p_world);
	// Puts liquid down around a column. The volume is in m^3; r_left is what found no room.
	void add(int p_cell, const Vector3 &p_position, float p_radius, float p_volume, const float *p_value, const Vector3 &p_velocity, LiquidWorld *p_world);
	// Takes liquid away, at most p_volume. Returns how much.
	void raise(int p_cell, float p_depth, const float *p_value);
	float take(const Vector3 &p_position, float p_radius, float p_volume);
	void pull(const Vector3 &p_position, float p_radius, float p_depth);
	// Leaves a mark without liquid: footprints, drips.
	void mark(int p_cell, float p_film, const float *p_value);
	void push(const Vector3 &p_position, float p_radius, const Vector2 &p_velocity, float p_strength);
	void wake_around(const Vector3 &p_position, float p_radius);
	void wake_all();

	bool ignite(const Vector3 &p_position, float p_radius);
	void extinguish(const Vector3 &p_position, float p_radius);

	// Looks again at the ground of some of the columns: doors open, floors break.
	void look_again(int p_count, LiquidWorld *p_world, LocalVector<Spill> &r_spills);

	Vector2 center(int p_cell) const { return Vector2((loads[p_cell].x + 0.5f) * flow.cell, (loads[p_cell].z + 0.5f) * flow.cell); }
	float surface(int p_cell) const { return cells[p_cell].ground + cells[p_cell].depth; }
	Vector2 velocity(int p_cell) const;
	double get_volume() const { return volume + spilling; }
	int get_cell_count() const { return cell_count; }
	int get_wet_count() const { return wet_count; }
	int get_burning_count() const { return burning_count; }
	bool is_full() const { return cell_count >= flow.max_cells; }

	// What the surface shader reads: three layers of TEXELS x TEXELS x 4 half floats.
	void fill_texels(int p_tile, uint16_t *r_shape, uint16_t *r_color, uint16_t *r_extra);

	void save(PackedFloat32Array &r_numbers) const;
	bool restore(const PackedFloat32Array &p_numbers);

private:
	HashMap<Vector2i, int> columns; // The first column at a place.
	HashMap<Vector2i, LocalVector<int>> tile_map;
	LocalVector<int> free_cells;
	LocalVector<int> free_tiles;
	LocalVector<int> running; // Tiles that take part in this step.
	double volume = 0.0;
	double spilling = 0.0; // Hangs on ledges, about to drop.
	int cell_count = 0;
	int wet_count = 0;
	int burning_count = 0;
	int look_cursor = 0;
	int open_cursor = 0;
	uint32_t steps = 0;
	float step_delta = 0.0f;

	int _make_cell(int p_x, int p_z, float p_ground, int p_from);
	void _free_cell(int p_cell);
	void _join(int p_a, int p_side, int p_b);
	int _find_at(int p_x, int p_z, float p_y, float p_above, float p_below) const;
	bool _open_side(int p_cell, int p_side, LiquidWorld *p_world);
	void _expand(LiquidWorld *p_world);
	void _run(void (LiquidPool::*p_pass)(uint32_t, void *));
	void _pass_speed(uint32_t p_index, void *);
	void _pass_limit(uint32_t p_index, void *);
	void _pass_gather(uint32_t p_index, void *);
	void _pass_commit(uint32_t p_index, void *);
	void _pass_carry(uint32_t p_index, void *);
	void _spill_over(float p_delta, float p_drop_volume, LocalVector<Spill> &r_spills);
	void _settle(float p_delta);
	void _burn(float p_delta);
	void _wake(int p_tile, int p_steps = 30);
	float _thickening(const Load &p_load) const;
	void _around(int p_cell, const Vector2 &p_middle, float p_radius, LiquidWorld *p_world, LocalVector<int> &r_cells);
	void _nudge(int p_cell, const Vector2 &p_velocity);
	static float _noise(int p_x, int p_z);
	float _hold_at(int p_x, int p_z) const;
};

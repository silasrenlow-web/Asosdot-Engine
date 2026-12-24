/**************************************************************************/
/*  liquid_pool.cpp                                                       */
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

#include "liquid_pool.h"

#include "core/object/worker_thread_pool.h"
#include "core/templates/hash_set.h"

static const int SIDE_X[4] = { 1, 0, -1, 0 };
static const int SIDE_Z[4] = { 0, 1, 0, -1 };
// Looking for the ground costs physics queries. More than this per step wait for the next.
static constexpr int LOOKS_PER_STEP = 260;
static constexpr int SLOW_STEPS = 8; // Drying, cooling and burning happen this seldom.

float LiquidPool::_noise(int p_x, int p_z) {
	// Smooth enough that the edge of a puddle bulges instead of fraying.
	auto at = [](int x, int z) {
		uint32_t h = uint32_t(x) * 374761393u + uint32_t(z) * 668265263u;
		h = (h ^ (h >> 13)) * 1274126177u;
		return float((h ^ (h >> 16)) & 0xffff) / 65535.0f;
	};
	const float fx = p_x / 4.0f;
	const float fz = p_z / 4.0f;
	const int x = int(Math::floor(fx));
	const int z = int(Math::floor(fz));
	const float tx = fx - x;
	const float tz = fz - z;
	const float sx = tx * tx * (3.0f - 2.0f * tx);
	const float sz = tz * tz * (3.0f - 2.0f * tz);
	return Math::lerp(Math::lerp(at(x, z), at(x + 1, z), sx), Math::lerp(at(x, z + 1), at(x + 1, z + 1), sx), sz);
}

float LiquidPool::_hold_at(int p_x, int p_z) const {
	// A puddle ends up a bit thinner than what its edge can hold back.
	return MAX(flow.thickness * 1.3f * (1.0f + (_noise(p_x, p_z) - 0.5f) * 1.4f * flow.raggedness), EMPTY * 2.0f);
}

void LiquidPool::refresh() {
	for (uint32_t i = 0; i < cells.size(); i++) {
		if (loads[i].alive) {
			cells[i].hold = _hold_at(loads[i].x, loads[i].z);
		}
	}
	wake_all();
}

void LiquidPool::clear() {
	cells.clear();
	loads.clear();
	tiles.clear();
	columns.clear();
	tile_map.clear();
	free_cells.clear();
	free_tiles.clear();
	running.clear();
	volume = 0.0;
	spilling = 0.0;
	cell_count = 0;
	wet_count = 0;
	burning_count = 0;
	look_cursor = 0;
	open_cursor = 0;
}

void LiquidPool::_wake(int p_tile, int p_steps) {
	Tile &tile = tiles[p_tile];
	tile.awake = MAX(tile.awake, p_steps);
	tile.changed = true;
}

void LiquidPool::wake_all() {
	for (uint32_t i = 0; i < tiles.size(); i++) {
		if (tiles[i].alive) {
			_wake(i);
		}
	}
}

// ---------------------------------------------------------------------------
// Columns
// ---------------------------------------------------------------------------

int LiquidPool::_find_at(int p_x, int p_z, float p_y, float p_above, float p_below) const {
	const int *first = columns.getptr(Vector2i(p_x, p_z));
	int best = -1;
	float best_off = 1e9f;
	for (int i = first ? *first : -1; i >= 0; i = loads[i].below) {
		const float off = cells[i].ground - p_y;
		if (off <= p_above && off >= -p_below && Math::abs(off) < best_off) {
			best_off = Math::abs(off);
			best = i;
		}
	}
	return best;
}

int LiquidPool::find(const Vector3 &p_position, float p_above, float p_below) const {
	return _find_at(int(Math::floor(p_position.x / flow.cell)), int(Math::floor(p_position.z / flow.cell)), p_position.y, p_above, p_below);
}

int LiquidPool::_make_cell(int p_x, int p_z, float p_ground, int p_from) {
	int index;
	if (free_cells.is_empty()) {
		index = cells.size();
		cells.push_back(Cell());
		loads.push_back(Load());
	} else {
		index = free_cells[free_cells.size() - 1];
		free_cells.resize(free_cells.size() - 1);
		cells[index] = Cell();
		loads[index] = Load();
	}
	Cell &cell = cells[index];
	Load &load = loads[index];
	cell.ground = p_ground;
	cell.hold = _hold_at(p_x, p_z);
	load.x = p_x;
	load.z = p_z;
	load.alive = true;
	for (float &b : load.blocked_at) {
		b = -1e9f;
	}
	int *first = columns.getptr(Vector2i(p_x, p_z));
	if (first) {
		load.below = *first;
		*first = index;
	} else {
		columns.insert(Vector2i(p_x, p_z), index);
	}

	// The tile it belongs to: that of the column it was found from if it has room, so that one
	// floor does not get mixed up with another.
	const Vector2i place(int(Math::floor(p_x / float(TILE))), int(Math::floor(p_z / float(TILE))));
	const int slot = (p_z - place.y * TILE) * TILE + (p_x - place.x * TILE);
	int tile_index = -1;
	if (p_from >= 0) {
		const int from_tile = cells[p_from].tile;
		if (tiles[from_tile].x == place.x && tiles[from_tile].z == place.y && tiles[from_tile].slots[slot] < 0) {
			tile_index = from_tile;
		}
	}
	LocalVector<int> &here = tile_map[place];
	if (tile_index < 0) {
		for (int t : here) {
			const Tile &tile = tiles[t];
			if (tile.slots[slot] < 0 && p_ground > tile.lowest - 0.6f && p_ground < tile.highest + 0.6f) {
				tile_index = t;
				break;
			}
		}
	}
	if (tile_index < 0) {
		if (free_tiles.is_empty()) {
			tile_index = tiles.size();
			tiles.push_back(Tile());
		} else {
			tile_index = free_tiles[free_tiles.size() - 1];
			free_tiles.resize(free_tiles.size() - 1);
			tiles[tile_index] = Tile();
		}
		Tile &tile = tiles[tile_index];
		tile.alive = true;
		tile.x = place.x;
		tile.z = place.y;
		tile.lowest = p_ground;
		tile.highest = p_ground;
		for (int &s : tile.slots) {
			s = -1;
		}
		here.push_back(tile_index);
	}
	Tile &tile = tiles[tile_index];
	tile.slots[slot] = index;
	tile.count++;
	tile.lowest = MIN(tile.lowest, p_ground);
	tile.highest = MAX(tile.highest, p_ground);
	cell.tile = tile_index;
	load.slot = slot;
	_wake(tile_index);
	cell_count++;
	return index;
}

void LiquidPool::_free_cell(int p_cell) {
	Load &load = loads[p_cell];
	spilling = MAX(spilling - load.spilled, 0.0);
	for (int side = 0; side < 4; side++) {
		const int other = cells[p_cell].link[side];
		if (other >= 0) {
			cells[other].link[(side + 2) % 4] = LINK_UNKNOWN;
			if (side >= 2) {
				cells[other].speed[side - 2] = 0.0f;
				cells[other].flux[side - 2] = 0.0f;
				cells[other].sill[side - 2] = -1e9f;
			}
		}
	}
	const Vector2i place(load.x, load.z);
	int *first = columns.getptr(place);
	if (first) {
		if (*first == p_cell) {
			if (load.below >= 0) {
				*first = load.below;
			} else {
				columns.erase(place);
			}
		} else {
			for (int i = *first; i >= 0; i = loads[i].below) {
				if (loads[i].below == p_cell) {
					loads[i].below = load.below;
					break;
				}
			}
		}
	}
	Tile &tile = tiles[cells[p_cell].tile];
	tile.slots[load.slot] = -1;
	tile.changed = true;
	if (--tile.count == 0) {
		tile.alive = false;
		LocalVector<int> *here = tile_map.getptr(Vector2i(tile.x, tile.z));
		if (here) {
			here->erase(cells[p_cell].tile);
			if (here->is_empty()) {
				tile_map.erase(Vector2i(tile.x, tile.z));
			}
		}
		free_tiles.push_back(cells[p_cell].tile);
	}
	load.alive = false;
	cells[p_cell] = Cell();
	free_cells.push_back(p_cell);
	cell_count--;
}

void LiquidPool::_join(int p_a, int p_side, int p_b) {
	cells[p_a].link[p_side] = p_b;
	cells[p_b].link[(p_side + 2) % 4] = p_a;
}

// Looks over one side of a column for the ground there. Returns whether it asked the world.
bool LiquidPool::_open_side(int p_cell, int p_side, LiquidWorld *p_world) {
	const Vector2 here = center(p_cell);
	const Vector2 there = here + Vector2(SIDE_X[p_side], SIDE_Z[p_side]) * flow.cell;
	const float ground = cells[p_cell].ground;
	const float top = surface(p_cell);
	// A little further on both ends, or a wall exactly at the middle of a column would be missed.
	const Vector2 more = Vector2(SIDE_X[p_side], SIDE_Z[p_side]) * (flow.cell * 0.1f);
	Vector3 position;
	Vector3 normal;
	bool inside = false;

	// First just above the ground, then over the liquid: that tells a curb it flows over.
	const float low = ground + 0.012f;
	const float high = MAX(top + 0.004f, low);
	float from = low;
	bool curb = false;
	auto blocked = [&](float p_height) {
		return p_world->ray(Vector3(here.x - more.x, p_height, here.y - more.y), Vector3(there.x + more.x, p_height, there.y + more.y), position, normal, &inside);
	};
	if (blocked(low)) {
		curb = true;
		from = high;
		if (high < low + 0.003f || blocked(high)) {
			cells[p_cell].link[p_side] = LINK_WALL;
			loads[p_cell].blocked_at[p_side] = top;
			return true;
		}
	}
	if (!p_world->ray(Vector3(there.x, from, there.y), Vector3(there.x, ground - LEDGE, there.y), position, normal, &inside)) {
		cells[p_cell].link[p_side] = LINK_LEDGE;
		return true;
	}
	if (inside) {
		cells[p_cell].link[p_side] = LINK_WALL;
		loads[p_cell].blocked_at[p_side] = top;
		return true;
	}
	const int x = loads[p_cell].x + SIDE_X[p_side];
	const int z = loads[p_cell].z + SIDE_Z[p_side];
	int other = _find_at(x, z, position.y, 0.04f, 0.04f);
	if (other < 0) {
		if (is_full()) {
			return true; // Stays unknown: it stops here until there is room again.
		}
		other = _make_cell(x, z, position.y, p_cell);
	}
	_join(p_cell, p_side, other);
	// A thin wall between two low grounds is still in the way when the liquid has sunk.
	const int owner = p_side < 2 ? p_cell : other;
	cells[owner].sill[p_side % 2] = curb && position.y < from - 0.03f ? from - 0.004f : -1e9f;
	cells[owner].speed[p_side % 2] = 0.0f;
	return true;
}

int LiquidPool::reach(const Vector3 &p_position, LiquidWorld *p_world) {
	// The middle of the column may be behind a thin wall that the liquid landed in front of.
	auto apart = [&](const Vector2 &p_middle) {
		Vector2 way = p_middle - Vector2(p_position.x, p_position.z);
		if (way.length_squared() < flow.cell * flow.cell * 0.01f) {
			return false;
		}
		way += way.normalized() * (flow.cell * 0.1f);
		const Vector3 from = p_position + Vector3(0, 0.03f, 0);
		Vector3 position;
		Vector3 normal;
		return p_world->ray(from, from + Vector3(way.x, 0, way.y), position, normal);
	};
	int index = find(p_position, 0.05f, 0.05f);
	if (index >= 0 && !apart(center(index))) {
		return index;
	}
	if (index < 0 && is_full()) {
		return -1;
	}
	// The ground in the middle of the column, which is not quite where the drop landed. On an edge
	// there may be none, then the column next to it has to do.
	const float fx = p_position.x / flow.cell;
	const float fz = p_position.z / flow.cell;
	const int x = int(Math::floor(fx));
	const int z = int(Math::floor(fz));
	const int beside_x = fx - x < 0.5f ? -1 : 1;
	const int beside_z = fz - z < 0.5f ? -1 : 1;
	const int tries[6][2] = { { 0, 0 }, { -beside_x, 0 }, { 0, -beside_z }, { beside_x, 0 }, { 0, beside_z }, { -beside_x, -beside_z } };
	for (const int *offset : tries) {
		const Vector3 middle((x + offset[0] + 0.5f) * flow.cell, p_position.y, (z + offset[1] + 0.5f) * flow.cell);
		if (apart(Vector2(middle.x, middle.z))) {
			continue;
		}
		Vector3 position;
		Vector3 normal;
		if (p_world->ray(middle + Vector3(0, 0.08f, 0), middle - Vector3(0, 0.12f, 0), position, normal)) {
			index = _find_at(x + offset[0], z + offset[1], position.y, 0.04f, 0.04f);
			return index >= 0 || is_full() ? index : _make_cell(x + offset[0], z + offset[1], position.y, -1);
		}
	}
	return -1;
}

// The columns around one that liquid can get to from it, so nothing passes through a wall.
void LiquidPool::_around(int p_cell, const Vector2 &p_middle, float p_radius, LiquidWorld *p_world, LocalVector<int> &r_cells) {
	r_cells.clear();
	r_cells.push_back(p_cell);
	HashSet<int> seen;
	seen.insert(p_cell);
	for (uint32_t i = 0; i < r_cells.size() && r_cells.size() < 4000; i++) {
		for (int side = 0; side < 4; side++) {
			const int from = r_cells[i];
			const Vector2 there = center(from) + Vector2(SIDE_X[side], SIDE_Z[side]) * flow.cell;
			if (there.distance_squared_to(p_middle) > p_radius * p_radius) {
				continue;
			}
			if (cells[from].link[side] == LINK_UNKNOWN && p_world) {
				_open_side(from, side, p_world);
			}
			const int next = cells[from].link[side];
			if (next >= 0 && !seen.has(next)) {
				seen.insert(next);
				r_cells.push_back(next);
			}
		}
	}
}

void LiquidPool::_nudge(int p_cell, const Vector2 &p_velocity) {
	Cell &cell = cells[p_cell];
	for (int axis = 0; axis < 2; axis++) {
		const float half = p_velocity[axis] * 0.5f;
		if (cell.link[axis] >= 0) {
			cell.speed[axis] += half;
		}
		if (cell.link[axis + 2] >= 0) {
			cells[cell.link[axis + 2]].speed[axis] += half;
		}
	}
}

void LiquidPool::add(int p_cell, const Vector3 &p_position, float p_radius, float p_volume, const float *p_value, const Vector3 &p_velocity, LiquidWorld *p_world) {
	if (p_volume <= 0.0f || p_cell < 0) {
		return;
	}
	LocalVector<int> around;
	const Vector2 middle(p_position.x, p_position.z);
	_around(p_cell, middle, p_radius, p_world, around);
	LocalVector<float> weights;
	weights.resize(around.size());
	float total = 0.0f;
	const float reach_squared = MAX(p_radius * p_radius, flow.cell * flow.cell);
	for (uint32_t i = 0; i < around.size(); i++) {
		weights[i] = MAX(1.0f - center(around[i]).distance_squared_to(middle) / (reach_squared * 1.2f), 0.05f);
		total += weights[i];
	}
	const float depth = p_volume / (flow.cell * flow.cell);
	for (uint32_t i = 0; i < around.size(); i++) {
		Cell &cell = cells[around[i]];
		Load &load = loads[around[i]];
		const float more = depth * weights[i] / total;
		const float share = more / (cell.depth + more);
		cell.depth += more;
		for (int k = 0; k < 6; k++) {
			load.value[k] += (p_value[k] - load.value[k]) * share;
		}
		// Falling liquid is pushed aside by what comes after it.
		const Vector2 off = center(around[i]) - middle;
		const float distance = off.length();
		Vector2 velocity_there(p_velocity.x, p_velocity.z);
		if (distance > 0.001f) {
			velocity_there += off * (MAX(-p_velocity.y, 0.0f) * 0.45f / MAX(distance, flow.cell));
		}
		_nudge(around[i], (velocity_there - velocity(around[i])) * share);
		tiles[cell.tile].held += more;
		_wake(cell.tile);
	}
	volume += p_volume;
}

// More liquid in one column, exactly there.
void LiquidPool::raise(int p_cell, float p_depth, const float *p_value) {
	Cell &cell = cells[p_cell];
	Load &load = loads[p_cell];
	const float share = p_depth / (cell.depth + p_depth);
	cell.depth += p_depth;
	for (int k = 0; k < 6; k++) {
		load.value[k] += (p_value[k] - load.value[k]) * share;
	}
	tiles[cell.tile].held += p_depth;
	_wake(cell.tile);
	volume += p_depth * flow.cell * flow.cell;
}

float LiquidPool::take(const Vector3 &p_position, float p_radius, float p_volume) {
	const int reach_cells = int(Math::ceil(p_radius / flow.cell));
	const int cx = int(Math::floor(p_position.x / flow.cell));
	const int cz = int(Math::floor(p_position.z / flow.cell));
	const float area = flow.cell * flow.cell;
	LocalVector<int> near;
	float there = 0.0f;
	for (int z = cz - reach_cells; z <= cz + reach_cells; z++) {
		for (int x = cx - reach_cells; x <= cx + reach_cells; x++) {
			const int i = _find_at(x, z, p_position.y, 0.3f, 0.6f);
			if (i >= 0 && cells[i].depth > 0.0f && center(i).distance_to(Vector2(p_position.x, p_position.z)) <= p_radius + flow.cell * 0.5f) {
				near.push_back(i);
				there += cells[i].depth * area;
			}
		}
	}
	if (there <= 0.0f) {
		return 0.0f;
	}
	const float part = MIN(p_volume / there, 1.0f);
	for (int i : near) {
		tiles[cells[i].tile].held -= cells[i].depth * part;
		cells[i].depth -= cells[i].depth * part;
		_wake(cells[i].tile);
	}
	const float taken = there * part;
	volume = MAX(volume - taken, 0.0);
	return taken;
}

// Makes the liquid run towards a place, as if the floor sloped to it.
void LiquidPool::pull(const Vector3 &p_position, float p_radius, float p_depth) {
	const int reach_cells = int(Math::ceil(p_radius / flow.cell));
	const int cx = int(Math::floor(p_position.x / flow.cell));
	const int cz = int(Math::floor(p_position.z / flow.cell));
	for (int z = cz - reach_cells; z <= cz + reach_cells; z++) {
		for (int x = cx - reach_cells; x <= cx + reach_cells; x++) {
			const int i = _find_at(x, z, p_position.y, 0.3f, 0.6f);
			const float off = i >= 0 ? center(i).distance_to(Vector2(p_position.x, p_position.z)) : p_radius;
			if (off < p_radius) {
				cells[i].raised = MIN(cells[i].raised, -p_depth * (1.0f - off / p_radius));
				if (cells[i].depth > EMPTY) {
					_wake(cells[i].tile, 6);
				}
			}
		}
	}
}

void LiquidPool::mark(int p_cell, float p_film, const float *p_value) {
	Load &load = loads[p_cell];
	if (cells[p_cell].depth <= EMPTY) {
		for (int k = 0; k < 6; k++) {
			load.value[k] = p_value[k];
		}
	}
	load.film = MAX(load.film, p_film);
	tiles[cells[p_cell].tile].changed = true;
}

void LiquidPool::push(const Vector3 &p_position, float p_radius, const Vector2 &p_velocity, float p_strength) {
	const int reach_cells = int(Math::ceil(p_radius / flow.cell));
	const int cx = int(Math::floor(p_position.x / flow.cell));
	const int cz = int(Math::floor(p_position.z / flow.cell));
	for (int z = cz - reach_cells; z <= cz + reach_cells; z++) {
		for (int x = cx - reach_cells; x <= cx + reach_cells; x++) {
			const int i = _find_at(x, z, p_position.y, 0.3f, 0.6f);
			if (i < 0 || cells[i].depth <= EMPTY) {
				continue;
			}
			const float off = center(i).distance_to(Vector2(p_position.x, p_position.z));
			if (off < p_radius) {
				_nudge(i, (p_velocity - velocity(i)) * (p_strength * (1.0f - off / p_radius)));
				_wake(cells[i].tile);
			}
		}
	}
}

void LiquidPool::wake_around(const Vector3 &p_position, float p_radius) {
	const float size = flow.cell * TILE;
	for (uint32_t i = 0; i < tiles.size(); i++) {
		const Tile &tile = tiles[i];
		if (tile.alive && p_position.x > tile.x * size - p_radius && p_position.x < (tile.x + 1) * size + p_radius && p_position.z > tile.z * size - p_radius && p_position.z < (tile.z + 1) * size + p_radius) {
			_wake(i);
		}
	}
}

Vector2 LiquidPool::velocity(int p_cell) const {
	const Cell &cell = cells[p_cell];
	Vector2 result;
	for (int axis = 0; axis < 2; axis++) {
		const int before = cell.link[axis + 2];
		result[axis] = (cell.speed[axis] + (before >= 0 ? cells[before].speed[axis] : 0.0f)) * 0.5f;
	}
	return result;
}

void LiquidPool::look_again(int p_count, LiquidWorld *p_world, LocalVector<Spill> &r_spills) {
	if (cells.is_empty()) {
		return;
	}
	const uint32_t size = cells.size();
	uint32_t seen = 0;
	while (p_count > 0 && seen < size) {
		look_cursor = (look_cursor + 1) % size;
		seen++;
		const int i = look_cursor;
		if (!loads[i].alive) {
			continue;
		}
		p_count--;
		const Vector2 middle = center(i);
		const float above = cells[i].ground + MAX(cells[i].depth, 0.0f) + 0.06f;
		Vector3 position;
		Vector3 normal;
		bool moved = false;
		bool inside = false;
		const bool found = p_world->ray(Vector3(middle.x, above, middle.y), Vector3(middle.x, cells[i].ground - LEDGE, middle.y), position, normal, &inside);
		if (inside) {
			continue; // Something was put on top of it.
		}
		if (!found) {
			// The ground is gone: what lay on it falls.
			if (cells[i].depth > EMPTY || loads[i].spilled > 0.0f) {
				Spill spill;
				spill.position = Vector3(middle.x, cells[i].ground, middle.y);
				spill.volume = cells[i].depth * flow.cell * flow.cell;
				for (int k = 0; k < 6; k++) {
					spill.value[k] = loads[i].value[k];
				}
				r_spills.push_back(spill);
				tiles[cells[i].tile].held -= cells[i].depth;
				volume = MAX(volume - spill.volume, 0.0);
				spill.volume += loads[i].spilled;
			}
			for (int side = 0; side < 4; side++) {
				if (cells[i].link[side] >= 0) {
					_wake(cells[cells[i].link[side]].tile);
				}
			}
			_free_cell(i);
			continue;
		}
		if (Math::abs(position.y - cells[i].ground) > 0.015f) {
			cells[i].ground = position.y;
			Tile &tile = tiles[cells[i].tile];
			tile.lowest = MIN(tile.lowest, position.y);
			tile.highest = MAX(tile.highest, position.y);
			moved = true;
		}
		for (int side = 0; side < 4; side++) {
			// Walls and ledges are looked at again when there is liquid to go there.
			if (cells[i].link[side] == LINK_WALL || cells[i].link[side] == LINK_LEDGE) {
				if (cells[i].depth > EMPTY) {
					_open_side(i, side, p_world);
					moved = moved || cells[i].link[side] >= 0;
				} else {
					cells[i].link[side] = LINK_UNKNOWN;
				}
			}
		}
		if (moved) {
			_wake(cells[i].tile);
		}
	}
}

// ---------------------------------------------------------------------------
// Flowing
// ---------------------------------------------------------------------------

float LiquidPool::_thickening(const Load &p_load) const {
	float factor = 1.0f;
	if (flow.cold_viscosity != 1.0f && p_load.value[HEAT] < 1.0f) {
		factor = Math::pow(flow.cold_viscosity, 1.0f - MAX(p_load.value[HEAT], 0.0f));
	}
	if (p_load.value[HARD] > 0.001f) {
		const float hard = p_load.value[HARD];
		factor *= 1.0f + hard * hard * 5000.0f;
	}
	return factor;
}

void LiquidPool::_pass_speed(uint32_t p_index, void *) {
	const Tile &tile = tiles[running[p_index]];
	const float dt = step_delta;
	const float width = flow.cell;
	const float fastest = 0.4f * width / dt;
	const bool thickens = flow.cooling > 0.0f || flow.hardening > 0.0f;
	for (int i : tile.slots) {
		if (i < 0) {
			continue;
		}
		Cell &a = cells[i];
		for (int axis = 0; axis < 2; axis++) {
			const int j = a.link[axis];
			if (j < 0) {
				a.speed[axis] = 0.0f;
				a.flux[axis] = 0.0f;
				continue;
			}
			const Cell &b = cells[j];
			if (b.tile != a.tile && !tiles[b.tile].runs) {
				// At rest. If something really happens here it is woken up for the next step.
				a.flux[axis] = 0.0f;
				continue;
			}
			if (a.depth <= EMPTY && b.depth <= EMPTY) {
				a.speed[axis] = 0.0f;
				a.flux[axis] = 0.0f;
				continue;
			}
			const float slope = (a.ground + a.depth + a.raised - b.ground - b.depth - b.raised) / width;
			const float wanted = a.speed[axis] + dt * flow.gravity * slope;
			const bool forward = wanted > 0.0f;
			const Cell &up = forward ? a : b;
			const Cell &down = forward ? b : a;
			const float sill = MAX(MAX(a.ground, b.ground), a.sill[axis]);
			float deep = MIN(up.depth, up.ground + up.depth - sill);
			if (deep <= EMPTY) {
				a.speed[axis] = 0.0f;
				a.flux[axis] = 0.0f;
				continue;
			}
			const float drop = MAX(up.ground + up.raised - down.ground - down.raised, 0.0f);
			// The edge of a puddle: surface tension holds it. It gives way where the edge curves
			// inwards, so gaps close and corners become round.
			static const float ROUNDING[5] = { 1.0f, 1.0f, 0.93f, 0.55f, 0.1f };
			int wet_sides = 4;
			if (down.depth < down.hold * 0.3f) {
				wet_sides = 0;
				for (int link : down.link) {
					wet_sides += link >= 0 && cells[link].depth > cells[link].hold * 0.5f;
				}
			}
			if (down.depth < down.hold * 0.3f && up.depth + drop < up.hold * ROUNDING[wet_sides] * down.grip) {
				a.speed[axis] = 0.0f;
				a.flux[axis] = 0.0f;
				continue;
			}
			float viscosity = flow.viscosity;
			if (thickens) {
				const Load &load = loads[forward ? i : j];
				if (load.value[HARD] > 0.97f) {
					a.speed[axis] = 0.0f;
					a.flux[axis] = 0.0f;
					continue;
				}
				viscosity *= _thickening(load);
			}
			float speed = wanted;
			// A thin layer sticks to the floor, and comes to rest before it is quite level.
			float hold = dt * flow.gravity * up.hold * 0.09f / width * CLAMP(2.0f - deep / up.hold, 0.0f, 1.0f);
			if (flow.yield > 0.0f) {
				hold += dt * flow.yield / deep;
			}
			if (hold > 0.0f && speed != 0.0f) {
				// What holds it acts against the direction it moves in, not on each axis by itself:
				// otherwise thick liquid would spread in the shape of a diamond.
				const int across = 1 - axis;
				const float ahead = a.link[across] >= 0 ? cells[a.link[across]].ground + cells[a.link[across]].depth : a.ground + a.depth;
				const float behind = a.link[across + 2] >= 0 ? cells[a.link[across + 2]].ground + cells[a.link[across + 2]].depth : a.ground + a.depth;
				const float other = (behind - ahead) / (2.0f * width) * flow.gravity * dt;
				const float share = Math::abs(speed) / Math::sqrt(speed * speed + other * other);
				speed = Math::abs(speed) <= hold * share ? 0.0f : speed - SIGN(speed) * hold * share;
			}
			// The floor, turbulence, and what breaking waves lose.
			speed /= 1.0f + dt * (0.45f + 3.0f * viscosity / (deep * deep) + 0.012f * Math::abs(speed) / deep);
			speed = CLAMP(speed, -fastest, fastest);
			a.speed[axis] = speed;
			// The last of it sticks to the floor.
			deep = MAX(deep - up.hold * 0.1f, 0.0f);
			a.flux[axis] = speed * deep * dt / width;
		}
	}
}

void LiquidPool::_pass_limit(uint32_t p_index, void *) {
	const Tile &tile = tiles[running[p_index]];
	for (int i : tile.slots) {
		if (i < 0) {
			continue;
		}
		Cell &cell = cells[i];
		float out = MAX(cell.flux[0], 0.0f) + MAX(cell.flux[1], 0.0f);
		for (int axis = 0; axis < 2; axis++) {
			const int before = cell.link[axis + 2];
			if (before >= 0) {
				out += MAX(-cells[before].flux[axis], 0.0f);
			}
		}
		cell.keep = out > cell.depth && out > 0.0f ? cell.depth / out : 1.0f;
	}
}

void LiquidPool::_pass_gather(uint32_t p_index, void *) {
	const Tile &tile = tiles[running[p_index]];
	for (int i : tile.slots) {
		if (i < 0) {
			continue;
		}
		Cell &cell = cells[i];
		Load &load = loads[i];
		float left = cell.depth;
		float arrived = 0.0f;
		float carried[6] = {};
		const Vector2 own = velocity(i);
		Vector2 momentum;
		for (int side = 0; side < 4; side++) {
			const int other = cell.link[side];
			if (other < 0) {
				continue;
			}
			const float over = side < 2 ? cell.flux[side] : -cells[other].flux[side - 2];
			if (over > 0.0f) {
				left -= over * cell.keep;
			} else if (over < 0.0f) {
				const float in = -over * cells[other].keep;
				arrived += in;
				for (int k = 0; k < 6; k++) {
					carried[k] += loads[other].value[k] * in;
				}
				momentum += velocity(other) * in;
			}
		}
		left = MAX(left, 0.0f);
		const float total = left + arrived;
		cell.next_depth = total;
		if (arrived > 0.0f && total > EMPTY) {
			for (int k = 0; k < 6; k++) {
				load.next[k] = (load.value[k] * left + carried[k]) / total;
			}
			const Vector2 change = (own * left + momentum) / total - own;
			cell.pull[0] = change.x;
			cell.pull[1] = change.y;
		} else {
			for (int k = 0; k < 6; k++) {
				load.next[k] = load.value[k];
			}
			cell.pull[0] = 0.0f;
			cell.pull[1] = 0.0f;
		}
	}
}

void LiquidPool::_pass_commit(uint32_t p_index, void *) {
	Tile &tile = tiles[running[p_index]];
	float busiest = 0.0f;
	float deepest = 0.0f;
	float held = 0.0f;
	float lowest = 1e9f;
	float highest = -1e9f;
	for (int i : tile.slots) {
		if (i < 0) {
			continue;
		}
		Cell &cell = cells[i];
		Load &load = loads[i];
		lowest = MIN(lowest, cell.ground);
		highest = MAX(highest, cell.ground + cell.next_depth);
		busiest = MAX(busiest, Math::abs(cell.next_depth - cell.depth));
		cell.depth = cell.next_depth;
		if (cell.depth > cell.hold * 0.5f) {
			cell.grip = 0.35f;
		}
		deepest = MAX(deepest, cell.depth);
		held += cell.depth;
		for (int k = 0; k < 6; k++) {
			load.value[k] = load.next[k];
		}
	}
	tile.busiest = MAX(tile.busiest, busiest);
	tile.deepest = deepest;
	tile.held = held;
	tile.lowest = lowest;
	tile.highest = highest;
}

void LiquidPool::_pass_carry(uint32_t p_index, void *) {
	const Tile &tile = tiles[running[p_index]];
	for (int i : tile.slots) {
		if (i < 0) {
			continue;
		}
		Cell &cell = cells[i];
		for (int axis = 0; axis < 2; axis++) {
			const int other = cell.link[axis];
			if (other >= 0 && cell.speed[axis] != 0.0f) {
				cell.speed[axis] += (cell.pull[axis] + cells[other].pull[axis]) * 0.45f;
			}
		}
	}
}

void LiquidPool::_run(void (LiquidPool::*p_pass)(uint32_t, void *)) {
	const int count = running.size();
	// Waking the other threads is not worth it for a puddle.
	if (count < 12) {
		for (int i = 0; i < count; i++) {
			(this->*p_pass)(i, nullptr);
		}
		return;
	}
	const WorkerThreadPool::GroupID group = WorkerThreadPool::get_singleton()->add_template_group_task(this, p_pass, (void *)nullptr, count, -1, true, SNAME("Liquid3D"));
	WorkerThreadPool::get_singleton()->wait_for_group_task_completion(group);
}

void LiquidPool::_expand(LiquidWorld *p_world) {
	const uint32_t count = running.size();
	if (count == 0) {
		return;
	}
	int looks = 0;
	open_cursor = (open_cursor + 1) % count;
	for (uint32_t n = 0; n < count; n++) {
		const int t = running[(open_cursor + n) % count];
		for (int s = 0; s < TILE * TILE; s++) {
			const int i = tiles[t].slots[s];
			if (i < 0 || cells[i].depth <= cells[i].hold * 0.35f) {
				continue;
			}
			for (int side = 0; side < 4; side++) {
				const int link = cells[i].link[side];
				if (link == LINK_UNKNOWN || (link == LINK_WALL && surface(i) > loads[i].blocked_at[side] + 0.01f)) {
					looks += _open_side(i, side, p_world);
				}
			}
			if (looks > LOOKS_PER_STEP) {
				open_cursor = (open_cursor + n) % count;
				return;
			}
		}
	}
}

void LiquidPool::_spill_over(float p_delta, float p_drop_volume, LocalVector<Spill> &r_spills) {
	const float area = flow.cell * flow.cell;
	for (int t : running) {
		for (int i : tiles[t].slots) {
			if (i < 0 || cells[i].depth <= cells[i].hold * 0.5f) {
				continue;
			}
			Cell &cell = cells[i];
			for (int side = 0; side < 4; side++) {
				if (cell.link[side] != LINK_LEDGE) {
					continue;
				}
				Load &load = loads[i];
				const float deep = cell.depth - cell.hold * 0.4f;
				float speed = 0.7f * Math::sqrt(flow.gravity * deep);
				const float viscosity = flow.viscosity * _thickening(load);
				speed = MIN(speed, flow.gravity * deep * deep / (3.0f * viscosity + 1e-9f));
				if (load.value[HARD] > 0.97f) {
					speed = 0.0f;
				}
				const float gone = MIN(deep * speed * p_delta / flow.cell, deep * 0.5f);
				if (gone <= 0.0f) {
					continue;
				}
				cell.depth -= gone;
				tiles[t].held -= gone;
				tiles[t].busiest = MAX(tiles[t].busiest, gone);
				volume -= gone * area;
				load.spilled += gone * area;
				spilling += gone * area;
				// Now and then a small drop: a trickle must not wait forever.
				if (load.spilled >= p_drop_volume || (load.spilled >= p_drop_volume * 0.1f && (steps + uint32_t(i) * 7) % 23 == 0)) {
					const Vector2 middle = center(i);
					Spill spill;
					spill.position = Vector3(middle.x + SIDE_X[side] * flow.cell * 1.02f, cell.ground + cell.depth * 0.5f, middle.y + SIDE_Z[side] * flow.cell * 1.02f);
					spill.velocity = Vector3(SIDE_X[side], 0, SIDE_Z[side]) * MIN(speed, 2.0f);
					spill.volume = load.spilled;
					for (int k = 0; k < 6; k++) {
						spill.value[k] = load.value[k];
					}
					r_spills.push_back(spill);
					spilling -= load.spilled;
					load.spilled = 0.0f;
				}
			}
		}
	}
}

// Falling asleep, and everything slow: drying, soaking in, cooling, hardening.
void LiquidPool::_settle(float p_delta) {
	// How fast the surface may still rise or sink when it counts as being at rest, in m/s.
	const float quiet = 1.2e-4f + flow.thickness * 0.06f;
	const float to_speed = 1.0f / MAX(step_delta, 0.0001f);
	float liveliest = 0.0f;
	const float slow_delta = p_delta * SLOW_STEPS;
	const float area = flow.cell * flow.cell;
	double total = 0.0;
	int wet_total = 0;
	int burning_total = 0;
	for (uint32_t t = 0; t < tiles.size(); t++) {
		if (!tiles[t].alive) {
			continue;
		}
		const float speed = tiles[t].busiest * to_speed;
		liveliest = MAX(liveliest, speed);
		if (speed > quiet + tiles[t].deepest * 0.012f) {
			// What is next to it may have to move as well.
			for (int i : tiles[t].slots) {
				if (i < 0 || cells[i].depth <= EMPTY) {
					continue;
				}
				for (int link : cells[i].link) {
					if (link >= 0 && cells[link].tile != int(t)) {
						Tile &next = tiles[cells[link].tile];
						next.awake = MAX(next.awake, 6);
					}
				}
			}
			tiles[t].awake = MAX(tiles[t].awake, 30);
		}
		if (tiles[t].awake > 0) {
			tiles[t].awake--;
			// Drawn again when there is something new to see, and once more when it comes to rest.
			tiles[t].unseen += tiles[t].busiest;
			if (tiles[t].unseen > 4e-5f || tiles[t].awake == 0) {
				tiles[t].changed = true;
			}
		}
		tiles[t].busiest = 0.0f;

		if ((steps + t) % SLOW_STEPS == 0) {
			bool any = false;
			float held = 0.0f;
			int wet_here = 0;
			const bool gone_quiet = tiles[t].awake <= 1;
			for (int s = 0; s < TILE * TILE; s++) {
				const int i = tiles[t].slots[s];
				if (i < 0) {
					continue;
				}
				Cell &cell = cells[i];
				Load &load = loads[i];
				if (load.spilled > 0.0f && gone_quiet) {
					// It stopped running over: what hung there belongs to the puddle again.
					cell.depth += load.spilled / area;
					spilling -= load.spilled;
					load.spilled = 0.0f;
				}
				if (cell.depth > 0.0f) {
					const float shown = CLAMP(cell.depth / (cell.hold * 0.5f), 0.0f, 1.0f) * flow.stain;
					load.film = MAX(load.film, shown);
					const float hard = load.value[HARD];
					const float lost = (flow.evaporation + flow.soaking) * slow_delta * (1.0f - hard);
					if (lost > 0.0f) {
						cell.depth = MAX(cell.depth - lost, 0.0f);
						any = true;
					}
					if (flow.cooling > 0.0f && load.value[HEAT] > 0.0f) {
						// Thin liquid cools faster.
						load.value[HEAT] = MAX(load.value[HEAT] - flow.cooling * slow_delta * CLAMP(0.03f / (cell.depth + 0.01f), 0.4f, 2.0f), 0.0f);
						any = true;
					}
					if (flow.hardening > 0.0f && hard < 1.0f && (flow.cooling <= 0.0f || load.value[HEAT] < 0.35f)) {
						load.value[HARD] = MIN(hard + flow.hardening * slow_delta, 1.0f);
						any = true;
					}
					if (load.value[FOAM] > 0.0f) {
						load.value[FOAM] = MAX(load.value[FOAM] - slow_delta * (0.25f + load.value[FOAM]), 0.0f);
						any = true;
					}
				} else if (load.film > 0.0f && flow.stain_time > 0.0f) {
					load.film = MAX(load.film - slow_delta / flow.stain_time, 0.0f);
					any = true;
				}
				held += cell.depth;
				wet_here += cell.depth > EMPTY;
				if (cell.depth <= EMPTY && load.film <= 0.002f) {
					// Nothing left to see. It goes once nothing around it needs it.
					bool needed = false;
					for (int link : cell.link) {
						needed = needed || (link >= 0 && cells[link].depth > EMPTY);
					}
					if (!needed) {
						held -= cell.depth;
						_free_cell(i);
						if (!tiles[t].alive) {
							break;
						}
					}
				}
			}
			if (!tiles[t].alive) {
				continue;
			}
			tiles[t].held = held;
			tiles[t].wet = wet_here > 0;
			if (any) {
				tiles[t].changed = true;
			}
		}
		total += double(tiles[t].held) * area;
	}
	volume = total;
	stride = liveliest > 0.004f || burning_count > 0 ? 1 : (liveliest > 0.0008f ? 2 : 3);
	// Counted now and then: only shown to people.
	if (steps % 15 == 0) {
		for (uint32_t i = 0; i < cells.size(); i++) {
			if (loads[i].alive) {
				wet_total += cells[i].depth > EMPTY;
				burning_total += loads[i].burning > 0.0f;
			}
		}
		wet_count = wet_total;
		burning_count = burning_total;
	}
}

void LiquidPool::step(float p_tick, LiquidWorld *p_world, float p_drop_volume, LocalVector<Spill> &r_spills) {
	saved_delta += p_tick;
	if (++saved_steps < stride) {
		return;
	}
	const float p_delta = saved_delta;
	saved_delta = 0.0f;
	saved_steps = 0;
	steps++;
	running.clear();
	float deepest = 0.0f;
	for (uint32_t t = 0; t < tiles.size(); t++) {
		Tile &tile = tiles[t];
		const bool ran = tile.runs;
		tile.runs = tile.alive && tile.awake > 0;
		if (tile.runs) {
			running.push_back(t);
			deepest = MAX(deepest, tile.deepest);
		} else if (ran && tile.alive) {
			for (int i : tile.slots) {
				if (i >= 0) {
					cells[i].speed[0] = cells[i].speed[1] = 0.0f;
					cells[i].flux[0] = cells[i].flux[1] = 0.0f;
				}
			}
		}
	}
	if (!running.is_empty()) {
		_expand(p_world);
		// Waves in deep liquid outrun a column in one step.
		const int substeps = CLAMP(int(Math::ceil(Math::sqrt(flow.gravity * deepest) * p_delta / (flow.cell * 0.5f))), 1, 4);
		step_delta = p_delta / substeps;
		for (int n = 0; n < substeps; n++) {
			_run(&LiquidPool::_pass_speed);
			_run(&LiquidPool::_pass_limit);
			_run(&LiquidPool::_pass_gather);
			_run(&LiquidPool::_pass_commit);
			if (flow.viscosity < 0.002f) {
				_run(&LiquidPool::_pass_carry);
			}
		}
		_spill_over(p_delta, p_drop_volume, r_spills);
	}
	if (flow.burn_rate > 0.0f && burning_count > 0 && steps % 4 == 0) {
		_burn(p_delta * 4.0f);
	}
	_settle(p_delta);
}

// ---------------------------------------------------------------------------
// Burning
// ---------------------------------------------------------------------------

bool LiquidPool::ignite(const Vector3 &p_position, float p_radius) {
	const int reach_cells = int(Math::ceil(p_radius / flow.cell));
	const int cx = int(Math::floor(p_position.x / flow.cell));
	const int cz = int(Math::floor(p_position.z / flow.cell));
	bool lit = false;
	for (int z = cz - reach_cells; z <= cz + reach_cells; z++) {
		for (int x = cx - reach_cells; x <= cx + reach_cells; x++) {
			const int i = _find_at(x, z, p_position.y, 0.3f, 0.6f);
			if (i >= 0 && cells[i].depth > EMPTY * 4.0f && center(i).distance_to(Vector2(p_position.x, p_position.z)) <= p_radius && loads[i].burning <= 0.0f) {
				loads[i].burning = 0.01f;
				loads[i].burn_clock = 0.0f;
				burning_count++;
				lit = true;
			}
		}
	}
	return lit;
}

void LiquidPool::extinguish(const Vector3 &p_position, float p_radius) {
	for (uint32_t i = 0; i < cells.size(); i++) {
		if (loads[i].alive && loads[i].burning > 0.0f && (p_radius <= 0.0f || Vector3(center(i).x, cells[i].ground, center(i).y).distance_to(p_position) <= p_radius)) {
			loads[i].burning = 0.0f;
			tiles[cells[i].tile].changed = true;
		}
	}
}

void LiquidPool::_burn(float p_delta) {
	LocalVector<int> catching;
	int burning = 0;
	for (uint32_t i = 0; i < cells.size(); i++) {
		Load &load = loads[i];
		if (!load.alive || load.burning <= 0.0f) {
			continue;
		}
		if (cells[i].depth <= EMPTY * 2.0f) {
			load.burning = 0.0f;
			tiles[cells[i].tile].changed = true;
			continue;
		}
		burning++;
		load.burning = MIN(load.burning + p_delta * 2.5f, 1.0f);
		const float before = cells[i].depth;
		cells[i].depth = MAX(cells[i].depth - flow.burn_rate * p_delta * load.burning, 0.0f);
		if (cells[i].depth <= EMPTY * 2.0f) {
			cells[i].depth = 0.0f;
		}
		tiles[cells[i].tile].held -= before - cells[i].depth;
		load.film = MAX(load.film, 0.6f * load.burning); // Soot.
		load.burn_clock += p_delta;
		tiles[cells[i].tile].changed = true;
		if (load.burn_clock >= flow.cell / MAX(flow.burn_spread, 0.01f) * (0.6f + 0.8f * _noise(load.x * 3, load.z * 3))) {
			load.burn_clock = -1e6f; // Once is enough.
			for (int link : cells[i].link) {
				if (link >= 0 && loads[link].burning <= 0.0f && cells[link].depth > EMPTY * 4.0f) {
					catching.push_back(link);
				}
			}
		}
	}
	for (int i : catching) {
		if (loads[i].burning <= 0.0f) {
			loads[i].burning = 0.01f;
			loads[i].burn_clock = 0.0f;
			burning++;
		}
	}
	burning_count = burning;
}

// ---------------------------------------------------------------------------
// For the shader
// ---------------------------------------------------------------------------

void LiquidPool::fill_texels(int p_tile, uint16_t *r_shape, uint16_t *r_color, uint16_t *r_extra) {
	Tile &tile = tiles[p_tile];
	int index[TEXELS * TEXELS];
	float height[TEXELS * TEXELS];
	float deep[TEXELS * TEXELS];
	float color[TEXELS * TEXELS][3];
	bool known[TEXELS * TEXELS];
	const int left = tile.x * TILE - BORDER;
	const int top = tile.z * TILE - BORDER;
	float lowest = 1e9f;
	float highest = -1e9f;
	const float middle = (tile.lowest + tile.highest) * 0.5f;
	const float around = (tile.highest - tile.lowest) * 0.5f + 0.35f;
	for (int z = 0; z < TEXELS; z++) {
		for (int x = 0; x < TEXELS; x++) {
			const int n = z * TEXELS + x;
			const bool inside = x >= BORDER && z >= BORDER && x < BORDER + TILE && z < BORDER + TILE;
			const int i = inside ? tile.slots[(z - BORDER) * TILE + x - BORDER] : _find_at(left + x, top + z, middle, around, around);
			index[n] = i;
			known[n] = i >= 0 && cells[i].depth > EMPTY;
			deep[n] = known[n] ? cells[i].depth : 0.0f;
			height[n] = 0.0f;
			if (i >= 0) {
				for (int k = 0; k < 3; k++) {
					color[n][k] = loads[i].value[k];
				}
				if (inside) {
					lowest = MIN(lowest, cells[i].ground);
					highest = MAX(highest, cells[i].ground + cells[i].depth);
				}
			}
			if (known[n]) {
				height[n] = surface(i) + MAX(cells[i].raised, 0.0f);
			}
		}
	}
	tile.base = lowest;
	tile.lowest = lowest;
	tile.highest = MAX(highest, lowest);
	// Where there is no liquid the surface goes on as it is next to it. Behind a wall it also
	// stays as deep, so that it meets the wall and does not thin out before it.
	float next_height[TEXELS * TEXELS];
	for (int z = 0; z < TEXELS; z++) {
		for (int x = 0; x < TEXELS; x++) {
			const int n = z * TEXELS + x;
			next_height[n] = height[n];
			if (known[n]) {
				continue;
			}
			float sum = 0.0f;
			float weight = 0.0f;
			float walled = 0.0f;
			float walled_weight = 0.0f;
			float mixed[3] = {};
			for (int dz = -1; dz <= 1; dz++) {
				for (int dx = -1; dx <= 1; dx++) {
					const int ox = x + dx;
					const int oz = z + dz;
					if (ox < 0 || oz < 0 || ox >= TEXELS || oz >= TEXELS || !known[oz * TEXELS + ox]) {
						continue;
					}
					const int m = oz * TEXELS + ox;
					sum += height[m];
					weight += 1.0f;
					for (int k = 0; k < 3; k++) {
						mixed[k] += color[m][k];
					}
					// From the wet column towards this one.
					const Cell &wet = cells[index[m]];
					bool wall = false;
					if (dx != 0) {
						wall = wall || wet.link[dx < 0 ? 0 : 2] == LINK_WALL;
					}
					if (dz != 0) {
						wall = wall || wet.link[dz < 0 ? 1 : 3] == LINK_WALL;
					}
					if (index[n] >= 0 && cells[index[n]].ground > height[m] - 0.002f) {
						wall = true; // Dry because it stands higher.
					}
					if (wall) {
						walled += wet.depth;
						walled_weight += 1.0f;
					}
				}
			}
			if (weight > 0.0f) {
				const float near = sum / weight;
				const bool lower = index[n] >= 0 && cells[index[n]].ground < near;
				next_height[n] = lower ? cells[index[n]].ground : near;
				for (int k = 0; k < 3; k++) {
					color[n][k] = mixed[k] / weight;
				}
			} else {
				next_height[n] = index[n] >= 0 ? cells[index[n]].ground : lowest;
				if (index[n] < 0) {
					color[n][0] = color[n][1] = color[n][2] = 0.0f;
				}
			}
			if (walled_weight > 0.0f) {
				deep[n] = walled / walled_weight;
			}
		}
	}
	for (int n = 0; n < TEXELS * TEXELS; n++) {
		const int i = index[n];
		const Vector2 moving = known[n] ? velocity(i) : Vector2();
		r_shape[n * 4 + 0] = Math::make_half_float(next_height[n] - tile.base);
		r_shape[n * 4 + 1] = Math::make_half_float(deep[n]);
		r_shape[n * 4 + 2] = Math::make_half_float(moving.x);
		r_shape[n * 4 + 3] = Math::make_half_float(moving.y);
		r_color[n * 4 + 0] = Math::make_half_float(color[n][0]);
		r_color[n * 4 + 1] = Math::make_half_float(color[n][1]);
		r_color[n * 4 + 2] = Math::make_half_float(color[n][2]);
		r_color[n * 4 + 3] = Math::make_half_float(i >= 0 ? loads[i].film : 0.0f);
		r_extra[n * 4 + 0] = Math::make_half_float(i >= 0 ? loads[i].value[FOAM] : 0.0f);
		r_extra[n * 4 + 1] = Math::make_half_float(i >= 0 ? loads[i].value[HEAT] : 0.0f);
		r_extra[n * 4 + 2] = Math::make_half_float(i >= 0 ? loads[i].value[HARD] : 0.0f);
		r_extra[n * 4 + 3] = Math::make_half_float(i >= 0 ? loads[i].burning : 0.0f);
	}
}

// ---------------------------------------------------------------------------
// Saving
// ---------------------------------------------------------------------------

static constexpr int SAVED_NUMBERS = 12;

void LiquidPool::save(PackedFloat32Array &r_numbers) const {
	r_numbers.push_back(flow.cell);
	for (uint32_t i = 0; i < cells.size(); i++) {
		const Load &load = loads[i];
		if (!load.alive || (cells[i].depth <= EMPTY && load.film <= 0.01f)) {
			continue;
		}
		r_numbers.push_back(load.x);
		r_numbers.push_back(load.z);
		r_numbers.push_back(cells[i].ground);
		r_numbers.push_back(cells[i].depth);
		r_numbers.push_back(load.film);
		r_numbers.push_back(load.burning);
		for (float v : load.value) {
			r_numbers.push_back(v);
		}
	}
}

bool LiquidPool::restore(const PackedFloat32Array &p_numbers) {
	clear();
	const int size = p_numbers.size();
	if (size < 1) {
		return true;
	}
	ERR_FAIL_COND_V_MSG((size - 1) % SAVED_NUMBERS != 0 || !Math::is_equal_approx(p_numbers[0], flow.cell), false, "This saved liquid was made with another cell size, or is damaged.");
	const float *r = p_numbers.ptr();
	for (int n = 1; n < size; n += SAVED_NUMBERS) {
		for (int k = 0; k < SAVED_NUMBERS; k++) {
			if (!Math::is_finite(r[n + k])) {
				clear();
				ERR_FAIL_V_MSG(false, "This saved liquid is damaged.");
			}
		}
		if (Math::abs(r[n]) > 1e6f || Math::abs(r[n + 1]) > 1e6f || is_full()) {
			continue;
		}
		const int i = _make_cell(int(r[n]), int(r[n + 1]), r[n + 2], -1);
		cells[i].depth = CLAMP(r[n + 3], 0.0f, 100.0f);
		loads[i].film = CLAMP(r[n + 4], 0.0f, 1.0f);
		loads[i].burning = CLAMP(r[n + 5], 0.0f, 1.0f);
		burning_count += loads[i].burning > 0.0f;
		for (int k = 0; k < 6; k++) {
			loads[i].value[k] = r[n + 6 + k];
		}
		tiles[cells[i].tile].held += cells[i].depth;
		volume += cells[i].depth * flow.cell * flow.cell;
	}
	return true;
}

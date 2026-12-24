/**************************************************************************/
/*  liquid_spray.cpp                                                      */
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

#include "liquid_spray.h"

#include "core/object/worker_thread_pool.h"

static constexpr int BUCKETS = 1024;
static constexpr int LOOK_STEPS = 3; // A ray checks the path of this many steps at once.
static constexpr int MAX_BEADS = 240;
static constexpr float FLOOR_SLOPE = 0.6f; // Steeper than this is a wall.

void LiquidSpray::clear() {
	drops.clear();
	hits.clear();
	streaming = 0;
	small = 0;
}

double LiquidSpray::get_volume() const {
	double total = 0.0;
	for (const Drop &drop : drops) {
		total += drop.volume;
	}
	return total;
}

Vector3 LiquidSpray::_scattered() {
	return Vector3(random.randf() * 2.0f - 1.0f, random.randf() * 2.0f - 1.0f, random.randf() * 2.0f - 1.0f);
}

void LiquidSpray::add(const Vector3 &p_position, const Vector3 &p_velocity, float p_volume, const float *p_value, bool p_fine) {
	if (p_volume <= 0.0f) {
		return;
	}
	if (int(drops.size()) >= max_drops && !drops.is_empty()) {
		// No room: the nearest one takes it along, so that nothing is lost.
		int nearest = -1;
		float nearest_distance = 9.0f;
		for (uint32_t i = 0; i < drops.size(); i++) {
			const float distance = drops[i].position.distance_squared_to(p_position);
			if (drops[i].state != BEAD && !drops[i].dead && distance < nearest_distance) {
				nearest_distance = distance;
				nearest = i;
			}
		}
		if (nearest >= 0) {
			drops[nearest].volume += p_volume;
			drops[nearest].radius = radius_of(drops[nearest].volume);
			return;
		}
		lost += p_volume;
		return;
	}
	Drop drop;
	drop.position = p_position;
	drop.velocity = p_velocity;
	drop.volume = p_volume;
	drop.radius = radius_of(p_volume);
	drop.fine = p_fine;
	for (int k = 0; k < 6; k++) {
		drop.value[k] = p_value[k];
	}
	drops.push_back(drop);
}

void LiquidSpray::scatter(const Vector3 &p_position, const Vector3 &p_push, float p_volume, int p_count, float p_spread, const float *p_value) {
	p_count = MIN(p_count, max_drops - int(drops.size()));
	if (p_count <= 0) {
		add(p_position, p_push, p_volume, p_value);
		return;
	}
	const float each = p_volume / p_count;
	for (int i = 0; i < p_count; i++) {
		Vector3 aside = _scattered();
		aside.y *= 0.35f;
		add(p_position + aside * 0.01f, p_push * (0.5f + random.randf() * 0.7f) + aside * p_spread, each, p_value, true);
	}
}

// Drops next to each other move together, and pull at each other a little.
void LiquidSpray::_hold_together(float p_delta) {
	const uint32_t count = drops.size();
	if (count < 2 || stickiness <= 0.0f) {
		return;
	}
	float radius = 0.0f;
	int big = 0;
	for (const Drop &drop : drops) {
		if (drop.state == FALLING && !drop.fine) {
			radius += drop.radius;
			big++;
		}
	}
	if (big < 2) {
		return;
	}
	const float reach = MAX(radius / big * 3.0f, 0.01f);
	grid_first.resize(BUCKETS);
	grid_next.resize(count);
	for (int &first : grid_first) {
		first = -1;
	}
	auto bucket = [](const Vector3i &p) {
		return (uint32_t(p.x) * 73856093u ^ uint32_t(p.y) * 19349663u ^ uint32_t(p.z) * 83492791u) % BUCKETS;
	};
	for (uint32_t i = 0; i < count; i++) {
		if (drops[i].state == FALLING && !drops[i].fine) {
			const uint32_t b = bucket(Vector3i((drops[i].position / reach).floor()));
			grid_next[i] = grid_first[b];
			grid_first[b] = i;
		}
	}
	// Thick liquid moves as one.
	const float together = CLAMP(stickiness * (4.0f + viscosity * 60000.0f) * p_delta, 0.0f, 0.6f);
	for (uint32_t i = 0; i < count; i++) {
		Drop &drop = drops[i];
		if (drop.state != FALLING || drop.fine) {
			continue;
		}
		const Vector3i place = Vector3i((drop.position / reach).floor());
		Vector3 speed;
		Vector3 pull;
		float weight = 0.0f;
		int seen = 0;
		for (int n = 0; n < 27 && seen < 24; n++) {
			const Vector3i near = place + Vector3i(n % 3 - 1, (n / 3) % 3 - 1, n / 9 - 1);
			for (int j = grid_first[bucket(near)]; j >= 0; j = grid_next[j]) {
				if (j == int(i)) {
					continue;
				}
				const Vector3 to = drops[j].position - drop.position;
				const float distance = to.length();
				if (distance >= reach) {
					continue;
				}
				seen++;
				const float w = 1.0f - distance / reach;
				speed += drops[j].velocity * w;
				weight += w;
				// Closer than touching pushes, further pulls.
				const float rest = (drop.radius + drops[j].radius) * 0.75f;
				if (distance > 1e-4f) {
					// Only sideways: a stream gets thinner as it falls, but must not gather into lumps.
					const Vector3 sideways = to.slide(drop.velocity.length_squared() > 0.01f ? drop.velocity.normalized() : Vector3(0, 1, 0));
					pull += sideways * (w * (distance > rest ? 1.0f : -0.5f) / distance);
				}
			}
		}
		if (weight > 0.0f) {
			drop.velocity += (speed / weight - drop.velocity) * together;
			drop.velocity += pull * (stickiness * 9.0f * p_delta);
		}
	}
}

void LiquidSpray::_land(Drop &r_drop, const Vector3 &p_position, const Vector3 &p_normal, LiquidPool &r_pool, LiquidWorld *p_world) {
	const float impact = MAX(-r_drop.velocity.dot(p_normal), 0.0f);
	// Thick liquid does not splash.
	const float thin = 1.0f / (1.0f + viscosity * 12000.0f);
	const float strength = splash * thin * Math::smoothstep(1.2f, 6.0f, impact);

	if (p_normal.y >= FLOOR_SLOPE) {
		const int cell = r_pool.reach(p_position, p_world);
		if (cell < 0) {
			if (r_pool.is_full()) {
				lost += r_drop.volume;
				r_drop.dead = true;
				return;
			}
			// Too narrow to lie on: it rolls off.
			r_drop.position = p_position + p_normal * 0.01f;
			r_drop.velocity = r_drop.velocity.slide(p_normal) * 0.5f + _scattered().slide(p_normal) * 0.4f;
			r_drop.state = FALLING;
			r_drop.look = 0;
			return;
		}
		float volume = r_drop.volume;
		if (!r_drop.fine && strength > 0.02f) {
			const float part = MIN(strength * 0.16f, 0.35f);
			const int pieces = int(strength * 4.0f + random.randf());
			if (pieces > 0 && int(drops.size()) + pieces < max_drops) {
				const Vector3 along = r_drop.velocity.slide(p_normal) * 0.35f;
				scatter(p_position + p_normal * (r_drop.radius * 0.5f + 0.004f), along + p_normal * (impact * 0.24f), volume * part, pieces, impact * 0.24f, r_drop.value);
				volume *= 1.0f - part;
			}
		}
		float value[6];
		for (int k = 0; k < 6; k++) {
			value[k] = r_drop.value[k];
		}
		value[LiquidPool::FOAM] = MAX(value[LiquidPool::FOAM], r_drop.fine ? 0.0f : MIN(strength, 1.0f) * foam);
		r_pool.add(cell, p_position, MAX(r_drop.radius * 1.5f, r_drop.fine ? 0.0f : r_pool.flow.cell * 1.1f), volume, value, r_drop.velocity, p_world);
		landed += volume;
		landed_at = p_position;
		r_drop.dead = true;
		return;
	}
	if (p_normal.y > -0.25f && cling > 0.0f) {
		// A wall: some of it runs down, the rest drops off.
		const float stays = r_drop.fine ? 1.0f : CLAMP(cling * (0.6f + 0.4f * (1.0f - thin)), 0.0f, 1.0f);
		if (stays < 0.95f && int(drops.size()) < max_drops) {
			const Vector3 away = r_drop.velocity.slide(p_normal) * 0.55f + p_normal * (impact * 0.12f) + _scattered() * (impact * 0.08f);
			const int pieces = strength > 0.3f ? 3 : 1;
			scatter(p_position + p_normal * (r_drop.radius * 0.6f + 0.01f), away, r_drop.volume * (1.0f - stays), pieces, impact * 0.12f * strength, r_drop.value);
			r_drop.volume *= stays;
		}
		r_drop.radius = radius_of(r_drop.volume);
		r_drop.state = RUNNING;
		r_drop.position = p_position;
		r_drop.normal = p_normal;
		r_drop.velocity = Vector3();
		r_drop.will_hit = false;
		r_drop.look = 0;
		r_drop.age = 0.0f;
		r_drop.stride = 0.03f;
		r_drop.trail = r_drop.stride;
		return;
	}
	// A ceiling, or nothing sticks: it glances off.
	r_drop.position = p_position + p_normal * (r_drop.radius * 0.3f + 0.003f);
	r_drop.velocity = r_drop.velocity.slide(p_normal) * 0.6f + p_normal * (impact * 0.1f);
	r_drop.will_hit = false;
	r_drop.look = 0;
}

void LiquidSpray::_run_down(Drop &r_drop, float p_delta, LiquidPool &r_pool, LiquidWorld *p_world) {
	const Vector3 down = Vector3(0, -1, 0).slide(r_drop.normal);
	const float film = CLAMP(r_drop.radius * 0.12f, 0.0003f, 0.0025f);
	float speed = gravity * film * film / (3.0f * viscosity + 1e-9f) * down.length();
	// Surface tension holds back what is small.
	speed = CLAMP(speed, 0.0f, 0.9f) * CLAMP(r_drop.radius / 0.004f - 0.4f, 0.0f, 1.0f);
	if (speed < 0.0005f) {
		r_drop.state = BEAD;
		r_drop.trail = 0.0f;
		r_drop.age = 0.0f;
		return;
	}
	r_drop.velocity = r_drop.velocity.lerp(down.normalized() * speed, MIN(p_delta * 6.0f, 1.0f));
	if (--r_drop.look > 0) {
		r_drop.position += r_drop.velocity * p_delta;
	} else {
		r_drop.look = 2;
		const Vector3 step = r_drop.velocity * p_delta;
		const Vector3 off = r_drop.normal * 0.02f;
		Vector3 position;
		Vector3 normal;
		// What it runs into, such as the floor.
		if (p_world->ray(r_drop.position + off, r_drop.position + off + step * 2.0f + down.normalized() * 0.02f, position, normal)) {
			r_drop.velocity = Vector3(0, -speed, 0);
			if (normal.y >= FLOOR_SLOPE) {
				r_drop.fine = true;
				_land(r_drop, position, normal, r_pool, p_world);
				return;
			}
			r_drop.normal = normal;
			r_drop.position = position;
			return;
		}
		// The wall it runs on.
		const Vector3 next = r_drop.position + step;
		if (!p_world->ray(next + off, next - r_drop.normal * 0.03f, position, normal)) {
			r_drop.state = FALLING;
			r_drop.fine = r_drop.radius < 0.006f;
			r_drop.position = next + r_drop.normal * 0.01f;
			r_drop.look = 0;
			return;
		}
		r_drop.position = position;
		if (normal.y >= FLOOR_SLOPE) {
			r_drop.fine = true;
			_land(r_drop, position, normal, r_pool, p_world);
			return;
		}
		r_drop.normal = normal;
	}
	// It gets smaller on the way: that is the trace it leaves.
	r_drop.trail -= r_drop.velocity.length() * p_delta;
	if (r_drop.trail <= 0.0f && bead_count < MAX_BEADS && int(drops.size()) < max_drops) {
		bead_count++;
		Drop bead = r_drop;
		r_drop.stride = 0.025f + random.randf() * 0.035f;
		r_drop.trail = r_drop.stride;
		bead.state = BEAD;
		bead.volume = MIN(r_drop.volume * (0.02f + random.randf() * 0.03f), 1.2e-7f);
		bead.radius = r_drop.radius * (0.45f + random.randf() * 0.25f); // Wide, but hardly any liquid.
		bead.age = 0.0f;
		bead.trail = bead.stride * 1.5f;
		bead.position -= r_drop.velocity.normalized() * bead.stride * 0.5f;
		r_drop.volume -= bead.volume;
		r_drop.radius = radius_of(r_drop.volume);
		drops.push_back(bead);
	}
}

void LiquidSpray::step(float p_delta, LiquidPool &r_pool, LiquidWorld *p_world) {
	hits.clear();
	landed = 0.0;
	_hold_together(p_delta);
	int beads = 0;
	// New drops from splashes are appended while going through them; they start next time.
	const uint32_t count = drops.size();
	for (uint32_t i = 0; i < count; i++) {
		Drop drop = drops[i]; // A copy: adding drops moves them in memory.
		drops[i].dead = true; // Nothing may be added to it meanwhile.
		drop.age += p_delta;
		if (drop.state == BEAD) {
			beads++;
			if (drop.age > bead_time || int(beads) > max_drops / 2) {
				drop.dead = true;
				lost += drop.volume;
			}
			drops[i] = drop;
			continue;
		}
		if (drop.state == RUNNING) {
			_run_down(drop, p_delta, r_pool, p_world);
			drops[i] = drop;
			continue;
		}

		drop.velocity.y -= gravity * p_delta;
		const float speed = drop.velocity.length();
		drop.velocity /= 1.0f + 0.00035f * speed * p_delta / MAX(drop.radius, 0.0008f);
		if (drop.look <= 0) {
			drop.look = LOOK_STEPS;
			const float time = p_delta * LOOK_STEPS;
			const Vector3 path = drop.velocity * time + Vector3(0, -0.5f * gravity * time * time, 0);
			const Vector3 to = drop.position + path + path.normalized() * (drop.radius * 0.5f);
			drop.will_hit = p_world->hit(drop.position, to, drop.ignore, drop.hit_position, drop.hit_normal, drop.hit_body);
			if (drop.will_hit) {
				const float part = drop.position.distance_to(drop.hit_position) / MAX(drop.position.distance_to(to), 1e-5f);
				drop.look = CLAMP(int(Math::ceil(part * LOOK_STEPS)), 1, LOOK_STEPS);
			}
		}
		drop.look--;
		if (drop.will_hit && drop.look <= 0) {
			drop.will_hit = false;
			if (drop.hit_body.is_valid()) {
				Hit hit;
				hit.body = drop.hit_body;
				hit.position = drop.hit_position;
				hit.velocity = drop.velocity;
				hit.volume = drop.volume;
				hits.push_back(hit);
				// Runs off it, and falls on.
				const float impact = MAX(-drop.velocity.dot(drop.hit_normal), 0.0f);
				drop.ignore = drop.hit_body;
				drop.position = drop.hit_position;
				drop.velocity = drop.velocity.slide(drop.hit_normal) * 0.4f + (drop.hit_normal + _scattered() * 0.6f) * (impact * 0.12f);
			} else {
				_land(drop, drop.hit_position, drop.hit_normal, r_pool, p_world);
			}
			drops[i] = drop;
			continue;
		}
		drop.position += drop.velocity * p_delta;
		// Liquid that is already there.
		const int cell = r_pool.find(drop.position, 0.06f, 3.0f);
		if (cell >= 0 && r_pool.cells[cell].depth > 0.012f && drop.position.y < r_pool.surface(cell)) {
			const Vector2 middle = r_pool.center(cell);
			_land(drop, Vector3(middle.x, r_pool.cells[cell].ground, middle.y), Vector3(0, 1, 0), r_pool, p_world);
		} else if (drop.age > 12.0f) {
			lost += drop.volume; // Fell out of the world.
			drop.dead = true;
		}
		drops[i] = drop;
	}
	streaming = 0;
	small = 0;
	bead_count = beads;
	for (uint32_t i = 0; i < drops.size();) {
		if (drops[i].dead) {
			drops.remove_at(i); // In order: the oldest beads go first.
		} else {
			if (drops[i].state == FALLING && !drops[i].fine) {
				streaming++;
			} else {
				small++;
			}
			i++;
		}
	}
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

int LiquidSpray::fill_small(float p_ahead, Vector<float> &r_buffer, AABB &r_bounds) const {
	r_buffer.resize(MAX(small, 1) * 20);
	float *w = r_buffer.ptrw();
	int count = 0;
	for (const Drop &drop : drops) {
		if (drop.state == FALLING && !drop.fine) {
			continue;
		}
		if (count >= small) {
			break;
		}
		Vector3 x;
		Vector3 y;
		Vector3 z;
		Vector3 position = drop.position;
		if (drop.state == FALLING) {
			position += drop.velocity * p_ahead;
			const float speed = drop.velocity.length();
			const float longer = 1.0f + MIN(speed * 0.35f, 2.5f);
			const float narrow = drop.radius / Math::sqrt(longer);
			y = speed > 0.01f ? drop.velocity / speed : Vector3(0, 1, 0);
			x = y.get_any_perpendicular();
			z = x.cross(y);
			x *= narrow;
			z *= narrow;
			y *= drop.radius * longer;
		} else {
			// Flat on the wall, longer where it runs.
			const float fade = drop.state == BEAD ? Math::sqrt(CLAMP(1.0f - drop.age / bead_time, 0.0f, 1.0f)) : 1.0f;
			const bool streak = drop.state == BEAD && drop.trail > 0.0f;
			const float longer = 1.6f + MIN(drop.velocity.length() * 4.0f, 2.0f);
			z = drop.normal * (drop.radius * 0.3f * fade);
			y = Vector3(0, 1, 0).slide(drop.normal);
			y = y.length_squared() > 1e-6f ? y.normalized() : drop.normal.get_any_perpendicular();
			x = y.cross(drop.normal) * (drop.radius * 1.6f * fade);
			y *= streak ? drop.trail * 0.5f : drop.radius * longer * fade;
			position += drop.velocity * p_ahead;
		}
		const float row[20] = {
			float(x.x), float(y.x), float(z.x), float(position.x), //
			float(x.y), float(y.y), float(z.y), float(position.y), //
			float(x.z), float(y.z), float(z.z), float(position.z), //
			drop.value[0], drop.value[1], drop.value[2], 1.0f, //
			drop.value[3], drop.value[4], drop.value[5], 1.0f
		};
		memcpy(w + count * 20, row, sizeof(row));
		if (count == 0) {
			r_bounds = AABB(position, Vector3());
		} else {
			r_bounds.expand_to(position);
		}
		count++;
	}
	r_bounds.grow_by(0.1f);
	return count;
}

// One surface around all drops of the stream: a field that is high near them, and a mesh where it
// crosses a value ("naive surface nets"). Only the parts of space with drops in them are looked at.
void LiquidSpray::build_surface(float p_ahead, const Vector3 &p_eye, Surface &r_surface) {
	r_surface.vertices.clear();
	r_surface.normals.clear();
	r_surface.colors.clear();
	r_surface.uvs.clear();
	r_surface.indices.clear();
	block_map.clear();
	block_count = 0;
	touches.clear();
	splats.clear();
	float radius = 0.0f;
	float skin = 0.0f;
	float nearest = 1e9f;
	int count = 0;
	for (const Drop &drop : drops) {
		if (drop.state == FALLING && !drop.fine) {
			radius += drop.radius;
			skin += drop.radius * drop.radius;
			nearest = MIN(nearest, float(drop.position.distance_to(p_eye)));
			count++;
		}
	}
	if (count == 0) {
		return;
	}
	// A flood gets a coarser surface than a trickle, so that it does not cost much more.
	static constexpr float MOST_VERTICES = 12000.0f;
	const float affordable = Math::sqrt(skin * float(Math::TAU) * 2.0f * 2.46f / MOST_VERTICES);
	voxel = CLAMP(MAX(MAX(radius / count * 0.6f, nearest * 0.0035f), affordable), 0.006f, 0.15f);

	mixed = false;
	const float *common = nullptr;
	for (const Drop &drop : drops) {
		if (drop.state != FALLING || drop.fine) {
			continue;
		}
		Splat splat;
		splat.middle = (drop.position + drop.velocity * p_ahead) / voxel;
		const float speed = drop.velocity.length();
		const float longer = 1.0f + MIN(speed * 0.3f, 2.2f);
		splat.along = speed > 0.01f ? drop.velocity / speed : Vector3(0, 1, 0);
		const float reach = MAX(drop.radius / voxel, 0.75f) * 2.2f; // Of the field, across.
		const float across = reach / Math::sqrt(longer);
		const float lengthwise = reach * longer;
		splat.inverse_across = 1.0f / (across * across);
		splat.inverse_long = 1.0f / (lengthwise * lengthwise);
		Vector3 extent;
		for (int axis = 0; axis < 3; axis++) {
			extent[axis] = Math::sqrt(across * across + (lengthwise * lengthwise - across * across) * splat.along[axis] * splat.along[axis]);
		}
		splat.from = Vector3i((splat.middle - extent).floor());
		splat.to = Vector3i((splat.middle + extent).ceil());
		for (int k = 0; k < 5; k++) {
			splat.value[k] = drop.value[k];
			mixed = mixed || (common && Math::abs(common[k] - drop.value[k]) > 0.01f);
		}
		common = common ? common : drop.value;
		const int index = splats.size();
		splats.push_back(splat);
		// All parts of space it reaches, and one sample more: a surface needs both of its sides.
		for (int z = (splat.from.z - 1) >> 3; z <= (splat.to.z + 1) >> 3; z++) {
			for (int y = (splat.from.y - 1) >> 3; y <= (splat.to.y + 1) >> 3; y++) {
				for (int x = (splat.from.x - 1) >> 3; x <= (splat.to.x + 1) >> 3; x++) {
					const Vector3i place(x, y, z);
					const int *known = block_map.getptr(place);
					int at = known ? *known : -1;
					if (at < 0) {
						if (block_count >= 1500) {
							continue;
						}
						at = block_count++;
						if (at >= int(blocks.size())) {
							blocks.push_back(Block());
						}
						blocks[at].place = place;
						blocks[at].touches = -1;
						block_map.insert(place, at);
					}
					touches.push_back({ index, blocks[at].touches });
					blocks[at].touches = touches.size() - 1;
				}
			}
		}
	}
	if (mixed) {
		values.resize(block_count * 512 * 5);
	}

	WorkerThreadPool *workers = WorkerThreadPool::get_singleton();
	workers->wait_for_group_task_completion(workers->add_template_group_task(this, &LiquidSpray::_fill_block, (void *)nullptr, block_count, -1, true, SNAME("Liquid3D")));
	workers->wait_for_group_task_completion(workers->add_template_group_task(this, &LiquidSpray::_cut_block, (void *)nullptr, block_count, -1, true, SNAME("Liquid3D")));

	int vertex_count = 0;
	int index_count = 0;
	for (uint32_t i = 0; i < block_count; i++) {
		blocks[i].first_vertex = vertex_count;
		blocks[i].first_index = index_count;
		vertex_count += blocks[i].vertices.size();
		index_count += blocks[i].indices.size();
	}
	if (index_count == 0) {
		return;
	}
	r_surface.vertices.resize(vertex_count);
	r_surface.normals.resize(vertex_count);
	r_surface.colors.resize(vertex_count);
	r_surface.uvs.resize(vertex_count);
	r_surface.indices.resize(index_count);
	Vector3 *vertices = r_surface.vertices.ptrw();
	Vector3 *normals = r_surface.normals.ptrw();
	Color *colors = r_surface.colors.ptrw();
	Vector2 *uvs = r_surface.uvs.ptrw();
	int *indices = r_surface.indices.ptrw();
	bool first = true;
	for (uint32_t i = 0; i < block_count; i++) {
		const Block &block = blocks[i];
		for (uint32_t n = 0; n < block.vertices.size(); n++) {
			const int at = block.first_vertex + n;
			vertices[at] = block.vertices[n];
			normals[at] = block.normals[n];
			colors[at] = block.colors[n];
			uvs[at] = block.uvs[n];
			if (first) {
				r_surface.bounds = AABB(vertices[at], Vector3());
				first = false;
			}
			r_surface.bounds.expand_to(vertices[at]);
		}
		for (uint32_t n = 0; n < block.indices.size(); n++) {
			indices[block.first_index + n] = block.indices[n] + block.first_vertex;
		}
	}
}

// How much of the drops is at each sample.
void LiquidSpray::_fill_block(uint32_t p_index, void *) {
	Block &block = blocks[p_index];
	memset(block.field, 0, sizeof(block.field));
	float *value = mixed ? &values[p_index * 512 * 5] : nullptr;
	if (value) {
		memset(value, 0, 512 * 5 * sizeof(float));
	}
	const Vector3i base = block.place * 8;
	for (int t = block.touches; t >= 0; t = touches[t].next) {
		const Splat &splat = splats[touches[t].splat];
		const Vector3i from = splat.from.max(base);
		const Vector3i to = splat.to.min(base + Vector3i(7, 7, 7));
		const Vector3 &along = splat.along;
		const float bend = splat.inverse_long - splat.inverse_across;
		const float qa = splat.inverse_across + float(along.x * along.x) * bend;
		for (int z = from.z; z <= to.z; z++) {
			for (int y = from.y; y <= to.y; y++) {
				// Which part of this row is inside: most of the box around a slanted drop is empty.
				const Vector3 start = Vector3(from.x, y, z) - splat.middle;
				const float start_along = start.dot(along);
				const float qb = float(start.x) * splat.inverse_across + start_along * float(along.x) * bend;
				const float qc = float(start.length_squared()) * splat.inverse_across + start_along * start_along * bend - 1.0f;
				const float under_root = qb * qb - qa * qc;
				if (under_root <= 0.0f) {
					continue;
				}
				const float root = Math::sqrt(under_root);
				const int first = from.x + MAX(int(Math::ceil((-qb - root) / qa)), 0);
				const int last = MIN(to.x, from.x + int(Math::floor((-qb + root) / qa)));
				const int row = ((z & 7) << 6) | ((y & 7) << 3);
				for (int x = first; x <= last; x++) {
					const float o = x - from.x;
					const float inside_by = MAX(-(qa * o * o + 2.0f * qb * o + qc), 0.0f); // 1 in its middle.
					const float w = inside_by * inside_by;
					const int n = row | (x & 7);
					block.field[n] += w;
					if (value) {
						for (int k = 0; k < 5; k++) {
							value[n * 5 + k] += splat.value[k] * w;
						}
					}
				}
			}
		}
	}
}

// The surface where that crosses a limit: a vertex in every small cube it goes through.
void LiquidSpray::_cut_block(uint32_t p_index, void *) {
	static constexpr int SIDE = 10; // Samples -1 to 8 of a block.
	static constexpr float LEVEL = 0.4f;
	Block &block = blocks[p_index];
	LocalVector<Vector3> &vertices = block.vertices;
	LocalVector<Vector3> &normals = block.normals;
	LocalVector<Color> &colors = block.colors;
	LocalVector<Vector2> &uvs = block.uvs;
	LocalVector<int> &indices = block.indices;
	vertices.clear();
	normals.clear();
	colors.clear();
	uvs.clear();
	indices.clear();
	float field[SIDE * SIDE * SIDE];
	int vertex_at[9 * 9 * 9];
	int around_index[27];
	const Block *around[27];
	for (int n = 0; n < 27; n++) {
		const int *found = block_map.getptr(block.place + Vector3i(n % 3 - 1, (n / 3) % 3 - 1, n / 9 - 1));
		around_index[n] = found ? *found : -1;
		around[n] = found ? &blocks[*found] : nullptr;
	}
	// Rows of samples: the last one of the block before, eight of this one, the first of the next.
	int inside_count = 0;
	for (int z = 0; z < SIDE; z++) {
		for (int y = 0; y < SIDE; y++) {
			const int at = ((z + 7) >> 3) * 9 + ((y + 7) >> 3) * 3;
			const int row = (((z + 7) & 7) << 6) | (((y + 7) & 7) << 3);
			float *f = &field[(z * SIDE + y) * SIDE];
			f[0] = around[at] ? around[at]->field[row | 7] : 0.0f;
			if (around[at + 1]) {
				memcpy(f + 1, around[at + 1]->field + row, 8 * sizeof(float));
			} else {
				memset(f + 1, 0, 8 * sizeof(float));
			}
			f[9] = around[at + 2] ? around[at + 2]->field[row] : 0.0f;
			for (int x = 0; x < SIDE; x++) {
				inside_count += f[x] > LEVEL;
			}
		}
	}
	if (inside_count == 0 || inside_count == SIDE * SIDE * SIDE) {
		return; // The surface does not go through here.
	}
	const Vector3 origin = Vector3(block.place) * 8.0f - Vector3(1, 1, 1);
	for (int z = 0; z < 9; z++) {
		for (int y = 0; y < 9; y++) {
			for (int x = 0; x < 9; x++) {
				int &made = vertex_at[(z * 9 + y) * 9 + x];
				made = -1;
				const float *f = &field[(z * SIDE + y) * SIDE + x];
				const float c[8] = { f[0], f[1], f[SIDE], f[SIDE + 1], f[SIDE * SIDE], f[SIDE * SIDE + 1], f[SIDE * SIDE + SIDE], f[SIDE * SIDE + SIDE + 1] };
				int inside = 0;
				for (int n = 0; n < 8; n++) {
					inside += c[n] > LEVEL;
				}
				if (inside == 0 || inside == 8) {
					continue;
				}
				Vector3 sum;
				int crossings = 0;
				static const uint8_t EDGES[12][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
				for (const uint8_t *edge : EDGES) {
					const float a = c[edge[0]];
					const float b = c[edge[1]];
					if ((a > LEVEL) == (b > LEVEL)) {
						continue;
					}
					const float t = (LEVEL - a) / (b - a);
					const Vector3 pa(edge[0] & 1, (edge[0] >> 1) & 1, edge[0] >> 2);
					const Vector3 pb(edge[1] & 1, (edge[1] >> 1) & 1, edge[1] >> 2);
					sum += pa.lerp(pb, t);
					crossings++;
				}
				const Vector3 local = sum / crossings;
				const Vector3 slope(
						(c[1] - c[0]) + (c[3] - c[2]) + (c[5] - c[4]) + (c[7] - c[6]),
						(c[2] - c[0]) + (c[3] - c[1]) + (c[6] - c[4]) + (c[7] - c[5]),
						(c[4] - c[0]) + (c[5] - c[1]) + (c[6] - c[2]) + (c[7] - c[3]));
				made = vertices.size();
				vertices.push_back((origin + Vector3(x, y, z) + local) * voxel);
				normals.push_back(slope.length_squared() > 1e-12f ? -slope.normalized() : Vector3(0, 1, 0));
				const float *carried = splats[0].value;
				float share = 1.0f;
				if (mixed) {
					// From the corner with the most liquid.
					int best = 0;
					for (int n = 1; n < 8; n++) {
						if (c[n] > c[best]) {
							best = n;
						}
					}
					const int sx = x + (best & 1) + 7;
					const int sy = y + ((best >> 1) & 1) + 7;
					const int sz = z + (best >> 2) + 7;
					const int from = around_index[(sz >> 3) * 9 + (sy >> 3) * 3 + (sx >> 3)];
					if (from >= 0) {
						carried = &values[(from * 512 + (((sz & 7) << 6) | ((sy & 7) << 3) | (sx & 7))) * 5];
						share = 1.0f / MAX(c[best], 0.0001f);
					}
				}
				const Color color(carried[0] * share, carried[1] * share, carried[2] * share);
				const Vector2 uv(carried[3] * share, carried[4] * share);
				colors.push_back(color);
				uvs.push_back(uv);
			}
		}
	}
	// A quad across every edge that goes from inside to outside.
	for (int z = 1; z < 9; z++) {
		for (int y = 1; y < 9; y++) {
			for (int x = 1; x < 9; x++) {
				const int n = (z * SIDE + y) * SIDE + x;
				const bool inside = field[n] > LEVEL;
				const int step[3] = { 1, SIDE, SIDE * SIDE };
				const int cell_step[3] = { 1, 9, 81 };
				// Cell (x, y, z) here has its first corner at sample (x, y, z). The cells around an
				// edge that starts at 8 would be outside of what was gathered, so 1 to 8 it is.
				for (int axis = 0; axis < 3; axis++) {
					if (inside == (field[n + step[axis]] > LEVEL)) {
						continue;
					}
					const int u = cell_step[(axis + 1) % 3];
					const int v = cell_step[(axis + 2) % 3];
					const int cell = (z * 9 + y) * 9 + x;
					const int a = vertex_at[cell - u - v];
					const int b = vertex_at[cell - v];
					const int c = vertex_at[cell];
					const int d = vertex_at[cell - u];
					if (a < 0 || b < 0 || c < 0 || d < 0) {
						continue;
					}
					if (inside) {
						const int quad[6] = { a, c, b, a, d, c };
						for (int q : quad) {
							indices.push_back(q);
						}
					} else {
						const int quad[6] = { a, b, c, a, c, d };
						for (int q : quad) {
							indices.push_back(q);
						}
					}
				}
			}
		}
	}
}

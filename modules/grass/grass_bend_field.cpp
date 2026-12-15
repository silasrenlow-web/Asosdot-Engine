/**************************************************************************/
/*  grass_bend_field.cpp                                                  */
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

#include "grass_bend_field.h"

#include "core/math/math_funcs.h"

static constexpr float SUBSTEP = 1.0f / 60.0f;
static constexpr int MAX_SUBSTEPS = 4;
static constexpr float MAX_LEAN = 1.2f;
static constexpr float REST = 0.002f;
// The front of a blast: how fast it runs out and how thick it is.
static constexpr float BLAST_SPEED = 9.0f;
static constexpr float BLAST_HALF_WIDTH = 0.6f;

void GrassBendField::configure(float p_area, float p_cell_size) {
	const float new_cell = MAX(p_cell_size, 0.05f);
	const int new_size = CLAMP(int(Math::ceil(p_area / new_cell)), 8, 512);
	if (new_size == size && Math::is_equal_approx(new_cell, cell_size)) {
		return;
	}
	size = new_size;
	cell_size = new_cell;
	cells.resize(size * size);
	forces.resize(size * size);
	clear();
}

void GrassBendField::clear() {
	for (Cell &cell : cells) {
		cell = Cell();
	}
	blasts.clear();
	active = false;
	placed = false;
	time_left = 0.0f;
}

void GrassBendField::recenter(const Vector2 &p_center) {
	if (size == 0) {
		return;
	}
	const Vector2i wanted = Vector2i(int(Math::floor(p_center.x / cell_size)), int(Math::floor(p_center.y / cell_size))) - Vector2i(size / 2, size / 2);
	// Only once the point has wandered an eighth of the way across.
	const Vector2i moved = wanted - corner;
	if (placed && Math::abs(moved.x) < size / 8 && Math::abs(moved.y) < size / 8) {
		return;
	}
	if (placed && active) {
		const LocalVector<Cell> old(cells);
		for (int z = 0; z < size; z++) {
			for (int x = 0; x < size; x++) {
				const int ox = x + moved.x;
				const int oz = z + moved.y;
				_cell(x, z) = (ox >= 0 && oz >= 0 && ox < size && oz < size) ? old[oz * size + ox] : Cell();
			}
		}
	}
	corner = wanted;
	placed = true;
}

bool GrassBendField::_cell_range(const Vector2 &p_position, float p_radius, Vector2i &r_from, Vector2i &r_to) const {
	if (size == 0 || !placed || p_radius <= 0.0f) {
		return false;
	}
	const Vector2 origin = get_origin();
	r_from.x = MAX(int(Math::floor((p_position.x - p_radius - origin.x) / cell_size)), 0);
	r_from.y = MAX(int(Math::floor((p_position.y - p_radius - origin.y) / cell_size)), 0);
	r_to.x = MIN(int(Math::ceil((p_position.x + p_radius - origin.x) / cell_size)), size - 1);
	r_to.y = MIN(int(Math::ceil((p_position.y + p_radius - origin.y) / cell_size)), size - 1);
	return r_from.x <= r_to.x && r_from.y <= r_to.y;
}

void GrassBendField::push(const Vector2 &p_position, float p_height, float p_radius, float p_strength, float p_trample, float p_delta) {
	Vector2i from, to;
	const float radius = MAX(p_radius, cell_size);
	if (!_cell_range(p_position, radius, from, to)) {
		return;
	}
	const Vector2 origin = get_origin();
	const float follow = 1.0f - Math::exp(-22.0f * p_delta);
	for (int z = from.y; z <= to.y; z++) {
		for (int x = from.x; x <= to.x; x++) {
			const Vector2 offset = origin + Vector2(x + 0.5f, z + 0.5f) * cell_size - p_position;
			const float distance = offset.length();
			if (distance >= radius) {
				continue;
			}
			const float falloff = 1.0f - Math::smoothstep(0.45f, 1.0f, distance / radius);
			const Vector2 away = distance > 0.001f ? offset / distance : Vector2(1.0f, 0.0f);
			Cell &cell = _cell(x, z);
			cell.lean = cell.lean.lerp(away * MIN(falloff * p_strength, MAX_LEAN), follow * falloff);
			cell.velocity *= 1.0f - follow * falloff;
			cell.trample = MAX(cell.trample, falloff * p_trample);
			cell.height = p_height;
			active = true;
		}
	}
}

void GrassBendField::impulse(const Vector2 &p_position, float p_height, float p_radius, float p_strength) {
	if (size == 0 || !placed || p_radius <= 0.0f) {
		return;
	}
	Blast blast;
	blast.position = p_position;
	blast.height = p_height;
	blast.radius = p_radius;
	blast.strength = p_strength;
	blasts.push_back(blast);
	active = true;
}

// Kicks the springs each front is passing over.
void GrassBendField::_advance_blasts(float p_delta) {
	const Vector2 origin = get_origin();
	for (uint32_t i = 0; i < blasts.size();) {
		Blast &blast = blasts[i];
		blast.front += BLAST_SPEED * p_delta;
		const float outer = blast.front + BLAST_HALF_WIDTH;
		Vector2i from, to;
		if (_cell_range(blast.position, MIN(outer, blast.radius), from, to)) {
			// Over the whole passage this adds up to the same speed for any cell.
			const float kick = blast.strength * 8.0f * p_delta * BLAST_SPEED / BLAST_HALF_WIDTH;
			for (int z = from.y; z <= to.y; z++) {
				for (int x = from.x; x <= to.x; x++) {
					const Vector2 offset = origin + Vector2(x + 0.5f, z + 0.5f) * cell_size - blast.position;
					const float distance = offset.length();
					const float weight = 1.0f - Math::abs(distance - blast.front) / BLAST_HALF_WIDTH;
					if (weight <= 0.0f || distance >= blast.radius) {
						continue;
					}
					const float falloff = 1.0f - Math::smoothstep(0.5f, 1.0f, distance / blast.radius);
					const Vector2 away = distance > 0.001f ? offset / distance : Vector2(1.0f, 0.0f);
					Cell &cell = _cell(x, z);
					cell.velocity += away * (kick * weight * falloff);
					cell.height = blast.height;
				}
			}
		}
		if (blast.front - BLAST_HALF_WIDTH > blast.radius) {
			blasts.remove_at_unordered(i);
		} else {
			i++;
		}
	}
}

bool GrassBendField::step(float p_delta, const Settings &p_settings) {
	if (!active) {
		time_left = 0.0f;
		return false;
	}
	time_left = MIN(time_left + p_delta, SUBSTEP * MAX_SUBSTEPS);
	const float stiffness = CLAMP(p_settings.stiffness, 1.0f, 600.0f);
	const float damping = CLAMP(p_settings.damping, 0.0f, 40.0f);
	// Spread sets how fast a disturbance travels on by itself, up to 8 m/s,
	// held to what the step length keeps stable.
	const float wave_speed = CLAMP(p_settings.spread, 0.0f, 1.0f) * 8.0f;
	const float coupling = MIN(Math::pow(wave_speed / cell_size, 2.0f), 900.0f);
	const float recover = SUBSTEP / MAX(p_settings.recovery_time, 0.05f);

	while (time_left >= SUBSTEP) {
		time_left -= SUBSTEP;
		_advance_blasts(SUBSTEP);
		for (int z = 0; z < size; z++) {
			for (int x = 0; x < size; x++) {
				Cell &cell = _cell(x, z);
				const Cell &west = _cell(MAX(x - 1, 0), z);
				const Cell &east = _cell(MIN(x + 1, size - 1), z);
				const Cell &north = _cell(x, MAX(z - 1, 0));
				const Cell &south = _cell(x, MIN(z + 1, size - 1));
				const Vector2 around = (west.lean + east.lean + north.lean + south.lean) - cell.lean * 4.0f;
				forces[z * size + x] = around * coupling - cell.lean * stiffness - cell.velocity * damping;
				// A wave arriving where nothing has been takes its height along.
				if (cell.lean.length_squared() < REST * REST && cell.trample < REST) {
					for (const Cell *other : { &west, &east, &north, &south }) {
						if (other->lean.length_squared() > REST * REST) {
							cell.height = other->height;
							break;
						}
					}
				}
			}
		}
		bool moving = false;
		for (uint32_t i = 0; i < cells.size(); i++) {
			Cell &cell = cells[i];
			cell.velocity += forces[i] * SUBSTEP;
			cell.lean += cell.velocity * SUBSTEP;
			const float length = cell.lean.length();
			if (length > MAX_LEAN) {
				cell.lean *= MAX_LEAN / length;
			}
			cell.trample = MAX(cell.trample - recover, 0.0f);
			if (cell.trample > REST || Math::abs(cell.lean.x) > REST || Math::abs(cell.lean.y) > REST || Math::abs(cell.velocity.x) > REST * 10.0f || Math::abs(cell.velocity.y) > REST * 10.0f) {
				moving = true;
			}
		}
		if (!moving && blasts.is_empty()) {
			for (Cell &cell : cells) {
				cell = Cell();
			}
			active = false;
			time_left = 0.0f;
			break;
		}
	}
	return active;
}

Vector3 GrassBendField::sample(const Vector2 &p_position) const {
	if (size == 0 || !placed) {
		return Vector3();
	}
	const Vector2 local = (p_position - get_origin()) / cell_size;
	const int x = int(Math::floor(local.x));
	const int z = int(Math::floor(local.y));
	if (x < 0 || z < 0 || x >= size || z >= size) {
		return Vector3();
	}
	const Cell &cell = cells[z * size + x];
	return Vector3(cell.lean.x, cell.lean.y, cell.trample);
}

void GrassBendField::write_image(const Ref<Image> &p_image) const {
	ERR_FAIL_COND(p_image.is_null() || p_image->get_width() != size || p_image->get_height() != size || p_image->get_format() != Image::FORMAT_RGBAH);
	uint16_t *write = reinterpret_cast<uint16_t *>(p_image->ptrw());
	for (uint32_t i = 0; i < cells.size(); i++) {
		const Cell &cell = cells[i];
		write[i * 4 + 0] = Math::make_half_float(cell.lean.x);
		write[i * 4 + 1] = Math::make_half_float(cell.lean.y);
		write[i * 4 + 2] = Math::make_half_float(cell.trample);
		write[i * 4 + 3] = Math::make_half_float(cell.height);
	}
}

/**************************************************************************/
/*  water_ripples.cpp                                                     */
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

#include "water_ripples.h"

#include "core/io/image.h"
#include "core/math/math_funcs.h"

void WaterRipples::configure(const Vector2 &p_size) {
	size = p_size;
	// About 8 cm a cell, and never more than 160 x 160 of them.
	const float cell = MAX(MAX(p_size.x, p_size.y) / 160.0f, 0.08f);
	const Vector2i wanted(CLAMP(int(p_size.x / cell) + 1, 8, 161), CLAMP(int(p_size.y / cell) + 1, 8, 161));
	if (wanted == cells) {
		return;
	}
	cells = wanted;
	const uint32_t count = cells.x * cells.y;
	height.resize(count);
	previous.resize(count);
	foam.resize(count);
	pixels.resize(count * 8);
	texture.unref();
	clear();
}

void WaterRipples::clear() {
	for (uint32_t i = 0; i < height.size(); i++) {
		height[i] = 0.0f;
		previous[i] = 0.0f;
		foam[i] = 0.0f;
	}
	if (pixels.size() > 0) {
		memset(pixels.ptrw(), 0, pixels.size());
	}
	active = false;
	dirty = true;
	accumulator = 0.0f;
}

void WaterRipples::add_impulse(const Vector2 &p_position, float p_height, float p_radius) {
	if (cells.x == 0) {
		return;
	}
	const Vector2 cell_size(size.x / (cells.x - 1), size.y / (cells.y - 1));
	const float radius = MAX(p_radius, MAX(cell_size.x, cell_size.y) * 1.5f);
	const Vector2 from = (p_position - Vector2(radius, radius) * 2.0f + size * 0.5f) / cell_size;
	const Vector2 to = (p_position + Vector2(radius, radius) * 2.0f + size * 0.5f) / cell_size;
	for (int y = MAX(int(from.y), 1); y <= MIN(int(to.y) + 1, cells.y - 2); y++) {
		for (int x = MAX(int(from.x), 1); x <= MIN(int(to.x) + 1, cells.x - 2); x++) {
			const float d = (Vector2(x, y) * cell_size - size * 0.5f - p_position).length() / radius;
			if (d < 2.0f) {
				// A dip with a ring raised round it, so no water is made or lost
				// however often something pushes.
				const float shape = d < 1.0f ? -(0.5f + 0.5f * Math::cos(d * (float)Math::PI)) : 0.156f * Math::sin((d - 1.0f) * (float)Math::PI);
				float &h = height[y * cells.x + x];
				h = CLAMP(h + p_height * shape, -MAX_HEIGHT, MAX_HEIGHT);
				active = true;
			}
		}
	}
}

void WaterRipples::add_foam(const Vector2 &p_position, float p_amount, float p_radius) {
	if (cells.x == 0) {
		return;
	}
	const Vector2 cell_size(size.x / (cells.x - 1), size.y / (cells.y - 1));
	const Vector2 from = (p_position - Vector2(p_radius, p_radius) + size * 0.5f) / cell_size;
	const Vector2 to = (p_position + Vector2(p_radius, p_radius) + size * 0.5f) / cell_size;
	for (int y = MAX(int(from.y), 0); y <= MIN(int(to.y) + 1, cells.y - 1); y++) {
		for (int x = MAX(int(from.x), 0); x <= MIN(int(to.x) + 1, cells.x - 1); x++) {
			const float d = (Vector2(x, y) * cell_size - size * 0.5f - p_position).length() / MAX(p_radius, 0.01f);
			if (d < 1.0f) {
				float &f = foam[y * cells.x + x];
				f = MIN(f + p_amount * (1.0f - d), 1.0f);
				active = true;
			}
		}
	}
}

float WaterRipples::_cell_height(int p_x, int p_y) const {
	return height[CLAMP(p_y, 0, cells.y - 1) * cells.x + CLAMP(p_x, 0, cells.x - 1)];
}

float WaterRipples::get_height(const Vector2 &p_position) const {
	if (!active || cells.x == 0) {
		return 0.0f;
	}
	const Vector2 at = (p_position / size + Vector2(0.5, 0.5)) * Vector2(cells.x - 1, cells.y - 1);
	const int x = int(Math::floor(at.x));
	const int y = int(Math::floor(at.y));
	const float fx = at.x - x;
	const float fy = at.y - y;
	return Math::lerp(Math::lerp(_cell_height(x, y), _cell_height(x + 1, y), fx),
			Math::lerp(_cell_height(x, y + 1), _cell_height(x + 1, y + 1), fx), fy);
}

void WaterRipples::_step() {
	const float cell = size.x / (cells.x - 1);
	// The wave equation is only stable while this stays under 0.5.
	const float k = MIN(Math::pow(WAVE_SPEED * STEP / cell, 2.0f), 0.3f);
	for (int y = 1; y < cells.y - 1; y++) {
		const float *row = &height[y * cells.x];
		float *out = &previous[y * cells.x];
		for (int x = 1; x < cells.x - 1; x++) {
			const float around = row[x - 1] + row[x + 1] + row[x - cells.x] + row[x + cells.x];
			const float velocity = (row[x] - out[x]) * 0.988f;
			out[x] = CLAMP((row[x] + velocity + k * (around - 4.0f * row[x])) * 0.997f, -MAX_HEIGHT, MAX_HEIGHT);
		}
	}
	// The edges mirror the row inside them: rings bounce off the walls.
	for (int x = 0; x < cells.x; x++) {
		previous[x] = previous[cells.x + x];
		previous[(cells.y - 1) * cells.x + x] = previous[(cells.y - 2) * cells.x + x];
	}
	for (int y = 0; y < cells.y; y++) {
		previous[y * cells.x] = previous[y * cells.x + 1];
		previous[y * cells.x + cells.x - 1] = previous[y * cells.x + cells.x - 2];
	}
	SWAP(height, previous);
}

bool WaterRipples::update(float p_delta) {
	if (cells.x == 0 || (!active && !dirty)) {
		return false;
	}
	accumulator = MIN(accumulator + p_delta, STEP * 4.0f);
	bool stepped = false;
	while (active && accumulator >= STEP) {
		accumulator -= STEP;
		_step();
		for (uint32_t i = 0; i < foam.size(); i++) {
			foam[i] *= 0.985f;
		}
		stepped = true;
	}
	if (!stepped && !dirty) {
		return false;
	}

	float loudest = 0.0f;
	const float inverse_x = (cells.x - 1) / size.x * 0.5f;
	const float inverse_y = (cells.y - 1) / size.y * 0.5f;
	uint16_t *out = reinterpret_cast<uint16_t *>(pixels.ptrw());
	for (int y = 0; y < cells.y; y++) {
		for (int x = 0; x < cells.x; x++) {
			const int i = y * cells.x + x;
			const float h = height[i];
			loudest = MAX(loudest, MAX(Math::abs(h), MAX(Math::abs(previous[i]), foam[i] * 0.01f)));
			out[i * 4 + 0] = Math::make_half_float(h);
			out[i * 4 + 1] = Math::make_half_float((_cell_height(x + 1, y) - _cell_height(x - 1, y)) * inverse_x);
			out[i * 4 + 2] = Math::make_half_float((_cell_height(x, y + 1) - _cell_height(x, y - 1)) * inverse_y);
			out[i * 4 + 3] = Math::make_half_float(foam[i]);
		}
	}
	if (active && loudest < 0.0004f) {
		clear();
		out = reinterpret_cast<uint16_t *>(pixels.ptrw());
	}
	dirty = false;

	const Ref<Image> image = Image::create_from_data(cells.x, cells.y, false, Image::FORMAT_RGBAH, pixels);
	if (texture.is_null()) {
		texture = ImageTexture::create_from_image(image);
	} else {
		texture->update(image);
	}
	return true;
}

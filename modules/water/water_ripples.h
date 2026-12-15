/**************************************************************************/
/*  water_ripples.h                                                       */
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

#include "core/math/vector2.h"
#include "core/math/vector2i.h"
#include "core/templates/local_vector.h"
#include "scene/resources/image_texture.h"

// The rings on a Water3D: a small wave simulation on the CPU. It only runs while
// something has disturbed the water, so still water costs nothing.
class WaterRipples {
	static constexpr float STEP = 1.0f / 60.0f;
	static constexpr float WAVE_SPEED = 1.1f; // Metres per second.
	static constexpr float MAX_HEIGHT = 0.12f;

	Vector2i cells = Vector2i(0, 0);
	Vector2 size;
	LocalVector<float> height;
	LocalVector<float> previous;
	LocalVector<float> foam;
	float accumulator = 0.0f;
	bool active = false;
	bool dirty = false;

	Vector<uint8_t> pixels;
	Ref<ImageTexture> texture;

	float _cell_height(int p_x, int p_y) const;
	void _step();

public:
	void configure(const Vector2 &p_size);
	void clear();
	// Positions in metres from the middle of the water.
	void add_impulse(const Vector2 &p_position, float p_height, float p_radius);
	void add_foam(const Vector2 &p_position, float p_amount, float p_radius);
	float get_height(const Vector2 &p_position) const;
	bool is_active() const { return active; }
	// Advances the simulation. Returns true when the texture changed.
	bool update(float p_delta);
	Ref<ImageTexture> get_texture() const { return texture; }
};

/**************************************************************************/
/*  grass_bend_field.h                                                    */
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

#include "core/io/image.h"
#include "core/math/vector2.h"
#include "core/math/vector2i.h"
#include "core/math/vector3.h"
#include "core/templates/local_vector.h"

// The physics of grass that has been walked through: a square of damped
// springs on the ground, one per cell, each coupled to its neighbours. Things
// push the springs aside; they swing back past upright and settle, and the
// coupling carries the disturbance outward as a wave.
class GrassBendField {
	struct Cell {
		Vector2 lean;
		Vector2 velocity;
		float trample = 0.0f;
		float height = 0.0f; // Of whatever last disturbed the cell.
	};

	// A blast's front, on its way out.
	struct Blast {
		Vector2 position;
		float height = 0.0f;
		float radius = 0.0f;
		float strength = 0.0f;
		float front = 0.0f;
	};

	LocalVector<Cell> cells;
	LocalVector<Vector2> forces;
	LocalVector<Blast> blasts;
	int size = 0;
	float cell_size = 0.25f;
	Vector2i corner; // The world cell that cells[0] stands for.
	bool placed = false;
	bool active = false;
	float time_left = 0.0f;

	Cell &_cell(int p_x, int p_z) { return cells[p_z * size + p_x]; }
	bool _cell_range(const Vector2 &p_position, float p_radius, Vector2i &r_from, Vector2i &r_to) const;
	void _advance_blasts(float p_delta);

public:
	struct Settings {
		float stiffness = 60.0f;
		float damping = 4.0f;
		float spread = 0.35f; // 0 to 1, how strongly waves travel outward.
		float recovery_time = 4.0f;
	};

	void configure(float p_area, float p_cell_size);
	void clear();
	// Keeps the square around a point of the world, carrying over what it holds.
	void recenter(const Vector2 &p_center);
	// Something standing at a spot: blades lean away from it and are flattened.
	void push(const Vector2 &p_position, float p_height, float p_radius, float p_strength, float p_trample, float p_delta);
	// A sudden blast from a spot, reaching out to a radius.
	void impulse(const Vector2 &p_position, float p_height, float p_radius, float p_strength);
	// Moves the springs on. True while anything is still moving or flattened.
	bool step(float p_delta, const Settings &p_settings);

	bool is_active() const { return active; }
	int get_size() const { return size; }
	float get_area() const { return size * cell_size; }
	Vector2 get_origin() const { return Vector2(corner) * cell_size; }
	// xy the lean and z the trample at a spot, all zero outside the square.
	Vector3 sample(const Vector2 &p_position) const;
	// Fills an RGBAH image of get_size() a side: lean, trample, height.
	void write_image(const Ref<Image> &p_image) const;
};

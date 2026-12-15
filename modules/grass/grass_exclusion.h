/**************************************************************************/
/*  grass_exclusion.h                                                     */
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

#include "core/math/rect2.h"
#include "core/math/vector2i.h"
#include "core/math/vector3.h"
#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"

// The triangles of the meshes grass must keep off, sorted into squares of the
// ground so that each clump only looks at the few near it.
class GrassExclusion {
	struct Triangle {
		Vector3 point[3];
	};

	LocalVector<Triangle> triangles;
	HashMap<Vector2i, LocalVector<uint32_t>> cells;
	Rect2 area;
	float margin = 0.0f;

public:
	// Over the ground inside p_area (x and z), keeping p_margin clear around
	// every triangle.
	void setup(const Rect2 &p_area, float p_margin);
	void add_triangle(const Vector3 &p_a, const Vector3 &p_b, const Vector3 &p_c);
	bool is_empty() const { return triangles.is_empty(); }
	// Whether a triangle passes within the margin of a spot, at a height between
	// p_below under it and p_above over it.
	bool covers(const Vector3 &p_point, float p_below, float p_above) const;
};

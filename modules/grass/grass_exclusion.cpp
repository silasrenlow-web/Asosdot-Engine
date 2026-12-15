/**************************************************************************/
/*  grass_exclusion.cpp                                                   */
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

#include "grass_exclusion.h"

#include "core/math/math_funcs.h"

static constexpr float CELL = 1.0f;

static Vector2i cell_of(float p_x, float p_z) {
	return Vector2i(int(Math::floor(p_x / CELL)), int(Math::floor(p_z / CELL)));
}

void GrassExclusion::setup(const Rect2 &p_area, float p_margin) {
	triangles.clear();
	cells.clear();
	area = p_area;
	margin = MAX(p_margin, 0.0f);
}

void GrassExclusion::add_triangle(const Vector3 &p_a, const Vector3 &p_b, const Vector3 &p_c) {
	const float min_x = MIN(p_a.x, MIN(p_b.x, p_c.x)) - margin;
	const float max_x = MAX(p_a.x, MAX(p_b.x, p_c.x)) + margin;
	const float min_z = MIN(p_a.z, MIN(p_b.z, p_c.z)) - margin;
	const float max_z = MAX(p_a.z, MAX(p_b.z, p_c.z)) + margin;
	const Rect2 reach = Rect2(min_x, min_z, max_x - min_x, max_z - min_z);
	if (!area.intersects(reach, true)) {
		return;
	}
	const uint32_t index = triangles.size();
	triangles.push_back({ { p_a, p_b, p_c } });

	// Only the squares over the grass, however big the triangle is.
	const Rect2 over = area.intersection(reach);
	const Vector2i from = cell_of(over.position.x, over.position.y);
	const Vector2i to = cell_of(over.get_end().x, over.get_end().y);
	for (int z = from.y; z <= to.y; z++) {
		for (int x = from.x; x <= to.x; x++) {
			cells[Vector2i(x, z)].push_back(index);
		}
	}
}

bool GrassExclusion::covers(const Vector3 &p_point, float p_below, float p_above) const {
	const LocalVector<uint32_t> *near = cells.getptr(cell_of(p_point.x, p_point.z));
	if (!near) {
		return false;
	}
	const float low = p_point.y - p_below;
	const float high = p_point.y + p_above;
	const Vector2 spot(p_point.x, p_point.z);
	for (const uint32_t index : *near) {
		const Vector3 *point = triangles[index].point;
		if (MIN(point[0].y, MIN(point[1].y, point[2].y)) > high || MAX(point[0].y, MAX(point[1].y, point[2].y)) < low) {
			continue;
		}
		const Vector2 flat[3] = { Vector2(point[0].x, point[0].z), Vector2(point[1].x, point[1].z), Vector2(point[2].x, point[2].z) };

		// Straight over or under it.
		const float area_twice = (flat[1] - flat[0]).cross(flat[2] - flat[0]);
		if (Math::abs(area_twice) > 0.00001f) {
			const float v = (spot - flat[0]).cross(flat[2] - flat[0]) / area_twice;
			const float w = (flat[1] - flat[0]).cross(spot - flat[0]) / area_twice;
			if (v >= 0.0f && w >= 0.0f && v + w <= 1.0f) {
				const float height = point[0].y + (point[1].y - point[0].y) * v + (point[2].y - point[0].y) * w;
				if (height >= low && height <= high) {
					return true;
				}
				continue;
			}
		}

		// Or beside it, or a wall, which seen from above is only a line.
		for (int i = 0; i < 3; i++) {
			const int j = (i + 1) % 3;
			const Vector2 along = flat[j] - flat[i];
			const float length_squared = along.length_squared();
			const float t = length_squared > 0.000001f ? CLAMP((spot - flat[i]).dot(along) / length_squared, 0.0f, 1.0f) : 0.0f;
			if (spot.distance_to(flat[i] + along * t) > MAX(margin, 0.001f)) {
				continue;
			}
			// An upright edge covers every height between its ends.
			const float a = length_squared > 0.000001f ? Math::lerp(float(point[i].y), float(point[j].y), t) : float(point[i].y);
			const float b = length_squared > 0.000001f ? a : float(point[j].y);
			if (MAX(a, b) >= low && MIN(a, b) <= high) {
				return true;
			}
		}
	}
	return false;
}

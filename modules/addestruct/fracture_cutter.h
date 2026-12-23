/**************************************************************************/
/*  fracture_cutter.h                                                     */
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

#include "core/math/aabb.h"
#include "core/math/color.h"
#include "core/math/vector2.h"
#include "core/templates/local_vector.h"
#include "core/templates/vector.h"
#include "scene/resources/mesh.h"

// One corner of a triangle, with everything that has to survive a cut.
struct FractureVertex {
	Vector3 position;
	Vector3 normal;
	float tangent[4] = { 1, 0, 0, 1 };
	Vector2 uv;
	Vector2 uv2;
	Color color = Color(1, 1, 1, 1);
};

// The mesh to break, on the CPU: three vertices per triangle.
struct FractureSource {
	Vector<FractureVertex> vertices;
	Vector<int> slots; // The surface each triangle belongs to.
	int slot_count = 0;
	bool has_uv2 = false;
	bool has_color = false;

	bool is_empty() const { return slots.is_empty(); }
	static FractureSource from_mesh(const Ref<Mesh> &p_mesh);
};

// A run of triangles of one piece that share a material and face one neighbor.
struct FracturePart {
	enum {
		OUTSIDE = -1,
		SEVERAL = -2, // Faces more than one piece, so it is always drawn.
	};

	int slot = 0; // -1 is the inside material.
	int neighbor = OUTSIDE; // The piece on the other side of the cut.
	int vertex_start = 0;
	int vertex_count = 0;
	int index_start = 0;
	int index_count = 0;
};

struct FracturePiece {
	Vector3 center;
	float volume = 0.0f;
	AABB aabb;
	Vector<FractureVertex> vertices;
	Vector<int> indices; // Relative to the part's first vertex.
	Vector<FracturePart> parts;
	Vector<Vector3> hull;
	Vector<int> neighbors;
};

struct FractureSettings {
	enum Pattern {
		PATTERN_CHUNKS,
		PATTERN_GLASS,
		PATTERN_SPLINTERS,
		PATTERN_PLATES,
	};

	int pattern = PATTERN_CHUNKS;
	int pieces = 24;
	uint32_t seed = 0;
	float jaggedness = 0.0f;
	bool hollow = false;
	float thickness = 0.02f;
	Vector3 grain;
	float splinter_length = 6.0f;
	// Where the cracks start. Glass spreads from here, the rest get smaller near it.
	bool has_focus = false;
	Vector3 focus;
};

namespace FractureCutter {

constexpr int SLOT_INSIDE = -1;

// Cuts the mesh into closed pieces that together fill it. Safe to call from any
// thread. Returns nothing (and says why in r_error) if there is no solid to cut.
Vector<FracturePiece> cut(const FractureSource &p_source, const FractureSettings &p_settings, String *r_error = nullptr);

} // namespace FractureCutter

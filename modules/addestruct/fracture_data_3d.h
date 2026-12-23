/**************************************************************************/
/*  fracture_data_3d.h                                                    */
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

#include "fracture_cutter.h"

#include "core/io/resource.h"

// The pieces a Fracture3D breaks into, cut ahead of time and saved with the scene.
// Nothing changes them afterwards, so copies of a node share one.
class FractureData3D : public Resource {
	GDCLASS(FractureData3D, Resource);

	FractureSource source;
	Vector<FracturePiece> pieces;
	uint32_t settings_hash = 0;
	Vector<Vector3> crack_lines; // Pairs, worked out when first asked for.
	Vector<int> crack_line_pieces; // The piece each pair belongs to.

	void _set_pieces(const PackedByteArray &p_bytes);
	PackedByteArray _get_pieces() const;
	void _set_settings_hash(int64_t p_hash) { settings_hash = p_hash; }
	int64_t _get_settings_hash() const { return settings_hash; }

protected:
	static void _bind_methods();

public:
	void setup(const FractureSource &p_source, const Vector<FracturePiece> &p_pieces, uint32_t p_settings_hash);
	const FractureSource &get_source() const { return source; }
	const Vector<FracturePiece> &get_pieces() const { return pieces; }
	uint32_t get_settings_hash() const { return settings_hash; }

	// Where the cuts reach the surface, for drawing.
	const Vector<Vector3> &get_crack_lines();
	const Vector<int> &get_crack_line_pieces();

	// The surface of the whole mesh, for collision.
	PackedVector3Array get_surface_faces() const;

	// Joins pieces into one set of arrays per material: 0 is the inside, then one per surface.
	// Cuts between two pieces that are both in p_together are left out, since nobody can see them.
	LocalVector<Array> build_arrays(const LocalVector<int> &p_pieces, const LocalVector<uint8_t> *p_together, const LocalVector<Transform3D> *p_transforms = nullptr) const;

	int get_piece_count() const { return pieces.size(); }
	Vector3 get_piece_center(int p_piece) const;
	float get_piece_volume(int p_piece) const;
	int get_triangle_count() const;
};

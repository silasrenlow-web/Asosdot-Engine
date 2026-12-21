/**************************************************************************/
/*  spinning_blades.h                                                     */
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

#include "core/templates/local_vector.h"
#include "scene/resources/mesh.h"

class MeshInstance3D;
class MultiMeshInstance3D;
class Node;
class Node3D;

// The model's own blades, motion blurred. The geometry inside the spinning
// volume is cut out of its meshes (only in what is drawn: no node, mesh or
// scene file is changed) and drawn as many faint copies spread along the arc it
// sweeps.
class SpinningBlades {
	// The meshes this rotor took blades from.
	LocalVector<ObjectID> sources;
	MultiMeshInstance3D *ghosts = nullptr;
	// The blades with their own materials, for when they turn slowly or not at all.
	MeshInstance3D *solid = nullptr;
	int triangle_count = 0;

	static void _apply_overrides(Node *p_mesh_instance);
	// Draws a mesh without everything any rotor has taken from it.
	static void _redraw(ObjectID p_mesh_instance);

public:
	struct Look {
		int blade_count = 4;
		int samples = 32;
		float sweep = 1.0f;
		float opacity = 0.6f;
		float sharpness = 0.35f;
		float direction = -1.0f;
		bool shaded = true;
		uint32_t layers = 1;
		// 0 at rest, 1 at full speed.
		float spool = 1.0f;
	};

	// Takes the blades out of every MeshInstance3D at and under p_source.
	void build(Node3D *p_owner, Node *p_source, float p_radius, float p_depth, float p_hub_radius);
	// Puts the model back as it was.
	void clear();
	// Spreads the copies and sets how strong each one is.
	void set_look(const Look &p_look);
	void set_turn(float p_angle);

	bool has_blades() const { return triangle_count > 0; }
	int get_triangle_count() const { return triangle_count; }
	static void free_shared();
};

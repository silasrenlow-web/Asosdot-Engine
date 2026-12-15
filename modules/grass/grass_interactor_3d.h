/**************************************************************************/
/*  grass_interactor_3d.h                                                 */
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
#include "scene/3d/node_3d.h"

// Something grass gets out of the way of. Put one under a character, a wheel
// or anything that moves through the grass: every Grass3D in the same world
// bends around it and springs back behind it.
class GrassInteractor3D : public Node3D {
	GDCLASS(GrassInteractor3D, Node3D);

	static LocalVector<GrassInteractor3D *> interactors;

	bool enabled = true;
	float radius = 0.5;
	float strength = 1.0;
	float trample = 0.8;

protected:
	void _notification(int p_what);
	static void _bind_methods();

public:
	static const LocalVector<GrassInteractor3D *> &get_interactors() { return interactors; }

	void set_enabled(bool p_enabled);
	bool is_enabled() const { return enabled; }
	void set_radius(float p_radius);
	float get_radius() const { return radius; }
	void set_strength(float p_strength);
	float get_strength() const { return strength; }
	void set_trample(float p_trample);
	float get_trample() const { return trample; }
};

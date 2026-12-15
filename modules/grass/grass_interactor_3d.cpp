/**************************************************************************/
/*  grass_interactor_3d.cpp                                               */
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

#include "grass_interactor_3d.h"

#include "core/object/class_db.h"

LocalVector<GrassInteractor3D *> GrassInteractor3D::interactors;

void GrassInteractor3D::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_TREE: {
			interactors.push_back(this);
		} break;
		case NOTIFICATION_EXIT_TREE: {
			interactors.erase(this);
		} break;
	}
}

void GrassInteractor3D::set_enabled(bool p_enabled) {
	enabled = p_enabled;
}

void GrassInteractor3D::set_radius(float p_radius) {
	radius = MAX(p_radius, 0.01f);
	update_gizmos();
}

void GrassInteractor3D::set_strength(float p_strength) {
	strength = MAX(p_strength, 0.0f);
}

void GrassInteractor3D::set_trample(float p_trample) {
	trample = CLAMP(p_trample, 0.0f, 1.0f);
}

void GrassInteractor3D::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_enabled", "enabled"), &GrassInteractor3D::set_enabled);
	ClassDB::bind_method(D_METHOD("is_enabled"), &GrassInteractor3D::is_enabled);
	ClassDB::bind_method(D_METHOD("set_radius", "radius"), &GrassInteractor3D::set_radius);
	ClassDB::bind_method(D_METHOD("get_radius"), &GrassInteractor3D::get_radius);
	ClassDB::bind_method(D_METHOD("set_strength", "strength"), &GrassInteractor3D::set_strength);
	ClassDB::bind_method(D_METHOD("get_strength"), &GrassInteractor3D::get_strength);
	ClassDB::bind_method(D_METHOD("set_trample", "trample"), &GrassInteractor3D::set_trample);
	ClassDB::bind_method(D_METHOD("get_trample"), &GrassInteractor3D::get_trample);

	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "enabled"), "set_enabled", "is_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "radius", PROPERTY_HINT_RANGE, "0.05,5,0.01,or_greater,suffix:m"), "set_radius", "get_radius");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "strength", PROPERTY_HINT_RANGE, "0,1.2,0.01,or_greater"), "set_strength", "get_strength");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "trample", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_trample", "get_trample");
}

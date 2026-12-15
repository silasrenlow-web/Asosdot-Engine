/**************************************************************************/
/*  water_drain_3d.cpp                                                    */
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

#include "water_drain_3d.h"

#include "water_3d.h"

#include "core/object/class_db.h"

Water3D *WaterDrain3D::get_water() const {
	return water_id.is_valid() ? ObjectDB::get_instance<Water3D>(water_id) : nullptr;
}

void WaterDrain3D::_attach() {
	_detach();
	Water3D *water = nullptr;
	if (water_path.is_empty()) {
		water = Object::cast_to<Water3D>(get_parent());
	} else if (has_node(water_path)) {
		water = Object::cast_to<Water3D>(get_node(water_path));
	}
	if (water) {
		water_id = water->get_instance_id();
		water->add_drain(this);
	}
	update_configuration_warnings();
}

void WaterDrain3D::_detach() {
	Water3D *water = get_water();
	if (water) {
		water->remove_drain(this);
	}
	water_id = ObjectID();
}

void WaterDrain3D::_changed() {
	Water3D *water = get_water();
	if (water) {
		water->update_gizmos();
	}
	update_gizmos();
}

void WaterDrain3D::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_READY: {
			// Once more: a water named by path may have entered after this.
			_attach();
		} break;
		case NOTIFICATION_ENTER_TREE: {
			_attach();
		} break;
		case NOTIFICATION_EXIT_TREE: {
			_detach();
		} break;
		case NOTIFICATION_TRANSFORM_CHANGED: {
			_changed();
		} break;
	}
}

void WaterDrain3D::set_radius(float p_radius) {
	radius = MAX(p_radius, 0.02f);
	_changed();
}

float WaterDrain3D::get_radius() const {
	return radius;
}

void WaterDrain3D::set_strength(float p_strength) {
	strength = MAX(p_strength, 0.0f);
	_changed();
}

float WaterDrain3D::get_strength() const {
	return strength;
}

void WaterDrain3D::set_water_path(const NodePath &p_path) {
	water_path = p_path;
	if (is_inside_tree()) {
		_attach();
		_changed();
	}
}

NodePath WaterDrain3D::get_water_path() const {
	return water_path;
}

float WaterDrain3D::get_share() const {
	const Water3D *water = get_water();
	return water ? water->get_drain_share(this) : 0.0f;
}

PackedStringArray WaterDrain3D::get_configuration_warnings() const {
	PackedStringArray warnings = Node3D::get_configuration_warnings();
	if (is_inside_tree() && !get_water()) {
		warnings.push_back(RTR("WaterDrain3D needs a Water3D: make it a child of one, or set Water."));
	}
	return warnings;
}

void WaterDrain3D::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_radius", "radius"), &WaterDrain3D::set_radius);
	ClassDB::bind_method(D_METHOD("get_radius"), &WaterDrain3D::get_radius);
	ClassDB::bind_method(D_METHOD("set_strength", "strength"), &WaterDrain3D::set_strength);
	ClassDB::bind_method(D_METHOD("get_strength"), &WaterDrain3D::get_strength);
	ClassDB::bind_method(D_METHOD("set_water_path", "path"), &WaterDrain3D::set_water_path);
	ClassDB::bind_method(D_METHOD("get_water_path"), &WaterDrain3D::get_water_path);
	ClassDB::bind_method(D_METHOD("get_share"), &WaterDrain3D::get_share);

	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "radius", PROPERTY_HINT_RANGE, "0.02,3,0.01,or_greater,suffix:m"), "set_radius", "get_radius");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "strength", PROPERTY_HINT_RANGE, "0,4,0.01,or_greater"), "set_strength", "get_strength");
	ADD_PROPERTY(PropertyInfo(Variant::NODE_PATH, "water", PROPERTY_HINT_NODE_PATH_VALID_TYPES, "Water3D"), "set_water_path", "get_water_path");
}

WaterDrain3D::WaterDrain3D() {
	set_notify_transform(true);
}

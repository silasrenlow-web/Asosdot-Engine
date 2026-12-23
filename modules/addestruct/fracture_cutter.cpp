/**************************************************************************/
/*  fracture_cutter.cpp                                                   */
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

#include "fracture_cutter.h"

#include "core/math/random_pcg.h"
#include "core/object/worker_thread_pool.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"

#include <manifold/manifold.h>

namespace {

enum {
	PROP_POSITION = 0,
	PROP_NORMAL = 3,
	PROP_TANGENT = 6,
	PROP_UV = 10,
	PROP_UV2 = 12,
	PROP_COLOR = 14,
	PROP_COUNT = 18,
};

// The cells are cut in double precision: neighbours must agree on their shared planes.
struct Vec3d {
	double x = 0, y = 0, z = 0;

	Vec3d() {}
	Vec3d(double p_x, double p_y, double p_z) :
			x(p_x), y(p_y), z(p_z) {}
	Vec3d(const Vector3 &p_v) :
			x(p_v.x), y(p_v.y), z(p_v.z) {}
	Vec3d operator+(const Vec3d &p_v) const { return Vec3d(x + p_v.x, y + p_v.y, z + p_v.z); }
	Vec3d operator-(const Vec3d &p_v) const { return Vec3d(x - p_v.x, y - p_v.y, z - p_v.z); }
	Vec3d operator*(double p_s) const { return Vec3d(x * p_s, y * p_s, z * p_s); }
	double dot(const Vec3d &p_v) const { return x * p_v.x + y * p_v.y + z * p_v.z; }
	Vec3d cross(const Vec3d &p_v) const { return Vec3d(y * p_v.z - z * p_v.y, z * p_v.x - x * p_v.z, x * p_v.y - y * p_v.x); }
	double length() const { return Math::sqrt(dot(*this)); }
	Vec3d normalized() const {
		const double l = length();
		return l > 0 ? *this * (1.0 / l) : Vec3d();
	}
	Vector3 to_vector3() const { return Vector3(x, y, z); }
};

// ---------------------------------------------------------------------------
// From triangles to a solid
// ---------------------------------------------------------------------------

// Gives corners at (nearly) the same place the same number.
struct Welder {
	HashMap<Vector3i, LocalVector<int>> cells;
	LocalVector<Vector3> points;
	float distance = 1e-5f;

	int get(const Vector3 &p_point) {
		const float cell = distance * 4.0f;
		const Vector3i home = Vector3i((p_point / cell).floor());
		const Vector3 inside = p_point - Vector3(home) * cell;
		// Only look next door when the point is close enough to the wall for it to matter.
		for (int x = inside.x < distance ? -1 : 0; x <= (inside.x > cell - distance ? 1 : 0); x++) {
			for (int y = inside.y < distance ? -1 : 0; y <= (inside.y > cell - distance ? 1 : 0); y++) {
				for (int z = inside.z < distance ? -1 : 0; z <= (inside.z > cell - distance ? 1 : 0); z++) {
					const LocalVector<int> *found = cells.getptr(home + Vector3i(x, y, z));
					if (!found) {
						continue;
					}
					for (int index : *found) {
						if (points[index].distance_squared_to(p_point) <= distance * distance) {
							return index;
						}
					}
				}
			}
		}
		const int index = points.size();
		points.push_back(p_point);
		cells[home].push_back(index);
		return index;
	}
};

uint64_t edge_key(int p_a, int p_b) {
	return (uint64_t(uint32_t(p_a)) << 32) | uint32_t(p_b);
}

struct SolidTriangle {
	int point[3];
	FractureVertex corner[3];
	int slot;
};

struct SolidBuilder {
	HashMap<uint32_t, int> slot_of_id;
	uint32_t first_id = 0;
	int slot_count = 0;

	uint32_t id_of(int p_slot) const { return first_id + p_slot + 1; }

	void setup(int p_slot_count) {
		slot_count = p_slot_count;
		first_id = manifold::Manifold::ReserveIDs(p_slot_count + 1);
		for (int i = -1; i < p_slot_count; i++) {
			slot_of_id[id_of(i)] = i;
		}
	}

	manifold::Manifold build(const LocalVector<SolidTriangle> &p_triangles, const LocalVector<Vector3> &p_points) const {
		manifold::MeshGL64 mesh;
		mesh.numProp = PROP_COUNT;
		mesh.vertProperties.reserve(p_triangles.size() * 3 * PROP_COUNT);
		LocalVector<int> first_use;
		first_use.resize(p_points.size());
		for (int &use : first_use) {
			use = -1;
		}
		for (int slot = -1; slot < slot_count; slot++) {
			const size_t begin = mesh.triVerts.size();
			for (const SolidTriangle &triangle : p_triangles) {
				if (triangle.slot != slot) {
					continue;
				}
				// Triangles are clockwise in the engine and counter-clockwise in the library.
				for (int corner : { 0, 2, 1 }) {
					const FractureVertex &v = triangle.corner[corner];
					// Corners that belong together must be at exactly the same place.
					const Vector3 &p = p_points[triangle.point[corner]];
					const uint64_t index = mesh.vertProperties.size() / PROP_COUNT;
					const double properties[PROP_COUNT] = {
						p.x, p.y, p.z,
						v.normal.x, v.normal.y, v.normal.z,
						v.tangent[0], v.tangent[1], v.tangent[2], v.tangent[3],
						v.uv.x, v.uv.y, v.uv2.x, v.uv2.y,
						v.color.r, v.color.g, v.color.b, v.color.a
					};
					mesh.vertProperties.insert(mesh.vertProperties.end(), properties, properties + PROP_COUNT);
					mesh.triVerts.push_back(index);
					int &first = first_use[triangle.point[corner]];
					if (first < 0) {
						first = index;
					} else {
						mesh.mergeFromVert.push_back(index);
						mesh.mergeToVert.push_back(first);
					}
				}
			}
			if (mesh.triVerts.size() > begin) {
				mesh.runIndex.push_back(begin);
				mesh.runOriginalID.push_back(id_of(slot));
			}
		}
		mesh.runIndex.push_back(mesh.triVerts.size());
		return manifold::Manifold(mesh);
	}
};

int find_root(LocalVector<int> &r_parents, int p_index) {
	while (r_parents[p_index] != p_index) {
		r_parents[p_index] = r_parents[r_parents[p_index]];
		p_index = r_parents[p_index];
	}
	return p_index;
}

// Which way is out at every point, scaled so that moving by it moves each face by one.
LocalVector<Vector3> offset_directions(const LocalVector<SolidTriangle> &p_triangles, const LocalVector<Vector3> &p_points) {
	LocalVector<Vector3> sums;
	sums.resize(p_points.size());
	for (Vector3 &sum : sums) {
		sum = Vector3();
	}
	LocalVector<Vector3> face_normals;
	for (const SolidTriangle &triangle : p_triangles) {
		const Vector3 &a = p_points[triangle.point[0]];
		const Vector3 &b = p_points[triangle.point[1]];
		const Vector3 &c = p_points[triangle.point[2]];
		const Vector3 normal = (c - a).cross(b - a).normalized();
		face_normals.push_back(normal);
		sums[triangle.point[0]] += normal * (b - a).angle_to(c - a);
		sums[triangle.point[1]] += normal * (c - b).angle_to(a - b);
		sums[triangle.point[2]] += normal * (a - c).angle_to(b - c);
	}
	LocalVector<float> least;
	least.resize(p_points.size());
	for (uint32_t i = 0; i < sums.size(); i++) {
		sums[i].normalize();
		least[i] = 1.0f;
	}
	for (uint32_t t = 0; t < p_triangles.size(); t++) {
		for (int point : p_triangles[t].point) {
			least[point] = MIN(least[point], sums[point].dot(face_normals[t]));
		}
	}
	for (uint32_t i = 0; i < sums.size(); i++) {
		sums[i] /= MAX(least[i], 0.35f);
	}
	return sums;
}

double signed_volume(const LocalVector<SolidTriangle> &p_triangles, const LocalVector<Vector3> &p_points) {
	double volume = 0.0;
	for (const SolidTriangle &triangle : p_triangles) {
		const Vec3d a = p_points[triangle.point[0]];
		const Vec3d b = p_points[triangle.point[1]];
		const Vec3d c = p_points[triangle.point[2]];
		volume += a.dot(c.cross(b)) / 6.0;
	}
	return volume;
}

void flip(LocalVector<SolidTriangle> &r_triangles, bool p_normals) {
	for (SolidTriangle &triangle : r_triangles) {
		SWAP(triangle.point[1], triangle.point[2]);
		SWAP(triangle.corner[1], triangle.corner[2]);
		if (p_normals) {
			for (FractureVertex &corner : triangle.corner) {
				corner.normal = -corner.normal;
			}
		}
	}
}

// The same surface moved inwards.
void moved_in(const LocalVector<SolidTriangle> &p_triangles, const LocalVector<Vector3> &p_points, const LocalVector<Vector3> &p_directions, float p_distance, LocalVector<SolidTriangle> &r_triangles, LocalVector<Vector3> &r_points) {
	r_points.resize(p_points.size());
	for (uint32_t i = 0; i < p_points.size(); i++) {
		r_points[i] = p_points[i] - p_directions[i] * p_distance;
	}
	r_triangles = p_triangles;
	for (SolidTriangle &triangle : r_triangles) {
		triangle.slot = FractureCutter::SLOT_INSIDE;
	}
}

struct Solid {
	manifold::Manifold manifold;
	bool is_shell = false; // Mostly surface: there is no point in cracks that start in the middle.
	int skipped = 0;
};

Solid build_solid(const FractureSource &p_source, const FractureSettings &p_settings, const SolidBuilder &p_builder) {
	Solid solid;

	AABB bounds;
	for (int i = 0; i < p_source.vertices.size(); i++) {
		if (i == 0) {
			bounds.position = p_source.vertices[i].position;
		} else {
			bounds.expand_to(p_source.vertices[i].position);
		}
	}
	const float size = bounds.get_longest_axis_size();

	Welder welder;
	welder.distance = MAX(size * 1e-5f, 1e-6f);
	LocalVector<SolidTriangle> triangles;
	for (int t = 0; t < p_source.slots.size(); t++) {
		SolidTriangle triangle;
		triangle.slot = p_source.slots[t];
		for (int c = 0; c < 3; c++) {
			triangle.corner[c] = p_source.vertices[t * 3 + c];
			triangle.point[c] = welder.get(triangle.corner[c].position);
		}
		if (triangle.point[0] != triangle.point[1] && triangle.point[1] != triangle.point[2] && triangle.point[2] != triangle.point[0]) {
			triangles.push_back(triangle);
		}
	}

	// Most models are several shapes pushed into each other. Each is made solid on its own.
	LocalVector<int> parents;
	parents.resize(welder.points.size());
	for (uint32_t i = 0; i < parents.size(); i++) {
		parents[i] = i;
	}
	for (const SolidTriangle &triangle : triangles) {
		parents[find_root(parents, triangle.point[0])] = find_root(parents, triangle.point[1]);
		parents[find_root(parents, triangle.point[1])] = find_root(parents, triangle.point[2]);
	}
	HashMap<int, int> shape_of_root;
	LocalVector<LocalVector<SolidTriangle>> shapes;
	for (const SolidTriangle &triangle : triangles) {
		const int root = find_root(parents, triangle.point[0]);
		if (!shape_of_root.has(root)) {
			shape_of_root[root] = shapes.size();
			shapes.push_back(LocalVector<SolidTriangle>());
		}
		shapes[shape_of_root[root]].push_back(triangle);
	}

	const float thickness = MAX(p_settings.thickness, size * 1e-3f);
	std::vector<manifold::Manifold> added;
	std::vector<manifold::Manifold> removed;
	double shell_area = 0.0;
	double solid_area = 0.0;

	for (LocalVector<SolidTriangle> &shape : shapes) {
		// Points of this shape only.
		HashMap<int, int> local;
		LocalVector<Vector3> points;
		double area = 0.0;
		for (SolidTriangle &triangle : shape) {
			for (int &point : triangle.point) {
				if (!local.has(point)) {
					local[point] = points.size();
					points.push_back(welder.points[point]);
				}
				point = local[point];
			}
			area += (points[triangle.point[1]] - points[triangle.point[0]]).cross(points[triangle.point[2]] - points[triangle.point[0]]).length() * 0.5;
		}

		// Closed if every edge is walked as often one way as the other.
		HashMap<uint64_t, int> edges;
		for (const SolidTriangle &triangle : shape) {
			for (int c = 0; c < 3; c++) {
				edges[edge_key(triangle.point[c], triangle.point[(c + 1) % 3])]++;
			}
		}
		LocalVector<Pair<int, int>> rim;
		for (const KeyValue<uint64_t, int> &E : edges) {
			const int a = int(E.key >> 32);
			const int b = int(E.key & 0xffffffff);
			const int *back = edges.getptr(edge_key(b, a));
			for (int i = back ? *back : 0; i < E.value; i++) {
				rim.push_back(Pair<int, int>(a, b));
			}
		}

		if (rim.is_empty()) {
			const double volume = signed_volume(shape, points);
			bool cavity = false;
			if (volume < 0.0) {
				// Inside out: a hollow in another shape, or a shape that is simply the wrong way round.
				AABB shape_bounds(points[0], Vector3());
				for (const Vector3 &point : points) {
					shape_bounds.expand_to(point);
				}
				for (const manifold::Manifold &other : added) {
					const manifold::Box box = other.BoundingBox();
					if (AABB(Vector3(box.min.x, box.min.y, box.min.z), Vector3(box.max.x - box.min.x, box.max.y - box.min.y, box.max.z - box.min.z)).encloses(shape_bounds)) {
						cavity = true;
						break;
					}
				}
				flip(shape, false);
			}
			manifold::Manifold made = p_builder.build(shape, points);
			if (made.Status() != manifold::Manifold::Error::NoError || made.IsEmpty()) {
				solid.skipped++;
				continue;
			}
			if (cavity) {
				removed.push_back(made);
				continue;
			}
			if (p_settings.hollow) {
				LocalVector<SolidTriangle> inner;
				LocalVector<Vector3> inner_points;
				moved_in(shape, points, offset_directions(shape, points), thickness, inner, inner_points);
				if (signed_volume(inner, inner_points) > 0.0) {
					for (SolidTriangle &triangle : inner) {
						for (FractureVertex &corner : triangle.corner) {
							corner.normal = -corner.normal;
						}
					}
					const manifold::Manifold hole = p_builder.build(inner, inner_points);
					if (hole.Status() == manifold::Manifold::Error::NoError && !hole.IsEmpty()) {
						const manifold::Manifold shell = made - hole;
						if (shell.Status() == manifold::Manifold::Error::NoError && !shell.IsEmpty()) {
							made = shell;
							shell_area += area;
							solid_area -= area;
						}
					}
				}
			}
			solid_area += area;
			added.push_back(made);
		} else {
			// A sheet: give it a back and close the edge.
			LocalVector<SolidTriangle> back;
			LocalVector<Vector3> back_points;
			moved_in(shape, points, offset_directions(shape, points), thickness, back, back_points);
			for (uint32_t i = 0; i < shape.size(); i++) {
				back[i].slot = shape[i].slot; // The back of a sheet looks like its front.
			}
			flip(back, true);
			const int offset = points.size();
			LocalVector<SolidTriangle> closed(shape);
			for (SolidTriangle triangle : back) {
				for (int &point : triangle.point) {
					point += offset;
				}
				closed.push_back(triangle);
			}
			for (const Vector3 &point : back_points) {
				points.push_back(point);
			}
			for (const Pair<int, int> &edge : rim) {
				const int a = edge.first;
				const int b = edge.second;
				const int quad[2][3] = { { b, a, a + offset }, { b, a + offset, b + offset } };
				for (const int *corners : quad) {
					SolidTriangle triangle;
					triangle.slot = FractureCutter::SLOT_INSIDE;
					for (int c = 0; c < 3; c++) {
						triangle.point[c] = corners[c];
						triangle.corner[c].position = points[corners[c]];
					}
					closed.push_back(triangle);
				}
			}
			const manifold::Manifold made = p_builder.build(closed, points);
			if (made.Status() != manifold::Manifold::Error::NoError || made.IsEmpty()) {
				solid.skipped++;
				continue;
			}
			shell_area += area;
			added.push_back(made);
		}
	}

	if (added.empty()) {
		return solid;
	}
	solid.manifold = added.size() == 1 ? added[0] : manifold::Manifold::BatchBoolean(added, manifold::OpType::Add);
	for (const manifold::Manifold &hole : removed) {
		const manifold::Manifold cut = solid.manifold - hole;
		if (!cut.IsEmpty()) {
			solid.manifold = cut;
		}
	}
	const double box_volume = double(bounds.size.x) * bounds.size.y * bounds.size.z;
	solid.is_shell = shell_area > solid_area || (box_volume > 0.0 && solid.manifold.Volume() < box_volume * 0.12);
	return solid;
}

// ---------------------------------------------------------------------------
// Where the cracks go
// ---------------------------------------------------------------------------

// Cells are worked out in a space where they are round, then stretched along the grain.
struct PatternSpace {
	Basis to_pattern;
	Basis to_local;
	AABB bounds; // Of the mesh, in pattern space.

	void setup(const FractureSource &p_source, const FractureSettings &p_settings) {
		AABB local_bounds(p_source.vertices[0].position, Vector3());
		for (const FractureVertex &vertex : p_source.vertices) {
			local_bounds.expand_to(vertex.position);
		}
		if (p_settings.pattern == FractureSettings::PATTERN_SPLINTERS) {
			Vector3 grain = p_settings.grain;
			if (grain.is_zero_approx()) {
				grain[local_bounds.get_longest_axis_index()] = 1.0f;
			}
			grain.normalize();
			const Vector3 side = grain.get_any_perpendicular();
			const Basis turned(side, grain.cross(side).normalized(), grain);
			const float stretch = MAX(p_settings.splinter_length, 1.0f);
			to_local = turned * Basis::from_scale(Vector3(1, 1, stretch));
			to_pattern = to_local.inverse();
			bounds = AABB(to_pattern.xform(p_source.vertices[0].position), Vector3());
			for (const FractureVertex &vertex : p_source.vertices) {
				bounds.expand_to(to_pattern.xform(vertex.position));
			}
		} else {
			bounds = local_bounds;
		}
	}
};

bool is_inside(const FractureSource &p_source, const Vector3 &p_point) {
	// Along a direction that lines up with nothing, so edges are not hit twice.
	const Vector3 direction = Vector3(0.5773f, 0.6123f, 0.5404f).normalized();
	int crossings = 0;
	for (int t = 0; t < p_source.slots.size(); t++) {
		const Vector3 &a = p_source.vertices[t * 3].position;
		const Vector3 e1 = p_source.vertices[t * 3 + 1].position - a;
		const Vector3 e2 = p_source.vertices[t * 3 + 2].position - a;
		const Vector3 h = direction.cross(e2);
		const float det = e1.dot(h);
		if (Math::abs(det) < 1e-12f) {
			continue;
		}
		const Vector3 s = p_point - a;
		const float u = s.dot(h) / det;
		if (u < 0.0f || u > 1.0f) {
			continue;
		}
		const Vector3 q = s.cross(e1);
		const float v = direction.dot(q) / det;
		if (v < 0.0f || u + v > 1.0f || e2.dot(q) / det <= 0.0f) {
			continue;
		}
		crossings++;
	}
	return crossings & 1;
}

LocalVector<Vector3> glass_sites(const PatternSpace &p_space, const FractureSettings &p_settings, RandomPCG &r_random) {
	// Cracks run out from one spot and are joined by rings, which get wider apart further out.
	const Vector3 size = p_space.bounds.size;
	const int thin = p_space.bounds.get_shortest_axis_index();
	const int u = (thin + 1) % 3;
	const int v = (thin + 2) % 3;
	const Vector3 middle = p_space.bounds.get_center();
	Vector3 center = middle;
	if (p_settings.has_focus) {
		center = p_settings.focus.clamp(p_space.bounds.position, p_space.bounds.get_end());
		center[thin] = middle[thin];
	} else {
		center[u] += r_random.random(-0.2f, 0.2f) * size[u];
		center[v] += r_random.random(-0.2f, 0.2f) * size[v];
	}
	float reach = 0.0f;
	for (int corner = 0; corner < 4; corner++) {
		Vector3 point = middle;
		point[u] += (corner & 1 ? 0.5f : -0.5f) * size[u];
		point[v] += (corner & 2 ? 0.5f : -0.5f) * size[v];
		reach = MAX(reach, point.distance_to(center));
	}

	const int spokes = CLAMP(int(Math::round(Math::sqrt(p_settings.pieces * 2.2f))), 5, 28);
	const int rings = MAX(2, int(Math::ceil(float(p_settings.pieces) / spokes)));
	LocalVector<float> angles;
	const float turn = r_random.randf() * float(Math::TAU);
	for (int s = 0; s < spokes; s++) {
		angles.push_back(turn + float(Math::TAU) * (s + r_random.random(-0.32f, 0.32f)) / spokes);
	}
	LocalVector<Vector3> sites;
	for (int ring = 0; ring < rings; ring++) {
		const float from = Math::pow(float(ring) / rings, 1.7f);
		const float to = Math::pow(float(ring + 1) / rings, 1.7f);
		for (int s = 0; s < spokes; s++) {
			// The innermost ring would be needles: every other one is enough.
			if (ring == 0 && (s & 1)) {
				continue;
			}
			const float radius = Math::lerp(from, to, r_random.random(0.25f, 0.75f)) * reach + reach * 0.01f;
			const float angle = angles[s] + r_random.random(-0.12f, 0.12f) * float(Math::TAU) / spokes;
			Vector3 site = center;
			site[u] += Math::cos(angle) * radius;
			site[v] += Math::sin(angle) * radius;
			// Cells of sites well outside the pane would be empty or slivers.
			const float spare = (to - from) * reach * 0.35f;
			if (Math::abs(site[u] - middle[u]) < size[u] * 0.5f + spare && Math::abs(site[v] - middle[v]) < size[v] * 0.5f + spare) {
				sites.push_back(site);
			}
		}
	}
	return sites;
}

LocalVector<Vector3> spread_sites(const FractureSource &p_source, const PatternSpace &p_space, const FractureSettings &p_settings, bool p_surface_only, RandomPCG &r_random) {
	// Points spread over the material: on its surface, and through it if it is solid.
	LocalVector<double> areas;
	double area = 0.0;
	for (int t = 0; t < p_source.slots.size(); t++) {
		const Vector3 a = p_space.to_pattern.xform(p_source.vertices[t * 3].position);
		const Vector3 b = p_space.to_pattern.xform(p_source.vertices[t * 3 + 1].position);
		const Vector3 c = p_space.to_pattern.xform(p_source.vertices[t * 3 + 2].position);
		area += (b - a).cross(c - a).length();
		areas.push_back(area);
	}
	const auto surface_point = [&]() -> Vector3 {
		const double at = r_random.randd() * area;
		uint32_t low = 0;
		uint32_t high = areas.size() - 1;
		while (low < high) {
			const uint32_t half = (low + high) / 2;
			if (areas[half] < at) {
				low = half + 1;
			} else {
				high = half;
			}
		}
		float u = r_random.randf();
		float v = r_random.randf();
		if (u + v > 1.0f) {
			u = 1.0f - u;
			v = 1.0f - v;
		}
		const Vector3 &a = p_source.vertices[low * 3].position;
		const Vector3 &b = p_source.vertices[low * 3 + 1].position;
		const Vector3 &c = p_source.vertices[low * 3 + 2].position;
		return p_space.to_pattern.xform(a + (b - a) * u + (c - a) * v);
	};

	LocalVector<Vector3> pool;
	if (!p_surface_only) {
		const int wanted = p_settings.pieces * 6;
		for (int i = 0; i < wanted * 6 && int(pool.size()) < wanted; i++) {
			const Vector3 point = p_space.bounds.position + p_space.bounds.size * Vector3(r_random.randf(), r_random.randf(), r_random.randf());
			if (is_inside(p_source, p_space.to_local.xform(point))) {
				pool.push_back(point);
			}
		}
	}
	const int on_surface = pool.is_empty() ? p_settings.pieces * 12 : pool.size() / 3;
	for (int i = 0; i < on_surface; i++) {
		pool.push_back(surface_point());
	}

	// Each new point is the best of a few tries: far from the ones already there. More tries
	// give more even pieces.
	const int tries = p_settings.pattern == FractureSettings::PATTERN_PLATES ? 24 : 5;
	const float reach = MAX(p_space.bounds.size.length() * 0.5f, 1e-6f);
	const Vector3 focus = p_space.to_pattern.xform(p_settings.focus);
	LocalVector<Vector3> sites;
	while (int(sites.size()) < p_settings.pieces && !pool.is_empty()) {
		int best = -1;
		float best_score = -1.0f;
		for (int i = 0; i < tries; i++) {
			const int candidate = r_random.rand() % pool.size();
			float nearest = reach * reach * 16.0f;
			for (const Vector3 &site : sites) {
				nearest = MIN(nearest, site.distance_squared_to(pool[candidate]));
			}
			if (p_settings.has_focus) {
				const float crowding = 0.18f + MIN(focus.distance_to(pool[candidate]) / reach, 1.5f);
				nearest /= crowding * crowding;
			}
			if (nearest > best_score) {
				best_score = nearest;
				best = candidate;
			}
		}
		sites.push_back(pool[best]);
		pool.remove_at_unordered(best);
	}
	return sites;
}

// ---------------------------------------------------------------------------
// Cells
// ---------------------------------------------------------------------------

struct CellFace {
	LocalVector<Vec3d> points; // Counter-clockwise seen from outside.
	Vec3d normal;
	int neighbor = -1;
};

struct Cell {
	LocalVector<CellFace> faces;
};

Cell box_cell(const Vec3d &p_min, const Vec3d &p_max) {
	Cell cell;
	for (int axis = 0; axis < 3; axis++) {
		for (int side = 0; side < 2; side++) {
			const double low[3] = { p_min.x, p_min.y, p_min.z };
			const double high[3] = { p_max.x, p_max.y, p_max.z };
			const int u = (axis + 1) % 3;
			const int v = (axis + 2) % 3;
			CellFace face;
			double normal[3] = {};
			normal[axis] = side ? 1 : -1;
			face.normal = Vec3d(normal[0], normal[1], normal[2]);
			for (int corner = 0; corner < 4; corner++) {
				const int at = side ? corner : 3 - corner;
				double point[3];
				point[axis] = side ? high[axis] : low[axis];
				point[u] = (at == 1 || at == 2) ? high[u] : low[u];
				point[v] = at >= 2 ? high[v] : low[v];
				face.points.push_back(Vec3d(point[0], point[1], point[2]));
			}
			cell.faces.push_back(face);
		}
	}
	return cell;
}

// Keeps the side of the plane its normal points away from.
void clip_cell(Cell &r_cell, const Vec3d &p_normal, double p_distance, int p_neighbor, double p_tolerance) {
	bool any_outside = false;
	for (const CellFace &face : r_cell.faces) {
		for (const Vec3d &point : face.points) {
			any_outside = any_outside || p_normal.dot(point) - p_distance > p_tolerance;
		}
	}
	if (!any_outside) {
		return;
	}

	LocalVector<Vec3d> cut;
	LocalVector<CellFace> kept;
	for (const CellFace &face : r_cell.faces) {
		CellFace clipped;
		clipped.normal = face.normal;
		clipped.neighbor = face.neighbor;
		const int count = face.points.size();
		for (int i = 0; i < count; i++) {
			const Vec3d &a = face.points[i];
			const Vec3d &b = face.points[(i + 1) % count];
			const double da = p_normal.dot(a) - p_distance;
			const double db = p_normal.dot(b) - p_distance;
			if (da <= p_tolerance) {
				clipped.points.push_back(a);
				if (da >= -p_tolerance) {
					cut.push_back(a);
				}
			}
			if ((da > p_tolerance && db < -p_tolerance) || (da < -p_tolerance && db > p_tolerance)) {
				// Always from the same end, so both faces on this edge get the same point.
				const Vec3d point = da < db ? a + (b - a) * (da / (da - db)) : b + (a - b) * (db / (db - da));
				clipped.points.push_back(point);
				cut.push_back(point);
			}
		}
		if (clipped.points.size() >= 3) {
			kept.push_back(clipped);
		}
	}

	CellFace cap;
	cap.normal = p_normal;
	cap.neighbor = p_neighbor;
	Vec3d center;
	for (const Vec3d &point : cut) {
		bool known = false;
		for (const Vec3d &other : cap.points) {
			known = known || (other - point).length() <= p_tolerance * 8;
		}
		if (!known) {
			cap.points.push_back(point);
			center = center + point;
		}
	}
	if (cap.points.size() >= 3) {
		center = center * (1.0 / cap.points.size());
		const Vec3d side = (cap.points[0] - center).normalized();
		const Vec3d up = p_normal.cross(side);
		struct Corner {
			Vec3d point;
			double angle;
			bool operator<(const Corner &p_other) const { return angle < p_other.angle; }
		};
		LocalVector<Corner> corners;
		for (const Vec3d &point : cap.points) {
			corners.push_back({ point, Math::atan2((point - center).dot(up), (point - center).dot(side)) });
		}
		corners.sort();
		for (uint32_t i = 0; i < corners.size(); i++) {
			cap.points[i] = corners[i].point;
		}
		kept.push_back(cap);
	}
	r_cell.faces = kept;
}

double lattice(int p_x, int p_y, int p_z, uint32_t p_seed) {
	uint32_t h = p_seed;
	h = hash_murmur3_one_32(p_x, h);
	h = hash_murmur3_one_32(p_y, h);
	h = hash_murmur3_one_32(p_z, h);
	return hash_fmix32(h) / 4294967295.0 * 2.0 - 1.0;
}

double smooth_noise(const Vec3d &p_point, uint32_t p_seed) {
	const Vec3d base(Math::floor(p_point.x), Math::floor(p_point.y), Math::floor(p_point.z));
	const auto ease = [](double t) { return t * t * (3.0 - 2.0 * t); };
	const double fx = ease(p_point.x - base.x);
	const double fy = ease(p_point.y - base.y);
	const double fz = ease(p_point.z - base.z);
	double value = 0.0;
	for (int i = 0; i < 8; i++) {
		const double weight = (i & 1 ? fx : 1.0 - fx) * (i & 2 ? fy : 1.0 - fy) * (i & 4 ? fz : 1.0 - fz);
		value += weight * lattice(int(base.x) + (i & 1), int(base.y) + ((i >> 1) & 1), int(base.z) + ((i >> 2) & 1), p_seed);
	}
	return value;
}

// Roughens the cuts. It moves space itself rather than each face, so two neighbours still
// fit together exactly.
struct Roughen {
	double amount = 0.0;
	double frequency = 1.0;
	uint32_t seed = 0;

	Vec3d apply(const Vec3d &p_point) const {
		if (amount <= 0.0) {
			return p_point;
		}
		Vec3d moved = p_point;
		double strength = amount;
		double scale = frequency;
		for (int octave = 0; octave < 2; octave++) {
			const Vec3d at = p_point * scale;
			const uint32_t s = seed + octave * 101;
			moved = moved + Vec3d(smooth_noise(at, s), smooth_noise(at, s + 1), smooth_noise(at, s + 2)) * strength;
			strength *= 0.45;
			scale *= 2.3;
		}
		return moved;
	}
};

struct CellSolid {
	manifold::Manifold manifold;
	HashMap<uint32_t, int> neighbor_of_id;
};

CellSolid build_cell(const Cell &p_cell, const PatternSpace &p_space, const Roughen &p_roughen, double p_tolerance) {
	// Number the corners, so that faces that meet use the same ones.
	LocalVector<Vec3d> corners;
	LocalVector<LocalVector<int>> faces;
	for (const CellFace &face : p_cell.faces) {
		LocalVector<int> ids;
		for (const Vec3d &point : face.points) {
			int id = -1;
			for (uint32_t i = 0; i < corners.size(); i++) {
				if ((corners[i] - point).length() <= p_tolerance * 16) {
					id = i;
					break;
				}
			}
			if (id < 0) {
				id = corners.size();
				corners.push_back(point);
			}
			if (ids.is_empty() || ids[ids.size() - 1] != id) {
				ids.push_back(id);
			}
		}
		while (ids.size() > 1 && ids[0] == ids[ids.size() - 1]) {
			ids.resize(ids.size() - 1);
		}
		faces.push_back(LocalVector<int>(ids));
	}

	manifold::MeshGL64 mesh;
	mesh.numProp = 3;
	const auto add_vertex = [&](const Vec3d &p_point) -> int {
		const Vec3d moved = p_roughen.apply(p_point);
		const Vector3 *rows = p_space.to_local.rows;
		mesh.vertProperties.push_back(Vec3d(rows[0]).dot(moved));
		mesh.vertProperties.push_back(Vec3d(rows[1]).dot(moved));
		mesh.vertProperties.push_back(Vec3d(rows[2]).dot(moved));
		return mesh.vertProperties.size() / 3 - 1;
	};
	LocalVector<int> corner_vertices;
	for (const Vec3d &corner : corners) {
		corner_vertices.push_back(add_vertex(corner));
	}

	CellSolid result;
	const uint32_t first_id = manifold::Manifold::ReserveIDs(faces.size());
	// Rough cuts need points to move. Both cells on a cut divide it in the same way.
	const int steps = p_roughen.amount > 0.0 ? 3 : 1;
	HashMap<uint64_t, int> edge_vertices;
	const auto edge_vertex = [&](int p_a, int p_b, int p_step) -> int {
		// p_step counts from a to b.
		if (p_step == 0) {
			return corner_vertices[p_a];
		}
		if (p_step == steps) {
			return corner_vertices[p_b];
		}
		if (p_a > p_b) {
			SWAP(p_a, p_b);
			p_step = steps - p_step;
		}
		const uint64_t key = (edge_key(p_a, p_b) * uint64_t(steps)) + p_step;
		if (const int *known = edge_vertices.getptr(key)) {
			return *known;
		}
		const int made = add_vertex(corners[p_a] + (corners[p_b] - corners[p_a]) * (double(p_step) / steps));
		edge_vertices[key] = made;
		return made;
	};

	for (uint32_t f = 0; f < faces.size(); f++) {
		const LocalVector<int> &ids = faces[f];
		if (ids.size() < 3) {
			continue;
		}
		mesh.runIndex.push_back(mesh.triVerts.size());
		mesh.runOriginalID.push_back(first_id + f);
		result.neighbor_of_id[first_id + f] = p_cell.faces[f].neighbor;
		const auto triangle = [&](int p_a, int p_b, int p_c) {
			mesh.triVerts.push_back(p_a);
			mesh.triVerts.push_back(p_b);
			mesh.triVerts.push_back(p_c);
		};
		if (steps == 1) {
			for (uint32_t i = 2; i < ids.size(); i++) {
				triangle(corner_vertices[ids[0]], corner_vertices[ids[i - 1]], corner_vertices[ids[i]]);
			}
			continue;
		}
		Vec3d center;
		for (int id : ids) {
			center = center + corners[id];
		}
		center = center * (1.0 / ids.size());
		const int middle = add_vertex(center);
		// Points on the lines from the middle to each corner, shared by the two triangles there.
		LocalVector<LocalVector<int>> spokes;
		for (int id : ids) {
			LocalVector<int> spoke;
			spoke.push_back(middle);
			for (int s = 1; s < steps; s++) {
				spoke.push_back(add_vertex(center + (corners[id] - center) * (double(s) / steps)));
			}
			spokes.push_back(LocalVector<int>(spoke));
		}
		for (uint32_t i = 0; i < ids.size(); i++) {
			const uint32_t next = (i + 1) % ids.size();
			LocalVector<int> before;
			before.push_back(middle);
			for (int row = 1; row <= steps; row++) {
				LocalVector<int> line;
				for (int column = 0; column <= row; column++) {
					if (row == steps) {
						line.push_back(edge_vertex(ids[i], ids[next], column));
					} else if (column == 0) {
						line.push_back(spokes[i][row]);
					} else if (column == row) {
						line.push_back(spokes[next][row]);
					} else {
						const Vec3d a = center + (corners[ids[i]] - center) * (double(row) / steps);
						const Vec3d b = center + (corners[ids[next]] - center) * (double(row) / steps);
						line.push_back(add_vertex(a + (b - a) * (double(column) / row)));
					}
				}
				for (int column = 0; column < row; column++) {
					triangle(before[column], line[column], line[column + 1]);
					if (column + 1 < row) {
						triangle(before[column], line[column + 1], before[column + 1]);
					}
				}
				before = line;
			}
		}
	}
	mesh.runIndex.push_back(mesh.triVerts.size());
	result.manifold = manifold::Manifold(mesh);
	return result;
}

// ---------------------------------------------------------------------------
// Pieces
// ---------------------------------------------------------------------------

// Fewer points than the piece has corners, so the physics engine has little to do.
Vector<Vector3> collision_hull(const FracturePiece &p_piece) {
	static const LocalVector<Vector3> directions = []() {
		LocalVector<Vector3> made;
		for (int x = -1; x <= 1; x++) {
			for (int y = -1; y <= 1; y++) {
				for (int z = -1; z <= 1; z++) {
					if (x || y || z) {
						made.push_back(Vector3(x, y, z).normalized());
					}
				}
			}
		}
		return made;
	}();
	// Long or flat pieces are measured as if they were round, or corners get lost.
	const Vector3 round = Vector3(1, 1, 1) / p_piece.aabb.size.maxf(1e-6f);
	HashSet<Vector3> used;
	Vector<Vector3> hull;
	for (const Vector3 &direction : directions) {
		float best = -Math::INF;
		Vector3 point;
		for (const FractureVertex &vertex : p_piece.vertices) {
			const float along = ((vertex.position - p_piece.center) * round).dot(direction);
			if (along > best) {
				best = along;
				point = vertex.position;
			}
		}
		if (!used.has(point)) {
			used.insert(point);
			hull.push_back(point);
		}
	}
	return hull;
}

void measure(FracturePiece &r_piece) {
	r_piece.aabb = AABB(r_piece.vertices[0].position, Vector3());
	for (const FractureVertex &vertex : r_piece.vertices) {
		r_piece.aabb.expand_to(vertex.position);
	}
	const Vec3d origin = r_piece.aabb.get_center();
	double volume = 0.0;
	Vec3d center;
	for (const FracturePart &part : r_piece.parts) {
		for (int i = 0; i < part.index_count; i += 3) {
			const int *index = &r_piece.indices[part.index_start + i];
			const Vec3d a = Vec3d(r_piece.vertices[part.vertex_start + index[0]].position) - origin;
			const Vec3d b = Vec3d(r_piece.vertices[part.vertex_start + index[1]].position) - origin;
			const Vec3d c = Vec3d(r_piece.vertices[part.vertex_start + index[2]].position) - origin;
			const double v = a.dot(c.cross(b)) / 6.0;
			volume += v;
			center = center + (a + b + c) * (v * 0.25);
		}
	}
	r_piece.volume = Math::abs(volume);
	r_piece.center = volume != 0.0 ? (origin + center * (1.0 / volume)).to_vector3() : r_piece.aabb.get_center();
	if (!r_piece.aabb.grow(1e-4f).has_point(r_piece.center)) {
		r_piece.center = r_piece.aabb.get_center();
	}
}

FracturePiece extract_piece(const manifold::Manifold &p_manifold, const SolidBuilder &p_builder, const HashMap<uint32_t, int> &p_neighbor_of_id) {
	FracturePiece piece;
	const manifold::MeshGL64 mesh = p_manifold.GetMeshGL64();
	if (mesh.triVerts.empty()) {
		return piece;
	}
	const auto property = [&](uint64_t p_vertex, int p_property) -> double {
		return p_property < int(mesh.numProp) ? mesh.vertProperties[p_vertex * mesh.numProp + p_property] : 0.0;
	};

	for (size_t run = 0; run + 1 < mesh.runIndex.size(); run++) {
		const size_t begin = mesh.runIndex[run];
		const size_t end = mesh.runIndex[run + 1];
		if (begin == end) {
			continue;
		}
		const uint32_t id = mesh.runOriginalID[run];
		const int *slot = p_builder.slot_of_id.getptr(id);
		const int *neighbor = p_neighbor_of_id.getptr(id);

		FracturePart part;
		part.slot = slot ? *slot : FractureCutter::SLOT_INSIDE;
		part.neighbor = neighbor ? *neighbor : -1;
		part.vertex_start = piece.vertices.size();
		part.index_start = piece.indices.size();
		HashMap<uint64_t, int> known;
		for (size_t i = begin; i < end; i += 3) {
			for (int corner : { 0, 2, 1 }) {
				const uint64_t index = mesh.triVerts[i + corner];
				int *local = known.getptr(index);
				if (!local) {
					FractureVertex vertex;
					vertex.position = Vector3(property(index, 0), property(index, 1), property(index, 2));
					vertex.normal = Vector3(property(index, PROP_NORMAL), property(index, PROP_NORMAL + 1), property(index, PROP_NORMAL + 2)).normalized();
					for (int t = 0; t < 4; t++) {
						vertex.tangent[t] = property(index, PROP_TANGENT + t);
					}
					vertex.tangent[3] = vertex.tangent[3] < 0.0f ? -1.0f : 1.0f;
					vertex.uv = Vector2(property(index, PROP_UV), property(index, PROP_UV + 1));
					vertex.uv2 = Vector2(property(index, PROP_UV2), property(index, PROP_UV2 + 1));
					vertex.color = Color(property(index, PROP_COLOR), property(index, PROP_COLOR + 1), property(index, PROP_COLOR + 2), property(index, PROP_COLOR + 3));
					known[index] = piece.vertices.size() - part.vertex_start;
					piece.vertices.push_back(vertex);
					local = known.getptr(index);
				}
				piece.indices.push_back(*local);
			}
		}
		part.vertex_count = piece.vertices.size() - part.vertex_start;
		part.index_count = piece.indices.size() - part.index_start;

		if (part.slot == FractureCutter::SLOT_INSIDE) {
			// New surface: give it normals, and a texture laid flat on it, one unit per tile.
			FractureVertex *vertices = piece.vertices.ptrw() + part.vertex_start;
			const int *indices = piece.indices.ptr() + part.index_start;
			LocalVector<Vector3> normals;
			normals.resize(part.vertex_count);
			for (Vector3 &normal : normals) {
				normal = Vector3();
			}
			Vector3 facing;
			const bool is_cut = neighbor != nullptr;
			for (int i = 0; i < part.index_count; i += 3) {
				const Vector3 &a = vertices[indices[i]].position;
				const Vector3 normal = (vertices[indices[i + 2]].position - a).cross(vertices[indices[i + 1]].position - a);
				facing += normal.abs();
				for (int c = 0; c < 3; c++) {
					normals[indices[i + c]] += normal;
				}
			}
			for (int i = 0; i < part.vertex_count; i++) {
				FractureVertex &vertex = vertices[i];
				if (is_cut || vertex.normal.is_zero_approx()) {
					vertex.normal = normals[i].normalized();
				}
				const int axis = is_cut ? facing.max_axis_index() : vertex.normal.abs().max_axis_index();
				const int u = (axis + 1) % 3;
				const int v = (axis + 2) % 3;
				vertex.uv = Vector2(vertex.position[u], vertex.position[v]);
				vertex.uv2 = Vector2();
				vertex.color = Color(1, 1, 1, 1);
				Vector3 along;
				along[u] = 1.0f;
				along = (along - vertex.normal * vertex.normal.dot(along)).normalized();
				vertex.tangent[0] = along.x;
				vertex.tangent[1] = along.y;
				vertex.tangent[2] = along.z;
				vertex.tangent[3] = vertex.normal[axis] < 0.0f ? 1.0f : -1.0f;
			}
		}
		piece.parts.push_back(part);
	}
	if (!piece.vertices.is_empty()) {
		measure(piece);
	}
	return piece;
}

// The two halves of a cut do not have to be shown while they are together.
void append_piece(FracturePiece &r_into, const FracturePiece &p_from) {
	const int vertices = r_into.vertices.size();
	const int indices = r_into.indices.size();
	r_into.vertices.append_array(p_from.vertices);
	r_into.indices.append_array(p_from.indices);
	for (FracturePart part : p_from.parts) {
		part.vertex_start += vertices;
		part.index_start += indices;
		r_into.parts.push_back(part);
	}
}

struct CutJob {
	const LocalVector<Vector3> *sites = nullptr;
	const PatternSpace *space = nullptr;
	const SolidBuilder *builder = nullptr;
	const manifold::Manifold *solid = nullptr;
	Roughen roughen;
	Vec3d box_min;
	Vec3d box_max;
	double tolerance = 0.0;
	LocalVector<Vector<FracturePiece>> results; // Per cell.

	void cut_cell(uint32_t p_index, void *p_userdata) {
		const LocalVector<Vector3> &all = *sites;
		const Vec3d site = all[p_index];
		Cell cell = box_cell(box_min, box_max);

		struct Other {
			double distance;
			int index;
			bool operator<(const Other &p_other) const { return distance < p_other.distance; }
		};
		LocalVector<Other> others;
		for (uint32_t i = 0; i < all.size(); i++) {
			if (i != p_index) {
				others.push_back({ (Vec3d(all[i]) - site).length(), int(i) });
			}
		}
		others.sort();
		for (const Other &other : others) {
			// Once the nearest sites have boxed the cell in, the far ones cannot reach it.
			double reach = 0.0;
			for (const CellFace &face : cell.faces) {
				for (const Vec3d &point : face.points) {
					reach = MAX(reach, (point - site).length());
				}
			}
			if (other.distance > reach * 2.0) {
				break;
			}
			if (other.distance <= tolerance) {
				continue;
			}
			const Vec3d there = all[other.index];
			const Vec3d normal = (there - site).normalized();
			clip_cell(cell, normal, normal.dot((site + there) * 0.5), other.index, tolerance);
		}

		CellSolid shape = build_cell(cell, *space, roughen, tolerance);
		if (shape.manifold.Status() != manifold::Manifold::Error::NoError && roughen.amount > 0.0) {
			shape = build_cell(cell, *space, Roughen(), tolerance);
		}
		if (shape.manifold.Status() != manifold::Manifold::Error::NoError || shape.manifold.IsEmpty()) {
			return;
		}
		const manifold::Manifold cut = *solid ^ shape.manifold;
		if (cut.Status() != manifold::Manifold::Error::NoError || cut.IsEmpty()) {
			return;
		}
		// A cell can hold several loose bits, such as the two walls of a pipe.
		LocalVector<FracturePiece> hollows;
		for (const manifold::Manifold &part : cut.Decompose()) {
			FracturePiece piece = extract_piece(part, *builder, shape.neighbor_of_id);
			if (piece.volume <= 0.0f) {
				continue;
			}
			if (part.Volume() < 0.0) {
				// The wall of a hollow that lies wholly inside this cell.
				hollows.push_back(piece);
			} else {
				results[p_index].push_back(piece);
			}
		}
		for (const FracturePiece &hollow : hollows) {
			for (FracturePiece &piece : results[p_index]) {
				if (piece.aabb.encloses(hollow.aabb)) {
					append_piece(piece, hollow);
					measure(piece);
					break;
				}
			}
		}
	}
};

AABB part_bounds(const FracturePiece &p_piece, const FracturePart &p_part) {
	AABB bounds(p_piece.vertices[p_part.vertex_start].position, Vector3());
	for (int i = 1; i < p_part.vertex_count; i++) {
		bounds.expand_to(p_piece.vertices[p_part.vertex_start + i].position);
	}
	return bounds;
}

} // namespace

FractureSource FractureSource::from_mesh(const Ref<Mesh> &p_mesh) {
	FractureSource source;
	if (p_mesh.is_null()) {
		return source;
	}
	source.slot_count = p_mesh->get_surface_count();
	for (int s = 0; s < source.slot_count; s++) {
		if (p_mesh->surface_get_primitive_type(s) != Mesh::PRIMITIVE_TRIANGLES) {
			continue;
		}
		const Array arrays = p_mesh->surface_get_arrays(s);
		if (arrays.size() != Mesh::ARRAY_MAX) {
			continue;
		}
		const PackedVector3Array positions = arrays[Mesh::ARRAY_VERTEX];
		const PackedVector3Array normals = arrays[Mesh::ARRAY_NORMAL];
		const PackedFloat32Array tangents = arrays[Mesh::ARRAY_TANGENT];
		const PackedVector2Array uvs = arrays[Mesh::ARRAY_TEX_UV];
		const PackedVector2Array uv2s = arrays[Mesh::ARRAY_TEX_UV2];
		const PackedColorArray colors = arrays[Mesh::ARRAY_COLOR];
		const PackedInt32Array indices = arrays[Mesh::ARRAY_INDEX];
		source.has_uv2 = source.has_uv2 || !uv2s.is_empty();
		source.has_color = source.has_color || !colors.is_empty();
		const int count = (indices.is_empty() ? positions.size() : indices.size()) / 3 * 3;
		for (int i = 0; i < count; i += 3) {
			FractureVertex corners[3];
			for (int c = 0; c < 3; c++) {
				const int index = indices.is_empty() ? i + c : indices[i + c];
				ERR_FAIL_INDEX_V(index, positions.size(), FractureSource());
				FractureVertex &v = corners[c];
				v.position = positions[index];
				if (index < normals.size()) {
					v.normal = normals[index];
				}
				if (index * 4 + 3 < tangents.size()) {
					for (int t = 0; t < 4; t++) {
						v.tangent[t] = tangents[index * 4 + t];
					}
				}
				if (index < uvs.size()) {
					v.uv = uvs[index];
				}
				if (index < uv2s.size()) {
					v.uv2 = uv2s[index];
				}
				if (index < colors.size()) {
					v.color = colors[index];
				}
			}
			const Vector3 flat = (corners[2].position - corners[0].position).cross(corners[1].position - corners[0].position).normalized();
			for (FractureVertex &v : corners) {
				if (v.normal.is_zero_approx()) {
					v.normal = flat;
				}
				source.vertices.push_back(v);
			}
			source.slots.push_back(s);
		}
	}
	return source;
}

Vector<FracturePiece> FractureCutter::cut(const FractureSource &p_source, const FractureSettings &p_settings, String *r_error) {
	Vector<FracturePiece> pieces;
	if (p_source.is_empty()) {
		if (r_error) {
			*r_error = "The mesh has no triangles.";
		}
		return pieces;
	}

	SolidBuilder builder;
	builder.setup(p_source.slot_count);
	const Solid solid = build_solid(p_source, p_settings, builder);
	if (solid.manifold.IsEmpty()) {
		if (r_error) {
			*r_error = "The mesh could not be made solid. Check it for faces that cross each other or stray edges.";
		}
		return pieces;
	}
	// Work it out now: every thread below reads it.
	solid.manifold.Status();

	PatternSpace space;
	space.setup(p_source, p_settings);
	RandomPCG random(p_settings.seed);
	const LocalVector<Vector3> sites = p_settings.pattern == FractureSettings::PATTERN_GLASS
			? glass_sites(space, p_settings, random)
			: spread_sites(p_source, space, p_settings, solid.is_shell || p_settings.pattern == FractureSettings::PATTERN_PLATES, random);

	const double size = space.bounds.size.length();
	double spacing = 0.0;
	for (uint32_t i = 0; i < sites.size(); i++) {
		float nearest = Math::INF;
		for (uint32_t j = 0; j < sites.size(); j++) {
			if (i != j) {
				nearest = MIN(nearest, sites[i].distance_to(sites[j]));
			}
		}
		spacing += sites.size() > 1 ? nearest : size;
	}
	spacing /= MAX(1u, sites.size());

	CutJob job;
	job.sites = &sites;
	job.space = &space;
	job.builder = &builder;
	job.solid = &solid.manifold;
	job.tolerance = size * 1e-9;
	job.roughen.amount = spacing * 0.16 * CLAMP(p_settings.jaggedness, 0.0f, 1.0f);
	job.roughen.frequency = 1.0 / MAX(spacing * 0.8, 1e-9);
	job.roughen.seed = p_settings.seed * 7919 + 17;
	const double margin = size * 0.1 + spacing;
	job.box_min = Vec3d(space.bounds.position) - Vec3d(margin, margin, margin);
	job.box_max = Vec3d(space.bounds.get_end()) + Vec3d(margin, margin, margin);
	job.results.resize(sites.size());

	WorkerThreadPool::GroupID group = WorkerThreadPool::get_singleton()->add_template_group_task(&job, &CutJob::cut_cell, (void *)nullptr, sites.size(), -1, true, SNAME("FractureCut"));
	WorkerThreadPool::get_singleton()->wait_for_group_task_completion(group);

	// Number the pieces, and turn "faces cell 5" into "faces piece 7".
	LocalVector<LocalVector<int>> pieces_of_cell;
	pieces_of_cell.resize(sites.size());
	double total = 0.0;
	for (uint32_t c = 0; c < sites.size(); c++) {
		for (const FracturePiece &piece : job.results[c]) {
			pieces_of_cell[c].push_back(pieces.size());
			pieces.push_back(piece);
			total += piece.volume;
		}
	}
	if (pieces.is_empty()) {
		if (r_error) {
			*r_error = "Cutting the mesh left nothing.";
		}
		return pieces;
	}

	LocalVector<int> cell_of;
	for (uint32_t c = 0; c < sites.size(); c++) {
		for (uint32_t i = 0; i < pieces_of_cell[c].size(); i++) {
			cell_of.push_back(c);
		}
	}
	FracturePiece *w = pieces.ptrw();
	const float touch = size * 1e-4f;
	struct Link {
		int piece;
		float size;
	};
	LocalVector<LocalVector<Link>> links;
	links.resize(pieces.size());
	LocalVector<LocalVector<int>> facing; // Per piece and part.
	facing.resize(pieces.size());
	for (int p = 0; p < pieces.size(); p++) {
		for (const FracturePart &part : w[p].parts) {
			if (part.neighbor < 0) {
				facing[p].push_back(FracturePart::OUTSIDE);
				continue;
			}
			// The neighbouring cell may be in several bits: find those that touch this cut.
			const AABB bounds = part_bounds(w[p], part).grow(touch);
			int found = FracturePart::OUTSIDE;
			for (int candidate : pieces_of_cell[part.neighbor]) {
				float size_shared = -1.0f;
				for (const FracturePart &other : w[candidate].parts) {
					if (other.neighbor != cell_of[p]) {
						continue;
					}
					const AABB other_bounds = part_bounds(w[candidate], other).grow(touch);
					if (bounds.intersects(other_bounds)) {
						size_shared = MAX(size_shared, bounds.intersection(other_bounds).size.length());
					}
				}
				if (size_shared >= 0.0f) {
					links[p].push_back({ candidate, size_shared });
					found = found == FracturePart::OUTSIDE ? candidate : FracturePart::SEVERAL;
				}
			}
			facing[p].push_back(found);
		}
	}
	for (int p = 0; p < pieces.size(); p++) {
		FracturePart *parts = w[p].parts.ptrw();
		for (int i = 0; i < w[p].parts.size(); i++) {
			parts[i].neighbor = facing[p][i];
		}
	}

	// Crumbs are no use to anyone: they join the neighbor they touch most.
	const double crumb = total / pieces.size() * 0.02;
	LocalVector<int> moved_to;
	for (int p = 0; p < pieces.size(); p++) {
		moved_to.push_back(p);
	}
	const auto now = [&](int p_piece) -> int {
		while (moved_to[p_piece] != p_piece) {
			p_piece = moved_to[p_piece];
		}
		return p_piece;
	};
	for (int p = 0; p < pieces.size(); p++) {
		if (w[p].volume >= crumb) {
			continue;
		}
		int best = -1;
		float best_size = -1.0f;
		for (const Link &link : links[p]) {
			const int target = now(link.piece);
			if (target != p && link.size > best_size) {
				best_size = link.size;
				best = target;
			}
		}
		if (best >= 0) {
			append_piece(w[best], w[p]);
			for (const Link &link : links[p]) {
				links[best].push_back(link);
			}
			moved_to[p] = best;
		}
	}

	LocalVector<int> final_index;
	int count = 0;
	for (int p = 0; p < pieces.size(); p++) {
		final_index.push_back(moved_to[p] == p ? count++ : -1);
	}
	Vector<FracturePiece> result;
	for (int p = 0; p < pieces.size(); p++) {
		if (moved_to[p] != p) {
			continue;
		}
		FracturePiece piece;
		piece.vertices = w[p].vertices;
		piece.indices = w[p].indices;
		for (FracturePart part : w[p].parts) {
			if (part.neighbor >= 0) {
				const int neighbor = now(part.neighbor);
				if (neighbor == p) {
					continue; // Now in the middle of one piece.
				}
				part.neighbor = final_index[neighbor];
			}
			piece.parts.push_back(part);
		}
		for (const Link &link : links[p]) {
			const int neighbor = now(link.piece);
			if (neighbor != p && !piece.neighbors.has(final_index[neighbor])) {
				piece.neighbors.push_back(final_index[neighbor]);
			}
		}
		measure(piece);
		piece.hull = collision_hull(piece);
		result.push_back(piece);
	}
	// Being neighbours goes both ways.
	FracturePiece *r = result.ptrw();
	for (int p = 0; p < result.size(); p++) {
		for (int other : r[p].neighbors) {
			if (!r[other].neighbors.has(p)) {
				r[other].neighbors.push_back(p);
			}
		}
	}
	if (solid.skipped && r_error) {
		*r_error = vformat("%d part(s) of the mesh could not be made solid and were left out.", solid.skipped);
	}
	return result;
}

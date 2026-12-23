/**************************************************************************/
/*  fracture_data_3d.cpp                                                  */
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

#include "fracture_data_3d.h"

#include "core/io/compression.h"
#include "core/io/marshalls.h"
#include "core/object/class_db.h"
#include "core/templates/hash_set.h"

static constexpr int FRACTURE_DATA_VERSION = 1;

// Saved pieces would be large: floats look like noise to a compressor. So numbers are rounded
// to what can be seen, and like is stored next to like (see _shuffle too).
static float _round_to(float p_value, float p_step) {
	return Math::round(p_value / p_step) * p_step;
}

static float *_field(FractureVertex &p_vertex, int p_field) {
	if (p_field < 3) {
		return &p_vertex.position[p_field];
	} else if (p_field < 6) {
		return &p_vertex.normal[p_field - 3];
	} else if (p_field < 10) {
		return &p_vertex.tangent[p_field - 6];
	} else if (p_field < 12) {
		return &p_vertex.uv[p_field - 10];
	} else if (p_field < 14) {
		return &p_vertex.uv2[p_field - 12];
	}
	return &p_vertex.color[p_field - 14];
}

static bool _has_field(int p_field, bool p_uv2, bool p_color) {
	return p_field < 12 || (p_field < 14 ? p_uv2 : p_color);
}

static constexpr int FIELD_COUNT = 18;

static void _write_vertices(const Vector<FractureVertex> &p_vertices, bool p_uv2, bool p_color, PackedFloat32Array &r_floats) {
	for (int field = 0; field < FIELD_COUNT; field++) {
		if (_has_field(field, p_uv2, p_color)) {
			for (FractureVertex v : p_vertices) {
				r_floats.push_back(*_field(v, field));
			}
		}
	}
}

static bool _read_vertices(int p_count, bool p_uv2, bool p_color, const PackedFloat32Array &p_floats, int &r_at, Vector<FractureVertex> &r_vertices) {
	const int fields = 12 + (p_uv2 ? 2 : 0) + (p_color ? 4 : 0);
	ERR_FAIL_COND_V(p_count < 0 || int64_t(r_at) + int64_t(p_count) * fields > p_floats.size(), false);
	r_vertices.resize(p_count);
	FractureVertex *w = r_vertices.ptrw();
	const float *f = p_floats.ptr() + r_at;
	for (int field = 0; field < FIELD_COUNT; field++) {
		if (_has_field(field, p_uv2, p_color)) {
			for (int i = 0; i < p_count; i++) {
				*_field(w[i], field) = *f++;
			}
		}
	}
	r_at += p_count * fields;
	return true;
}

static void _round_vertices(Vector<FractureVertex> &r_vertices, float p_step) {
	for (FractureVertex &v : r_vertices) {
		for (int field = 0; field < 12; field++) {
			float *value = _field(v, field);
			*value = _round_to(*value, field < 3 ? p_step : (field < 10 ? 1.0f / 512.0f : 1.0f / 8192.0f));
		}
	}
}

// First the first byte of every number, then the second of each, and so on.
static PackedByteArray _shuffle(const PackedByteArray &p_bytes, bool p_back) {
	PackedByteArray result;
	result.resize(p_bytes.size());
	const int64_t count = p_bytes.size() / 4;
	const uint8_t *from = p_bytes.ptr();
	uint8_t *to = result.ptrw();
	for (int64_t i = 0; i < count; i++) {
		for (int b = 0; b < 4; b++) {
			if (p_back) {
				to[i * 4 + b] = from[b * count + i];
			} else {
				to[b * count + i] = from[i * 4 + b];
			}
		}
	}
	return result;
}

PackedByteArray FractureData3D::_get_pieces() const {
	PackedInt32Array ints;
	PackedFloat32Array floats;
	ints.push_back(FRACTURE_DATA_VERSION);
	ints.push_back(source.has_uv2);
	ints.push_back(source.has_color);
	ints.push_back(source.slot_count);
	ints.push_back(source.slots.size());
	ints.append_array(source.slots);
	_write_vertices(source.vertices, source.has_uv2, source.has_color, floats);
	ints.push_back(pieces.size());
	for (const FracturePiece &piece : pieces) {
		ints.push_back(piece.vertices.size());
		ints.push_back(piece.indices.size());
		ints.push_back(piece.parts.size());
		ints.push_back(piece.hull.size());
		ints.push_back(piece.neighbors.size());
		ints.append_array(piece.indices);
		for (const FracturePart &part : piece.parts) {
			const int values[] = { part.slot, part.neighbor, part.vertex_start, part.vertex_count, part.index_start, part.index_count };
			for (int value : values) {
				ints.push_back(value);
			}
		}
		ints.append_array(piece.neighbors);
		_write_vertices(piece.vertices, source.has_uv2, source.has_color, floats);
		for (const Vector3 &point : piece.hull) {
			floats.push_back(point.x);
			floats.push_back(point.y);
			floats.push_back(point.z);
		}
		const float values[] = { piece.center.x, piece.center.y, piece.center.z, piece.volume };
		for (float value : values) {
			floats.push_back(value);
		}
	}

	PackedByteArray raw;
	raw.resize(4 + ints.size() * 4 + floats.size() * 4);
	encode_uint32(ints.size(), raw.ptrw());
	memcpy(raw.ptrw() + 4, ints.ptr(), ints.size() * 4);
	memcpy(raw.ptrw() + 4 + ints.size() * 4, floats.ptr(), floats.size() * 4);

	raw = _shuffle(raw, false);
	PackedByteArray packed;
	packed.resize(4 + Compression::get_max_compressed_buffer_size(raw.size(), Compression::MODE_ZSTD));
	encode_uint32(raw.size(), packed.ptrw());
	const int64_t size = Compression::compress(packed.ptrw() + 4, raw.ptr(), raw.size(), Compression::MODE_ZSTD);
	ERR_FAIL_COND_V(size < 0, PackedByteArray());
	packed.resize(4 + size);
	return packed;
}

void FractureData3D::_set_pieces(const PackedByteArray &p_bytes) {
	source = FractureSource();
	pieces.clear();
	crack_lines.clear();
	crack_line_pieces.clear();
	if (p_bytes.size() < 8) {
		return;
	}
	const uint32_t raw_size = decode_uint32(p_bytes.ptr());
	ERR_FAIL_COND_MSG(raw_size < 4 || raw_size % 4 != 0 || raw_size > (1u << 30), "Damaged fracture data.");
	PackedByteArray raw;
	raw.resize(raw_size);
	ERR_FAIL_COND_MSG(Compression::decompress(raw.ptrw(), raw_size, p_bytes.ptr() + 4, p_bytes.size() - 4, Compression::MODE_ZSTD) != int64_t(raw_size), "Damaged fracture data.");
	raw = _shuffle(raw, true);
	const uint32_t int_count = decode_uint32(raw.ptr());
	ERR_FAIL_COND_MSG(uint64_t(int_count) * 4 + 4 > raw_size, "Damaged fracture data.");
	PackedInt32Array ints;
	ints.resize(int_count);
	memcpy(ints.ptrw(), raw.ptr() + 4, int_count * 4);
	PackedFloat32Array floats;
	floats.resize((raw_size - 4 - int_count * 4) / 4);
	memcpy(floats.ptrw(), raw.ptr() + 4 + int_count * 4, floats.size() * 4);

	FractureSource read_source;
	Vector<FracturePiece> read_pieces;
	int at = 0;
	int float_at = 0;
	const auto next = [&]() -> int { return at < ints.size() ? ints[at++] : 0; };
	const auto read_ints = [&](int p_count) -> Vector<int> {
		Vector<int> values;
		if (p_count > 0 && at + p_count <= ints.size()) {
			values = ints.slice(at, at + p_count);
		}
		at += MAX(p_count, 0);
		return values;
	};
	ERR_FAIL_COND_MSG(next() != FRACTURE_DATA_VERSION, "This fracture data was made by another version of the engine. Cut the mesh again.");
	read_source.has_uv2 = next();
	read_source.has_color = next();
	read_source.slot_count = next();
	read_source.slots = read_ints(next());
	if (!_read_vertices(read_source.slots.size() * 3, read_source.has_uv2, read_source.has_color, floats, float_at, read_source.vertices)) {
		return;
	}
	ERR_FAIL_COND_MSG(read_source.slot_count < 0 || read_source.slot_count > 65536, "Damaged fracture data.");
	for (int slot : read_source.slots) {
		ERR_FAIL_INDEX_MSG(slot, read_source.slot_count, "Damaged fracture data.");
	}
	const int piece_count = next();
	ERR_FAIL_COND_MSG(piece_count < 0 || piece_count > ints.size(), "Damaged fracture data.");
	for (int p = 0; p < piece_count; p++) {
		FracturePiece piece;
		const int vertex_count = next();
		const int index_count = next();
		const int part_count = next();
		const int hull_count = next();
		const int neighbor_count = next();
		ERR_FAIL_COND_MSG(vertex_count < 0 || index_count < 0 || part_count < 0 || hull_count < 0 || neighbor_count < 0, "Damaged fracture data.");
		ERR_FAIL_COND_MSG(int64_t(at) + index_count + int64_t(part_count) * 6 + neighbor_count > ints.size(), "Damaged fracture data.");
		piece.indices = read_ints(index_count);
		for (int index : piece.indices) {
			ERR_FAIL_INDEX_MSG(index, vertex_count, "Damaged fracture data.");
		}
		for (int i = 0; i < part_count; i++) {
			FracturePart part;
			part.slot = next();
			part.neighbor = next();
			part.vertex_start = next();
			part.vertex_count = next();
			part.index_start = next();
			part.index_count = next();
			ERR_FAIL_COND_MSG(part.vertex_start < 0 || part.vertex_count < 0 || part.vertex_count > vertex_count - part.vertex_start || part.index_start < 0 || part.index_count < 0 || part.index_count > index_count - part.index_start || part.slot >= read_source.slot_count || part.neighbor >= piece_count, "Damaged fracture data.");
			piece.parts.push_back(part);
		}
		piece.neighbors = read_ints(neighbor_count);
		for (int neighbor : piece.neighbors) {
			ERR_FAIL_INDEX_MSG(neighbor, piece_count, "Damaged fracture data.");
		}
		if (!_read_vertices(vertex_count, read_source.has_uv2, read_source.has_color, floats, float_at, piece.vertices) || int64_t(float_at) + int64_t(hull_count) * 3 + 4 > floats.size()) {
			ERR_FAIL_MSG("Damaged fracture data.");
		}
		for (int i = 0; i < hull_count; i++) {
			piece.hull.push_back(Vector3(floats[float_at], floats[float_at + 1], floats[float_at + 2]));
			float_at += 3;
		}
		piece.center = Vector3(floats[float_at], floats[float_at + 1], floats[float_at + 2]);
		piece.volume = floats[float_at + 3];
		float_at += 4;
		for (int i = 0; i < vertex_count; i++) {
			if (i == 0) {
				piece.aabb = AABB(piece.vertices[0].position, Vector3());
			} else {
				piece.aabb.expand_to(piece.vertices[i].position);
			}
		}
		read_pieces.push_back(piece);
	}
	source = read_source;
	pieces = read_pieces;
}

void FractureData3D::setup(const FractureSource &p_source, const Vector<FracturePiece> &p_pieces, uint32_t p_settings_hash) {
	source = p_source;
	pieces = p_pieces;
	settings_hash = p_settings_hash;
	AABB bounds;
	for (const FracturePiece &piece : pieces) {
		bounds = bounds.has_surface() ? bounds.merge(piece.aabb) : piece.aabb;
	}
	// A power of two, some 0.02 mm for an object of three meters.
	const float step = Math::pow(2.0f, Math::ceil(Math::log2(MAX(float(bounds.get_longest_axis_size()), 1e-6f))) - 17.0f);
	_round_vertices(source.vertices, step);
	for (FracturePiece &piece : pieces) {
		_round_vertices(piece.vertices, step);
		for (Vector3 &point : piece.hull) {
			point = point.snappedf(step);
		}
	}
	crack_lines.clear();
	crack_line_pieces.clear();
	emit_changed();
}

const Vector<Vector3> &FractureData3D::get_crack_lines() {
	if (!crack_lines.is_empty()) {
		return crack_lines;
	}
	for (int p = 0; p < pieces.size(); p++) {
		const FracturePiece &piece = pieces[p];
		const float cell = MAX(piece.aabb.size.length() * 1e-5f, 1e-6f);
		const auto key = [&](const Vector3 &p_a, const Vector3 &p_b) -> Pair<Vector3i, Vector3i> {
			const Vector3i a = Vector3i((p_a / cell).round());
			const Vector3i b = Vector3i((p_b / cell).round());
			return a < b ? Pair<Vector3i, Vector3i>(a, b) : Pair<Vector3i, Vector3i>(b, a);
		};
		// An edge shared by an outside face and a cut.
		HashSet<Pair<Vector3i, Vector3i>> outside;
		for (int pass = 0; pass < 2; pass++) {
			for (const FracturePart &part : piece.parts) {
				const bool is_outside = part.neighbor == FracturePart::OUTSIDE;
				if (is_outside != (pass == 0)) {
					continue;
				}
				for (int i = 0; i < part.index_count; i += 3) {
					for (int c = 0; c < 3; c++) {
						const Vector3 &a = piece.vertices[part.vertex_start + piece.indices[part.index_start + i + c]].position;
						const Vector3 &b = piece.vertices[part.vertex_start + piece.indices[part.index_start + i + (c + 1) % 3]].position;
						const Pair<Vector3i, Vector3i> edge = key(a, b);
						if (is_outside) {
							outside.insert(edge);
						} else if (outside.has(edge)) {
							crack_lines.push_back(a);
							crack_lines.push_back(b);
							crack_line_pieces.push_back(p);
						}
					}
				}
			}
		}
	}
	return crack_lines;
}

const Vector<int> &FractureData3D::get_crack_line_pieces() {
	get_crack_lines();
	return crack_line_pieces;
}

PackedVector3Array FractureData3D::get_surface_faces() const {
	PackedVector3Array faces;
	faces.resize(source.vertices.size());
	Vector3 *w = faces.ptrw();
	for (int i = 0; i < source.vertices.size(); i++) {
		w[i] = source.vertices[i].position;
	}
	return faces;
}

LocalVector<Array> FractureData3D::build_arrays(const LocalVector<int> &p_pieces, const LocalVector<uint8_t> *p_together, const LocalVector<Transform3D> *p_transforms) const {
	const int slots = source.slot_count + 1;
	LocalVector<int> vertex_counts;
	LocalVector<int> index_counts;
	vertex_counts.resize(slots);
	index_counts.resize(slots);
	for (int s = 0; s < slots; s++) {
		vertex_counts[s] = 0;
		index_counts[s] = 0;
	}
	const auto is_hidden = [&](const FracturePart &p_part) -> bool {
		return p_together && p_part.neighbor >= 0 && (*p_together)[p_part.neighbor];
	};
	for (int p : p_pieces) {
		for (const FracturePart &part : pieces[p].parts) {
			if (!is_hidden(part)) {
				vertex_counts[part.slot + 1] += part.vertex_count;
				index_counts[part.slot + 1] += part.index_count;
			}
		}
	}

	LocalVector<Array> result;
	result.resize(slots);
	for (int s = 0; s < slots; s++) {
		if (index_counts[s] == 0) {
			continue;
		}
		PackedVector3Array positions;
		PackedVector3Array normals;
		PackedFloat32Array tangents;
		PackedVector2Array uvs;
		PackedVector2Array uv2s;
		PackedColorArray colors;
		PackedInt32Array indices;
		positions.resize(vertex_counts[s]);
		normals.resize(vertex_counts[s]);
		tangents.resize(vertex_counts[s] * 4);
		uvs.resize(vertex_counts[s]);
		uv2s.resize(source.has_uv2 ? vertex_counts[s] : 0);
		colors.resize(source.has_color ? vertex_counts[s] : 0);
		indices.resize(index_counts[s]);
		Vector3 *position = positions.ptrw();
		Vector3 *normal = normals.ptrw();
		float *tangent = tangents.ptrw();
		Vector2 *uv = uvs.ptrw();
		Vector2 *uv2 = source.has_uv2 ? uv2s.ptrw() : nullptr;
		Color *color = source.has_color ? colors.ptrw() : nullptr;
		int *index = indices.ptrw();
		int base = 0;
		for (uint32_t i = 0; i < p_pieces.size(); i++) {
			const FracturePiece &piece = pieces[p_pieces[i]];
			for (const FracturePart &part : piece.parts) {
				if (part.slot + 1 != s || is_hidden(part)) {
					continue;
				}
				const FractureVertex *v = piece.vertices.ptr() + part.vertex_start;
				for (int k = 0; k < part.vertex_count; k++, v++) {
					Vector3 along(v->tangent[0], v->tangent[1], v->tangent[2]);
					if (p_transforms) {
						const Transform3D &transform = (*p_transforms)[i];
						*position++ = transform.xform(v->position);
						*normal++ = transform.basis.xform(v->normal).normalized();
						along = transform.basis.xform(along).normalized();
					} else {
						*position++ = v->position;
						*normal++ = v->normal;
					}
					*tangent++ = along.x;
					*tangent++ = along.y;
					*tangent++ = along.z;
					*tangent++ = v->tangent[3];
					*uv++ = v->uv;
					if (uv2) {
						*uv2++ = v->uv2;
					}
					if (color) {
						*color++ = v->color;
					}
				}
				const int *from = piece.indices.ptr() + part.index_start;
				for (int k = 0; k < part.index_count; k++) {
					*index++ = from[k] + base;
				}
				base += part.vertex_count;
			}
		}
		Array arrays;
		arrays.resize(Mesh::ARRAY_MAX);
		arrays[Mesh::ARRAY_VERTEX] = positions;
		arrays[Mesh::ARRAY_NORMAL] = normals;
		arrays[Mesh::ARRAY_TANGENT] = tangents;
		arrays[Mesh::ARRAY_TEX_UV] = uvs;
		if (source.has_uv2) {
			arrays[Mesh::ARRAY_TEX_UV2] = uv2s;
		}
		if (source.has_color) {
			arrays[Mesh::ARRAY_COLOR] = colors;
		}
		arrays[Mesh::ARRAY_INDEX] = indices;
		result[s] = arrays;
	}
	return result;
}

Vector3 FractureData3D::get_piece_center(int p_piece) const {
	ERR_FAIL_INDEX_V(p_piece, pieces.size(), Vector3());
	return pieces[p_piece].center;
}

float FractureData3D::get_piece_volume(int p_piece) const {
	ERR_FAIL_INDEX_V(p_piece, pieces.size(), 0.0f);
	return pieces[p_piece].volume;
}

int FractureData3D::get_triangle_count() const {
	int count = 0;
	for (const FracturePiece &piece : pieces) {
		count += piece.indices.size() / 3;
	}
	return count;
}

void FractureData3D::_bind_methods() {
	ClassDB::bind_method(D_METHOD("get_piece_count"), &FractureData3D::get_piece_count);
	ClassDB::bind_method(D_METHOD("get_piece_center", "piece"), &FractureData3D::get_piece_center);
	ClassDB::bind_method(D_METHOD("get_piece_volume", "piece"), &FractureData3D::get_piece_volume);
	ClassDB::bind_method(D_METHOD("get_triangle_count"), &FractureData3D::get_triangle_count);
	ClassDB::bind_method(D_METHOD("_set_pieces", "bytes"), &FractureData3D::_set_pieces);
	ClassDB::bind_method(D_METHOD("_get_pieces"), &FractureData3D::_get_pieces);
	ClassDB::bind_method(D_METHOD("_set_settings_hash", "hash"), &FractureData3D::_set_settings_hash);
	ClassDB::bind_method(D_METHOD("_get_settings_hash"), &FractureData3D::_get_settings_hash);
	ADD_PROPERTY(PropertyInfo(Variant::PACKED_BYTE_ARRAY, "_pieces", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_NO_EDITOR | PROPERTY_USAGE_INTERNAL), "_set_pieces", "_get_pieces");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "_settings_hash", PROPERTY_HINT_NONE, "", PROPERTY_USAGE_NO_EDITOR | PROPERTY_USAGE_INTERNAL), "_set_settings_hash", "_get_settings_hash");
}

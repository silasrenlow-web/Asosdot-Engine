/**************************************************************************/
/*  water_textures.cpp                                                    */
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

#include "water_textures.h"

#include "core/io/image.h"
#include "core/math/math_funcs.h"
#include "core/math/random_pcg.h"
#include "scene/resources/image_texture.h"

static constexpr int TEXTURE_SIZE = 256;

static Ref<Texture2D> _to_texture(const Vector<uint8_t> &p_data, Image::Format p_format, bool p_normals) {
	const Ref<Image> image = Image::create_from_data(TEXTURE_SIZE, TEXTURE_SIZE, false, p_format, p_data);
	image->generate_mipmaps(p_normals);
	return ImageTexture::create_from_image(image);
}

Ref<Texture2D> WaterTextures::make_normal_map() {
	// Small choppy ripples: many short waves of whole numbers per tile, so it repeats.
	struct Wave {
		Vector2 k;
		float phase = 0.0f;
		float amplitude = 0.0f;
	};
	RandomPCG random(1234);
	Wave waves[48];
	for (int i = 0; i < 48; i++) {
		Vector2 k;
		do {
			k = Vector2(int(random.rand(29)) - 14, int(random.rand(29)) - 14);
		} while (k.length() < 3.0f || k.length() > 15.0f);
		waves[i].k = k * (float)Math::TAU;
		waves[i].phase = random.randf() * (float)Math::TAU;
		waves[i].amplitude = 1.0f / Math::pow(k.length(), 1.6f);
	}
	Vector<uint8_t> data;
	data.resize(TEXTURE_SIZE * TEXTURE_SIZE * 3);
	uint8_t *w = data.ptrw();
	for (int y = 0; y < TEXTURE_SIZE; y++) {
		for (int x = 0; x < TEXTURE_SIZE; x++) {
			const Vector2 p = Vector2(x, y) / TEXTURE_SIZE;
			Vector2 slope;
			for (const Wave &wave : waves) {
				slope += wave.k * (wave.amplitude * Math::cos(wave.k.dot(p) + wave.phase));
			}
			const Vector3 n = Vector3(-slope.x * 0.09f, -slope.y * 0.09f, 1.0f).normalized();
			const int i = (y * TEXTURE_SIZE + x) * 3;
			w[i + 0] = uint8_t(CLAMP((n.x * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
			w[i + 1] = uint8_t(CLAMP((n.y * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
			w[i + 2] = uint8_t(CLAMP((n.z * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
		}
	}
	return _to_texture(data, Image::FORMAT_RGB8, true);
}

// The distances to the two closest of one jittered point per grid cell, wrapping.
static Vector2 _cells(const Vector2 &p_at, int p_grid, const Vector<Vector2> &p_points) {
	const int cx = int(Math::floor(p_at.x));
	const int cy = int(Math::floor(p_at.y));
	Vector2 closest(8.0f, 8.0f);
	for (int y = cy - 1; y <= cy + 1; y++) {
		for (int x = cx - 1; x <= cx + 1; x++) {
			const Vector2 &jitter = p_points[Math::posmod(y, p_grid) * p_grid + Math::posmod(x, p_grid)];
			const float d = (Vector2(x, y) + jitter - p_at).length();
			if (d < closest.x) {
				closest = Vector2(d, closest.x);
			} else if (d < closest.y) {
				closest.y = d;
			}
		}
	}
	return closest;
}

static Vector<Vector2> _cell_points(int p_grid, uint64_t p_seed) {
	RandomPCG random(p_seed);
	Vector<Vector2> points;
	points.resize(p_grid * p_grid);
	for (int i = 0; i < points.size(); i++) {
		points.write[i] = Vector2(random.randf(), random.randf()) * 0.9f + Vector2(0.05f, 0.05f);
	}
	return points;
}

// Bends the coordinates, so cells do not look like straight-edged tiles.
static Vector2 _warp(const Vector2 &p_at, float p_amount) {
	const float t = (float)Math::TAU;
	return p_at + Vector2(Math::sin(p_at.y * t * 3.0f) + 0.5f * Math::sin((p_at.x + p_at.y) * t * 5.0f), Math::sin(p_at.x * t * 4.0f) + 0.5f * Math::sin((p_at.x - p_at.y) * t * 3.0f)) * p_amount;
}

Ref<Texture2D> WaterTextures::make_foam() {
	const Vector<Vector2> big = _cell_points(14, 7);
	const Vector<Vector2> small = _cell_points(34, 9);
	Vector<uint8_t> data;
	data.resize(TEXTURE_SIZE * TEXTURE_SIZE);
	uint8_t *w = data.ptrw();
	for (int y = 0; y < TEXTURE_SIZE; y++) {
		for (int x = 0; x < TEXTURE_SIZE; x++) {
			const Vector2 p = _warp(Vector2(x, y) / TEXTURE_SIZE, 0.018f);
			// Bubbles: bright rims between cells of two sizes.
			const Vector2 a = _cells(p * 14.0f, 14, big);
			const Vector2 b = _cells(p * 34.0f, 34, small);
			const float rims = (1.0f - CLAMP((a.y - a.x) * 2.2f, 0.0f, 1.0f)) * 0.6f + (1.0f - CLAMP((b.y - b.x) * 2.0f, 0.0f, 1.0f)) * 0.5f;
			w[y * TEXTURE_SIZE + x] = uint8_t(CLAMP(rims * 255.0f, 0.0f, 255.0f));
		}
	}
	return _to_texture(data, Image::FORMAT_L8, false);
}

Ref<Texture2D> WaterTextures::make_caustics() {
	const Vector<Vector2> points = _cell_points(7, 21);
	Vector<uint8_t> data;
	data.resize(TEXTURE_SIZE * TEXTURE_SIZE);
	uint8_t *w = data.ptrw();
	for (int y = 0; y < TEXTURE_SIZE; y++) {
		for (int x = 0; x < TEXTURE_SIZE; x++) {
			const Vector2 p = _warp(Vector2(x, y) / TEXTURE_SIZE, 0.035f);
			const Vector2 d = _cells(p * 7.0f, 7, points);
			// Thin bright threads where two cells meet.
			const float thread = Math::pow(1.0f - CLAMP((d.y - d.x) * 1.5f, 0.0f, 1.0f), 4.0f);
			w[y * TEXTURE_SIZE + x] = uint8_t(CLAMP(thread * 255.0f, 0.0f, 255.0f));
		}
	}
	return _to_texture(data, Image::FORMAT_L8, false);
}

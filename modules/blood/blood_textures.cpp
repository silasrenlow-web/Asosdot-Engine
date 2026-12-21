/**************************************************************************/
/*  blood_textures.cpp                                                    */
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

#include "blood_textures.h"

#include "core/io/image.h"
#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "scene/resources/image_texture.h"

// Small on purpose: these join the stain's picture in the decal atlas.
static constexpr int MAP_SIZE = 256;

static HashMap<String, BloodMaps> maps;

void blood_free_maps() {
	maps.clear();
}

static void _blur(LocalVector<float> &r_values, int p_radius) {
	LocalVector<float> temp;
	temp.resize(r_values.size());
	for (int pass = 0; pass < 2; pass++) {
		const bool vertical = pass == 1;
		const LocalVector<float> &from = vertical ? temp : r_values;
		LocalVector<float> &to = vertical ? r_values : temp;
		for (int y = 0; y < MAP_SIZE; y++) {
			for (int x = 0; x < MAP_SIZE; x++) {
				float sum = 0.0f;
				for (int k = -p_radius; k <= p_radius; k++) {
					const int sx = vertical ? x : CLAMP(x + k, 0, MAP_SIZE - 1);
					const int sy = vertical ? CLAMP(y + k, 0, MAP_SIZE - 1) : y;
					sum += from[sy * MAP_SIZE + sx];
				}
				to[y * MAP_SIZE + x] = sum / (p_radius * 2 + 1);
			}
		}
	}
}

BloodMaps blood_get_maps(const Ref<Texture2D> &p_texture, float p_wetness, float p_bump) {
	BloodMaps result;
	if (p_texture.is_null()) {
		return result;
	}
	const String key = uitos(uint64_t(p_texture->get_instance_id())) + ":" + String::num(p_wetness, 2) + ":" + String::num(p_bump, 2);
	if (const BloodMaps *found = maps.getptr(key)) {
		return *found;
	}

	Ref<Image> image = p_texture->get_image();
	if (image.is_null() || image->is_empty()) {
		// Nothing to read (the headless renderer keeps no pixels): a flat stain.
		maps.insert(key, result);
		return result;
	}
	image = image->duplicate();
	if (image->is_compressed() && image->decompress() != OK) {
		maps.insert(key, result);
		return result;
	}
	image->clear_mipmaps();
	image->convert(Image::FORMAT_RGBA8);
	image->resize(MAP_SIZE, MAP_SIZE, Image::INTERPOLATE_BILINEAR);

	const Vector<uint8_t> data = image->get_data();
	LocalVector<float> alpha;
	alpha.resize(MAP_SIZE * MAP_SIZE);
	for (int i = 0; i < MAP_SIZE * MAP_SIZE; i++) {
		alpha[i] = data[i * 4 + 3] / 255.0f;
	}
	// Two blurs: a round edge, and a broad swelling towards the thick middle.
	LocalVector<float> height;
	height = alpha;
	_blur(height, 3);
	_blur(height, 3);
	LocalVector<float> broad;
	broad = height;
	_blur(broad, 9);
	for (int i = 0; i < MAP_SIZE * MAP_SIZE; i++) {
		height[i] = height[i] * 0.7f + broad[i] * 0.3f;
	}

	const float roughness = Math::lerp(0.7f, 0.04f, CLAMP(p_wetness, 0.0f, 1.0f));
	Vector<uint8_t> normal_data;
	Vector<uint8_t> orm_data;
	normal_data.resize(MAP_SIZE * MAP_SIZE * 4);
	orm_data.resize(MAP_SIZE * MAP_SIZE * 4);
	uint8_t *normal_w = normal_data.ptrw();
	uint8_t *orm_w = orm_data.ptrw();
	for (int y = 0; y < MAP_SIZE; y++) {
		for (int x = 0; x < MAP_SIZE; x++) {
			const int i = y * MAP_SIZE + x;
			const float dx = height[y * MAP_SIZE + MIN(x + 1, MAP_SIZE - 1)] - height[y * MAP_SIZE + MAX(x - 1, 0)];
			const float dy = height[MIN(y + 1, MAP_SIZE - 1) * MAP_SIZE + x] - height[MAX(y - 1, 0) * MAP_SIZE + x];
			const Vector3 normal = Vector3(-dx * p_bump * 4.0f, dy * p_bump * 4.0f, 1.0f).normalized();
			normal_w[i * 4 + 0] = uint8_t(CLAMP((normal.x * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
			normal_w[i * 4 + 1] = uint8_t(CLAMP((normal.y * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
			normal_w[i * 4 + 2] = uint8_t(CLAMP((normal.z * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
			normal_w[i * 4 + 3] = 255;
			// The thin rim dries first and is duller.
			const float thin = 1.0f - CLAMP((alpha[i] - 0.4f) / 0.6f, 0.0f, 1.0f);
			orm_w[i * 4 + 0] = 255;
			orm_w[i * 4 + 1] = uint8_t(CLAMP(Math::lerp(roughness, 0.6f, thin * 0.7f) * 255.0f, 0.0f, 255.0f));
			orm_w[i * 4 + 2] = 0;
			orm_w[i * 4 + 3] = 255;
		}
	}
	Ref<Image> normal_image = Image::create_from_data(MAP_SIZE, MAP_SIZE, false, Image::FORMAT_RGBA8, normal_data);
	Ref<Image> orm_image = Image::create_from_data(MAP_SIZE, MAP_SIZE, false, Image::FORMAT_RGBA8, orm_data);
	normal_image->generate_mipmaps();
	orm_image->generate_mipmaps();
	result.normal = ImageTexture::create_from_image(normal_image);
	result.orm = ImageTexture::create_from_image(orm_image);
	maps.insert(key, result);
	return result;
}

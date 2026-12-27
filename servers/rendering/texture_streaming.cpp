/**************************************************************************/
/*  texture_streaming.cpp                                                 */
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

#include "texture_streaming.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/object/class_db.h"
#include "core/os/os.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/rendering_server.h"
#include "servers/rendering/rendering_server_globals.h"
#include "servers/rendering/storage/texture_storage.h"

TextureStreaming *TextureStreaming::singleton = nullptr;

static constexpr uint64_t EVALUATE_MSEC = 100;
static constexpr uint64_t IDLE_MSEC = 5000; // Not seen for this long: first to give memory back.
static constexpr uint64_t KEEP_MSEC = 1500; // A texture does not get coarser right after it changed.
static constexpr uint32_t MAX_JOBS = 4;
static constexpr int MAX_SWAPS_PER_FRAME = 2;
static constexpr int NO_MIPMAPS_MIN_SIZE = 2048; // Smaller ones are mostly interface pictures: loaded whole, made smaller only as a decal or when memory is short.

bool TextureStreaming::is_active() const {
	uint32_t s = state.get();
	if (s == STATE_UNKNOWN) {
		// Only the two RenderingDevice renderers report what is seen. The editor always shows full
		// textures, and imports read them back.
		const bool on = RenderingDevice::get_singleton() != nullptr && !Engine::get_singleton()->is_editor_hint() && !Engine::get_singleton()->is_project_manager_hint() && bool(GLOBAL_GET("rendering/textures/streaming/enabled"));
		s = on ? STATE_ON : STATE_OFF;
		state.set(s);
	}
	return s == STATE_ON;
}

int TextureStreaming::_allowed_level(const Entry *p_entry, int p_level) const {
	// Direct3D 12 needs block compressed textures with sides that are a multiple of the block.
	static const bool whole_blocks = OS::get_singleton()->get_current_rendering_driver_name() == "d3d12";
	if (whole_blocks && Image::is_format_compressed(p_entry->format)) {
		while (p_level > 0 && (((p_entry->width >> p_level) & 3) || ((p_entry->height >> p_level) & 3))) {
			p_level--;
		}
	}
	return p_level;
}

int TextureStreaming::_level_of_size(const Entry *p_entry, int p_size) const {
	int level = 0;
	while ((MAX(p_entry->width, p_entry->height) >> level) > p_size && (MIN(p_entry->width, p_entry->height) >> (level + 1)) >= 4) {
		level++;
	}
	return _allowed_level(p_entry, level);
}

uint64_t TextureStreaming::_bytes(const Entry *p_entry, int p_level) const {
	return Image::get_image_data_size(MAX(1, p_entry->width >> p_level), MAX(1, p_entry->height >> p_level), p_entry->format, p_entry->stored_mipmaps);
}

int TextureStreaming::get_first_level(int p_width, int p_height, Image::Format p_format, bool p_stored_mipmaps) const {
	Entry e;
	e.width = p_width;
	e.height = p_height;
	e.format = p_format;
	if (p_stored_mipmaps) {
		const int level = _level_of_size(&e, initial_size);
		return level > 0 ? level : -1;
	}
	// The whole file has to be unpacked to get a small one, so start with a useful size.
	const int level = _level_of_size(&e, decal_size);
	if (level == 0) {
		return -1;
	}
	return MAX(p_width, p_height) < NO_MIPMAPS_MIN_SIZE ? 0 : level;
}

TextureStreaming::Entry *TextureStreaming::register_texture(RID p_texture, const String &p_path, int p_width, int p_height, Image::Format p_format, bool p_stored_mipmaps, int p_level, LoadFunc p_load) {
	MutexLock lock(mutex);
	Entry *e = nullptr;
	if (Entry **existing = by_texture.getptr(p_texture)) {
		e = *existing;
	} else if (free_entries.size()) {
		e = free_entries[free_entries.size() - 1];
		free_entries.resize(free_entries.size() - 1);
	} else {
		e = memnew(Entry);
		entries.push_back(e);
	}
	e->generation++;
	e->texture = p_texture;
	e->path = p_path;
	e->load = p_load;
	e->width = p_width;
	e->height = p_height;
	e->format = p_format;
	e->stored_mipmaps = p_stored_mipmaps;
	e->coarsest = MAX(p_level, p_stored_mipmaps ? 0 : _level_of_size(e, decal_size));
	e->level = p_level;
	e->goal = p_level;
	e->wanted = 0.0f;
	e->demand = 0.0f;
	e->seen_msec = 0;
	e->changed_msec = 0;
	e->decal = false;
	e->pinned.clear();
	e->loading = false;
	e->alive = true;
	by_texture[p_texture] = e;
	return e;
}

void TextureStreaming::unregister_texture(RID p_texture) {
	MutexLock lock(mutex);
	Entry **found = by_texture.getptr(p_texture);
	if (!found) {
		return;
	}
	Entry *e = *found;
	by_texture.erase(p_texture);
	e->alive = false;
	e->generation++; // A job that is still reading throws its result away.
	e->texture = RID();
	free_entries.push_back(e);
}

TextureStreaming::Entry *TextureStreaming::get_entry(RID p_texture) const {
	MutexLock lock(mutex);
	Entry *const *found = by_texture.getptr(p_texture);
	return found ? *found : nullptr;
}

void TextureStreaming::mark_decal(RID p_texture) {
	if (Entry *e = get_entry(p_texture)) {
		e->decal = true;
	}
}

void TextureStreaming::mark_pinned(RID p_texture) {
	if (Entry *e = get_entry(p_texture)) {
		e->pinned.set();
	}
}

void TextureStreaming::require_full_now(Entry *p_entry) {
	if (p_entry->pinned.is_set() && p_entry->level == 0) {
		return;
	}
	MutexLock lock(mutex);
	p_entry->pinned.set();
	if (!p_entry->alive || p_entry->level == 0) {
		return;
	}
	Ref<Image> image = p_entry->load(p_entry->path, 0);
	if (image.is_null() || image->is_empty()) {
		return;
	}
	RenderingServer *rs = RenderingServer::get_singleton();
	rs->texture_replace(p_entry->texture, rs->texture_2d_create(image));
	rs->texture_set_size_override(p_entry->texture, p_entry->width, p_entry->height);
	rs->texture_set_path(p_entry->texture, p_entry->path);
	p_entry->level = 0;
	p_entry->goal = 0;
	p_entry->loading = false;
	p_entry->generation++;
}

void TextureStreaming::_run_loader(void *p_self) {
	TextureStreaming *self = static_cast<TextureStreaming *>(p_self);
	while (true) {
		self->loader_wakes.wait();
		if (self->loader_quits.is_set()) {
			return;
		}
		Job *job = nullptr;
		{
			MutexLock lock(self->waiting_mutex);
			if (self->waiting.size()) {
				job = self->waiting[0];
				self->waiting.remove_at(0);
			}
		}
		if (job) {
			_run_job(job);
		}
	}
}

void TextureStreaming::_run_job(Job *p_job) {
	Ref<Image> image = p_job->load(p_job->path, p_job->level);
	if (image.is_valid() && !image->is_empty()) {
		p_job->result = RenderingServer::get_singleton()->texture_2d_create(image);
	}
	p_job->done.set();
}

void TextureStreaming::_apply(Entry *p_entry, RID p_new_texture, int p_level) {
	RSG::texture_storage->texture_replace(p_entry->texture, p_new_texture);
	RSG::texture_storage->texture_set_size_override(p_entry->texture, p_entry->width, p_entry->height);
	RSG::texture_storage->texture_set_path(p_entry->texture, p_entry->path);
	p_entry->level = p_level;
	p_entry->changed_msec = OS::get_singleton()->get_ticks_msec();
	swaps++;
}

void TextureStreaming::_collect_jobs(bool p_wait) {
	// Every new decal texture rebuilds the shared decal sheet, so those go in together.
	bool decals_ready = true;
	for (const Job *job : jobs) {
		if (job->entry->decal && !job->done.is_set()) {
			decals_ready = false;
		}
	}
	int swapped = 0;
	for (uint32_t i = 0; i < jobs.size();) {
		Job *job = jobs[i];
		Entry *e = job->entry;
		if (!p_wait) {
			const bool stale = job->generation != e->generation;
			if (!job->done.is_set() || (!stale && e->decal && !decals_ready) || (!stale && !e->decal && swapped >= MAX_SWAPS_PER_FRAME)) {
				i++;
				continue;
			}
		}
		if (job->generation == e->generation && !p_wait) {
			e->loading = false;
			if (job->result.is_valid()) {
				_apply(e, job->result, job->level);
				swapped++;
			} else {
				// The file could not be read. Stay with what is there and do not ask again.
				e->coarsest = e->level;
				e->pinned.clear();
				e->alive = false;
			}
		} else if (job->result.is_valid()) {
			RenderingServer::get_singleton()->free_rid(job->result);
		}
		memdelete(job);
		jobs.remove_at_unordered(i);
	}
}

int TextureStreaming::_wanted_level(const Entry *p_entry, float p_pressure) const {
	if (p_entry->pinned.is_set()) {
		return 0;
	}
	if (p_entry->decal) {
		return MIN(p_entry->coarsest, _level_of_size(p_entry, decal_size));
	}
	if (p_entry->demand <= 0.0f) {
		return p_entry->coarsest;
	}
	const float size = MAX(p_entry->width, p_entry->height);
	const float level = Math::log2(size / p_entry->demand) - detail_bias + p_pressure;
	return MIN(_allowed_level(p_entry, CLAMP(int(Math::floor(level)), 0, p_entry->coarsest)), p_entry->coarsest);
}

void TextureStreaming::_evaluate(uint64_t p_msec) {
	const bool on = is_active();
	for (Entry *e : entries) {
		if (e->alive && e->wanted > 0.0f) {
			e->demand = e->wanted;
			e->seen_msec = p_msec;
		}
		e->wanted = 0.0f;
	}

	// How much coarser must everything be to fit?
	const auto bytes_wanted = [&](float p_pressure) {
		uint64_t sum = 0;
		for (const Entry *e : entries) {
			if (e->alive) {
				const bool idle = p_msec > e->seen_msec + IDLE_MSEC;
				sum += _bytes(e, idle && !e->pinned.is_set() && !e->decal ? e->coarsest : _wanted_level(e, p_pressure));
			}
		}
		return sum;
	};
	if (budget == 0 || !on) {
		pressure = 0.0f;
	} else {
		while (pressure < 12.0f && bytes_wanted(pressure) > budget) {
			pressure += 0.5f;
		}
		// Relax only with room to spare, so a texture does not go back and forth at the edge.
		while (pressure > 0.0f && bytes_wanted(pressure - 0.5f) < budget / 10 * 9) {
			pressure -= 0.5f;
		}
	}

	uint64_t total = 0;
	full_bytes = 0;
	LocalVector<Entry *> spare;
	for (Entry *e : entries) {
		if (!e->alive) {
			continue;
		}
		full_bytes += _bytes(e, 0);
		const int level = on ? _wanted_level(e, pressure) : 0;
		if (level > e->level && !e->decal) {
			// Finer than needed: a cache, kept for as long as there is room.
			e->goal = e->level;
			if (p_msec > e->changed_msec + KEEP_MSEC) {
				spare.push_back(e);
			}
		} else {
			e->goal = level;
		}
		total += _bytes(e, e->goal);
	}
	if (budget > 0 && total > budget) {
		struct OldestFirst {
			bool operator()(const Entry *p_a, const Entry *p_b) const { return p_a->seen_msec < p_b->seen_msec; }
		};
		spare.sort_custom<OldestFirst>();
		for (Entry *e : spare) {
			if (total <= budget) {
				break;
			}
			const bool idle = p_msec > e->seen_msec + IDLE_MSEC;
			const int level = idle && !e->decal ? e->coarsest : _wanted_level(e, pressure);
			total -= _bytes(e, e->goal) - _bytes(e, level);
			e->goal = level;
		}
	}

	used_bytes = 0;
	for (const Entry *e : entries) {
		if (e->alive) {
			used_bytes += _bytes(e, e->level);
		}
	}
}

void TextureStreaming::_start_jobs() {
	while (jobs.size() < MAX_JOBS) {
		Entry *best = nullptr;
		float best_score = 0.0f;
		for (Entry *e : entries) {
			if (!e->alive || e->loading || e->goal == e->level) {
				continue;
			}
			// Giving memory back goes first, then whatever misses the most levels.
			float score = e->goal > e->level ? 1000.0f : float(e->level - e->goal);
			if (e->pinned.is_set() || e->decal) {
				score += 100.0f;
			}
			if (score > best_score) {
				best_score = score;
				best = e;
			}
		}
		if (!best) {
			return;
		}
		Job *job = memnew(Job);
		job->entry = best;
		job->generation = best->generation;
		job->level = best->goal;
		job->path = best->path;
		job->load = best->load;
		best->loading = true;
		jobs.push_back(job);
		{
			MutexLock lock(waiting_mutex);
			waiting.push_back(job);
		}
		if (!loader.is_started()) {
			Thread::Settings settings;
			settings.priority = Thread::PRIORITY_LOW;
			loader.start(&TextureStreaming::_run_loader, this, settings);
		}
		loader_wakes.post();
	}
}

void TextureStreaming::update() {
	if (finished || state.get() == STATE_UNKNOWN) {
		return;
	}
	MutexLock lock(mutex);
	if (by_texture.is_empty() && jobs.is_empty()) {
		return;
	}
	if (jobs.size()) {
		_collect_jobs(false);
	}
	const uint64_t msec = OS::get_singleton()->get_ticks_msec();
	if (msec >= evaluated_msec + EVALUATE_MSEC) {
		evaluated_msec = msec;
		_evaluate(msec);
	}
	_start_jobs();
}

void TextureStreaming::finish() {
	MutexLock lock(mutex);
	if (finished) {
		return;
	}
	finished = true;
	state.set(STATE_OFF);
	if (loader.is_started()) {
		loader_quits.set();
		loader_wakes.post();
		loader.wait_to_finish();
	}
	waiting.clear();
	_collect_jobs(true);
}

void TextureStreaming::set_enabled(bool p_enabled) {
	if (!is_active() && p_enabled) {
		ERR_FAIL_COND_MSG(RenderingDevice::get_singleton() == nullptr, "Texture streaming needs the Forward+ or the Mobile renderer.");
		ERR_FAIL_COND_MSG(Engine::get_singleton()->is_editor_hint(), "Texture streaming does not run in the editor.");
	}
	state.set(p_enabled ? STATE_ON : STATE_OFF);
}

bool TextureStreaming::is_enabled() const {
	return is_active();
}

void TextureStreaming::set_memory_budget_mb(int p_mb) {
	ERR_FAIL_COND(p_mb < 0);
	MutexLock lock(mutex);
	budget = uint64_t(p_mb) << 20;
}

int TextureStreaming::get_memory_budget_mb() const {
	return int(budget >> 20);
}

void TextureStreaming::set_detail_bias(float p_bias) {
	detail_bias = CLAMP(p_bias, -4.0f, 4.0f);
}

float TextureStreaming::get_detail_bias() const {
	return detail_bias;
}

void TextureStreaming::set_decal_texture_size(int p_size) {
	ERR_FAIL_COND(p_size < 16);
	decal_size = p_size;
}

int TextureStreaming::get_decal_texture_size() const {
	return decal_size;
}

bool TextureStreaming::is_loading() const {
	MutexLock lock(mutex);
	if (jobs.size()) {
		return true;
	}
	for (const Entry *e : entries) {
		if (e->alive && e->goal < e->level) {
			return true;
		}
	}
	return false;
}

Dictionary TextureStreaming::get_statistics() const {
	MutexLock lock(mutex);
	Dictionary d;
	d["textures"] = by_texture.size();
	d["memory_used"] = used_bytes;
	d["memory_full"] = full_bytes;
	d["memory_budget"] = budget;
	d["loading"] = jobs.size();
	d["swaps"] = swaps;
	d["pressure"] = pressure;
	return d;
}

TypedArray<Dictionary> TextureStreaming::get_texture_list() const {
	MutexLock lock(mutex);
	TypedArray<Dictionary> list;
	for (const Entry *e : entries) {
		if (!e->alive) {
			continue;
		}
		Dictionary d;
		d["path"] = e->path;
		d["full_size"] = Vector2i(e->width, e->height);
		d["size"] = Vector2i(MAX(1, e->width >> e->level), MAX(1, e->height >> e->level));
		d["memory"] = _bytes(e, e->level);
		d["wanted_size"] = e->demand;
		d["use"] = e->pinned.is_set() ? "full" : (e->decal ? "decal" : "3d");
		list.push_back(d);
	}
	return list;
}

void TextureStreaming::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_enabled", "enabled"), &TextureStreaming::set_enabled);
	ClassDB::bind_method(D_METHOD("is_enabled"), &TextureStreaming::is_enabled);
	ClassDB::bind_method(D_METHOD("set_memory_budget_mb", "megabytes"), &TextureStreaming::set_memory_budget_mb);
	ClassDB::bind_method(D_METHOD("get_memory_budget_mb"), &TextureStreaming::get_memory_budget_mb);
	ClassDB::bind_method(D_METHOD("set_detail_bias", "levels"), &TextureStreaming::set_detail_bias);
	ClassDB::bind_method(D_METHOD("get_detail_bias"), &TextureStreaming::get_detail_bias);
	ClassDB::bind_method(D_METHOD("set_decal_texture_size", "pixels"), &TextureStreaming::set_decal_texture_size);
	ClassDB::bind_method(D_METHOD("get_decal_texture_size"), &TextureStreaming::get_decal_texture_size);
	ClassDB::bind_method(D_METHOD("is_loading"), &TextureStreaming::is_loading);
	ClassDB::bind_method(D_METHOD("get_statistics"), &TextureStreaming::get_statistics);
	ClassDB::bind_method(D_METHOD("get_texture_list"), &TextureStreaming::get_texture_list);

	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "enabled"), "set_enabled", "is_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "memory_budget_mb", PROPERTY_HINT_RANGE, "0,8192,1,or_greater,suffix:MB"), "set_memory_budget_mb", "get_memory_budget_mb");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "detail_bias", PROPERTY_HINT_RANGE, "-4,4,0.1"), "set_detail_bias", "get_detail_bias");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "decal_texture_size", PROPERTY_HINT_RANGE, "16,4096,1,suffix:px"), "set_decal_texture_size", "get_decal_texture_size");
}

TextureStreaming::TextureStreaming() {
	singleton = this;
	GLOBAL_DEF_RST("rendering/textures/streaming/enabled", false);
	GLOBAL_DEF_RST("rendering/textures/streaming/enabled.mobile", true);
	budget = uint64_t(int(GLOBAL_DEF_RST(PropertyInfo(Variant::INT, "rendering/textures/streaming/memory_budget_mb", PROPERTY_HINT_RANGE, "0,8192,1,or_greater,suffix:MB"), 1024))) << 20;
	GLOBAL_DEF_RST("rendering/textures/streaming/memory_budget_mb.mobile", 256);
	budget = uint64_t(int(GLOBAL_GET("rendering/textures/streaming/memory_budget_mb"))) << 20;
	detail_bias = GLOBAL_DEF_RST(PropertyInfo(Variant::FLOAT, "rendering/textures/streaming/detail_bias", PROPERTY_HINT_RANGE, "-4,4,0.1"), 0.0f);
	initial_size = MAX(16, int(GLOBAL_DEF_RST(PropertyInfo(Variant::INT, "rendering/textures/streaming/initial_size", PROPERTY_HINT_RANGE, "16,1024,1,suffix:px"), 256)));
	GLOBAL_DEF_RST(PropertyInfo(Variant::INT, "rendering/textures/streaming/decal_texture_size", PROPERTY_HINT_RANGE, "16,4096,1,suffix:px"), 1024);
	GLOBAL_DEF_RST("rendering/textures/streaming/decal_texture_size.mobile", 512);
	decal_size = MAX(16, int(GLOBAL_GET("rendering/textures/streaming/decal_texture_size")));
}

TextureStreaming::~TextureStreaming() {
	finish(); // The rendering server ends after this singleton.
	for (Entry *e : entries) {
		memdelete(e);
	}
	singleton = nullptr;
}

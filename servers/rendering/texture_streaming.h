/**************************************************************************/
/*  texture_streaming.h                                                   */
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

#include "core/io/image.h"
#include "core/object/object.h"
#include "core/os/mutex.h"
#include "core/os/semaphore.h"
#include "core/os/thread.h"
#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "core/templates/safe_refcount.h"
#include "core/variant/typed_dictionary.h"

/// Keeps only the detail of each texture that can be seen in memory. The files stay as they are:
/// a texture starts with its small mipmaps, the renderers report how many pixels one repetition of
/// it covers on screen, and a thread of its own reads finer or coarser mipmaps from the file to match,
/// within a memory budget.
class TextureStreaming : public Object {
	GDCLASS(TextureStreaming, Object);

public:
	/// Reads the texture file from mipmap p_level on (level 0 is the full size).
	typedef Ref<Image> (*LoadFunc)(const String &p_path, int p_level);

	/// Entries are pooled and never freed while the engine runs, so a material may keep a pointer
	/// to one that was given to another texture: the worst case is one wrong wish for a frame.
	struct Entry {
		RID texture;
		String path;
		LoadFunc load = nullptr;
		int width = 0;
		int height = 0;
		Image::Format format = Image::FORMAT_MAX;
		bool stored_mipmaps = true;
		int coarsest = 0; // The level a texture starts with, and never goes below.
		int level = 0; // What is in memory.
		int goal = 0;
		uint32_t generation = 0;
		bool alive = false;

		// Written by the renderer, read in update(), both on the render thread.
		float wanted = 0.0f; // Texels across the whole texture, the most of this interval.
		float demand = 0.0f; // The same, of the last interval it was seen in.
		uint64_t seen_msec = 0;
		uint64_t changed_msec = 0;
		bool decal = false;

		// Set from any thread.
		SafeFlag pinned; // Needs the full size: 2D, particles, shaders that read single texels.

		bool loading = false;
	};

private:
	static TextureStreaming *singleton;

	struct Job {
		Entry *entry = nullptr;
		uint32_t generation = 0;
		int level = 0;
		String path;
		LoadFunc load = nullptr;
		RID result;
		SafeFlag done;
	};

	mutable Mutex mutex;
	LocalVector<Entry *> entries;
	LocalVector<Entry *> free_entries;
	HashMap<RID, Entry *> by_texture;
	LocalVector<Job *> jobs;

	// A thread of its own: the shared ones can be busy for seconds with navigation or physics.
	Thread loader;
	Semaphore loader_wakes;
	Mutex waiting_mutex;
	LocalVector<Job *> waiting;
	SafeFlag loader_quits;

	enum State {
		STATE_UNKNOWN,
		STATE_OFF,
		STATE_ON,
	};
	mutable SafeNumeric<uint32_t> state;
	bool finished = false;

	uint64_t budget = 0;
	float detail_bias = 0.0f;
	int initial_size = 256;
	int decal_size = 1024;
	float pressure = 0.0f; // Levels that everything is coarser by, to fit in the budget.
	uint64_t evaluated_msec = 0;
	uint64_t used_bytes = 0;
	uint64_t full_bytes = 0;
	uint32_t swaps = 0;

	static void _run_loader(void *p_self);
	static void _run_job(Job *p_job);
	int _level_of_size(const Entry *p_entry, int p_size) const;
	int _allowed_level(const Entry *p_entry, int p_level) const;
	uint64_t _bytes(const Entry *p_entry, int p_level) const;
	int _wanted_level(const Entry *p_entry, float p_pressure) const;
	void _apply(Entry *p_entry, RID p_new_texture, int p_level);
	void _collect_jobs(bool p_wait);
	void _evaluate(uint64_t p_msec);
	void _start_jobs();

protected:
	static void _bind_methods();

public:
	static TextureStreaming *get_singleton() { return singleton; }

	bool is_active() const;

	// Textures (any thread).
	/// The level a texture with these sizes should be loaded with first; -1 when it is too small to stream.
	int get_first_level(int p_width, int p_height, Image::Format p_format, bool p_stored_mipmaps) const;
	Entry *register_texture(RID p_texture, const String &p_path, int p_width, int p_height, Image::Format p_format, bool p_stored_mipmaps, int p_level, LoadFunc p_load);
	void unregister_texture(RID p_texture);
	/// Loads the full size right now. For 2D drawing, which must never show a blurry frame.
	void require_full_now(Entry *p_entry);

	// Renderer (render thread).
	Entry *get_entry(RID p_texture) const;
	void mark_decal(RID p_texture);
	void mark_pinned(RID p_texture);
	void update();
	void finish();

	// Scripts.
	void set_enabled(bool p_enabled);
	bool is_enabled() const;
	void set_memory_budget_mb(int p_mb);
	int get_memory_budget_mb() const;
	void set_detail_bias(float p_bias);
	float get_detail_bias() const;
	void set_decal_texture_size(int p_size);
	int get_decal_texture_size() const;
	bool is_loading() const;
	Dictionary get_statistics() const;
	TypedArray<Dictionary> get_texture_list() const;

	TextureStreaming();
	~TextureStreaming();
};

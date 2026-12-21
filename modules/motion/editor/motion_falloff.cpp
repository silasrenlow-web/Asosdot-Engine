/**************************************************************************/
/*  motion_falloff.cpp                                                    */
/**************************************************************************/
/*  Asosdot: the Motion tab's time selection and its falloff edits.       */
/**************************************************************************/

#include "motion_falloff.h"

namespace {

constexpr double TIME_EPSILON = 1e-6;

bool is_interpolatable(const Variant &p_value) {
	return Animation::is_variant_interpolatable(p_value);
}

// One value toward another by a weight, the way the track blends.
Variant lerp_value(Animation::TrackType p_type, const Variant &p_from, const Variant &p_to, float p_weight) {
	switch (p_type) {
		case Animation::TYPE_POSITION_3D:
		case Animation::TYPE_SCALE_3D:
			return Vector3(p_from).lerp(Vector3(p_to), p_weight);
		case Animation::TYPE_ROTATION_3D:
			return Quaternion(p_from).normalized().slerp(Quaternion(p_to).normalized(), p_weight);
		case Animation::TYPE_BLEND_SHAPE:
			return Math::lerp(float(p_from), float(p_to), p_weight);
		default:
			if (is_interpolatable(p_from) && p_from.get_type() == p_to.get_type()) {
				return Animation::interpolate_variant(p_from, p_to, p_weight);
			}
			return p_weight >= 0.999f ? p_to : p_from;
	}
}

// A key changed by (p_to - p_from) times a weight.
Variant add_change(Animation::TrackType p_type, const Variant &p_key, const Variant &p_from, const Variant &p_to, float p_weight) {
	switch (p_type) {
		case Animation::TYPE_POSITION_3D:
			return Vector3(p_key) + (Vector3(p_to) - Vector3(p_from)) * p_weight;
		case Animation::TYPE_ROTATION_3D: {
			const Quaternion change = (Quaternion(p_to).normalized() * Quaternion(p_from).normalized().inverse()).normalized();
			return (Quaternion().slerp(change, p_weight) * Quaternion(p_key)).normalized();
		}
		case Animation::TYPE_SCALE_3D: {
			const Vector3 from = p_from;
			const Vector3 to = p_to;
			const Vector3 ratio(Math::is_zero_approx(from.x) ? 1.0f : to.x / from.x, Math::is_zero_approx(from.y) ? 1.0f : to.y / from.y, Math::is_zero_approx(from.z) ? 1.0f : to.z / from.z);
			return Vector3(p_key) * Vector3(1, 1, 1).lerp(ratio, p_weight);
		}
		case Animation::TYPE_BLEND_SHAPE:
			return float(p_key) + (float(p_to) - float(p_from)) * p_weight;
		default:
			if (is_interpolatable(p_key) && p_key.get_type() == p_to.get_type() && p_from.get_type() == p_to.get_type()) {
				return Animation::blend_variant(p_key, Animation::subtract_variant(p_to, p_from), p_weight);
			}
			// A value that can't be blended changes only where the edit counts fully.
			return p_weight >= 0.999f ? p_to : p_key;
	}
}

bool is_close(const Variant &p_a, const Variant &p_b) {
	if (p_a.get_type() != p_b.get_type()) {
		return false;
	}
	switch (p_a.get_type()) {
		case Variant::FLOAT:
		case Variant::INT:
			return Math::abs(double(p_a) - double(p_b)) < 1e-3;
		case Variant::VECTOR2:
			return Vector2(p_a).distance_to(Vector2(p_b)) < 1e-3;
		case Variant::VECTOR3:
			return Vector3(p_a).distance_to(Vector3(p_b)) < 1e-3;
		case Variant::QUATERNION:
			return Quaternion(p_a).normalized().angle_to(Quaternion(p_b).normalized()) < 2e-3;
		case Variant::COLOR: {
			const Color a = p_a;
			const Color b = p_b;
			return Math::abs(a.r - b.r) + Math::abs(a.g - b.g) + Math::abs(a.b - b.b) + Math::abs(a.a - b.a) < 2e-3;
		}
		default:
			return p_a == p_b;
	}
}

double clamp_time(const Ref<Animation> &p_animation, double p_time) {
	return CLAMP(p_time, 0.0, p_animation->get_length());
}

// Keys at the selection's four times and at each frame of its ramps, at the values the track
// has there now, so the edit that follows leaves the outside alone and the fade keeps its shape.
// The ramps' keys are listed in r_added, for thinning afterwards.
void add_anchors(const Ref<Animation> &p_animation, int p_track, const MotionTimeSelection &p_selection, double p_frame, const Variant &p_empty_value, LocalVector<double> &r_added) {
	if (!p_selection.active) {
		return;
	}
	const bool empty = p_animation->track_get_key_count(p_track) == 0;
	LocalVector<double> times;
	for (int i = 0; i < 4; i++) {
		times.push_back(clamp_time(p_animation, p_selection.times[i]));
	}
	// A hard edge (no ramp): the key on it counts fully, so a key a frame outside keeps the
	// motion leading up to it.
	if (p_frame > TIME_EPSILON) {
		const MotionTimeSelection &s = p_selection;
		if (s.times[MotionTimeSelection::HOLD_IN] - s.times[MotionTimeSelection::RAMP_IN] < p_frame * 0.5 && s.times[MotionTimeSelection::RAMP_IN] - p_frame > -TIME_EPSILON) {
			times.push_back(s.times[MotionTimeSelection::RAMP_IN] - p_frame);
		}
		if (s.times[MotionTimeSelection::RAMP_OUT] - s.times[MotionTimeSelection::HOLD_OUT] < p_frame * 0.5 && s.times[MotionTimeSelection::RAMP_OUT] + p_frame < p_animation->get_length() + TIME_EPSILON) {
			times.push_back(s.times[MotionTimeSelection::RAMP_OUT] + p_frame);
		}
	}
	LocalVector<double> ramp_times;
	if (p_frame > TIME_EPSILON) {
		for (int side = 0; side < 2; side++) {
			const double from = clamp_time(p_animation, p_selection.times[side * 2]);
			const double to = clamp_time(p_animation, p_selection.times[side * 2 + 1]);
			for (double time = from + p_frame; time < to - p_frame * 0.5; time += p_frame) {
				ramp_times.push_back(time);
			}
		}
	}
	// Values first: a new key must not change the values the next ones are read from.
	LocalVector<Variant> values;
	LocalVector<Variant> ramp_values;
	for (double time : times) {
		values.push_back(empty ? p_empty_value : MotionFalloff::track_value(p_animation, p_track, time));
	}
	for (double time : ramp_times) {
		ramp_values.push_back(empty ? p_empty_value : MotionFalloff::track_value(p_animation, p_track, time));
	}
	for (uint32_t i = 0; i < times.size(); i++) {
		if (values[i].get_type() != Variant::NIL && p_animation->track_find_key(p_track, times[i], Animation::FIND_MODE_APPROX) < 0) {
			p_animation->track_insert_key(p_track, times[i], values[i]);
		}
	}
	for (uint32_t i = 0; i < ramp_times.size(); i++) {
		if (ramp_values[i].get_type() != Variant::NIL && p_animation->track_find_key(p_track, ramp_times[i], Animation::FIND_MODE_APPROX) < 0) {
			p_animation->track_insert_key(p_track, ramp_times[i], ramp_values[i]);
			r_added.push_back(ramp_times[i]);
		}
	}
}

// Removes the keys at these times (ascending) where the keys left give the same values: at
// the removed key's time and at every key removed before it in the same gap.
int thin_times(const Ref<Animation> &p_animation, int p_track, const LocalVector<double> &p_times) {
	struct Removed {
		double time = 0.0;
		Variant value;
	};
	LocalVector<Removed> gap;
	int removed = 0;
	for (double time : p_times) {
		const int key = p_animation->track_find_key(p_track, time, Animation::FIND_MODE_APPROX);
		const int count = p_animation->track_get_key_count(p_track);
		if (key <= 0 || key >= count - 1) {
			gap.clear();
			continue; // The first and the last key hold the track's ends.
		}
		const double key_time = p_animation->track_get_key_time(p_track, key);
		const Variant value = p_animation->track_get_key_value(p_track, key);
		const real_t transition = p_animation->track_get_key_transition(p_track, key);
		p_animation->track_remove_key(p_track, key);
		bool same = is_close(MotionFalloff::track_value(p_animation, p_track, key_time), value);
		for (uint32_t i = 0; same && i < gap.size(); i++) {
			same = is_close(MotionFalloff::track_value(p_animation, p_track, gap[i].time), gap[i].value);
		}
		if (same) {
			gap.push_back({ key_time, value });
			removed++;
		} else {
			p_animation->track_insert_key(p_track, key_time, value, transition);
			gap.clear();
		}
	}
	return removed;
}

} // namespace

float MotionTimeSelection::shape_curve(Shape p_shape, float p_x) {
	const float x = CLAMP(p_x, 0.0f, 1.0f);
	switch (p_shape) {
		case SHAPE_LINEAR:
			return x;
		case SHAPE_EASE_IN:
			return x * x;
		case SHAPE_EASE_OUT:
			return 1.0f - (1.0f - x) * (1.0f - x);
		default:
			return x * x * (3.0f - 2.0f * x);
	}
}

float MotionTimeSelection::weight(double p_time) const {
	if (!active) {
		return 1.0f;
	}
	if (p_time < times[RAMP_IN] - TIME_EPSILON || p_time > times[RAMP_OUT] + TIME_EPSILON) {
		return 0.0f;
	}
	if (p_time >= times[HOLD_IN] - TIME_EPSILON && p_time <= times[HOLD_OUT] + TIME_EPSILON) {
		return 1.0f;
	}
	if (p_time < times[HOLD_IN]) {
		const double width = times[HOLD_IN] - times[RAMP_IN];
		return width > TIME_EPSILON ? shape_curve(shape, (p_time - times[RAMP_IN]) / width) : 1.0f;
	}
	const double width = times[RAMP_OUT] - times[HOLD_OUT];
	return width > TIME_EPSILON ? shape_curve(shape, (times[RAMP_OUT] - p_time) / width) : 1.0f;
}

bool MotionTimeSelection::contains(double p_time) const {
	return active && p_time >= times[RAMP_IN] - TIME_EPSILON && p_time <= times[RAMP_OUT] + TIME_EPSILON;
}

void MotionTimeSelection::set(double p_ramp_in, double p_hold_in, double p_hold_out, double p_ramp_out) {
	times[HOLD_IN] = MIN(p_hold_in, p_hold_out);
	times[HOLD_OUT] = MAX(p_hold_in, p_hold_out);
	times[RAMP_IN] = MIN(p_ramp_in, times[HOLD_IN]);
	times[RAMP_OUT] = MAX(p_ramp_out, times[HOLD_OUT]);
	active = true;
}

void MotionTimeSelection::move_handle(int p_handle, double p_time) {
	switch (p_handle) {
		case RAMP_IN:
			times[RAMP_IN] = MIN(p_time, times[HOLD_IN]);
			break;
		case HOLD_IN: {
			const double moved = MIN(p_time, times[HOLD_OUT]) - times[HOLD_IN];
			times[HOLD_IN] += moved;
			times[RAMP_IN] = MIN(times[RAMP_IN] + moved, times[HOLD_IN]);
		} break;
		case HOLD_OUT: {
			const double moved = MAX(p_time, times[HOLD_IN]) - times[HOLD_OUT];
			times[HOLD_OUT] += moved;
			times[RAMP_OUT] = MAX(times[RAMP_OUT] + moved, times[HOLD_OUT]);
		} break;
		case RAMP_OUT:
			times[RAMP_OUT] = MAX(p_time, times[HOLD_OUT]);
			break;
	}
}

Variant MotionFalloff::track_value(const Ref<Animation> &p_animation, int p_track, double p_time) {
	if (p_animation.is_null() || p_track < 0 || p_track >= p_animation->get_track_count() || p_animation->track_get_key_count(p_track) == 0) {
		return Variant();
	}
	switch (p_animation->track_get_type(p_track)) {
		case Animation::TYPE_POSITION_3D:
			return p_animation->position_track_interpolate(p_track, p_time);
		case Animation::TYPE_ROTATION_3D:
			return p_animation->rotation_track_interpolate(p_track, p_time);
		case Animation::TYPE_SCALE_3D:
			return p_animation->scale_track_interpolate(p_track, p_time);
		case Animation::TYPE_BLEND_SHAPE:
			return p_animation->blend_shape_track_interpolate(p_track, p_time);
		case Animation::TYPE_VALUE:
			return p_animation->value_track_interpolate(p_track, p_time);
		default:
			return Variant();
	}
}

void MotionFalloff::set_key(const Ref<Animation> &p_animation, int p_track, double p_time, const Variant &p_value) {
	const int existing = p_animation->track_find_key(p_track, p_time, Animation::FIND_MODE_APPROX);
	if (existing >= 0) {
		p_animation->track_set_key_value(p_track, existing, p_value);
	} else {
		p_animation->track_insert_key(p_track, p_time, p_value);
	}
}

void MotionFalloff::apply_change(const Ref<Animation> &p_animation, int p_track, const MotionTimeSelection &p_selection, double p_playhead, double p_frame, const Variant &p_from, const Variant &p_to) {
	ERR_FAIL_COND(p_animation.is_null() || p_track < 0 || p_track >= p_animation->get_track_count());
	const Animation::TrackType type = p_animation->track_get_type(p_track);
	LocalVector<double> added;
	// A key at the playhead, so the edit is where it was made.
	const Variant at_playhead = p_animation->track_get_key_count(p_track) == 0 ? p_from : track_value(p_animation, p_track, p_playhead);
	add_anchors(p_animation, p_track, p_selection, p_frame, p_from, added);
	if (p_animation->track_find_key(p_track, p_playhead, Animation::FIND_MODE_APPROX) < 0) {
		p_animation->track_insert_key(p_track, p_playhead, at_playhead);
	}
	for (int key = 0; key < p_animation->track_get_key_count(p_track); key++) {
		const float weight = p_selection.weight(p_animation->track_get_key_time(p_track, key));
		if (weight <= 0.0f) {
			continue;
		}
		p_animation->track_set_key_value(p_track, key, add_change(type, p_animation->track_get_key_value(p_track, key), p_from, p_to, weight));
	}
	thin_times(p_animation, p_track, added);
}

void MotionFalloff::blend_to(const Ref<Animation> &p_animation, int p_track, const MotionTimeSelection &p_selection, double p_frame, const Variant &p_target) {
	ERR_FAIL_COND(p_animation.is_null() || p_track < 0 || p_track >= p_animation->get_track_count());
	if (p_animation->track_get_key_count(p_track) == 0 || p_target.get_type() == Variant::NIL) {
		return;
	}
	const Animation::TrackType type = p_animation->track_get_type(p_track);
	LocalVector<double> added;
	add_anchors(p_animation, p_track, p_selection, p_frame, Variant(), added);
	for (int key = 0; key < p_animation->track_get_key_count(p_track); key++) {
		const float weight = p_selection.weight(p_animation->track_get_key_time(p_track, key));
		if (weight <= 0.0f) {
			continue;
		}
		p_animation->track_set_key_value(p_track, key, lerp_value(type, p_animation->track_get_key_value(p_track, key), p_target, weight));
	}
	thin_times(p_animation, p_track, added);
}

// A value as up to four numbers, to average. Returns how many (0: can't be averaged).
static int to_numbers(const Variant &p_value, real_t r_numbers[4]) {
	switch (p_value.get_type()) {
		case Variant::FLOAT:
			r_numbers[0] = p_value;
			return 1;
		case Variant::VECTOR2: {
			const Vector2 v = p_value;
			r_numbers[0] = v.x;
			r_numbers[1] = v.y;
			return 2;
		}
		case Variant::VECTOR3: {
			const Vector3 v = p_value;
			r_numbers[0] = v.x;
			r_numbers[1] = v.y;
			r_numbers[2] = v.z;
			return 3;
		}
		case Variant::QUATERNION: {
			const Quaternion q = Quaternion(p_value).normalized();
			r_numbers[0] = q.x;
			r_numbers[1] = q.y;
			r_numbers[2] = q.z;
			r_numbers[3] = q.w;
			return 4;
		}
		case Variant::COLOR: {
			const Color c = p_value;
			r_numbers[0] = c.r;
			r_numbers[1] = c.g;
			r_numbers[2] = c.b;
			r_numbers[3] = c.a;
			return 4;
		}
		default:
			return 0;
	}
}

static Variant from_numbers(Variant::Type p_type, const real_t p_numbers[4]) {
	switch (p_type) {
		case Variant::FLOAT:
			return p_numbers[0];
		case Variant::VECTOR2:
			return Vector2(p_numbers[0], p_numbers[1]);
		case Variant::VECTOR3:
			return Vector3(p_numbers[0], p_numbers[1], p_numbers[2]);
		case Variant::QUATERNION:
			return Quaternion(p_numbers[0], p_numbers[1], p_numbers[2], p_numbers[3]).normalized();
		default:
			return Color(p_numbers[0], p_numbers[1], p_numbers[2], p_numbers[3]);
	}
}

bool MotionFalloff::smooth(const Ref<Animation> &p_animation, int p_track, const MotionTimeSelection &p_selection, double p_frame) {
	ERR_FAIL_COND_V(p_animation.is_null() || p_track < 0 || p_track >= p_animation->get_track_count() || p_frame <= TIME_EPSILON, false);
	const Animation::TrackType type = p_animation->track_get_type(p_track);
	if (p_animation->track_get_key_count(p_track) < 2) {
		return false;
	}
	if (type == Animation::TYPE_VALUE && p_animation->value_track_get_update_mode(p_track) != Animation::UPDATE_CONTINUOUS) {
		return false;
	}
	const double length = p_animation->get_length();
	const double from = p_selection.active ? clamp_time(p_animation, p_selection.times[MotionTimeSelection::RAMP_IN]) : 0.0;
	const double to = p_selection.active ? clamp_time(p_animation, p_selection.times[MotionTimeSelection::RAMP_OUT]) : length;
	// The blur: a bell about 0.2 s wide each way, whatever the frame rate.
	const double sigma = 0.2;
	const int reach = MAX(1, int(Math::ceil(sigma * 2.5 / p_frame)));
	LocalVector<real_t> bell;
	for (int k = -reach; k <= reach; k++) {
		const double x = k * p_frame / sigma;
		bell.push_back(Math::exp(-0.5 * x * x));
	}

	// The curve as it is, each frame from a reach before the selection to a reach after it (the
	// track's ends hold beyond the cutscene's).
	const int frames = int(Math::round((to - from) / p_frame)) + 1;
	LocalVector<Variant> curve;
	LocalVector<double> times;
	for (int i = -reach; i < frames + reach; i++) {
		const double time = CLAMP(from + i * p_frame, 0.0, length);
		curve.push_back(track_value(p_animation, p_track, time));
		if (i >= 0 && i < frames) {
			times.push_back(MIN(from + i * p_frame, to));
		}
	}
	const Variant::Type value_type = curve[0].get_type();
	real_t numbers[4] = {};
	const int count = to_numbers(curve[0], numbers);
	if (count == 0 || (type == Animation::TYPE_VALUE && value_type == Variant::INT)) {
		return false;
	}

	// Each frame toward the blurred curve, by the weight there. Without a selection, the track's
	// two ends stay where they are.
	LocalVector<Variant> result;
	bool changed = false;
	for (int i = 0; i < frames; i++) {
		const Variant &here = curve[i + reach];
		float weight = p_selection.active ? p_selection.weight(times[i]) : 1.0f;
		if (!p_selection.active && (i == 0 || i == frames - 1)) {
			weight = 0.0f;
		}
		if (weight <= 0.0f) {
			result.push_back(here);
			continue;
		}
		real_t sum[4] = {};
		real_t total = 0.0;
		real_t centre[4] = {};
		to_numbers(here, centre);
		for (int k = -reach; k <= reach; k++) {
			real_t sample[4] = {};
			to_numbers(curve[i + reach + k], sample);
			if (value_type == Variant::QUATERNION) {
				// The same turn, on the same side as the frame's own.
				const real_t dot = sample[0] * centre[0] + sample[1] * centre[1] + sample[2] * centre[2] + sample[3] * centre[3];
				if (dot < 0.0) {
					for (int c = 0; c < 4; c++) {
						sample[c] = -sample[c];
					}
				}
			}
			const real_t w = bell[k + reach];
			for (int c = 0; c < count; c++) {
				sum[c] += sample[c] * w;
			}
			total += w;
		}
		for (int c = 0; c < count; c++) {
			sum[c] /= total;
		}
		const Variant smoothed = lerp_value(type, here, from_numbers(value_type, sum), weight);
		changed = changed || !is_close(smoothed, here);
		result.push_back(smoothed);
	}
	if (!changed) {
		return false;
	}
	// Keys at the selection's edges first (and a frame outside a hard edge), so the outside stays,
	// then a key each frame, then the ones the others give anyway go.
	LocalVector<double> added;
	add_anchors(p_animation, p_track, p_selection, p_frame, Variant(), added);
	for (int i = 0; i < frames; i++) {
		set_key(p_animation, p_track, times[i], result[i]);
	}
	thin_times(p_animation, p_track, times);
	return true;
}

bool MotionFalloff::is_motion_track(const Ref<Animation> &p_animation, int p_track) {
	if (p_animation.is_null() || p_track < 0 || p_track >= p_animation->get_track_count()) {
		return false;
	}
	switch (p_animation->track_get_type(p_track)) {
		case Animation::TYPE_POSITION_3D:
		case Animation::TYPE_ROTATION_3D:
		case Animation::TYPE_SCALE_3D:
		case Animation::TYPE_BLEND_SHAPE:
			return true;
		case Animation::TYPE_VALUE: {
			if (p_animation->value_track_get_update_mode(p_track) != Animation::UPDATE_CONTINUOUS || p_animation->track_get_key_count(p_track) == 0) {
				return false;
			}
			const Variant value = p_animation->track_get_key_value(p_track, 0);
			real_t numbers[4];
			return to_numbers(value, numbers) > 0;
		}
		default:
			return false;
	}
}

int MotionFalloff::auto_smooth(const Ref<Animation> &p_animation, int p_track, double p_frame, bool *r_changed) {
	if (r_changed) {
		*r_changed = false;
	}
	if (!is_motion_track(p_animation, p_track) || p_frame <= TIME_EPSILON) {
		return -1;
	}
	bool changed = false;
	if (p_animation->track_get_interpolation_type(p_track) != Animation::INTERPOLATION_CUBIC) {
		p_animation->track_set_interpolation_type(p_track, Animation::INTERPOLATION_CUBIC);
		changed = true;
	}
	// The stops: keys in a row that hold one value, more than two frames from the first to the
	// last. A stop smoothed before already has its keys a frame inside each end, and is left as it
	// is: smoothing again only reaches what is new.
	struct Stop {
		double from = 0.0;
		double to = 0.0;
		Variant value;
	};
	LocalVector<Stop> stops;
	const int count = p_animation->track_get_key_count(p_track);
	int first = 0;
	for (int key = 1; key <= count; key++) {
		if (key < count && is_close(p_animation->track_get_key_value(p_track, key), p_animation->track_get_key_value(p_track, first))) {
			continue;
		}
		const int last = key - 1;
		const double from = p_animation->track_get_key_time(p_track, first);
		const double to = p_animation->track_get_key_time(p_track, last);
		if (last > first && to - from > p_frame * 2.5) {
			const bool done = p_animation->track_find_key(p_track, from + p_frame, Animation::FIND_MODE_APPROX) >= 0 && p_animation->track_find_key(p_track, to - p_frame, Animation::FIND_MODE_APPROX) >= 0;
			if (!done) {
				stops.push_back({ from, to, p_animation->track_get_key_value(p_track, first) });
			}
		}
		first = key;
	}
	for (const Stop &s : stops) {
		if (p_animation->track_find_key(p_track, s.from + p_frame, Animation::FIND_MODE_APPROX) < 0) {
			p_animation->track_insert_key(p_track, s.from + p_frame, s.value);
		}
		if (p_animation->track_find_key(p_track, s.to - p_frame, Animation::FIND_MODE_APPROX) < 0) {
			p_animation->track_insert_key(p_track, s.to - p_frame, s.value);
		}
	}
	if (r_changed) {
		*r_changed = changed || !stops.is_empty();
	}
	return stops.size();
}

void MotionFalloff::stop(const Ref<Animation> &p_animation, int p_track, const MotionTimeSelection &p_selection, double p_frame, const Variant &p_target) {
	ERR_FAIL_COND(p_animation.is_null() || p_track < 0 || p_track >= p_animation->get_track_count() || !p_selection.active);
	if (p_animation->track_get_key_count(p_track) == 0 || p_target.get_type() == Variant::NIL) {
		return;
	}
	// The eases: the motion blends into the held value and back out of it, smoothly, so it comes
	// to rest and sets off again without a jolt.
	MotionTimeSelection eased = p_selection;
	eased.shape = MotionTimeSelection::SHAPE_SMOOTH;
	blend_to(p_animation, p_track, eased, p_frame, p_target);
	const double hold_in = clamp_time(p_animation, p_selection.times[MotionTimeSelection::HOLD_IN]);
	const double hold_out = clamp_time(p_animation, p_selection.times[MotionTimeSelection::HOLD_OUT]);
	for (int key = p_animation->track_get_key_count(p_track) - 1; key >= 0; key--) {
		const double time = p_animation->track_get_key_time(p_track, key);
		if (time > hold_in + TIME_EPSILON && time < hold_out - TIME_EPSILON) {
			p_animation->track_remove_key(p_track, key);
		}
	}
	set_key(p_animation, p_track, hold_in, p_target);
	set_key(p_animation, p_track, hold_out, p_target);
	if (hold_out - hold_in > p_frame * 2.5) {
		// A frame inside each end too: a cubic track then stays still all through the stop.
		set_key(p_animation, p_track, hold_in + p_frame, p_target);
		set_key(p_animation, p_track, hold_out - p_frame, p_target);
	}
}

int MotionFalloff::thin(const Ref<Animation> &p_animation, int p_track, const MotionTimeSelection &p_selection) {
	ERR_FAIL_COND_V(p_animation.is_null() || p_track < 0 || p_track >= p_animation->get_track_count(), 0);
	LocalVector<double> times;
	for (int key = 0; key < p_animation->track_get_key_count(p_track); key++) {
		const double time = p_animation->track_get_key_time(p_track, key);
		if (!p_selection.active || p_selection.contains(time)) {
			times.push_back(time);
		}
	}
	return thin_times(p_animation, p_track, times);
}

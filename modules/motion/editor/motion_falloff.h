/**************************************************************************/
/*  motion_falloff.h                                                      */
/**************************************************************************/
/*  Asosdot: the Motion tab's time selection and its falloff edits.       */
/**************************************************************************/

#pragma once

#include "core/templates/local_vector.h"
#include "scene/resources/animation.h"

// A time selection: a hold, where an edit counts fully, with a ramp on each side where it fades
// out. Four times: the ramp in starts, the hold starts, the hold ends, the ramp out ends.
struct MotionTimeSelection {
	enum Shape {
		SHAPE_LINEAR,
		SHAPE_SMOOTH,
		SHAPE_EASE_IN,
		SHAPE_EASE_OUT,
		SHAPE_MAX,
	};

	enum Handle {
		RAMP_IN,
		HOLD_IN,
		HOLD_OUT,
		RAMP_OUT,
	};

	bool active = false;
	double times[4] = { 0.0, 0.0, 0.0, 0.0 };
	Shape shape = SHAPE_SMOOTH;

	// How much of an edit counts at a time: 1 in the hold, 0 outside, shaped in the ramps.
	// Without a selection, everything counts.
	float weight(double p_time) const;
	bool contains(double p_time) const;
	// Moves a handle, keeping the four in order. A hold handle takes its ramp along.
	void move_handle(int p_handle, double p_time);
	void set(double p_ramp_in, double p_hold_in, double p_hold_out, double p_ramp_out);
	static float shape_curve(Shape p_shape, float p_x);
};

// Edits of a track over a time selection. The keys outside the selection never change: keys are
// added at its four times first (and at each frame of the ramps, so the fade has its shape),
// then the ones that turned out not to be needed are thinned away.
namespace MotionFalloff {

// The track's value at a time, or an empty Variant for a track without keys.
Variant track_value(const Ref<Animation> &p_animation, int p_track, double p_time);
// A key at a time, set to a value (replacing one there).
void set_key(const Ref<Animation> &p_animation, int p_track, double p_time, const Variant &p_value);

// The value at the playhead goes from p_from to p_to; every key in the selection changes by as
// much, times the weight at its time. Positions and numbers add, rotations turn, scales multiply.
// A track without keys gets p_from at the selection's ends first, so it stays as it was outside.
void apply_change(const Ref<Animation> &p_animation, int p_track, const MotionTimeSelection &p_selection, double p_playhead, double p_frame, const Variant &p_from, const Variant &p_to);
// Every key in the selection goes toward p_target by the weight at its time (Hold, Rest).
void blend_to(const Ref<Animation> &p_animation, int p_track, const MotionTimeSelection &p_selection, double p_frame, const Variant &p_target);
// Softens the motion in the selection (the whole track without one), as SFM's Smooth does: the
// curve, sampled each frame, is blurred over about a fifth of a second either way, and each frame
// goes toward the blurred curve by the weight at its time. Corners round off and jitter goes; the
// motion outside the selection stays. Each time smooths more. Returns whether the track changed.
bool smooth(const Ref<Animation> &p_animation, int p_track, const MotionTimeSelection &p_selection, double p_frame);
// Whether a track carries motion that can be smoothed and stopped: transforms, blend shapes and
// continuous values that blend.
bool is_motion_track(const Ref<Animation> &p_animation, int p_track);
// Smooth motion between the keys, the keys staying as they are: the track goes cubic (a curve
// through its keys instead of straight lines), and where two keys in a row hold the same value
// (a stop), keys a frame inside each end keep it still, so the curve doesn't drift or wobble
// there. The keys are never moved. A track smoothed before keeps what it has: only a new stop, or
// the track itself if it isn't a curve yet, changes (r_changed says whether anything did).
// Returns the new stops kept still, or -1 if the track can't be smoothed.
int auto_smooth(const Ref<Animation> &p_animation, int p_track, double p_frame, bool *r_changed = nullptr);
// Stops the motion across the selection's hold, at p_target, easing into the stop through the ramp
// before it and out of it through the ramp after (smoothly, whatever the selection's shape): the
// keys inside the hold go, the hold's ends and a frame inside them hold p_target.
void stop(const Ref<Animation> &p_animation, int p_track, const MotionTimeSelection &p_selection, double p_frame, const Variant &p_target);
// Removes the keys in the selection that the keys around them give anyway. Returns how many.
int thin(const Ref<Animation> &p_animation, int p_track, const MotionTimeSelection &p_selection);

} // namespace MotionFalloff

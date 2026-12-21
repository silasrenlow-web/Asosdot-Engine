#!/usr/bin/env python3
"""Check the Motion tab's time selection and its falloff edits, headless.

A node is keyed from x=0 at 0 s to x=4 at 4 s. The falloff weights of the four shapes are checked
against fixed numbers. Then the node is raised at the playhead inside a selection (hold 2-3 s,
ramps 1-2 and 3-4): the raise counts fully in the hold, half in the middle of the ramps, not at
all outside, the fade's extra keys are thinned, and it is one undo step. A node keyed for the
first time inside a selection keeps where the level has it outside. Hold, Rest, Smooth and Thin
are checked on the values they leave: Smooth rounds a spike off (more each time) and, in a
selection, rounds only the corner inside it. Auto Smooth makes the tracks curves through the same
keys, keeps a stop still and makes new tracks curves too, and pressed again leaves what it smoothed
as it is, reaching only a new stop; Stop holds the pose across the hold,
eases in and out, leaves the outside alone and, without a selection, makes a half-second one."""

from __future__ import annotations

import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

LEVEL = """[gd_scene format=3]

[node name="Level" type="Node3D"]

[node name="Hero" type="Node3D" parent="."]

[node name="Prop" type="Node3D" parent="."]
transform = Transform3D(1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 5)
"""

PLUGIN = """@tool
extends EditorPlugin

var lines := []
var ws
var motion: MotionAnimation


func _enter_tree() -> void:
	_run.call_deferred()


func frames(p_count: int) -> void:
	for i in p_count:
		await get_tree().process_frame


func check(p_name: String, p_ok: bool, p_detail: Variant = "") -> void:
	lines.append(("PASS " if p_ok else "FAIL ") + p_name + "  " + str(p_detail))
	print(lines[-1])


func near(p_a: float, p_b: float) -> bool:
	return absf(p_a - p_b) < 0.01


func pos(p_element: String, p_time: float) -> Vector3:
	var animation := motion.get_animation()
	var track := animation.find_track(NodePath(p_element), Animation.TYPE_POSITION_3D)
	return animation.position_track_interpolate(track, p_time) if track >= 0 else Vector3(INF, INF, INF)


func pos_keys(p_element: String) -> int:
	var animation := motion.get_animation()
	var track := animation.find_track(NodePath(p_element), Animation.TYPE_POSITION_3D)
	return animation.track_get_key_count(track) if track >= 0 else -1


func at(p_time: float) -> void:
	ws.set_playhead(p_time)
	await frames(2)


func _run() -> void:
	for i in 600:
		if not EditorInterface.get_resource_filesystem().is_scanning():
			break
		await get_tree().process_frame
	EditorInterface.open_scene_from_path("res://level.tscn")
	for i in 300:
		if EditorInterface.get_edited_scene_root() != null:
			break
		await get_tree().process_frame
	var root := EditorInterface.get_edited_scene_root()
	var hero: Node3D = root.get_node("Hero")
	var prop: Node3D = root.get_node("Prop")
	EditorInterface.set_main_screen_editor("Motion")
	await frames(3)
	ws = EditorInterface.get_base_control().find_children("*", "MotionWorkspace", true, false)[0]
	ws.new_motion()
	await frames(2)
	motion = ws.get_motion()
	motion.length = 4.0
	ws.bind_nodes([hero, prop])
	await frames(3)

	# Plain keys: x goes from 0 to 4.
	await at(0.0)
	hero.position = Vector3(0, 0, 0)
	ws.key_element(&"Hero")
	await at(4.0)
	hero.position = Vector3(4, 0, 0)
	ws.key_element(&"Hero")
	await frames(2)
	check("plain keys without a time selection", pos_keys("Hero") == 2 and near(pos("Hero", 1.0).x, 1.0), pos_keys("Hero"))

	# The weights.
	ws.set_time_selection(1.0, 2.0, 3.0, 4.0)
	ws.set_time_selection_shape(0)
	check("linear falloff: none outside, half mid-ramp, all in the hold", near(ws.get_falloff_weight(0.5), 0.0) and near(ws.get_falloff_weight(1.5), 0.5) and near(ws.get_falloff_weight(2.5), 1.0) and near(ws.get_falloff_weight(3.5), 0.5) and near(ws.get_falloff_weight(4.2), 0.0), [ws.get_falloff_weight(1.5), ws.get_falloff_weight(3.5)])
	ws.set_time_selection_shape(1)
	var smooth: float = ws.get_falloff_weight(1.25)
	ws.set_time_selection_shape(2)
	var ease_in: float = ws.get_falloff_weight(1.5)
	ws.set_time_selection_shape(3)
	var ease_out: float = ws.get_falloff_weight(1.5)
	check("smooth, ease in and ease out shapes", near(smooth, 0.15625) and near(ease_in, 0.25) and near(ease_out, 0.75), [smooth, ease_in, ease_out])
	ws.set_time_selection_shape(0)

	# A motion edit: raise the node at 2.5 s.
	var history := EditorInterface.get_editor_undo_redo().get_history_undo_redo(EditorUndoRedoManager.GLOBAL_HISTORY)
	var version_before := history.get_version()
	await at(2.5)
	hero.position = Vector3(2.5, 1, 0)
	ws.key_element(&"Hero")
	await frames(2)
	check("the raise counts fully in the hold", near(pos("Hero", 2.0).y, 1.0) and near(pos("Hero", 2.5).y, 1.0) and near(pos("Hero", 3.0).y, 1.0) and near(pos("Hero", 2.5).x, 2.5), [pos("Hero", 2.0), pos("Hero", 2.5)])
	check("the raise fades through the ramps", near(pos("Hero", 1.5).y, 0.5) and near(pos("Hero", 3.5).y, 0.5) and near(pos("Hero", 1.5).x, 1.5), [pos("Hero", 1.5), pos("Hero", 3.5)])
	check("outside the selection nothing changed", near(pos("Hero", 0.5).y, 0.0) and near(pos("Hero", 0.5).x, 0.5) and near(pos("Hero", 1.0).y, 0.0) and near(pos("Hero", 4.0).x, 4.0), [pos("Hero", 0.5), pos("Hero", 4.0)])
	check("the fade's extra keys are thinned on a straight ramp", pos_keys("Hero") <= 7, pos_keys("Hero"))
	check("a motion edit is one undo step", history.get_version() == version_before + 1, history.get_version() - version_before)
	history.undo()
	await frames(2)
	var undone := near(pos("Hero", 2.5).y, 0.0) and pos_keys("Hero") == 2
	history.redo()
	await frames(2)
	check("undo takes the motion edit back, redo puts it back", undone and near(pos("Hero", 2.5).y, 1.0), undone)

	# A node keyed the first time inside a selection keeps where the level has it outside.
	await at(2.5)
	prop.position = Vector3(0, 2, 5)
	ws.key_element(&"Prop")
	await frames(2)
	check("a first key inside a selection stays local", pos("Prop", 0.5).is_equal_approx(Vector3(0, 0, 5)) and pos("Prop", 2.5).is_equal_approx(Vector3(0, 2, 5)) and near(pos("Prop", 1.5).y, 1.0), [pos("Prop", 0.5), pos("Prop", 1.5), pos("Prop", 2.5)])

	# The operations work on the tracks the timeline shows: the Hero's.
	EditorInterface.get_selection().clear()
	EditorInterface.get_selection().add_node(hero)
	await frames(2)
	ws.set_time_selection(1.0, 1.5, 2.5, 3.0)
	await at(2.0)
	var held: Vector3 = pos("Hero", 2.0)
	ws.time_selection_operation(0)
	await frames(2)
	check("Hold keeps the playhead's pose across the hold", pos("Hero", 2.4).is_equal_approx(held) and pos("Hero", 1.6).is_equal_approx(held), [held, pos("Hero", 2.4)])
	check("Hold fades through the ramps and leaves the outside", absf(pos("Hero", 2.75).x - 2.375) < 0.02 and near(pos("Hero", 0.5).x, 0.5), [pos("Hero", 2.75), pos("Hero", 0.5)])
	check("Hold leaves other elements alone", near(pos("Prop", 2.5).y, 2.0))

	ws.set_time_selection(1.0, 1.0, 3.0, 3.0)
	ws.time_selection_operation(1)
	await frames(2)
	check("Rest takes a node back where the level has it", pos("Hero", 2.0).is_equal_approx(Vector3.ZERO) and near(pos("Hero", 0.5).x, 0.5), [pos("Hero", 2.0), pos("Hero", 0.5)])

	# Smooth and Thin on keys made here.
	var animation := motion.get_animation()
	var track := animation.find_track(NodePath("Hero"), Animation.TYPE_POSITION_3D)
	while animation.track_get_key_count(track) > 0:
		animation.track_remove_key(track, 0)
	for i in 5:
		animation.position_track_insert_key(track, float(i), Vector3(1 if i == 2 else 0, 0, 0))
	ws.clear_time_selection()
	ws.time_selection_operation(2)
	animation = motion.get_animation()
	track = animation.find_track(NodePath("Hero"), Animation.TYPE_POSITION_3D)
	var peak := animation.position_track_interpolate(track, 2.0).x
	check("Smooth rounds a spike off, the ends stay", peak > 0.6 and peak < 0.95 and animation.position_track_interpolate(track, 1.0).x > 0.005 and near(animation.position_track_interpolate(track, 0.0).x, 0.0) and near(animation.position_track_interpolate(track, 4.0).x, 0.0), [peak, animation.position_track_interpolate(track, 1.0).x])
	ws.time_selection_operation(2)
	animation = motion.get_animation()
	track = animation.find_track(NodePath("Hero"), Animation.TYPE_POSITION_3D)
	check("Smooth again smooths more", animation.position_track_interpolate(track, 2.0).x < peak - 0.02, animation.position_track_interpolate(track, 2.0).x)
	while animation.track_get_key_count(track) > 0:
		animation.track_remove_key(track, 0)
	for i in 5:
		animation.position_track_insert_key(track, float(i), Vector3(1 if i == 2 else 0, 0, 0))
	# Only the corner at 3 s, fading in from 2 s and out by 4 s.
	ws.set_time_selection(2.0, 2.75, 3.25, 4.0)
	ws.time_selection_operation(2)
	animation = motion.get_animation()
	track = animation.find_track(NodePath("Hero"), Animation.TYPE_POSITION_3D)
	check("Smooth in a selection rounds the corner inside it", animation.position_track_interpolate(track, 3.0).x > 0.01, animation.position_track_interpolate(track, 3.0).x)
	check("and leaves the motion outside it", near(animation.position_track_interpolate(track, 2.0).x, 1.0) and near(animation.position_track_interpolate(track, 1.5).x, 0.5) and near(animation.position_track_interpolate(track, 1.0).x, 0.0), [animation.position_track_interpolate(track, 2.0).x, animation.position_track_interpolate(track, 1.5).x])
	ws.clear_time_selection()
	animation = motion.get_animation()
	track = animation.find_track(NodePath("Hero"), Animation.TYPE_POSITION_3D)
	while animation.track_get_key_count(track) > 0:
		animation.track_remove_key(track, 0)
	for i in 121:
		animation.position_track_insert_key(track, i / 30.0, Vector3(i / 30.0, 0, 0))
	ws.time_selection_operation(3)
	animation = motion.get_animation()
	track = animation.find_track(NodePath("Hero"), Animation.TYPE_POSITION_3D)
	check("Thin leaves a straight line's two ends, same values", animation.track_get_key_count(track) == 2 and near(animation.position_track_interpolate(track, 1.3).x, 1.3), animation.track_get_key_count(track))

	# Auto Smooth: curves between the keys, the keys where they were, stops still.
	ws.clear_time_selection()
	animation = motion.get_animation()
	track = animation.find_track(NodePath("Hero"), Animation.TYPE_POSITION_3D)
	while animation.track_get_key_count(track) > 0:
		animation.track_remove_key(track, 0)
	var smooth_keys := {0.0: 0.0, 1.0: 1.0, 2.5: 1.0, 3.5: 3.0, 4.0: 2.0}
	for t in smooth_keys:
		animation.position_track_insert_key(track, t, Vector3(smooth_keys[t], 0, 0))
	var version_before_smooth := history.get_version()
	ws.auto_smooth()
	animation = motion.get_animation()
	track = animation.find_track(NodePath("Hero"), Animation.TYPE_POSITION_3D)
	check("Auto Smooth makes the track a curve, one undo step", animation.track_get_interpolation_type(track) == Animation.INTERPOLATION_CUBIC and history.get_version() == version_before_smooth + 1, animation.track_get_interpolation_type(track))
	var exact := true
	for t in smooth_keys:
		exact = exact and near(animation.position_track_interpolate(track, t).x, smooth_keys[t])
	check("the keys stay where they were", exact)
	var wobble := 0.0
	for i in range(30, 76):
		wobble = maxf(wobble, absf(animation.position_track_interpolate(track, i / 30.0).x - 1.0))
	check("a stop stays still, no wobble", wobble < 0.005, wobble)
	# Smoothing again leaves what was smoothed as it is, and reaches only what is new.
	var keys_once := animation.track_get_key_count(track)
	var samples_once := []
	for i in 121:
		samples_once.append(animation.position_track_interpolate(track, i / 30.0).x)
	var version_once := history.get_version()
	ws.auto_smooth()
	animation = motion.get_animation()
	track = animation.find_track(NodePath("Hero"), Animation.TYPE_POSITION_3D)
	var same := animation.track_get_key_count(track) == keys_once
	for i in 121:
		same = same and is_equal_approx(animation.position_track_interpolate(track, i / 30.0).x, samples_once[i])
	check("Auto Smooth again changes nothing already smoothed (no undo step either)", same and history.get_version() == version_once, [animation.track_get_key_count(track), keys_once])
	# A new stop keyed after: 3 at 3.0 s, before the 3 at 3.5 s.
	animation.position_track_insert_key(track, 3.0, Vector3(3, 0, 0))
	ws.auto_smooth()
	animation = motion.get_animation()
	track = animation.find_track(NodePath("Hero"), Animation.TYPE_POSITION_3D)
	var old_stop_kept := true
	for i in range(30, 76):
		old_stop_kept = old_stop_kept and is_equal_approx(animation.position_track_interpolate(track, i / 30.0).x, samples_once[i])
	var new_still := 0.0
	for i in range(90, 106):
		new_still = maxf(new_still, absf(animation.position_track_interpolate(track, i / 30.0).x - 3.0))
	check("then only the new stop gets its keys, the old one is untouched", animation.track_get_key_count(track) == keys_once + 3 and old_stop_kept and new_still < 0.005, [animation.track_get_key_count(track), keys_once, new_still])
	await at(1.0)
	ws.key_element(&"Prop")
	animation = motion.get_animation()
	var prop_track := animation.find_track(NodePath("Prop"), Animation.TYPE_POSITION_3D)
	check("a new track after Auto Smooth moves smoothly too", prop_track >= 0 and animation.track_get_interpolation_type(prop_track) == Animation.INTERPOLATION_CUBIC, prop_track)

	# Stop: still across the hold, easing in and out through the ramps.
	while animation.track_get_key_count(track) > 0:
		animation.track_remove_key(track, 0)
	animation.position_track_insert_key(track, 0.0, Vector3.ZERO)
	animation.position_track_insert_key(track, 4.0, Vector3(4, 0, 0))
	# A straight line, to see what is left of it (Auto Smooth made it a curve).
	animation.track_set_interpolation_type(track, Animation.INTERPOLATION_LINEAR)
	ws.set_time_selection(1.0, 1.5, 2.5, 3.0)
	await at(2.0)
	var version_before_stop := history.get_version()
	ws.stop_motion()
	animation = motion.get_animation()
	track = animation.find_track(NodePath("Hero"), Animation.TYPE_POSITION_3D)
	var stopped := true
	for t in [1.5, 1.8, 2.0, 2.3, 2.5]:
		stopped = stopped and absf(animation.position_track_interpolate(track, t).x - 2.0) < 0.005
	check("Stop holds the pose at the playhead across the hold, one undo step", stopped and history.get_version() == version_before_stop + 1, [animation.position_track_interpolate(track, 1.8), animation.position_track_interpolate(track, 2.3)])
	check("the motion outside the stop is as it was", near(animation.position_track_interpolate(track, 0.5).x, 0.5) and near(animation.position_track_interpolate(track, 1.0).x, 1.0) and near(animation.position_track_interpolate(track, 3.0).x, 3.0) and near(animation.position_track_interpolate(track, 3.5).x, 3.5), [animation.position_track_interpolate(track, 1.0), animation.position_track_interpolate(track, 3.0)])
	var into := absf(animation.position_track_interpolate(track, 1.5 - 1.0 / 30.0).x - 2.0)
	var out_of := absf(animation.position_track_interpolate(track, 2.5 + 1.0 / 30.0).x - 2.0)
	check("it eases into the stop and out of it (slow by the hold's ends)", into < 0.02 and out_of < 0.02, [into, out_of])
	ws.clear_time_selection()
	await at(0.5)
	ws.stop_motion()
	animation = motion.get_animation()
	track = animation.find_track(NodePath("Hero"), Animation.TYPE_POSITION_3D)
	var made: PackedFloat64Array = ws.get_time_selection_times()
	var still := absf(animation.position_track_interpolate(track, 0.5).x - animation.position_track_interpolate(track, 1.0).x) < 0.005
	check("Stop without a time selection: a half-second stop from the playhead", made.size() == 4 and is_equal_approx(made[1], 0.5) and is_equal_approx(made[2], 1.0) and still, made)
	ws.clear_time_selection()

	EditorInterface.set_main_screen_editor("3D")
	await frames(3)
	_finish()


func _finish() -> void:
	var f := FileAccess.open("res://falloff_results.txt", FileAccess.WRITE)
	f.store_string("\\n".join(lines))
	f.close()
	get_tree().quit()
"""


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--temp-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="asosdot-motion-falloff-", dir=args.temp_dir) as directory:
        work = Path(directory)
        runtime = work / "runtime"
        runtime.mkdir()
        isolated = runtime / args.engine.name
        shutil.copy2(args.engine.resolve(), isolated)
        if args.engine.name.endswith(".console.exe"):
            main_exe = args.engine.resolve().with_name(args.engine.name.replace(".console.exe", ".exe"))
            shutil.copy2(main_exe, runtime / main_exe.name)
        (runtime / "_sc_").touch()
        project = work / "project"
        project.mkdir()
        (project / "level.tscn").write_text(LEVEL, encoding="utf-8")
        plugin = project / "addons" / "motion_test"
        plugin.mkdir(parents=True)
        (plugin / "plugin.cfg").write_text(
            '[plugin]\nname="motion test"\ndescription=""\nauthor=""\nversion="1"\nscript="plugin.gd"\n',
            encoding="utf-8",
        )
        (plugin / "plugin.gd").write_text(PLUGIN, encoding="utf-8")
        (project / "project.godot").write_text(
            f'config_version=5\n[application]\nconfig/name="Motion falloff {work.name}"\n'
            '[editor_plugins]\nenabled=PackedStringArray("res://addons/motion_test/plugin.cfg")\n',
            encoding="utf-8",
        )
        log_path = work / "editor.log"
        with log_path.open("w", encoding="utf-8", errors="replace") as log:
            process = subprocess.Popen(
                [str(isolated), "--headless", "--editor", "--path", str(project)],
                cwd=work,
                stdout=log,
                stderr=subprocess.STDOUT,
            )
            try:
                process.wait(timeout=240)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        output = log_path.read_text(encoding="utf-8", errors="replace")
        results_file = project / "falloff_results.txt"
        results = results_file.read_text(encoding="utf-8").splitlines() if results_file.exists() else []
        print("\n".join(results), flush=True)
        errors = [line for line in output.splitlines() if "ERROR" in line or "SCRIPT ERROR" in line]
        if errors:
            print("Engine errors:\n" + "\n".join(errors[:40]), flush=True)
        if not results:
            print("No results. The editor's last output:\n" + "\n".join(output.splitlines()[-60:]), flush=True)
        if not results or any(line.startswith("FAIL") for line in results):
            raise RuntimeError("Motion falloff checks failed.")
        print("MOTION_FALLOFF_TEST_OK", flush=True)


if __name__ == "__main__":
    main()

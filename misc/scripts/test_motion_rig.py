#!/usr/bin/env python3
"""Check the Motion tab's rig controls, motion paths and onion skin, headless.

A small rigged arm is made over a level: a skeleton with a hand IK control bone, a TwoBoneIK3D
driving the upper arm and forearm toward a ModifierBoneTarget3D that follows the control, a
finger posed by hand and a mechanism bone. The engine side is checked first (what the modifiers say
about the rig, the solved pose read without changing anything), then the tab: the actor's controls
are the IK control and the hand-posed bones (not the driven or mechanism ones), keying the control
at two times gives a motion path with a point each frame that goes from one key to the other, the
timeline shows only the selected control's tracks, the onion skin has its ghosts, and switching the
arm to FK keys the solver's influence and the arm's own rotations."""

from __future__ import annotations

import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

LEVEL = """[gd_scene format=3]

[node name="Level" type="Node3D"]

[node name="Hero" type="Node3D" parent="."]
"""

PLUGIN = """@tool
extends EditorPlugin

var lines := []


func _enter_tree() -> void:
	_run.call_deferred()


func frames(p_count: int) -> void:
	for i in p_count:
		await get_tree().process_frame


func check(p_name: String, p_ok: bool, p_detail: Variant = "") -> void:
	lines.append(("PASS " if p_ok else "FAIL ") + p_name + "  " + str(p_detail))
	print(lines[-1])


func add_bone(p_skeleton: Skeleton3D, p_name: String, p_parent: int, p_position: Vector3) -> int:
	var bone := p_skeleton.add_bone(p_name)
	p_skeleton.set_bone_parent(bone, p_parent)
	p_skeleton.set_bone_rest(bone, Transform3D(Basis(), p_position))
	p_skeleton.set_bone_pose(bone, Transform3D(Basis(), p_position))
	return bone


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

	# The rig.
	var skeleton := Skeleton3D.new()
	skeleton.name = "Skeleton3D"
	hero.add_child(skeleton)
	skeleton.owner = root
	var hips := add_bone(skeleton, "hips", -1, Vector3(0, 1, 0))
	var spine := add_bone(skeleton, "spine", hips, Vector3(0, 0.3, 0))
	var upper := add_bone(skeleton, "upper_arm.L", spine, Vector3(0.2, 0.2, 0))
	var fore := add_bone(skeleton, "forearm.L", upper, Vector3(0.3, 0, 0))
	var hand := add_bone(skeleton, "hand.L", fore, Vector3(0.3, 0, 0))
	var finger := add_bone(skeleton, "finger.L", hand, Vector3(0.1, 0, 0))
	var hand_ik := add_bone(skeleton, "hand_ik.L", hips, Vector3(0.8, 0.5, 0))
	add_bone(skeleton, "elbow_pole.L", hips, Vector3(0.5, 0.5, -0.5))
	add_bone(skeleton, "MCH-helper", spine, Vector3(0, 0.1, 0))
	var target := ModifierBoneTarget3D.new()
	target.name = "HandTarget"
	skeleton.add_child(target)
	target.owner = root
	target.set_bone_name("hand_ik.L")
	var pole := ModifierBoneTarget3D.new()
	pole.name = "ElbowPole"
	skeleton.add_child(pole)
	pole.owner = root
	pole.set_bone_name("elbow_pole.L")
	var ik := TwoBoneIK3D.new()
	ik.name = "ArmIK"
	skeleton.add_child(ik)
	ik.owner = root
	ik.set_setting_count(1)
	ik.set_root_bone_name(0, "upper_arm.L")
	ik.set_middle_bone_name(0, "forearm.L")
	ik.set_end_bone_name(0, "hand.L")
	ik.set_target_node(0, ik.get_path_to(target))
	# TwoBoneIK3D solves only with a pole.
	ik.set_pole_node(0, ik.get_path_to(pole))
	await frames(3)

	# The engine side.
	var links: Array = ik.get_rig_links()
	check("TwoBoneIK3D says it drives the arm toward its target, bent by its pole", links.size() == 2 and int(links[0]["role"]) == SkeletonModifier3D.RIG_ROLE_TARGET and Array(links[0]["driven"]) == [upper, fore] and ik.get_node(links[0]["control_node"]) == target and int(links[1]["role"]) == SkeletonModifier3D.RIG_ROLE_POLE and ik.get_node(links[1]["control_node"]) == pole, links)
	var follow: Array = target.get_rig_links()
	check("ModifierBoneTarget3D says it follows its bone", follow.size() == 1 and int(follow[0]["role"]) == SkeletonModifier3D.RIG_ROLE_FOLLOW and int(follow[0]["control_bone"]) == hand_ik, follow)
	var before_pose := skeleton.get_bone_pose(fore)
	skeleton.set_bone_pose_position(hand_ik, Vector3(0.4, 0.8, 0.2))
	var solved: Array = skeleton.get_modified_bone_global_poses()
	var reach: Vector3 = solved[hand].origin if solved.size() > hand else Vector3()
	check("the solved pose is read at once: the hand reaches for the moved control", solved.size() == skeleton.get_bone_count() and reach.distance_to(Vector3(0.4, 1.8, 0.2)) < 0.05, reach)
	check("reading the solved pose changes no bone", skeleton.get_bone_pose(fore).is_equal_approx(before_pose), skeleton.get_bone_pose(fore))
	skeleton.set_bone_pose_position(hand_ik, Vector3(0.8, 0.5, 0))
	await frames(3)
	check("the skeleton keeps updating after a solved-pose read", target.global_position.is_equal_approx(skeleton.global_transform * Vector3(0.8, 1.5, 0)), target.global_position)

	# The tab.
	EditorInterface.set_main_screen_editor("Motion")
	await frames(3)
	var ws = EditorInterface.get_base_control().find_children("*", "MotionWorkspace", true, false)[0]
	ws.new_motion()
	await frames(2)
	ws.bind_nodes([hero])
	await frames(3)
	var motion: MotionAnimation = ws.get_motion()
	# Short enough for a path point each frame (a long cutscene gets at most 150).
	motion.length = 4.0
	check("a node with a skeleton binds as an actor", motion.get_item_count(MotionAnimation.LIST_ELEMENTS) == 1 and int(motion.get_item_field(MotionAnimation.LIST_ELEMENTS, 0, &"kind")) == MotionAnimation.KIND_ACTOR)
	var controls = ws.get_controls()
	controls.set_actor(&"Hero")
	await frames(3)
	var names: PackedStringArray = controls.get_control_names()
	check("the controls are the IK control, its pole and the bones posed by hand", names.has("hand_ik.L:IK:Arms") and names.has("elbow_pole.L:pole:Arms") and names.has("finger.L:FK:Hands") and names.has("spine:FK:Body"), names)
	check("driven and mechanism bones are not controls", not str(names).contains("upper_arm") and not str(names).contains("forearm") and not str(names).contains("MCH"), names)

	# Key the control at two times.
	ws.set_playhead(0.0)
	await frames(2)
	ws.key_bones(skeleton, PackedInt32Array([hand_ik]))
	ws.set_playhead(1.0)
	await frames(2)
	skeleton.set_bone_pose_position(hand_ik, Vector3(0.3, 0.9, 0.3))
	ws.key_bones(skeleton, PackedInt32Array([hand_ik]))
	await frames(2)
	var animation := motion.get_animation()
	var track := animation.find_track(NodePath("Hero/Skeleton3D:hand_ik.L"), Animation.TYPE_POSITION_3D)
	check("the control is keyed at both times", track >= 0 and animation.track_get_key_count(track) == 2, animation.track_get_key_count(track) if track >= 0 else -1)

	controls.select_control("hand_ik.L")
	await frames(4)
	var points: PackedVector3Array = controls.get_path_points(0)
	var frames_count := int(round(motion.length * motion.fps)) + 1
	check("the motion path has a point each frame", points.size() == frames_count, [points.size(), frames_count])
	var global := skeleton.global_transform
	var start_ok := points.size() > 0 and points[0].distance_to(global * Vector3(0.8, 1.5, 0)) < 0.01
	var key_index := int(round(motion.fps))
	var end_ok := points.size() > key_index and points[key_index].distance_to(global * Vector3(0.3, 1.9, 0.3)) < 0.01
	check("the path goes from one key to the other", start_ok and end_ok, [points[0] if points.size() > 0 else null, points[key_index] if points.size() > key_index else null])
	check("the path's key dots are at the keys", controls.get_path_key_times(0) == PackedFloat64Array([0.0, 1.0]), controls.get_path_key_times(0))
	check("the playhead is put back after sampling", is_equal_approx(ws.get_playhead(), 1.0) and skeleton.get_bone_pose_position(hand_ik).is_equal_approx(Vector3(0.3, 0.9, 0.3)), skeleton.get_bone_pose_position(hand_ik))

	# Key the finger too: the timeline shows only the selected control's tracks.
	skeleton.set_bone_pose_rotation(finger, Quaternion(Vector3.FORWARD, 0.5))
	ws.key_bones(skeleton, PackedInt32Array([finger]))
	await frames(2)
	var finger_track := animation.find_track(NodePath("Hero/Skeleton3D:finger.L"), Animation.TYPE_ROTATION_3D)
	check("the timeline shows the selected control's tracks only", finger_track >= 0 and ws.is_track_shown(track) and not ws.is_track_shown(finger_track), [ws.is_track_shown(track), ws.is_track_shown(finger_track) if finger_track >= 0 else null])

	controls.set_show_onion(true)
	ws.set_playhead(0.5)
	await frames(6)
	check("the onion skin has ghosts before and after the playhead", controls.get_ghost_count() == 6, controls.get_ghost_count())

	# Switch the arm to FK at the playhead.
	var undo_before := EditorInterface.get_editor_undo_redo().get_history_undo_redo(EditorUndoRedoManager.GLOBAL_HISTORY).get_version()
	controls.set_control_ik("hand_ik.L", false)
	await frames(2)
	var influence := animation.find_track(NodePath("Hero/Skeleton3D/ArmIK:influence"), Animation.TYPE_VALUE)
	var upper_track := animation.find_track(NodePath("Hero/Skeleton3D:upper_arm.L"), Animation.TYPE_ROTATION_3D)
	check("switching to FK keys the solver's influence", influence >= 0 and is_equal_approx(animation.value_track_interpolate(influence, 0.0), 1.0) and is_equal_approx(animation.value_track_interpolate(influence, 0.5), 0.0), animation.track_get_key_count(influence) if influence >= 0 else -1)
	check("switching to FK keys the arm where the solver had it", upper_track >= 0 and animation.track_get_key_count(upper_track) == 1, upper_track)
	check("the switch is one undo step", EditorInterface.get_editor_undo_redo().get_history_undo_redo(EditorUndoRedoManager.GLOBAL_HISTORY).get_version() == undo_before + 1)

	EditorInterface.set_main_screen_editor("3D")
	await frames(3)
	_finish()


func _finish() -> void:
	var f := FileAccess.open("res://rig_results.txt", FileAccess.WRITE)
	f.store_string("\\n".join(lines))
	f.close()
	get_tree().quit()
"""


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--temp-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="asosdot-motion-rig-", dir=args.temp_dir) as directory:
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
            f'config_version=5\n[application]\nconfig/name="Motion rig {work.name}"\n'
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
        results_file = project / "rig_results.txt"
        results = results_file.read_text(encoding="utf-8").splitlines() if results_file.exists() else []
        print("\n".join(results), flush=True)
        errors = [line for line in output.splitlines() if "ERROR" in line or "SCRIPT ERROR" in line]
        if errors:
            print("Engine errors:\n" + "\n".join(errors[:40]), flush=True)
        if not results:
            print("No results. The editor's last output:\n" + "\n".join(output.splitlines()[-60:]), flush=True)
        if not results or any(line.startswith("FAIL") for line in results):
            raise RuntimeError("Motion rig checks failed.")
        print("MOTION_RIG_TEST_OK", flush=True)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Check the Motion tab's pilot, shot monitor, bake and the binary export of a .maa, headless.

A level has a node, a camera, a lamp and a speaker. A cutscene keys the node, cuts to the level's
camera at 0 s (again with a blend at 2 s) and to a camera of its own at 3 s, switches the lamp off, plays a sound on the
speaker and shows a subtitle.

- Pilot: turning it on takes the view to the shot's camera. Navigating the view moves the
  camera, Key keys the camera, a seek takes the view to where the camera is keyed, turning it off
  gives the view back, and Shot View turns it off.
- Monitor: shown while working, hidden while piloting or in Shot View.
- Bake: a new AnimationPlayer with the tracks on the level's paths, the camera's current, the
  lamp's visible and process_mode, an audio track on the speaker, the left-out parts listed, one
  undo step; baking into an AnimationPlayer under the node rebases the paths and a second bake
  replaces the first.
- Export: a .maa survives a save as a binary resource, and an exported pack has it as binary
  behind a remap that a game loads."""

from __future__ import annotations

import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

LEVEL = """[gd_scene format=3]

[node name="Level" type="Node3D"]

[node name="Hero" type="Node3D" parent="."]

[node name="Anim" type="AnimationPlayer" parent="Hero"]

[node name="Cam" type="Camera3D" parent="."]
transform = Transform3D(1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 5)

[node name="Lamp" type="Node3D" parent="."]

[node name="Speaker" type="AudioStreamPlayer3D" parent="."]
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


func same(p_a: Transform3D, p_b: Transform3D) -> bool:
	return p_a.origin.distance_to(p_b.origin) < 0.01 and p_a.basis.get_rotation_quaternion().angle_to(p_b.basis.get_rotation_quaternion()) < 0.01


func toolbar_button(p_text: String) -> Button:
	for button in ws.get_toolbar().find_children("*", "Button", true, false):
		if button.text == p_text:
			return button
	return null


func view_camera() -> Camera3D:
	return EditorInterface.get_editor_viewport_3d(0).get_camera_3d()


func track_of(p_animation: Animation, p_path: String) -> int:
	for t in p_animation.get_track_count():
		if str(p_animation.track_get_path(t)) == p_path:
			return t
	return -1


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
	var cam: Camera3D = root.get_node("Cam")
	var cam_start := cam.global_transform
	EditorInterface.set_main_screen_editor("Motion")
	await frames(3)
	ws = EditorInterface.get_base_control().find_children("*", "MotionWorkspace", true, false)[0]

	# The cutscene, made in code.
	motion = MotionAnimation.new()
	motion.length = 4.0
	motion.add_element(&"Hero", MotionAnimation.KIND_NODE, NodePath("Hero"))
	motion.add_element(&"Cam", MotionAnimation.KIND_CAMERA, NodePath("Cam"))
	motion.add_element(&"Lamp", MotionAnimation.KIND_NODE, NodePath("Lamp"))
	motion.add_element(&"Speaker", MotionAnimation.KIND_NODE, NodePath("Speaker"))
	motion.add_item(MotionAnimation.LIST_ELEMENTS, {"name": &"Crane", "kind": MotionAnimation.KIND_CAMERA, "source": MotionAnimation.SOURCE_OWNED, "transform": Transform3D(Basis(), Vector3(3, 2, 3))})
	var animation := motion.get_animation()
	var hero_track := animation.add_track(Animation.TYPE_POSITION_3D)
	animation.track_set_path(hero_track, NodePath("Hero"))
	animation.position_track_insert_key(hero_track, 0.0, Vector3.ZERO)
	animation.position_track_insert_key(hero_track, 4.0, Vector3(4, 0, 0))
	motion.add_shot(0.0, &"Cam")
	motion.add_shot(2.0, &"Cam", 0.4)
	motion.add_shot(3.0, &"Crane")
	motion.set_switch_key(&"Lamp", 1.0, false)
	var stream := AudioStreamWAV.new()
	stream.data = PackedByteArray([0, 0, 0, 0])
	motion.add_sound(0.5, stream, &"Speaker")
	motion.add_subtitle(1.0, 2.0, "Hello.")
	ws.edit_motion(motion)
	await frames(6)
	ws.set_playhead(0.0)
	await frames(3)

	# The monitor.
	check("the monitor shows while working", ws.is_monitor_shown())

	# Pilot.
	var saved_view := view_camera().global_transform
	ws.set_pilot(true)
	await frames(3)
	check("the pilot takes the view to the shot's camera", ws.is_pilot() and same(view_camera().global_transform, cam_start), [view_camera().global_transform.origin, cam_start.origin])
	check("the monitor hides while piloting", not ws.is_monitor_shown())
	var first := Transform3D(Basis.from_euler(Vector3(-0.2, 0.5, 0)), Vector3(2, 1.5, 4))
	view_camera().global_transform = first
	await frames(3)
	check("navigating the view moves the camera", same(cam.global_transform, first), cam.global_transform.origin)
	toolbar_button("Key").pressed.emit()
	await frames(3)
	var cam_track := track_of(motion.get_animation(), "Cam")
	check("Key keys the piloted camera", cam_track >= 0 and motion.get_animation().track_get_key_count(cam_track) == 1, cam_track)
	ws.set_playhead(2.0)
	await frames(3)
	var second := Transform3D(Basis.from_euler(Vector3(0.1, -0.4, 0)), Vector3(-2, 2, 6))
	view_camera().global_transform = second
	await frames(3)
	toolbar_button("Key").pressed.emit()
	await frames(3)
	cam_track = track_of(motion.get_animation(), "Cam")
	ws.set_playhead(0.0)
	await frames(4)
	check("a seek takes the camera to its key and the view with it", same(cam.global_transform, first) and same(view_camera().global_transform, first), [cam.global_transform.origin, view_camera().global_transform.origin])
	ws.set_pilot(false)
	await frames(3)
	check("turning the pilot off gives the view back", not ws.is_pilot() and same(view_camera().global_transform, saved_view), view_camera().global_transform.origin)
	check("the monitor comes back", ws.is_monitor_shown())
	ws.set_pilot(true)
	await frames(2)
	for button in ws.get_toolbar().find_children("*", "Button", true, false):
		if button.toggle_mode and button.tooltip_text.begins_with("Shot View"):
			button.button_pressed = true
	await frames(3)
	check("Shot View turns the pilot off and hides the monitor", not ws.is_pilot() and not ws.is_monitor_shown())
	for button in ws.get_toolbar().find_children("*", "Button", true, false):
		if button.toggle_mode and button.tooltip_text.begins_with("Shot View"):
			button.button_pressed = false
	ws.set_playhead(3.5)
	await frames(3)
	ws.set_pilot(true)
	await frames(3)
	var crane: Camera3D = ws.get_element_node(&"Crane")
	check("the pilot follows a cut to the cutscene's own camera", ws.is_pilot() and crane != null and same(view_camera().global_transform, crane.global_transform))
	ws.set_pilot(false)
	ws.set_monitor_visible(false)
	await frames(2)
	check("the Monitor button hides it", not ws.is_monitor_shown())
	ws.set_monitor_visible(true)
	ws.set_playhead(0.0)
	await frames(3)

	# Bake into a new AnimationPlayer.
	EditorInterface.get_selection().clear()
	var history := EditorInterface.get_editor_undo_redo().get_history_undo_redo(EditorInterface.get_editor_undo_redo().get_object_history_id(root))
	var version := history.get_version()
	var result: Dictionary = ws.bake_to_animation_player(null)
	await frames(2)
	var player: AnimationPlayer = root.get_node_or_null(result.get("player", NodePath("none")))
	check("Bake makes an AnimationPlayer in the level", player != null and player.owner == root and player.has_animation(result["animation"]), result)
	var baked: Animation = player.get_animation(result["animation"]) if player else Animation.new()
	var current := track_of(baked, "Cam:current")
	check("tracks get the level's paths", track_of(baked, "Hero") >= 0 and track_of(baked, "Cam") >= 0, range(baked.get_track_count()).map(func(t): return str(baked.track_get_path(t))))
	check("the shots cut through the camera's current", current >= 0 and baked.track_get_key_count(current) == 2 and baked.track_get_key_value(current, 0) == true)
	var visible := track_of(baked, "Lamp:visible")
	var process := track_of(baked, "Lamp:process_mode")
	check("on/off keys become visible and process_mode", visible >= 0 and process >= 0 and baked.track_get_key_value(visible, 0) == false and baked.track_get_key_value(process, 0) == Node.PROCESS_MODE_DISABLED)
	var audio := track_of(baked, "Speaker")
	check("a sound on a speaker becomes an audio track", audio >= 0 and baked.track_get_type(audio) == Animation.TYPE_AUDIO and is_equal_approx(baked.track_get_key_time(audio, 0), 0.5))
	var notes := " ".join(result.get("notes", PackedStringArray()))
	check("what was left out is listed", notes.contains("Crane") and notes.contains("Subtitles") and notes.contains("blend"), result.get("notes"))
	check("Bake is one undo step of the scene", history.get_version() == version + 1, history.get_version() - version)
	history.undo()
	await frames(2)
	check("undo takes the new AnimationPlayer away", root.get_node_or_null(result["player"]) == null)

	# Bake into an AnimationPlayer under the node: the paths are from there; again replaces.
	var anim: AnimationPlayer = root.get_node("Hero/Anim")
	result = ws.bake_to_animation_player(anim)
	result = ws.bake_to_animation_player(anim)
	baked = anim.get_animation(result["animation"])
	check("baking into a player under the node rebases the paths", track_of(baked, ".") >= 0 and track_of(baked, "../Cam:current") >= 0, range(baked.get_track_count()).map(func(t): return str(baked.track_get_path(t))))
	check("baking again replaces the animation", anim.get_animation_list().size() == 1, anim.get_animation_list())

	# The file: a save as binary keeps it whole.
	ResourceSaver.save(motion, "res://cut.maa")
	var loaded: MotionAnimation = load("res://cut.maa")
	ResourceSaver.save(loaded, "res://cut_binary.res")
	var binary = ResourceLoader.load("res://cut_binary.res", "", ResourceLoader.CACHE_MODE_IGNORE)
	check("a .maa survives a save as binary", binary is MotionAnimation and binary.get_item_count(MotionAnimation.LIST_ELEMENTS) == 5 and binary.get_item_count(MotionAnimation.LIST_SHOTS) == 3 and binary.get_animation().get_track_count() == motion.get_animation().get_track_count(), binary)

	EditorInterface.set_main_screen_editor("3D")
	await frames(3)
	_finish()


func _finish() -> void:
	var f := FileAccess.open("res://shots_results.txt", FileAccess.WRITE)
	f.store_string("\\n".join(lines))
	f.close()
	get_tree().quit()
"""

PACK_CHECK = """extends SceneTree


func _init() -> void:
	var motion = load("res://cut.maa")
	var ok: bool = motion is MotionAnimation and motion.get_item_count(MotionAnimation.LIST_SHOTS) == 3
	print("PACK_REMAP=", FileAccess.file_exists("res://cut.maa.remap"), " PACK_LOADED=", ok)
	quit()
"""


def export_pack(engine: Path, maa: Path, work: Path) -> None:
    """Exports a project holding the cutscene as a pack, then loads it from the pack in a game."""
    project = work / "pack_project"
    project.mkdir()
    shutil.copy2(maa, project / "cut.maa")
    (project / "check.gd").write_text(PACK_CHECK, encoding="utf-8")
    (project / "project.godot").write_text(
        f'config_version=5\n[application]\nconfig/name="Pack {work.name}"\n', encoding="utf-8"
    )
    (project / "export_presets.cfg").write_text(
        '[preset.0]\nname="Windows Desktop"\nplatform="Windows Desktop"\nrunnable=true\nexport_filter="all_resources"\n'
        'include_filter=""\nexclude_filter=""\nexport_path=""\n\n[preset.0.options]\n',
        encoding="utf-8",
    )
    pack = work / "cut.pck"
    subprocess.run(
        [str(engine), "--headless", "--path", str(project), "--export-pack", "Windows Desktop", str(pack)],
        cwd=work,
        capture_output=True,
        timeout=240,
        check=False,
    )
    if not pack.exists():
        raise RuntimeError("The pack wasn't exported.")
    game = subprocess.run(
        [str(engine), "--headless", "--main-pack", str(pack), "--script", "res://check.gd"],
        cwd=work,
        capture_output=True,
        text=True,
        errors="replace",
        timeout=120,
        check=False,
    )
    line = next((x for x in game.stdout.splitlines() if x.startswith("PACK_REMAP=")), "")
    print(
        ("PASS " if line == "PACK_REMAP=true PACK_LOADED=true" else "FAIL ")
        + "an exported pack has the .maa as binary behind a remap, and a game loads it  "
        + line,
        flush=True,
    )
    if line != "PACK_REMAP=true PACK_LOADED=true":
        print(game.stdout[-3000:], flush=True)
        raise RuntimeError("Motion shots checks failed.")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--temp-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="asosdot-motion-shots-", dir=args.temp_dir) as directory:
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
            f'config_version=5\n[application]\nconfig/name="Motion shots {work.name}"\n'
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
        results_file = project / "shots_results.txt"
        results = results_file.read_text(encoding="utf-8").splitlines() if results_file.exists() else []
        print("\n".join(results), flush=True)
        errors = [line for line in output.splitlines() if "ERROR" in line or "SCRIPT ERROR" in line]
        if errors:
            print("Engine errors:\n" + "\n".join(errors[:40]), flush=True)
        if not results:
            print("No results. The editor's last output:\n" + "\n".join(output.splitlines()[-60:]), flush=True)
        if not results or any(line.startswith("FAIL") for line in results):
            raise RuntimeError("Motion shots checks failed.")
        export_pack(isolated, project / "cut.maa", work)
        print("MOTION_SHOTS_TEST_OK", flush=True)


if __name__ == "__main__":
    main()

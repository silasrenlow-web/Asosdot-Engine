#!/usr/bin/env python3
"""Check the Motion tab (the cutscene editor), headless.

A cutscene is made over a level the way a person would: the tab opens with the 3D editor as its
viewer, a new cutscene takes the level as its stage, a node is bound, a camera of the cutscene's
own is added (made in the preview, with an owner so the viewer gives it gizmos), the bound node
is moved and keyed at two times and the preview follows the playhead between them, a shot cuts to
the camera, a subtitle, a sound and an on/off key are added, one undo step takes one change back
and redo puts it back, the cutscene is saved as a .maa, and the level saved meanwhile is the level
as it was (the node where it stood, no preview nodes). Leaving the tab puts the scene back;
opening the .maa from the FileSystem brings the tab back with it."""

from __future__ import annotations

import argparse
import shutil
import struct
import subprocess
import tempfile
import wave
from pathlib import Path

LEVEL = """[gd_scene format=3]

[node name="Level" type="Node3D"]

[node name="Hero" type="Node3D" parent="."]
transform = Transform3D(1, 0, 0, 0, 1, 0, 0, 0, 1, 5, 0, 0)

[node name="LevelCam" type="Camera3D" parent="."]
current = true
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


func _run() -> void:
	for i in 600:
		if not EditorInterface.get_resource_filesystem().is_scanning():
			break
		await get_tree().process_frame
	EditorInterface.open_scene_from_path("res://level.tscn")
	for i in 300:
		if EditorInterface.get_edited_scene_root():
			break
		await get_tree().process_frame
	await frames(5)
	var root := EditorInterface.get_edited_scene_root()
	var hero: Node3D = root.get_node("Hero")
	var level_cam: Camera3D = root.get_node("LevelCam")

	EditorInterface.set_main_screen_editor("Motion")
	await frames(5)
	var found := EditorInterface.get_base_control().find_children("*", "MotionWorkspace", true, false)
	check("the Motion tab has its workspace", found.size() == 1, found.size())
	if found.is_empty():
		_finish()
		return
	var ws = found[0]
	check("the workspace shows with the tab", ws.is_visible_in_tree())
	check("the tab takes the full space: FileSystem and Scene docks hidden, Inspector kept", not EditorInterface.get_file_system_dock().is_visible_in_tree() and EditorInterface.get_inspector().is_visible_in_tree(), [EditorInterface.get_file_system_dock().is_visible_in_tree(), EditorInterface.get_inspector().is_visible_in_tree()])

	ws.new_motion()
	await frames(3)
	var motion: MotionAnimation = ws.get_motion()
	check("a new cutscene takes the level as its stage", motion != null and motion.stage_scene == "res://level.tscn", motion.stage_scene if motion else "")

	ws.bind_nodes([hero])
	await frames(3)
	check("binding a node makes an element found by its path", motion.get_item_count(MotionAnimation.LIST_ELEMENTS) == 1 and str(motion.get_item_field(MotionAnimation.LIST_ELEMENTS, 0, &"path")) == "Hero", motion.get_element_names())

	var add_menus = ws.find_children("*", "MenuButton", true, false).filter(func(b): return b.get_popup().item_count == 3 and b.get_popup().get_item_text(0) == "Camera at View")
	check("the elements have an add menu", add_menus.size() == 1, add_menus.size())
	if add_menus.size() == 1:
		add_menus[0].get_popup().id_pressed.emit(0)
	await frames(5)
	var camera_index := motion.find_element(&"Camera")
	check("Camera at View adds a camera of the cutscene's own", camera_index >= 0 and motion.get_item_field(MotionAnimation.LIST_ELEMENTS, camera_index, &"source") == MotionAnimation.SOURCE_OWNED, motion.get_element_names())
	var own_camera = ws.get_element_node(&"Camera")
	check("the preview makes the camera, with an owner for its gizmo", own_camera is Camera3D and own_camera.owner != null and own_camera.get_parent() != root, own_camera)

	var key_buttons = ws.get_toolbar().find_children("*", "Button", true, false).filter(func(b): return b.text == "Key")
	check("the toolbar has a Key button", key_buttons.size() == 1)
	EditorInterface.get_selection().clear()
	EditorInterface.get_selection().add_node(hero)
	await frames(2)
	ws.set_playhead(0.0)
	hero.position = Vector3(0, 0, 0)
	key_buttons[0].pressed.emit()
	await frames(2)
	ws.set_playhead(1.0)
	hero.position = Vector3(2, 0, 0)
	key_buttons[0].pressed.emit()
	await frames(3)
	var animation := motion.animation
	var track := animation.find_track(NodePath("Hero"), Animation.TYPE_POSITION_3D)
	check("Key keys the selection at the playhead", track >= 0 and animation.track_get_key_count(track) == 2, animation.track_get_key_count(track) if track >= 0 else -1)
	ws.set_playhead(0.5)
	await frames(2)
	check("the preview follows the playhead between the keys", hero.position.is_equal_approx(Vector3(1, 0, 0)), hero.position)

	ws.set_playhead(0.0)
	ws.add_shot_at_playhead()
	await frames(2)
	check("a shot cuts to the camera", motion.get_item_count(MotionAnimation.LIST_SHOTS) == 1 and motion.get_item_field(MotionAnimation.LIST_SHOTS, 0, &"camera") == &"Camera")
	await frames(2)
	own_camera = ws.get_element_node(&"Camera")
	# In the edited scene "current" is a saved setting: the viewport's camera is what is seen.
	check("the shot's camera is the one seen in the preview", root.get_viewport().get_camera_3d() == own_camera and level_cam.current, root.get_viewport().get_camera_3d())

	ws.add_subtitle_at_playhead()
	ws.add_sounds(PackedStringArray(["res://beep.wav"]), 0.2)
	await frames(2)
	check("a subtitle and a sound are added", motion.get_item_count(MotionAnimation.LIST_SUBTITLES) == 1 and motion.get_item_count(MotionAnimation.LIST_SOUNDS) == 1, [motion.get_item_count(MotionAnimation.LIST_SUBTITLES), motion.get_item_count(MotionAnimation.LIST_SOUNDS)])

	var tree: Tree = ws.find_children("*", "Tree", true, false)[0]
	tree.get_root().get_first_child().select(0)
	ws.set_playhead(0.5)
	ws.add_switch_key_at_playhead()
	await frames(2)
	check("an on/off key for the selected element", motion.get_item_count(MotionAnimation.LIST_SWITCHES) == 1)

	var history := EditorInterface.get_editor_undo_redo().get_history_undo_redo(EditorUndoRedoManager.GLOBAL_HISTORY)
	history.undo()
	await frames(2)
	var undone := motion.get_item_count(MotionAnimation.LIST_SWITCHES) == 0 and motion.get_item_count(MotionAnimation.LIST_SOUNDS) == 1
	history.redo()
	await frames(2)
	check("one undo takes one change back, redo puts it back", undone and motion.get_item_count(MotionAnimation.LIST_SWITCHES) == 1, undone)

	check("the cutscene has unsaved changes", ws.is_dirty())
	var err: int = ws.save_motion("res://cut.maa")
	check("the cutscene saves as a .maa", err == OK and FileAccess.file_exists("res://cut.maa") and not ws.is_dirty(), err)

	EditorInterface.save_scene()
	await frames(5)
	var saved := FileAccess.get_file_as_string("res://level.tscn")
	check("the saved level is the level as it was", saved.contains("0, 0, 1, 5, 0, 0)") and not saved.contains("Motion") and not saved.contains("Camera\\""), saved.length())
	ws.set_playhead(0.5)
	await frames(3)
	check("the preview is back after the save", hero.position.is_equal_approx(Vector3(1, 0, 0)), hero.position)

	EditorInterface.set_main_screen_editor("3D")
	await frames(3)
	check("leaving the tab gives the docks back", EditorInterface.get_file_system_dock().is_visible_in_tree())
	check("leaving the tab puts the scene back", hero.position.is_equal_approx(Vector3(5, 0, 0)) and level_cam.current and root.get_viewport().get_camera_3d() == level_cam and not is_instance_valid(own_camera), [hero.position, level_cam.current])

	ws.new_motion()
	EditorInterface.edit_resource(ResourceLoader.load("res://cut.maa"))
	await frames(5)
	var reopened: MotionAnimation = ws.get_motion()
	check("opening the .maa brings the tab back with it", ws.is_visible_in_tree() and reopened != null and reopened.resource_path == "res://cut.maa" and reopened.get_item_count(MotionAnimation.LIST_ELEMENTS) == 2, reopened.resource_path if reopened else "")
	EditorInterface.set_main_screen_editor("3D")
	await frames(3)
	_finish()


func _finish() -> void:
	var f := FileAccess.open("res://editor_results.txt", FileAccess.WRITE)
	f.store_string("\\n".join(lines))
	f.close()
	get_tree().quit()
"""


def write_wav(path: Path) -> None:
    with wave.open(str(path), "wb") as out:
        out.setnchannels(1)
        out.setsampwidth(2)
        out.setframerate(22050)
        out.writeframes(b"".join(struct.pack("<h", 0) for _ in range(22050 // 2)))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--temp-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="asosdot-motion-editor-", dir=args.temp_dir) as directory:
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
        write_wav(project / "beep.wav")
        plugin = project / "addons" / "motion_test"
        plugin.mkdir(parents=True)
        (plugin / "plugin.cfg").write_text(
            '[plugin]\nname="motion test"\ndescription=""\nauthor=""\nversion="1"\nscript="plugin.gd"\n',
            encoding="utf-8",
        )
        (plugin / "plugin.gd").write_text(PLUGIN, encoding="utf-8")
        (project / "project.godot").write_text(
            f'config_version=5\n[application]\nconfig/name="Motion editor {work.name}"\n'
            '[editor_plugins]\nenabled=PackedStringArray("res://addons/motion_test/plugin.cfg")\n',
            encoding="utf-8",
        )
        # A first run imports the sound; the second runs the checks with it imported.
        output = ""
        for attempt in range(2):
            (project / "editor_results.txt").unlink(missing_ok=True)
            log_path = work / f"editor_{attempt}.log"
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
        results_file = project / "editor_results.txt"
        results = results_file.read_text(encoding="utf-8").splitlines() if results_file.exists() else []
        print("\n".join(results), flush=True)
        errors = [line for line in output.splitlines() if "ERROR" in line]
        if errors:
            print("Engine errors:\n" + "\n".join(errors[:40]), flush=True)
        if not results:
            print("No results. The editor's last output:\n" + "\n".join(output.splitlines()[-60:]), flush=True)
        if not results or any(line.startswith("FAIL") for line in results):
            raise RuntimeError("Motion tab checks failed.")
        print("MOTION_EDITOR_TEST_OK", flush=True)


if __name__ == "__main__":
    main()

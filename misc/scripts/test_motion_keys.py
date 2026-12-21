#!/usr/bin/env python3
"""Check the Motion tab's keyboard shortcuts in a headless editor, with real key presses.

Space plays and pauses, Shift+Space plays from the start, Home and End go to the ends, the
arrows step a frame or jump to the next key, K keys the selection, C toggles Shot View and Shift+C
the pilot. Typing in a text box keeps its keys, a shortcut rebound in the editor settings works
at once, and Cutscene > Keyboard Shortcuts opens the Shortcuts tab searched for the tab's keys."""

from __future__ import annotations

import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

LEVEL = """[gd_scene format=3]

[node name="Level" type="Node3D"]

[node name="Box" type="Node3D" parent="."]

[node name="Cam" type="Camera3D" parent="."]
transform = Transform3D(1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 5)
"""

PLUGIN = """@tool
extends EditorPlugin

var lines := []
var ws


func _enter_tree() -> void:
	_run.call_deferred()


func frames(p_count: int) -> void:
	for i in p_count:
		await get_tree().process_frame


func check(p_name: String, p_ok: bool, p_detail: Variant = "") -> void:
	lines.append(("PASS " if p_ok else "FAIL ") + p_name + "  " + str(p_detail))
	print(lines[-1])


func press(p_key: Key, p_shift := false) -> void:
	for pressed in [true, false]:
		var event := InputEventKey.new()
		event.keycode = p_key
		event.physical_keycode = p_key
		event.shift_pressed = p_shift
		event.pressed = pressed
		get_viewport().push_input(event)
		await frames(2)


func toolbar_button(p_tooltip: String) -> Button:
	for button in ws.get_toolbar().find_children("*", "Button", true, false):
		if button.tooltip_text.begins_with(p_tooltip):
			return button
	return null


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
	var box: Node3D = root.get_node("Box")
	EditorInterface.set_main_screen_editor("Motion")
	await frames(3)
	ws = EditorInterface.get_base_control().find_children("*", "MotionWorkspace", true, false)[0]
	var motion := MotionAnimation.new()
	motion.length = 4.0
	motion.add_element(&"Box", MotionAnimation.KIND_NODE, NodePath("Box"))
	motion.add_element(&"Cam", MotionAnimation.KIND_CAMERA, NodePath("Cam"))
	var animation := motion.get_animation()
	var track := animation.add_track(Animation.TYPE_POSITION_3D)
	animation.track_set_path(track, NodePath("Box"))
	animation.position_track_insert_key(track, 0.0, Vector3.ZERO)
	animation.position_track_insert_key(track, 1.0, Vector3(1, 0, 0))
	animation.position_track_insert_key(track, 2.5, Vector3(2, 0, 0))
	motion.add_shot(0.0, &"Cam")
	ws.edit_motion(motion)
	await frames(6)
	get_viewport().gui_release_focus()
	var fps := motion.fps

	# Playback.
	await press(KEY_SPACE)
	await frames(20)
	var moved: float = ws.get_playhead()
	await press(KEY_SPACE)
	var paused_at: float = ws.get_playhead()
	await frames(10)
	check("Space plays", moved > 0.0, moved)
	check("Space again pauses", is_equal_approx(ws.get_playhead(), paused_at), [paused_at, ws.get_playhead()])
	await press(KEY_END)
	check("End goes to the end", is_equal_approx(ws.get_playhead(), 4.0), ws.get_playhead())
	await press(KEY_HOME)
	check("Home goes to the start", ws.get_playhead() == 0.0, ws.get_playhead())
	await press(KEY_RIGHT)
	await press(KEY_RIGHT)
	check("Right steps a frame each", is_equal_approx(ws.get_playhead(), 2.0 / fps), ws.get_playhead())
	await press(KEY_LEFT)
	check("Left steps back a frame", is_equal_approx(ws.get_playhead(), 1.0 / fps), ws.get_playhead())
	await press(KEY_UP)
	check("Up jumps to the next key", is_equal_approx(ws.get_playhead(), 1.0), ws.get_playhead())
	await press(KEY_UP)
	check("Up again to the one after", is_equal_approx(ws.get_playhead(), 2.5), ws.get_playhead())
	await press(KEY_DOWN)
	check("Down jumps back a key", is_equal_approx(ws.get_playhead(), 1.0), ws.get_playhead())
	await press(KEY_END)
	await press(KEY_SPACE, true)
	await frames(10)
	var from_start: float = ws.get_playhead()
	await press(KEY_SPACE)
	check("Shift+Space plays from the start", from_start > 0.0 and from_start < 1.0, from_start)

	# Keying and the view.
	await press(KEY_HOME)
	await press(KEY_UP)
	await press(KEY_UP)
	EditorInterface.get_selection().clear()
	EditorInterface.get_selection().add_node(box)
	await frames(2)
	get_viewport().gui_release_focus()
	box.position = Vector3(2, 3, 0)
	await press(KEY_K)
	var keyed := false
	var position_track := -1
	for t in ws.get_motion().get_animation().get_track_count():
		if str(ws.get_motion().get_animation().track_get_path(t)) == "Box" and ws.get_motion().get_animation().track_get_type(t) == Animation.TYPE_POSITION_3D:
			position_track = t
	if position_track >= 0:
		var a: Animation = ws.get_motion().get_animation()
		var k := a.track_find_key(position_track, 2.5, Animation.FIND_MODE_APPROX)
		keyed = k >= 0 and a.track_get_key_value(position_track, k).is_equal_approx(Vector3(2, 3, 0))
	check("K keys the selection", keyed)
	var shot := toolbar_button("Shot View")
	await press(KEY_C)
	check("C turns Shot View on", shot.button_pressed)
	await press(KEY_C)
	check("C again turns it off", not shot.button_pressed)
	await press(KEY_C, true)
	check("Shift+C turns the pilot on", ws.is_pilot())
	await press(KEY_C, true)
	check("Shift+C again turns it off", not ws.is_pilot())

	# Typing keeps its keys.
	var filter: LineEdit = null
	for edit in ws.find_children("*", "LineEdit", true, false):
		if edit.is_visible_in_tree():
			filter = edit
			break
	var before: float = ws.get_playhead()
	filter.grab_focus()
	await press(KEY_SPACE)
	await press(KEY_HOME)
	await frames(10)
	check("a text box with the focus keeps Space and Home", filter != null and is_equal_approx(ws.get_playhead(), before), [filter, ws.get_playhead()])
	get_viewport().gui_release_focus()

	# A key rebound in the settings works at once.
	var play: Button = toolbar_button("Play or pause")
	var original: Array = play.shortcut.events
	var p := InputEventKey.new()
	p.keycode = KEY_P
	play.shortcut.events = [p]
	await press(KEY_HOME)
	await press(KEY_P)
	await frames(15)
	var rebound: float = ws.get_playhead()
	await press(KEY_P)
	var paused: float = ws.get_playhead()
	await press(KEY_SPACE)
	await frames(10)
	check("a rebound key plays and pauses, and the old one is free", rebound > 0.0 and is_equal_approx(ws.get_playhead(), paused), [rebound, paused, ws.get_playhead()])
	check("the button's tooltip names the rebound key", play.shortcut_in_tooltip and play.shortcut.get_as_text() == "P", play.shortcut.get_as_text())
	play.shortcut.events = original

	# The menu entry opens the Shortcuts tab, searched for the tab's keys.
	var menu: MenuButton = null
	for button in ws.get_toolbar().find_children("*", "MenuButton", true, false):
		menu = button
		break
	var popup := menu.get_popup()
	for i in popup.item_count:
		if popup.get_item_text(i).begins_with("Keyboard Shortcuts"):
			popup.id_pressed.emit(popup.get_item_id(i))
	await frames(4)
	var dialog = EditorInterface.get_base_control().find_children("*", "EditorSettingsDialog", true, false)
	var search := ""
	if not dialog.is_empty():
		for edit in dialog[0].find_children("*", "LineEdit", true, false):
			if edit.text.begins_with("motion_editor"):
				search = edit.text
	check("Keyboard Shortcuts opens the Shortcuts tab for the tab's keys", not dialog.is_empty() and dialog[0].visible and search == "motion_editor/", search)
	if not dialog.is_empty():
		dialog[0].hide()

	EditorInterface.set_main_screen_editor("3D")
	await frames(3)
	_finish()


func _finish() -> void:
	var f := FileAccess.open("res://keys_results.txt", FileAccess.WRITE)
	f.store_string("\\n".join(lines))
	f.close()
	get_tree().quit()
"""


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--temp-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="asosdot-motion-keys-", dir=args.temp_dir) as directory:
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
            f'config_version=5\n[application]\nconfig/name="Motion keys {work.name}"\n'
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
        results_file = project / "keys_results.txt"
        results = results_file.read_text(encoding="utf-8").splitlines() if results_file.exists() else []
        print("\n".join(results), flush=True)
        errors = [line for line in output.splitlines() if "ERROR" in line or "SCRIPT ERROR" in line]
        if errors:
            print("Engine errors:\n" + "\n".join(errors[:40]), flush=True)
        if not results:
            print("No results. The editor's last output:\n" + "\n".join(output.splitlines()[-60:]), flush=True)
        if not results or any(line.startswith("FAIL") for line in results):
            raise RuntimeError("Motion keys checks failed.")
        print("MOTION_KEYS_TEST_OK", flush=True)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Check the Motion tab's Graph view, headless.

A node is keyed from x=0 at 0 s to x=4 at 4 s, and a second node is keyed too. The Graph view
shows the curves of the selected element only (both with Show All), under the timeline's ruler,
which shrinks to the ruler alone. The curves' time axis is the ruler's. Dragging a key up changes
that number only and is one undo step in the cutscene's history; after the undo, which puts in
another Animation, the curves follow it. The viewer follows a drag live. Ctrl+Tab goes back to the key rows."""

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
"""

PLUGIN = """@tool
extends EditorPlugin

const FRAME_ALL := 0
const SELECT_NONE := 8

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


func mouse(graph: Control, at: Vector2, pressed: bool) -> void:
	var event := InputEventMouseButton.new()
	event.button_index = MOUSE_BUTTON_LEFT
	event.position = at
	event.pressed = pressed
	if pressed:
		event.button_mask = MOUSE_BUTTON_MASK_LEFT
	graph.send_view_input(event)


func drag(graph: Control, to: Vector2) -> void:
	var event := InputEventMouseMotion.new()
	event.position = to
	event.button_mask = MOUSE_BUTTON_MASK_LEFT
	graph.send_view_input(event)


func hero_key(p_key: int) -> Vector3:
	var animation := motion.get_animation()
	var track := animation.find_track(NodePath("Hero"), Animation.TYPE_POSITION_3D)
	return animation.track_get_key_value(track, p_key)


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
	for t in [0.0, 4.0]:
		ws.set_playhead(t)
		await frames(1)
		hero.position = Vector3(t, 0, 0)
		ws.key_element(&"Hero")
		prop.position = Vector3(0, t, 1)
		ws.key_element(&"Prop")
	ws.set_playhead(0.0)
	EditorInterface.get_selection().clear()
	EditorInterface.get_selection().add_node(hero)
	await frames(3)

	var timeline: Control = EditorInterface.get_base_control().find_children("*", "MotionTimeline", true, false)[0]
	var keys_height := timeline.size.y
	ws.set_graph_view(true)
	await frames(4)
	var graph: Control = ws.get_graph_editor()
	check("the Graph button shows the curves", ws.is_graph_view() and graph.is_visible_in_tree())
	check("the timeline shrinks to its ruler", timeline.size.y < 40 and timeline.size.y < keys_height, [keys_height, timeline.size.y])
	var labels: PackedStringArray = graph.get_channel_labels()
	check("only the selected element's curves", labels.size() > 0 and " ".join(labels).contains("Hero") and not " ".join(labels).contains("Prop"), labels)
	timeline.get_parent().find_children("*", "Button", true, false).filter(func(b): return b.text == "Show All")[0].button_pressed = true
	await frames(3)
	labels = graph.get_channel_labels()
	check("Show All shows every element's curves", " ".join(labels).contains("Hero") and " ".join(labels).contains("Prop"), labels)
	timeline.get_parent().find_children("*", "Button", true, false).filter(func(b): return b.text == "Show All")[0].button_pressed = false
	await frames(3)

	# The curves' time is the ruler's: the key at 0 s at the end of the name column, 4 s further on.
	graph.apply_menu_option(FRAME_ALL)
	await frames(3)
	var first: Vector2 = graph.get_key_point(1, 0)
	var last: Vector2 = graph.get_key_point(1, 1)
	var press := InputEventMouseButton.new()
	press.button_index = MOUSE_BUTTON_LEFT
	press.pressed = true
	press.button_mask = MOUSE_BUTTON_MASK_LEFT
	press.position = Vector2(timeline.global_position.x + last.x, timeline.global_position.y + 8)
	press.global_position = press.position
	get_tree().root.push_input(press)
	var release := press.duplicate()
	release.pressed = false
	release.button_mask = 0
	get_tree().root.push_input(release)
	await frames(2)
	check("the curves' time lines up with the ruler: a click above a key puts the playhead on it", absf(ws.get_playhead() - 4.0) < 0.02 and graph.global_position.x == timeline.global_position.x, [first, last, ws.get_playhead()])

	# Dragging a key: one undo step in the cutscene's history.
	var history := EditorInterface.get_editor_undo_redo().get_history_undo_redo(EditorUndoRedoManager.GLOBAL_HISTORY)
	var version := history.get_version()
	graph.apply_menu_option(SELECT_NONE)
	mouse(graph, last, true)
	mouse(graph, last, false)
	mouse(graph, last, true)
	drag(graph, last + Vector2(0, -20))
	drag(graph, last + Vector2(0, -40))
	await frames(3)
	check("the viewer follows the drag before the release", hero.position.y > 0.01, hero.position)
	mouse(graph, last + Vector2(0, -40), false)
	await frames(3)
	var moved := hero_key(1)
	check("dragging a key up raises that number only", moved.y > 0.01 and is_equal_approx(moved.x, 4.0), moved)
	check("a graph edit is one undo step in the cutscene's history", history.get_version() == version + 1, history.get_version() - version)
	history.undo()
	await frames(3)
	check("undo takes the drag back", hero_key(1).is_equal_approx(Vector3(4, 0, 0)), hero_key(1))
	var after_undo: Vector2 = graph.get_key_point(1, 1)
	check("the curves follow the Animation the undo put in", absf(after_undo.y - last.y) < 1.0, [last, after_undo])
	history.redo()
	await frames(3)
	check("redo puts the drag back", hero_key(1).y > 0.01, hero_key(1))

	# Ctrl+Tab in the curves goes back to the key rows.
	var key := InputEventKey.new()
	key.keycode = KEY_TAB
	key.ctrl_pressed = true
	key.pressed = true
	graph.grab_view_focus()
	get_tree().root.push_input(key)
	await frames(3)
	check("Ctrl+Tab goes back to the key rows", not ws.is_graph_view() and timeline.size.y > 100, timeline.size.y)

	EditorInterface.set_main_screen_editor("3D")
	await frames(3)
	_finish()


func _finish() -> void:
	var f := FileAccess.open("res://graph_results.txt", FileAccess.WRITE)
	f.store_string("\\n".join(lines))
	f.close()
	get_tree().quit()
"""


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--temp-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="asosdot-motion-graph-", dir=args.temp_dir) as directory:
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
            f'config_version=5\n[application]\nconfig/name="Motion graph {work.name}"\n'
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
        results_file = project / "graph_results.txt"
        results = results_file.read_text(encoding="utf-8").splitlines() if results_file.exists() else []
        print("\n".join(results), flush=True)
        errors = [line for line in output.splitlines() if "ERROR" in line or "SCRIPT ERROR" in line]
        if errors:
            print("Engine errors:\n" + "\n".join(errors[:40]), flush=True)
        if not results:
            print("No results. The editor's last output:\n" + "\n".join(output.splitlines()[-60:]), flush=True)
        if not results or any(line.startswith("FAIL") for line in results):
            raise RuntimeError("Motion graph checks failed.")
        print("MOTION_GRAPH_TEST_OK", flush=True)


if __name__ == "__main__":
    main()

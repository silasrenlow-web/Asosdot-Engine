#!/usr/bin/env python3
"""Check posing in the Motion tab, headless: Auto Key, unkeyed changes, the element list and the
time selection keys.

A character (Tim, with a skeleton) rides in a helicopter (Heli). Bound together, Tim is the actor
and the helicopter a node (the skeleton inside it is Tim's). Selecting Tim's skeleton marks
Tim's row only, not the helicopter's; clicking empty space in the list, or clearing the viewer's
selection, deselects every row. With Auto Key off, a bone turned by hand stays turned while the
motion path is sampled and while another bone is keyed, and a seek drops it. With Auto Key on, a
bone or node moved by an undoable action is keyed at the playhead and kept through seeks, Tim rides
along with the helicopter, and one undo takes the key away without keying it again. The motion
path fills in over a few frames to a point each frame. Shift+K toggles Auto Key, [ and ] make a
time selection at the playhead, Alt+[ clears it, Alt+S smooths and Alt+H stops. A box dragged on empty timeline
space selects the keys in it and a click there selects none. Going to another element clears the
time selection; adding one, clicking off or coming back keeps it. The Inspector's key button keys a
property of a node inside an element (a SpinningMotion3D's active), the preview follows it and the
level gets it back on leaving the tab."""

from __future__ import annotations

import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

LEVEL = """[gd_scene format=3]

[node name="Level" type="Node3D"]

[node name="Heli" type="Node3D" parent="."]

[node name="Blade" type="SpinningMotion3D" parent="Heli"]

[node name="Tim" type="Node3D" parent="Heli"]
transform = Transform3D(1, 0, 0, 0, 1, 0, 0, 0, 1, 0, -1, 0)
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


func press(p_key: Key, p_shift := false, p_alt := false) -> void:
	for pressed in [true, false]:
		var event := InputEventKey.new()
		event.keycode = p_key
		event.physical_keycode = p_key
		event.shift_pressed = p_shift
		event.alt_pressed = p_alt
		event.pressed = pressed
		get_viewport().push_input(event)
		await frames(2)


func mouse(p_at: Vector2, p_pressed: bool) -> void:
	var event := InputEventMouseButton.new()
	event.button_index = MOUSE_BUTTON_LEFT
	event.pressed = p_pressed
	event.button_mask = MOUSE_BUTTON_MASK_LEFT if p_pressed else 0
	event.position = p_at
	event.global_position = p_at
	get_viewport().push_input(event)
	await frames(2)


func wheel(p_at: Vector2, p_button: MouseButton, p_shift: bool, p_ctrl := false) -> void:
	for pressed in [true, false]:
		var event := InputEventMouseButton.new()
		event.button_index = p_button
		event.pressed = pressed
		event.shift_pressed = p_shift
		event.ctrl_pressed = p_ctrl
		event.position = p_at
		event.global_position = p_at
		get_viewport().push_input(event)
	await frames(2)


func drag_to(p_at: Vector2) -> void:
	var event := InputEventMouseMotion.new()
	event.button_mask = MOUSE_BUTTON_MASK_LEFT
	event.position = p_at
	event.global_position = p_at
	get_viewport().push_input(event)
	await frames(2)


func add_bone(p_skeleton: Skeleton3D, p_name: String, p_parent: int, p_position: Vector3) -> int:
	var bone := p_skeleton.add_bone(p_name)
	p_skeleton.set_bone_parent(bone, p_parent)
	p_skeleton.set_bone_rest(bone, Transform3D(Basis(), p_position))
	p_skeleton.set_bone_pose(bone, Transform3D(Basis(), p_position))
	return bone


func at(p_time: float) -> void:
	ws.set_playhead(p_time)
	await frames(2)


# A move the way the gizmo makes it: one undoable action.
func inspector_box(p_property: String) -> Control:
	var found: Array[Node] = EditorInterface.get_inspector().find_children("*", "EditorProperty", true, false)
	for property: EditorProperty in found:
		if property.get_edited_property() == StringName(p_property):
			var boxes := property.find_children("*", "LineEdit", true, false) + property.find_children("*", "TextEdit", true, false)
			return boxes[0] if not boxes.is_empty() else null
	return null


func type_text(p_text: String) -> void:
	for letter in p_text:
		var event := InputEventKey.new()
		event.unicode = letter.unicode_at(0)
		event.keycode = OS.find_keycode_from_string(letter.to_upper())
		event.shift_pressed = letter != letter.to_lower()
		event.pressed = true
		get_viewport().push_input(event)
		await frames(3)


func act(p_object: Object, p_method: String, p_args: Array, p_undo_args: Array) -> void:
	var ur := EditorInterface.get_editor_undo_redo()
	ur.create_action("Move")
	ur.callv("add_do_method", [p_object, p_method] + p_args)
	ur.callv("add_undo_method", [p_object, p_method] + p_undo_args)
	ur.commit_action()
	await frames(3)


func rows() -> Dictionary:
	var tree: Tree = null
	for t in ws.find_children("*", "Tree", true, false):
		if t.tooltip_text.begins_with("Click an element"):
			tree = t
	var result := {"tree": tree}
	if tree and tree.get_root():
		for item in tree.get_root().get_children():
			result[str(item.get_metadata(0))] = item.is_selected(0)
	return result


func track_of(p_path: String, p_type: int) -> int:
	return motion.get_animation().find_track(NodePath(p_path), p_type)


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
	var heli: Node3D = root.get_node("Heli")
	var tim: Node3D = root.get_node("Heli/Tim")
	var skeleton := Skeleton3D.new()
	skeleton.name = "Skeleton3D"
	tim.add_child(skeleton)
	skeleton.owner = root
	var hips := add_bone(skeleton, "hips", -1, Vector3(0, 1, 0))
	var arm := add_bone(skeleton, "arm", hips, Vector3(0.2, 0.4, 0))
	var hand := add_bone(skeleton, "hand", arm, Vector3(0.3, 0, 0))
	await frames(2)

	EditorInterface.set_main_screen_editor("Motion")
	await frames(3)
	ws = EditorInterface.get_base_control().find_children("*", "MotionWorkspace", true, false)[0]
	ws.new_motion()
	await frames(2)
	motion = ws.get_motion()
	motion.length = 2.0
	ws.bind_nodes([heli, tim])
	await frames(3)
	get_viewport().gui_release_focus()
	check("binding both at once makes Tim the actor and the helicopter a node", int(motion.get_item_field(MotionAnimation.LIST_ELEMENTS, 0, &"kind")) == MotionAnimation.KIND_NODE and int(motion.get_item_field(MotionAnimation.LIST_ELEMENTS, 1, &"kind")) == MotionAnimation.KIND_ACTOR, [motion.get_item_field(MotionAnimation.LIST_ELEMENTS, 0, &"kind"), motion.get_item_field(MotionAnimation.LIST_ELEMENTS, 1, &"kind")])

	# The element list.
	var selection := EditorInterface.get_selection()
	selection.clear()
	selection.add_node(skeleton)
	await frames(2)
	var r := rows()
	check("selecting Tim's skeleton marks Tim's row, not the helicopter's", r.get("Tim", false) and not r.get("Heli", true), r)
	r["tree"].empty_clicked.emit(Vector2(5, 5), MOUSE_BUTTON_LEFT)
	await frames(2)
	r = rows()
	check("clicking empty space in the list deselects every row", not r.get("Tim", true) and not r.get("Heli", true) and selection.get_selected_nodes().is_empty(), r)
	selection.add_node(heli)
	await frames(2)
	check("selecting the helicopter marks its row", rows().get("Heli", false))
	selection.clear()
	await frames(2)
	r = rows()
	check("clearing the viewer's selection deselects the rows", not r.get("Tim", true) and not r.get("Heli", true), r)

	# Keys at 0 s and 1 s for every bone and the helicopter.
	var all_bones := PackedInt32Array([hips, arm, hand])
	await at(0.0)
	ws.key_bones(skeleton, all_bones)
	ws.key_element(&"Heli")
	await at(1.0)
	ws.key_bones(skeleton, all_bones)
	ws.key_element(&"Heli")
	await frames(2)
	var turned := Quaternion(Vector3.FORWARD, 1.0)
	var rest_rotation := skeleton.get_bone_pose_rotation(arm)

	# Auto Key off: a turned bone stays until a seek.
	ws.set_auto_key(false)
	await at(0.5)
	await act(skeleton, "set_bone_pose_rotation", [arm, turned], [arm, rest_rotation])
	var unkeyed: PackedStringArray = ws.get_unkeyed_changes()
	check("with Auto Key off the turned bone is listed as unkeyed", unkeyed.has("Heli/Tim/Skeleton3D:arm"), unkeyed)
	var controls = ws.get_controls()
	controls.set_actor(&"Tim")
	controls.select_control("hand")
	await frames(12)
	check("it stays turned while the motion path is sampled", skeleton.get_bone_pose_rotation(arm).is_equal_approx(turned), skeleton.get_bone_pose_rotation(arm))
	var points: PackedVector3Array = controls.get_path_points(0)
	check("the path fills in to a point each frame", points.size() == int(round(motion.length * motion.fps)) + 1, points.size())
	skeleton.set_bone_pose_rotation(hand, Quaternion(Vector3.UP, 0.5))
	ws.key_bones(skeleton, PackedInt32Array([hand]))
	await frames(3)
	check("it stays turned when another bone is keyed", skeleton.get_bone_pose_rotation(arm).is_equal_approx(turned), skeleton.get_bone_pose_rotation(arm))
	await at(1.0)
	await at(0.5)
	check("a seek drops the unkeyed turn", not skeleton.get_bone_pose_rotation(arm).is_equal_approx(turned) and ws.get_unkeyed_changes().is_empty(), skeleton.get_bone_pose_rotation(arm))

	# Auto Key on.
	ws.set_auto_key(true)
	await at(0.5)
	var before := skeleton.get_bone_pose_rotation(arm)
	await act(skeleton, "set_bone_pose_rotation", [arm, turned], [arm, before])
	var arm_track := track_of("Tim/Skeleton3D:arm", Animation.TYPE_ROTATION_3D)
	var animation := motion.get_animation()
	var key := animation.track_find_key(arm_track, 0.5, Animation.FIND_MODE_APPROX) if arm_track >= 0 else -1
	check("with Auto Key on a turned bone is keyed at the playhead", key >= 0 and Quaternion(animation.track_get_key_value(arm_track, key)).is_equal_approx(turned), key)
	check("nothing is left unkeyed", ws.get_unkeyed_changes().is_empty(), ws.get_unkeyed_changes())
	await at(0.0)
	await at(0.5)
	check("the keyed turn is kept through seeks", skeleton.get_bone_pose_rotation(arm).is_equal_approx(turned), skeleton.get_bone_pose_rotation(arm))

	var heli_from := heli.position
	await act(heli, "set_position", [Vector3(0, 5, 0)], [heli_from])
	var heli_track := track_of("Heli", Animation.TYPE_POSITION_3D)
	animation = motion.get_animation()
	var heli_keys := animation.track_get_key_count(heli_track)
	check("a moved node is keyed at the playhead", animation.track_find_key(heli_track, 0.5, Animation.FIND_MODE_APPROX) >= 0 and animation.position_track_interpolate(heli_track, 0.5).is_equal_approx(Vector3(0, 5, 0)), heli_keys)
	await at(0.0)
	await at(0.5)
	check("Tim rides along with the helicopter", heli.position.is_equal_approx(Vector3(0, 5, 0)) and tim.global_position.is_equal_approx(Vector3(0, 4, 0)), [heli.position, tim.global_position])
	var history := EditorInterface.get_editor_undo_redo().get_history_undo_redo(EditorUndoRedoManager.GLOBAL_HISTORY)
	history.undo()
	await frames(4)
	animation = motion.get_animation()
	heli_track = track_of("Heli", Animation.TYPE_POSITION_3D)
	check("one undo takes the key away and does not key it again", animation.track_find_key(heli_track, 0.5, Animation.FIND_MODE_APPROX) < 0 and animation.track_get_key_count(heli_track) == heli_keys - 1, animation.track_get_key_count(heli_track))

	# Between two frames (where playback used to stop) the key goes on the nearest frame, so the pose
	# shown at the playhead is never quite the keyed one: Auto Key used to key again forever (a freeze).
	ws.set_playhead(0.51)
	await frames(2)
	var history_before := history.get_version()
	var leaning := Quaternion(Vector3.RIGHT, 0.7)
	await act(skeleton, "set_bone_pose_rotation", [arm, leaning], [arm, skeleton.get_bone_pose_rotation(arm)])
	await frames(6)
	check("posing between frames keys once, not forever", history.get_version() - history_before == 1, history.get_version() - history_before)
	animation = motion.get_animation()
	arm_track = track_of("Tim/Skeleton3D:arm", Animation.TYPE_ROTATION_3D)
	key = animation.track_find_key(arm_track, 0.5, Animation.FIND_MODE_APPROX)
	check("... on the nearest frame", key >= 0 and Quaternion(animation.track_get_key_value(arm_track, key)).is_equal_approx(leaning), key)
	check("... and the pose stays as posed", skeleton.get_bone_pose_rotation(arm).is_equal_approx(leaning), skeleton.get_bone_pose_rotation(arm))
	await act(heli, "set_visible", [true], [true])
	check("a later edit doesn't key it again", history.get_version() - history_before == 1, history.get_version() - history_before)

	# Pausing stops on a frame.
	await at(0.0)
	get_viewport().gui_release_focus()
	await press(KEY_SPACE)
	await frames(5)
	await press(KEY_SPACE)
	var paused_frame: float = ws.get_playhead() * motion.fps
	await frames(3)
	check("pausing stops on a frame", paused_frame > 0.0 and is_equal_approx(paused_frame, round(paused_frame)) and is_equal_approx(ws.get_playhead() * motion.fps, paused_frame), paused_frame)

	# Typing in the Inspector's boxes: each letter is saved, and the box must not be rebuilt for it
	# (the caret went back to the start, so text came out backwards).
	ws.add_subtitle_at_playhead()
	await frames(4)
	var speaker_box := inspector_box("speaker") as LineEdit
	speaker_box.grab_focus()
	speaker_box.select_all()
	await type_text("Tim")
	check("typing in a one-line box keeps the letters in order", speaker_box.text == "Tim", speaker_box.text)
	var text_box := inspector_box("text") as TextEdit
	text_box.grab_focus()
	text_box.select_all()
	await type_text("Hello")
	check("typing in a text box keeps the letters in order", text_box.text == "Hello", text_box.text)
	var line := motion.get_item_count(MotionAnimation.LIST_SUBTITLES) - 1
	check("... and the subtitle has them", motion.get_item_field(MotionAnimation.LIST_SUBTITLES, line, "speaker") == "Tim" and motion.get_item_field(MotionAnimation.LIST_SUBTITLES, line, "text") == "Hello", [motion.get_item_field(MotionAnimation.LIST_SUBTITLES, line, "speaker"), motion.get_item_field(MotionAnimation.LIST_SUBTITLES, line, "text")])
	get_viewport().gui_release_focus()

	# Keys.
	get_viewport().gui_release_focus()
	await press(KEY_K, true)
	check("Shift+K turns Auto Key off", not ws.is_auto_key())
	await press(KEY_K, true)
	check("Shift+K again turns it on", ws.is_auto_key())
	await at(1.0)
	await press(KEY_BRACKETLEFT)
	check("[ makes a time selection held at the playhead with half-second ramps", ws.get_time_selection_times() == PackedFloat64Array([0.5, 1.0, 1.0, 1.5]), ws.get_time_selection_times())
	await at(1.5)
	await press(KEY_BRACKETRIGHT)
	check("] ends the hold at the playhead, the ramp moving with it", ws.get_time_selection_times() == PackedFloat64Array([0.5, 1.0, 1.5, 2.0]), ws.get_time_selection_times())
	await at(0.2)
	await press(KEY_BRACKETLEFT, true)
	check("Shift+[ starts the ramp at the playhead", ws.get_time_selection_times() == PackedFloat64Array([0.2, 1.0, 1.5, 2.0]), ws.get_time_selection_times())
	# Shift+wheel over the timeline: the falloff.
	var tl = EditorInterface.get_base_control().find_children("*", "MotionTimeline", true, false)[0]
	var over: Vector2 = tl.get_global_rect().get_center()
	await wheel(over, MOUSE_BUTTON_WHEEL_UP, true)
	var wider: PackedFloat64Array = ws.get_time_selection_times()
	check("Shift+wheel up widens both ramps, the hold staying", wider[0] < 0.2 - 0.01 and wider[3] >= 2.0 - 0.001 and is_equal_approx(wider[1], 1.0) and is_equal_approx(wider[2], 1.5), wider)
	await wheel(over, MOUSE_BUTTON_WHEEL_DOWN, true)
	await wheel(over, MOUSE_BUTTON_WHEEL_DOWN, true)
	var narrower: PackedFloat64Array = ws.get_time_selection_times()
	check("Shift+wheel down narrows them", narrower[0] > wider[0] + 0.01, [wider, narrower])
	ws.set_time_selection(0.5, 1.0, 1.5, 2.0)
	motion.length = 3.0
	await wheel(over, MOUSE_BUTTON_WHEEL_UP, true, true)
	var ctrl: PackedFloat64Array = ws.get_time_selection_times()
	check("Ctrl+Shift+wheel widens one ramp only", (ctrl[0] < 0.5 - 0.01) != (ctrl[3] > 2.0 + 0.01) and is_equal_approx(ctrl[1], 1.0) and is_equal_approx(ctrl[2], 1.5), ctrl)
	ws.set_time_selection(0.5, 1.0, 1.5, 2.0)
	ws.change_time_selection_falloff(0.3, 0)
	var one_side: PackedFloat64Array = ws.get_time_selection_times()
	check("one side only: the ramp before the hold widens, the one after stays", is_equal_approx(one_side[0], 0.2) and is_equal_approx(one_side[3], 2.0), one_side)
	ws.change_time_selection_falloff(5.0, -1)
	check("the falloff stops at the cutscene's ends", is_equal_approx(ws.get_time_selection_times()[0], 0.0) and is_equal_approx(ws.get_time_selection_times()[3], 3.0), ws.get_time_selection_times())
	motion.length = 2.0
	await press(KEY_BRACKETLEFT, false, true)
	check("Alt+[ clears the time selection", ws.get_time_selection_times().is_empty(), ws.get_time_selection_times())

	# Alt+S smooths the selected element's motion.
	animation = motion.get_animation()
	heli_track = track_of("Heli", Animation.TYPE_POSITION_3D)
	while animation.track_get_key_count(heli_track) > 0:
		animation.track_remove_key(heli_track, 0)
	animation.position_track_insert_key(heli_track, 0.0, Vector3.ZERO)
	animation.position_track_insert_key(heli_track, 1.0, Vector3(0, 2, 0))
	animation.position_track_insert_key(heli_track, 2.0, Vector3.ZERO)
	selection.clear()
	selection.add_node(heli)
	await frames(2)
	get_viewport().gui_release_focus()
	await press(KEY_S, false, true)
	animation = motion.get_animation()
	heli_track = track_of("Heli", Animation.TYPE_POSITION_3D)
	var peak := animation.position_track_interpolate(heli_track, 1.0).y
	check("Alt+S smooths the selected element's motion", peak < 1.9 and peak > 1.0, peak)
	ws.clear_time_selection()
	await at(0.5)
	await press(KEY_H, false, true)
	animation = motion.get_animation()
	heli_track = track_of("Heli", Animation.TYPE_POSITION_3D)
	var stop_from := animation.position_track_interpolate(heli_track, 0.5)
	check("Alt+H stops the selected element for half a second from the playhead", ws.get_time_selection_times().size() == 4 and animation.position_track_interpolate(heli_track, 1.0).is_equal_approx(stop_from) and animation.position_track_interpolate(heli_track, 0.75).is_equal_approx(stop_from), [stop_from, animation.position_track_interpolate(heli_track, 1.0)])
	ws.clear_time_selection()

	# Box selection in the timeline, with the mouse.
	var timeline = EditorInterface.get_base_control().find_children("*", "MotionTimeline", true, false)[0]
	var area: Rect2 = timeline.get_global_rect()
	var corner := area.end - Vector2(40, 40)
	await mouse(corner, true)
	await mouse(corner, false)
	check("a click on empty timeline space selects no keys", timeline.get_selected_key_count() == 0, timeline.get_selected_key_count())
	await mouse(corner, true)
	await drag_to(Vector2(area.position.x + 2, area.position.y + 2))
	await mouse(Vector2(area.position.x + 2, area.position.y + 2), false)
	var boxed: int = timeline.get_selected_key_count()
	check("a box dragged over the keys selects them", boxed > 0, boxed)
	await mouse(corner, true)
	await mouse(corner, false)
	check("a click on empty space deselects them again", timeline.get_selected_key_count() == 0, timeline.get_selected_key_count())
	timeline.select_keys_in_box(Rect2(Vector2(-100000, -100000), Vector2(200000, 200000)), false)
	check("select_keys_in_box selects the same keys", timeline.get_selected_key_count() == boxed, [timeline.get_selected_key_count(), boxed])
	timeline.select_keys_in_box(Rect2(), false)

	# Going to another element clears the time selection; adding one keeps it.
	await at(1.0)
	await press(KEY_BRACKETLEFT)
	selection.clear()
	selection.add_node(skeleton)
	await frames(2)
	check("selecting another element clears the time selection", ws.get_time_selection_times().is_empty(), ws.get_time_selection_times())
	await press(KEY_BRACKETLEFT)
	selection.add_node(heli)
	await frames(2)
	check("adding an element to the selection keeps it", not ws.get_time_selection_times().is_empty(), ws.get_time_selection_times())
	selection.clear()
	await frames(2)
	check("clicking off keeps it", not ws.get_time_selection_times().is_empty(), ws.get_time_selection_times())
	selection.add_node(skeleton)
	await frames(2)
	check("coming back to the same element keeps it", not ws.get_time_selection_times().is_empty(), ws.get_time_selection_times())
	ws.clear_time_selection()

	# A property keyed with the Inspector's key button: the blades on at the start, off at 1 s.
	var blade: Node = heli.get_node("Blade")
	selection.clear()
	selection.add_node(blade)
	EditorInterface.edit_node(blade)
	await frames(2)
	await at(0.0)
	EditorInterface.get_inspector().property_keyed.emit("active", true, false)
	await at(1.0)
	blade.active = false
	EditorInterface.get_inspector().property_keyed.emit("active", false, false)
	await frames(2)
	animation = motion.get_animation()
	var active_track := track_of("Heli/Blade:active", Animation.TYPE_VALUE)
	check("the Inspector's key button keys a property of a node inside an element", active_track >= 0 and animation.track_get_key_count(active_track) == 2, [active_track, animation.track_get_key_count(active_track) if active_track >= 0 else -1])
	await at(0.5)
	var on_before: bool = blade.active
	await at(1.5)
	var off_after: bool = blade.active
	check("the blades are on before the key and off after it", on_before and not off_after, [on_before, off_after])
	EditorInterface.set_main_screen_editor("3D")
	await frames(3)
	check("leaving the tab gives the level its blades back on", blade.active, blade.active)
	_finish()


func _finish() -> void:
	var f := FileAccess.open("res://posing_results.txt", FileAccess.WRITE)
	f.store_string("\\n".join(lines))
	f.close()
	get_tree().quit()
"""


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--temp-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="asosdot-motion-posing-", dir=args.temp_dir) as directory:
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
            f'config_version=5\n[application]\nconfig/name="Motion posing {work.name}"\n'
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
        results_file = project / "posing_results.txt"
        results = results_file.read_text(encoding="utf-8").splitlines() if results_file.exists() else []
        print("\n".join(results), flush=True)
        errors = [line for line in output.splitlines() if "ERROR" in line or "SCRIPT ERROR" in line]
        if errors:
            print("Engine errors:\n" + "\n".join(errors[:40]), flush=True)
        if not results:
            print("No results. The editor's last output:\n" + "\n".join(output.splitlines()[-60:]), flush=True)
        if not results or any(line.startswith("FAIL") for line in results):
            raise RuntimeError("Motion posing checks failed.")
        print("MOTION_POSING_TEST_OK", flush=True)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Check .maa cutscenes and the MotionPlayer, headless (frames at a fixed 60 fps).

MotionAnimation: elements, shots kept in order, subtitles, on/off switches, renaming an
element (track paths and every reference follow), saving as a .maa text file (version,
uid, only what differs from a field's default) and loading it back, a field from a newer
version ignored, and turning an AnimationPlayer animation into a cutscene (Camera3D
current keys become shots, audio tracks become sound clips, an instanced scene becomes one
element).

MotionPlayer: elements found from the context, missing ones left out with their tracks,
owned cameras made and freed, shots cut and glided, a 3D sound riding an element, a
subtitle shown and hidden, switches, the player hidden, the element's own AnimationPlayer
paused, method and Transmit keys firing once, markers, then everything put back and the
screen given back. Skipping (only "fire on skip" tracks fire, a skip marker, the skip
action), stop(), bind(), a camera blend-out, and play_file() in one line."""

from __future__ import annotations

import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

from test_blender_roundtrip import run

TEST = r"""
extends Node3D

var fails := 0
var heard := []
var events := []


func check(p_name: String, p_ok: bool, p_detail: Variant = "") -> void:
	print(("PASS " if p_ok else "FAIL ") + p_name + "  " + str(p_detail))
	if not p_ok:
		fails += 1


func frames(p_count: int) -> void:
	for i in p_count:
		await get_tree().process_frame


func live_camera() -> String:
	var camera := get_viewport().get_camera_3d()
	return String(camera.name) if camera else "<none>"


func make_wav(p_seconds: float) -> AudioStreamWAV:
	var wav := AudioStreamWAV.new()
	wav.format = AudioStreamWAV.FORMAT_16_BITS
	wav.mix_rate = 22050
	var data := PackedByteArray()
	data.resize(int(22050 * p_seconds) * 2)
	wav.data = data
	return wav


func internal_children_of_type(p_node: Node, p_class: String) -> Array:
	var found := []
	for child in p_node.get_children(true):
		if child.is_class(p_class):
			found.append(child)
	return found


func make_motion() -> MotionAnimation:
	var m := MotionAnimation.new()
	m.length = 2.0
	m.add_element(&"Grandma", MotionAnimation.KIND_ACTOR, ^"Grandma")
	m.add_element(&"Lamp", MotionAnimation.KIND_NODE, ^"Lamp")
	m.add_element(&"Receiver", MotionAnimation.KIND_NODE, ^"Receiver")
	var hidden := m.add_element(&"Player", MotionAnimation.KIND_NODE, ^"Player")
	m.set_item_field(MotionAnimation.LIST_ELEMENTS, hidden, &"hide", true)
	for cam in [[&"CamA", Vector3(0, 1, 5)], [&"CamB", Vector3(5, 1, 0)]]:
		var index := m.add_element(cam[0], MotionAnimation.KIND_CAMERA)
		m.set_item_field(MotionAnimation.LIST_ELEMENTS, index, &"source", MotionAnimation.SOURCE_OWNED)
		m.set_item_field(MotionAnimation.LIST_ELEMENTS, index, &"transform", Transform3D(Basis(), cam[1]))
	m.add_element(&"Ghost", MotionAnimation.KIND_NODE, ^"NoSuchNode")

	var anim := m.animation
	var t := anim.add_track(Animation.TYPE_POSITION_3D)
	anim.track_set_path(t, ^"Grandma")
	anim.position_track_insert_key(t, 0.0, Vector3.ZERO)
	anim.position_track_insert_key(t, 1.0, Vector3(2, 0, 0))
	var b := anim.add_track(Animation.TYPE_ROTATION_3D)
	anim.track_set_path(b, ^"Grandma/Skeleton3D:Hand")
	anim.rotation_track_insert_key(b, 0.0, Quaternion())
	anim.rotation_track_insert_key(b, 1.0, Quaternion(Vector3.UP, PI / 2))
	var mt := anim.add_track(Animation.TYPE_METHOD)
	anim.track_set_path(mt, ^"Receiver")
	anim.track_insert_key(mt, 0.5, {"method": &"receive", "args": [1]})
	anim.track_insert_key(mt, 1.5, {"method": &"receive", "args": [2]})
	anim.track_insert_key(mt, 2.0, {"method": &"receive", "args": [9]})
	var g := anim.add_track(Animation.TYPE_POSITION_3D)
	anim.track_set_path(g, ^"Ghost")
	anim.position_track_insert_key(g, 0.0, Vector3.ONE)
	var tt := anim.add_track(Animation.TYPE_TRANSMIT)
	anim.track_set_path(tt, ^".")
	anim.track_insert_key(tt, 0.25, {"channel": &"cut", "arguments": [3]})
	anim.add_marker(&"beat", 1.0)

	m.add_shot(1.0, &"CamB", 0.5)
	m.add_shot(0.0, &"CamA")
	m.add_subtitle(0.5, 1.0, "Who's there?", "Grandma")
	m.set_switch_key(&"Lamp", 0.8, false)
	m.set_switch_key(&"Lamp", 1.8, true)
	var clip := m.add_sound(0.2, make_wav(1.0), &"Grandma")
	m.set_item_field(MotionAnimation.LIST_SOUNDS, clip, &"offset", Vector3(0, 2, 0))
	m.set_item_field(MotionAnimation.LIST_SOUNDS, clip, &"volume_db", -6.0)
	return m


func _ready() -> void:
	GlobalTransmit.listen(&"cut", func(n): heard.append(n))

	# --- The resource ---
	var m := make_motion()
	check("shots are kept in time order", m.get_item_field(MotionAnimation.LIST_SHOTS, 0, &"camera") == &"CamA" and m.get_item_field(MotionAnimation.LIST_SHOTS, 1, &"camera") == &"CamB")
	check("the shot at a time, and where it ends", m.get_shot_at(0.4) == 0 and m.get_shot_at(1.2) == 1 and is_equal_approx(m.get_shot_end(0), 1.0) and is_equal_approx(m.get_shot_end(1), 2.0))
	check("the subtitle at a time", m.get_subtitle_at(0.4) == -1 and m.get_subtitle_at(0.7) == 0 and m.get_subtitle_at(1.6) == -1)
	var lamp_lane := m.find_switch(&"Lamp")
	check("a switch lane is off then on again", m.get_switch_state(lamp_lane, 0.5) == -1 and m.get_switch_state(lamp_lane, 1.0) == 0 and m.get_switch_state(lamp_lane, 1.9) == 1)
	check("a track belongs to the element its path starts with", m.get_track_element(1) == &"Grandma" and m.get_track_element(5) == &"")
	check("an element's name has to be unique and usable in a path", m.add_element(&"Grandma") == -1 and m.add_element(&"a/b") == -1)
	check("the end of a sound clip comes from its stream", is_equal_approx(m.get_sound_end(0), 1.2), m.get_sound_end(0))

	var renamed := make_motion()
	renamed.fire_on_skip = PackedStringArray(["Grandma"])
	renamed.rename_element(renamed.find_element(&"Grandma"), &"Nana")
	check("renaming an element renames its tracks", renamed.animation.track_get_path(1) == ^"Nana/Skeleton3D:Hand" and renamed.animation.track_get_path(0) == ^"Nana", renamed.animation.track_get_path(1))
	check("renaming an element renames what points at it", renamed.get_item_field(MotionAnimation.LIST_SOUNDS, 0, &"attach") == &"Nana" and renamed.find_switch(&"Lamp") >= 0 and renamed.fire_on_skip[0] == "Nana")

	check(".maa is a MotionAnimation file", ResourceLoader.get_recognized_extensions_for_type("MotionAnimation").has("maa") and ResourceSaver.get_recognized_extensions(m).has("maa"))
	var err := ResourceSaver.save(m, "res://cut.maa")
	var text := FileAccess.get_file_as_string("res://cut.maa")
	check("it saves as text", err == OK and text.begins_with("[gd_resource type=\"MotionAnimation\""), text.substr(0, 80))
	check("the file says which version wrote it", text.contains("maa_version = 1"))
	check("fields are saved by name", text.contains("shots/0/camera = &\"CamA\"") and text.contains("sounds/0/offset = Vector3(0, 2, 0)"))
	check("a field at its default isn't written", not text.contains("sounds/0/pitch_scale") and not text.contains("elements/0/restore"))
	check("ResourceLoader knows the type without loading it", ResourceLoader.exists("res://cut.maa", "MotionAnimation"))

	var loaded: MotionAnimation = ResourceLoader.load("res://cut.maa", "", ResourceLoader.CACHE_MODE_IGNORE)
	check("it loads back", loaded != null and loaded.get_element_names() == m.get_element_names(), loaded.get_element_names() if loaded else null)
	if loaded:
		check("lists load back", loaded.get_item_count(MotionAnimation.LIST_SHOTS) == 2 and loaded.get_item_field(MotionAnimation.LIST_SOUNDS, 0, &"offset") == Vector3(0, 2, 0) and loaded.get_item_field(MotionAnimation.LIST_SUBTITLES, 0, &"text") == "Who's there?")
		check("switches load back", loaded.get_switch_state(loaded.find_switch(&"Lamp"), 1.0) == 0 and loaded.get_switch_state(loaded.find_switch(&"Lamp"), 1.9) == 1)
		check("the sound's stream loads back", loaded.get_item_field(MotionAnimation.LIST_SOUNDS, 0, &"stream") is AudioStreamWAV)
		check("the animation loads back", loaded.animation.get_track_count() == m.animation.get_track_count() and loaded.animation.track_get_path(1) == ^"Grandma/Skeleton3D:Hand" and loaded.animation.has_marker(&"beat"))
		check("the element's other fields load back", loaded.get_item_field(MotionAnimation.LIST_ELEMENTS, loaded.find_element(&"CamB"), &"transform") == Transform3D(Basis(), Vector3(5, 1, 0)) and loaded.get_item_field(MotionAnimation.LIST_ELEMENTS, 3, &"hide") == true)

	var future := text.replace("sounds/0/offset", "sounds/0/future_field = 3\nsounds/0/offset")
	var f := FileAccess.open("res://future.maa", FileAccess.WRITE)
	f.store_string(future)
	f.close()
	var future_loaded: MotionAnimation = ResourceLoader.load("res://future.maa", "", ResourceLoader.CACHE_MODE_IGNORE)
	check("a field from a newer version is left out", future_loaded != null and future_loaded.get_item_count(MotionAnimation.LIST_SOUNDS) == 1 and future_loaded.get_item_field(MotionAnimation.LIST_SOUNDS, 0, &"offset") == Vector3(0, 2, 0))

	# --- The level ---
	var level := Node3D.new()
	level.name = "Level"
	add_child(level)
	var grandma := Node3D.new()
	grandma.name = "Grandma"
	level.add_child(grandma)
	var skeleton := Skeleton3D.new()
	skeleton.name = "Skeleton3D"
	grandma.add_child(skeleton)
	skeleton.add_bone("Hips")
	skeleton.add_bone("Hand")
	skeleton.set_bone_parent(1, 0)
	var own := AnimationPlayer.new()
	own.name = "OwnAnimations"
	grandma.add_child(own)
	var lamp := Node3D.new()
	lamp.name = "Lamp"
	level.add_child(lamp)
	var receiver := preload("res://receiver.gd").new()
	receiver.name = "Receiver"
	level.add_child(receiver)
	var body := Node3D.new()
	body.name = "Player"
	level.add_child(body)
	var eyes := Camera3D.new()
	eyes.name = "Eyes"
	body.add_child(eyes)
	eyes.make_current()

	var player := MotionPlayer.new()
	player.motion = m
	level.add_child(player)
	player.started.connect(func(): events.append("started"))
	player.finished.connect(func(skipped): events.append(["finished", skipped]))
	player.stopped.connect(func(): events.append("stopped"))
	player.shot_changed.connect(func(index, camera): events.append(["shot", index, String(camera.name) if camera else ""]))
	player.subtitle_shown.connect(func(text, speaker, duration): events.append(["sub", text, speaker, snappedf(duration, 0.05)]))
	player.subtitle_hidden.connect(func(): events.append("sub_hidden"))
	player.marker_reached.connect(func(marker): events.append(["marker", marker]))

	player.play()
	check("it starts", events.has("started") and player.is_playing())
	check("an element that isn't in the level is left out", player.get_missing_elements() == PackedStringArray(["Ghost"]), player.get_missing_elements())
	check("the element's own AnimationPlayer is paused", not own.active)
	check("the hidden element is hidden", not body.visible)
	check("the first shot cuts in", live_camera() == "CamA", live_camera())
	var cam_a := player.get_element_node(&"CamA") as Camera3D
	check("an owned camera is made where the cutscene puts it", cam_a != null and cam_a.global_position.is_equal_approx(Vector3(0, 1, 5)))

	await frames(18) # 0.3 s
	check("a Transmit key fires", heard == [3], heard)
	var sound_players := internal_children_of_type(grandma, "AudioStreamPlayer3D")
	check("a 3D sound plays on its element", sound_players.size() == 1 and (sound_players[0] as Node3D).global_position.is_equal_approx(grandma.global_position + Vector3(0, 2, 0)) and is_equal_approx((sound_players[0] as AudioStreamPlayer3D).volume_db, -6.0), sound_players)

	await frames(18) # 0.6 s
	check("a method key fires once", receiver.received == [1], receiver.received)
	check("the element moves", grandma.position.x > 1.1 and grandma.position.x < 1.25, grandma.position)
	check("the bone turns", skeleton.get_bone_pose_rotation(1).get_angle() > 0.5, skeleton.get_bone_pose_rotation(1).get_angle())
	check("the subtitle shows with what's left of it", events.has(["sub", "Who's there?", "Grandma", 1.0]), events)
	if sound_players.size() == 1:
		check("the sound follows its element", (sound_players[0] as Node3D).global_position.is_equal_approx(grandma.global_position + Vector3(0, 2, 0)))

	await frames(18) # 0.9 s
	check("a switch turns its element off", not lamp.visible)

	await frames(9) # 1.05 s
	check("a marker is reached", events.has(["marker", &"beat"]), events)
	check("the cut to the next shot", events.has(["shot", 1, "CamB"]))
	check("a shot with a blend glides", live_camera() == "BlendCamera", live_camera())

	await frames(33) # 1.6 s
	check("the glide lands on its camera", live_camera() == "CamB", live_camera())
	check("the second method key fires", receiver.received == [1, 2], receiver.received)
	check("the subtitle is hidden when it ends", events.has("sub_hidden"))
	check("the sound has ended", internal_children_of_type(grandma, "AudioStreamPlayer3D").filter(func(n): return not n.is_queued_for_deletion()).is_empty())

	await frames(18) # 1.9 s
	check("a switch turns its element back on", lamp.visible)

	await frames(12) # 2.1 s
	check("it finishes once", events.count(["finished", false]) == 1, events)
	check("a key at the very end fires", receiver.received == [1, 2, 9], receiver.received)
	check("the screen goes back to the game's camera", live_camera() == "Eyes", live_camera())
	check("what it moved is put back", grandma.position == Vector3.ZERO and skeleton.get_bone_pose_rotation(1).is_equal_approx(Quaternion()), [grandma.position, skeleton.get_bone_pose_rotation(1)])
	check("what it paused and hid is put back", own.active and body.visible and lamp.visible)
	check("method keys fired only once each", receiver.received == [1, 2, 9], receiver.received)
	await frames(2)
	check("what the cutscene owned is gone", level.get_children(true).filter(func(n): return String(n.name).begins_with("MotionStage")).is_empty() and not is_instance_valid(cam_a))
	check("no sound is left on the element", internal_children_of_type(grandma, "AudioStreamPlayer3D").is_empty())

	# --- Skipping ---
	m.fire_on_skip = PackedStringArray(["Receiver"])
	receiver.received.clear()
	events.clear()
	player.play()
	await frames(6)
	player.skip()
	check("skipping fires the keys of a fire-on-skip track, and the end's", receiver.received == [1, 2, 9], receiver.received)
	check("skipping finishes as skipped", events.has(["finished", true]) and not player.is_active(), events)
	check("skipping gives the screen back", live_camera() == "Eyes")
	check("skipping puts things back", grandma.position == Vector3.ZERO and own.active and body.visible)

	m.fire_on_skip = PackedStringArray()
	m.animation.add_marker(&"skip", 1.2)
	receiver.received.clear()
	events.clear()
	player.play()
	await frames(6)
	player.skip()
	check("a skip marker is where a skip lands", player.is_playing() and is_equal_approx(snappedf(player.get_time(), 0.01), 1.2), player.get_time())
	check("keys a skip passes don't fire", receiver.received.is_empty(), receiver.received)
	await frames(54)
	check("after a skip marker the cutscene plays on", receiver.received == [2, 9] and events.has(["finished", false]), [receiver.received, events])
	m.animation.remove_marker(&"skip")

	events.clear()
	player.play()
	await frames(6)
	var press := InputEventAction.new()
	press.action = &"ui_cancel"
	press.pressed = true
	Input.parse_input_event(press)
	await frames(2)
	var release := InputEventAction.new()
	release.action = &"ui_cancel"
	Input.parse_input_event(release)
	check("the skip action skips", events.has(["finished", true]), events)

	# --- stop() ---
	events.clear()
	player.play()
	await frames(30)
	player.stop()
	check("stop() puts things back at once", events.has("stopped") and grandma.position == Vector3.ZERO and live_camera() == "Eyes" and not lamp.visible == false)

	# --- bind() ---
	var stand_in := Node3D.new()
	stand_in.name = "StandIn"
	level.add_child(stand_in)
	var stand_skeleton := Skeleton3D.new()
	stand_skeleton.name = "Skeleton3D"
	stand_in.add_child(stand_skeleton)
	stand_skeleton.add_bone("Hips")
	stand_skeleton.add_bone("Hand")
	player.bind(&"Grandma", stand_in)
	player.play()
	await frames(36)
	check("a bound node takes an element's place", stand_in.position.x > 1.0 and grandma.position == Vector3.ZERO, [stand_in.position, grandma.position])
	player.stop()
	player.clear_bindings()

	# --- Blend out ---
	events.clear()
	player.camera_blend_out = 0.25
	player.play(1.9)
	await frames(9)
	check("blending out glides back to the game's camera", player.get_state() == MotionPlayer.STATE_BLENDING_OUT and live_camera() == "BlendCamera" and not events.has(["finished", false]), [player.get_state(), live_camera()])
	await frames(18)
	check("it finishes when the glide lands", events.has(["finished", false]) and live_camera() == "Eyes", [events, live_camera()])
	player.camera_blend_out = 0.0

	# --- One line ---
	receiver.received.clear()
	var one := MotionPlayer.play_file("res://cut.maa", level)
	check("play_file() gives back the player", one is MotionPlayer)
	var skipped = await one.finished
	check("play_file() plays it to the end", skipped == false and receiver.received == [1, 2, 9], receiver.received)
	await frames(2)
	check("play_file()'s player frees itself", not is_instance_valid(one))
	check("the screen is the game's again", live_camera() == "Eyes")

	# --- From an AnimationPlayer ---
	var outro := Node3D.new()
	outro.name = "Outro"
	level.add_child(outro)
	var cam_x := Camera3D.new()
	cam_x.name = "CamX"
	outro.add_child(cam_x)
	var cam_y := Camera3D.new()
	cam_y.name = "CamY"
	outro.add_child(cam_y)
	var speaker := AudioStreamPlayer3D.new()
	speaker.name = "Speaker"
	speaker.unit_size = 3.0
	outro.add_child(speaker)
	var actor := Node3D.new()
	actor.name = "Body"
	actor.scene_file_path = "res://body.tscn"
	outro.add_child(actor)
	var actor_skeleton := Skeleton3D.new()
	actor_skeleton.name = "Skel"
	actor.add_child(actor_skeleton)
	actor_skeleton.add_bone("Hips")
	var source := Animation.new()
	source.length = 3.0
	var c1 := source.add_track(Animation.TYPE_VALUE)
	source.track_set_path(c1, ^"CamX:current")
	source.track_insert_key(c1, 0.0, true)
	source.track_insert_key(c1, 1.0, false)
	var c2 := source.add_track(Animation.TYPE_VALUE)
	source.track_set_path(c2, ^"CamY:current")
	source.track_insert_key(c2, 1.0, true)
	var au := source.add_track(Animation.TYPE_AUDIO)
	source.track_set_path(au, ^"Speaker")
	source.audio_track_insert_key(au, 0.5, make_wav(0.5))
	var bone := source.add_track(Animation.TYPE_ROTATION_3D)
	source.track_set_path(bone, ^"Body/Skel:Hips")
	source.rotation_track_insert_key(bone, 0.0, Quaternion())
	var say := source.add_track(Animation.TYPE_METHOD)
	source.track_set_path(say, ^".")
	source.track_insert_key(say, 2.0, {"method": &"finish", "args": []})
	var anim_player := AnimationPlayer.new()
	outro.add_child(anim_player)
	var imported := MotionAnimation.new()
	err = imported.import_animation(source, outro, level)
	check("an animation is turned into a cutscene", err == OK and is_equal_approx(imported.length, 3.0))
	check("cameras cut by \"current\" keys become shots", imported.get_item_count(MotionAnimation.LIST_SHOTS) == 2 and imported.get_item_field(MotionAnimation.LIST_SHOTS, 1, &"camera") == &"CamY")
	check("audio tracks become sound clips with the player's settings", imported.get_item_count(MotionAnimation.LIST_SOUNDS) == 1 and imported.get_item_field(MotionAnimation.LIST_SOUNDS, 0, &"attach") == &"Speaker" and is_equal_approx(imported.get_item_field(MotionAnimation.LIST_SOUNDS, 0, &"unit_size"), 3.0))
	var paths := []
	for i in imported.animation.get_track_count():
		paths.append(String(imported.animation.track_get_path(i)))
	check("tracks start with their element's name", paths == ["Body/Skel:Hips", "Outro"], paths)
	var body_index := imported.find_element(&"Body")
	check("an instanced scene is one element, an actor", body_index >= 0 and imported.get_item_field(MotionAnimation.LIST_ELEMENTS, body_index, &"kind") == MotionAnimation.KIND_ACTOR and imported.get_item_field(MotionAnimation.LIST_ELEMENTS, body_index, &"path") == ^"Outro/Body")
	check("cameras are camera elements", imported.get_item_field(MotionAnimation.LIST_ELEMENTS, imported.find_element(&"CamX"), &"kind") == MotionAnimation.KIND_CAMERA)

	GlobalTransmit.clear_channel(&"cut")
	print("MOTION_PLAYER fails=%d" % fails)
	get_tree().quit()
"""

RECEIVER = """extends Node

var received := []


func receive(a = null) -> void:
	received.append(a)
"""


# Saves the .maa from inside the editor, as the Motion tools do, then closes it.
EDITOR_SAVE = """@tool
extends EditorPlugin

var lines := []


func _enter_tree() -> void:
	_run.call_deferred()


func frames(p_count: int) -> void:
	for i in p_count:
		await get_tree().process_frame


func _run() -> void:
	# A first launch scans the project before scenes can open.
	for i in 600:
		if not EditorInterface.get_resource_filesystem().is_scanning():
			break
		await get_tree().process_frame
	var motion := ResourceLoader.load("res://cut.maa", "", ResourceLoader.CACHE_MODE_IGNORE)
	ResourceSaver.save(motion, "res://cut.maa")

	# The AnimationPlayer inspector's "Save as Cutscene (.maa)..." button, clicked through.
	EditorInterface.open_scene_from_path("res://outro.tscn")
	for i in 300:
		if EditorInterface.get_edited_scene_root():
			break
		await get_tree().process_frame
	await frames(5)
	var root := EditorInterface.get_edited_scene_root()
	EditorInterface.edit_node(root.get_node("AnimationPlayer"))
	await frames(10)
	var buttons := EditorInterface.get_inspector().find_children("*", "MenuButton", true, false).filter(func(b): return b.text.begins_with("Save as Cutscene"))
	lines.append("button=%d" % buttons.size())
	if buttons.is_empty():
		var inspector := EditorInterface.get_inspector()
		lines.append("editing=%s" % [inspector.get_edited_object()])
		lines.append("texts=%s" % [inspector.find_children("*", "Button", true, false).map(func(b): return b.text).filter(func(t): return t != "")])
	if buttons.size() == 1:
		var popup: PopupMenu = buttons[0].get_popup()
		popup.about_to_popup.emit()
		lines.append("items=%d:%s" % [popup.item_count, popup.get_item_text(0)])
		popup.id_pressed.emit(0)
		await frames(2)
		var dialogs := EditorInterface.get_base_control().find_children("*", "EditorFileDialog", true, false).filter(func(d): return d.visible)
		lines.append("dialog=%d" % dialogs.size())
		if dialogs.size() >= 1:
			dialogs[0].file_selected.emit("res://outro_cut.maa")
			dialogs[0].hide()
	await frames(2)
	var cut = ResourceLoader.load("res://outro_cut.maa", "", ResourceLoader.CACHE_MODE_IGNORE)
	if cut:
		lines.append("shots=%d:%s,%s" % [cut.get_item_count(MotionAnimation.LIST_SHOTS), cut.get_item_field(MotionAnimation.LIST_SHOTS, 0, &"camera"), cut.get_item_field(MotionAnimation.LIST_SHOTS, 1, &"camera")])
		lines.append("path=%s" % cut.get_item_field(MotionAnimation.LIST_ELEMENTS, cut.find_element(&"CamB"), &"path"))
		lines.append("stage=%s" % cut.stage_scene)
	else:
		lines.append("shots=none")
	var f := FileAccess.open("res://editor_results.txt", FileAccess.WRITE)
	f.store_string("\\n".join(lines))
	f.close()
	get_tree().quit()
"""

OUTRO_SCENE = """[gd_scene load_steps=3 format=3]

[sub_resource type="Animation" id="Animation_outro"]
resource_name = "outro"
length = 2.0
tracks/0/type = "value"
tracks/0/imported = false
tracks/0/enabled = true
tracks/0/path = NodePath("CamA:current")
tracks/0/interp = 1
tracks/0/loop_wrap = true
tracks/0/keys = {
"times": PackedFloat32Array(0, 1),
"transitions": PackedFloat32Array(1, 1),
"update": 1,
"values": [true, false]
}
tracks/1/type = "value"
tracks/1/imported = false
tracks/1/enabled = true
tracks/1/path = NodePath("CamB:current")
tracks/1/interp = 1
tracks/1/loop_wrap = true
tracks/1/keys = {
"times": PackedFloat32Array(1),
"transitions": PackedFloat32Array(1),
"update": 1,
"values": [true]
}

[sub_resource type="AnimationLibrary" id="AnimationLibrary_outro"]
_data = {
&"outro": SubResource("Animation_outro")
}

[node name="Outro" type="Node3D"]

[node name="CamA" type="Camera3D" parent="."]

[node name="CamB" type="Camera3D" parent="."]

[node name="AnimationPlayer" type="AnimationPlayer" parent="."]
libraries = {
&"": SubResource("AnimationLibrary_outro")
}
"""


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--temp-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="asosdot-motion-", dir=args.temp_dir) as directory:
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
        (project / "test.gd").write_text(TEST, encoding="utf-8")
        (project / "receiver.gd").write_text(RECEIVER, encoding="utf-8")
        (project / "main.tscn").write_text(
            '[gd_scene load_steps=2 format=3]\n\n[ext_resource type="Script" path="res://test.gd" id="1"]\n\n'
            '[node name="Main" type="Node3D"]\nscript = ExtResource("1")\n',
            encoding="utf-8",
        )
        (project / "project.godot").write_text(
            f'config_version=5\n[application]\nconfig/name="Motion {work.name}"\nrun/main_scene="res://main.tscn"\n',
            encoding="utf-8",
        )
        command = [str(isolated), "--headless", "--fixed-fps", "60", "--path", str(project)]
        try:
            run(command, "MOTION_PLAYER fails=0", work)
        finally:
            log = work / "MOTION_PLAYER fails=0.log"
            if log.exists():
                text = log.read_text(encoding="utf-8", errors="replace")
                print("\n".join(line for line in text.splitlines() if line.startswith(("PASS", "FAIL"))), flush=True)
        # The editor gives a .maa a uid when it scans the project, as it does a .tres: the text
        # format writes it into the file. (A game never has the editor's file system, so a .maa
        # or .tres a game saves has none.)
        header_before = (project / "cut.maa").read_text(encoding="utf-8").splitlines()[0]
        plugin = project / "addons" / "maa_uid"
        plugin.mkdir(parents=True)
        (plugin / "plugin.cfg").write_text(
            '[plugin]\nname="maa uid"\ndescription=""\nauthor=""\nversion="1"\nscript="plugin.gd"\n', encoding="utf-8"
        )
        (plugin / "plugin.gd").write_text(EDITOR_SAVE, encoding="utf-8")
        (project / "outro.tscn").write_text(OUTRO_SCENE, encoding="utf-8")
        with (project / "project.godot").open("a", encoding="utf-8") as settings:
            settings.write('\n[editor_plugins]\nenabled=PackedStringArray("res://addons/maa_uid/plugin.cfg")\n')
        subprocess.run(
            [str(isolated), "--headless", "--editor", "--path", str(project)],
            cwd=work,
            capture_output=True,
            timeout=180,
        )
        header = (project / "cut.maa").read_text(encoding="utf-8").splitlines()[0]
        uid_ok = 'uid="uid://' not in header_before and 'uid="uid://' in header
        print(("PASS" if uid_ok else "FAIL") + " the editor gives a .maa a uid  " + header, flush=True)
        uid_file_ok = not (project / "cut.maa.uid").exists()
        print(("PASS" if uid_file_ok else "FAIL") + " the uid is in the file, not a .uid file beside it", flush=True)
        results = (
            (project / "editor_results.txt").read_text(encoding="utf-8").splitlines()
            if (project / "editor_results.txt").exists()
            else []
        )
        expected = ["button=1", "items=1:outro", "dialog=1", "shots=2:CamA,CamB", "path=CamB", "stage=res://outro.tscn"]
        for want in expected:
            print(
                ("PASS" if want in results else "FAIL") + " AnimationPlayer inspector, Save as Cutscene: " + want,
                flush=True,
            )
        if not (uid_ok and uid_file_ok) or any(want not in results for want in expected):
            raise RuntimeError(f"Editor checks failed: {results}")
        print("MOTION_PLAYER_TEST_OK", flush=True)


if __name__ == "__main__":
    main()

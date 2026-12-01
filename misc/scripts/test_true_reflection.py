#!/usr/bin/env python3
"""Check True Reflection: a flat surface whose material has it on mirrors the real scene,
at the right place, without what lies behind the mirror, and objects can be kept out of
reflections or shown only in them. Renders, so it needs a GPU: run it with the editor
binary, not --headless, on Forward+ (the only renderer with the pass):
  python misc/scripts/test_true_reflection.py --engine bin/asosdot.windows.editor.x86_64.console.exe --rendering-driver d3d12
and again with --rendering-driver vulkan."""

from __future__ import annotations

import argparse
import shutil
import tempfile
from pathlib import Path

from test_blender_roundtrip import run

TEST = r"""
extends Node3D

var fails := 0
var camera: Camera3D
var floor_mesh: MeshInstance3D
var floor_material: StandardMaterial3D
var subject: MeshInstance3D
var under: MeshInstance3D


func check(p_name: String, p_ok: bool, p_detail: Variant = "") -> void:
	print(("PASS " if p_ok else "FAIL ") + p_name + "  " + str(p_detail))
	if not p_ok:
		fails += 1


func grab() -> Image:
	for i in 4:
		await get_tree().process_frame
	await RenderingServer.frame_post_draw
	return get_viewport().get_texture().get_image()


# How much of p_channel (0 red, 2 blue) stands out over the other two, summed over
# a square around a world point's pixel.
func colour_at(p_image: Image, p_world: Vector3, p_channel: int, p_radius: int = 6) -> float:
	var centre := camera.unproject_position(p_world)
	var total := 0.0
	for y in range(int(centre.y) - p_radius, int(centre.y) + p_radius + 1):
		for x in range(int(centre.x) - p_radius, int(centre.x) + p_radius + 1):
			if x < 0 or y < 0 or x >= p_image.get_width() or y >= p_image.get_height():
				continue
			var c := p_image.get_pixel(x, y)
			var v := [c.r, c.g, c.b]
			var others := 0.0
			for k in 3:
				if k != p_channel:
					others += v[k]
			total += maxf(0.0, v[p_channel] - others * 0.5)
	return total


func glowing(p_color: Color, p_size: Vector3, p_position: Vector3) -> MeshInstance3D:
	var mesh := BoxMesh.new()
	mesh.size = p_size
	var material := StandardMaterial3D.new()
	material.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	material.albedo_color = p_color
	mesh.material = material
	var mi := MeshInstance3D.new()
	mi.mesh = mesh
	mi.position = p_position
	add_child(mi)
	return mi


func _ready() -> void:
	var env := Environment.new()
	env.background_mode = Environment.BG_COLOR
	env.background_color = Color.BLACK
	env.ambient_light_source = Environment.AMBIENT_SOURCE_COLOR
	env.ambient_light_color = Color.BLACK
	env.reflected_light_source = Environment.REFLECTION_SOURCE_BG
	env.tonemap_mode = Environment.TONE_MAPPER_LINEAR
	var world_env := WorldEnvironment.new()
	world_env.environment = env
	add_child(world_env)

	camera = Camera3D.new()
	camera.position = Vector3(0, 1.5, 4)
	add_child(camera)
	camera.look_at(Vector3(0, 0.3, 0))
	camera.make_current()

	# A perfect mirror for a floor: metallic, smooth, white, so all it shows is
	# what it reflects.
	var plane := PlaneMesh.new()
	plane.size = Vector2(12, 12)
	floor_material = StandardMaterial3D.new()
	floor_material.albedo_color = Color.WHITE
	floor_material.metallic = 1.0
	floor_material.roughness = 0.0
	plane.material = floor_material
	floor_mesh = MeshInstance3D.new()
	floor_mesh.mesh = plane
	add_child(floor_mesh)

	subject = glowing(Color(1, 0, 0), Vector3(1, 1, 1), Vector3(0, 0.6, -1))
	# Below the floor, so behind the mirror: never part of the reflection. Its
	# mirror image would sit in front of the floor near the camera.
	under = glowing(Color(0, 0, 1), Vector3(0.6, 0.3, 0.6), Vector3(1.2, -0.35, 1.5))
	run.call_deferred()


func run() -> void:
	var direct_point := Vector3(0, 0.6, -1)
	var mirror_point := Vector3(0, -0.6, -1)
	var beside_point := Vector3(1.6, -0.6, -1)
	var under_mirror_point := Vector3(1.2, 0.35, 1.5)

	# --- Off: the floor reflects only the black background. --------------------
	var off := await grab()
	var direct := colour_at(off, direct_point, 0)
	var off_reflection := colour_at(off, mirror_point, 0)
	check("the box is seen directly", direct > 10.0, direct)
	check("without True Reflection the floor shows no box", off_reflection < direct * 0.05, [off_reflection, direct])

	# --- On. ---------------------------------------------------------------------
	floor_material.true_reflection_enabled = true
	var on := await grab()
	var reflection := colour_at(on, mirror_point, 0)
	var beside := colour_at(on, beside_point, 0)
	check("with True Reflection the floor mirrors the box", reflection > direct * 0.4, [reflection, direct])
	check("at its mirror image, not beside it", beside < reflection * 0.1, [beside, reflection])
	var under_blue := colour_at(on, under_mirror_point, 2)
	check("what is behind the mirror is clipped away", under_blue < 1.0, under_blue)
	check("the directly seen box is unchanged", absf(colour_at(on, direct_point, 0) - direct) < direct * 0.1, [colour_at(on, direct_point, 0), direct])

	# --- Exclusions. ---------------------------------------------------------------
	subject.true_reflection_visibility = GeometryInstance3D.TRUE_REFLECTION_VISIBILITY_HIDDEN
	var hidden := await grab()
	check("Hidden: still seen directly", colour_at(hidden, direct_point, 0) > direct * 0.9, colour_at(hidden, direct_point, 0))
	check("Hidden: gone from the reflection", colour_at(hidden, mirror_point, 0) < reflection * 0.05, colour_at(hidden, mirror_point, 0))

	subject.true_reflection_visibility = GeometryInstance3D.TRUE_REFLECTION_VISIBILITY_ONLY
	var only := await grab()
	check("Only In Reflections: not seen directly", colour_at(only, direct_point, 0) < direct * 0.05, colour_at(only, direct_point, 0))
	check("Only In Reflections: still in the reflection", colour_at(only, mirror_point, 0) > reflection * 0.8, colour_at(only, mirror_point, 0))
	subject.true_reflection_visibility = GeometryInstance3D.TRUE_REFLECTION_VISIBILITY_VISIBLE

	# --- Roughness blurs it: the peak drops and the light spreads out. -----------
	floor_material.roughness = 0.5
	var rough := await grab()
	# Just past the side of the reflected box: dark when sharp, lit when blurred.
	var edge_point := Vector3(0.8, -0.6, -1)
	var sharp_edge := colour_at(on, edge_point, 0, 2)
	var rough_edge := colour_at(rough, edge_point, 0, 2)
	check("a rough floor blurs the reflection", rough_edge > sharp_edge + 1.0 and colour_at(rough, mirror_point, 0) > 0.0, [rough_edge, sharp_edge])
	floor_material.roughness = 0.0

	# --- A curved surface gets a live cubemap. -------------------------------------
	# A chrome ball with a coloured box on each side: each colour must show on the
	# side of the ball that faces it. The floor stays a mirror meanwhile, which
	# also checks flat and curved reflections together.
	var sphere_mesh := SphereMesh.new()
	var sphere_material := floor_material.duplicate()
	sphere_mesh.material = sphere_material
	var sphere := MeshInstance3D.new()
	sphere.mesh = sphere_mesh
	var ball := Vector3(-1.8, 0.8, 0.0)
	sphere.position = ball
	add_child(sphere)
	var green := glowing(Color(0, 1, 0), Vector3(1, 1, 1), ball + Vector3(3, 0, 0))
	var blue := glowing(Color(0, 0, 1), Vector3(1, 1, 1), ball + Vector3(0, 3, 0))
	# Where the ball's normal points right, up and left, as the camera sees them.
	var to_camera := (camera.global_position - ball).normalized()
	var right_side := ball + (Vector3.RIGHT + to_camera).normalized() * 0.5
	var top_side := ball + (Vector3.UP + to_camera).normalized() * 0.5
	var left_side := ball + (Vector3.LEFT + to_camera).normalized() * 0.5
	sphere_material.true_reflection_enabled = false
	var ball_off := await grab()
	sphere_material.true_reflection_enabled = true
	var ball_on := await grab()
	var green_right := colour_at(ball_on, right_side, 1, 3)
	var blue_top := colour_at(ball_on, top_side, 2, 3)
	check("without it the ball shows no box", colour_at(ball_off, right_side, 1, 3) < 1.0 and colour_at(ball_off, top_side, 2, 3) < 1.0, [colour_at(ball_off, right_side, 1, 3), colour_at(ball_off, top_side, 2, 3)])
	check("a curved surface reflects what is beside it", green_right > 5.0, green_right)
	check("and what is above it", blue_top > 5.0, blue_top)
	check("each on the side facing it", colour_at(ball_on, left_side, 1, 3) < green_right * 0.1, [colour_at(ball_on, left_side, 1, 3), green_right])
	check("the floor still mirrors the box alongside", colour_at(ball_on, mirror_point, 0) > reflection * 0.8, colour_at(ball_on, mirror_point, 0))

	# An eyeball: solid parts inside the reflecting shell must not block its view.
	var inner_mesh := SphereMesh.new()
	inner_mesh.radius = 0.4
	inner_mesh.height = 0.8
	var inner_material := StandardMaterial3D.new()
	inner_material.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	inner_material.albedo_color = Color(1, 1, 1)
	inner_material.cull_mode = BaseMaterial3D.CULL_DISABLED
	inner_mesh.material = inner_material
	var inner := MeshInstance3D.new()
	inner.mesh = inner_mesh
	inner.position = ball
	add_child(inner)
	var eye := await grab()
	check("an iris inside the eye doesn't block its reflection", colour_at(eye, right_side, 1, 3) > green_right * 0.8, [colour_at(eye, right_side, 1, 3), green_right])

	# Hidden objects stay out of curved reflections too.
	green.true_reflection_visibility = GeometryInstance3D.TRUE_REFLECTION_VISIBILITY_HIDDEN
	var eye_hidden := await grab()
	check("Hidden: gone from a curved reflection", colour_at(eye_hidden, right_side, 1, 3) < green_right * 0.1, colour_at(eye_hidden, right_side, 1, 3))

	ProjectSettings.set_setting("rendering/reflections/true_reflection/max_curved_reflections", 0)
	green.true_reflection_visibility = GeometryInstance3D.TRUE_REFLECTION_VISIBILITY_VISIBLE
	var no_curved := await grab()
	check("max_curved_reflections 0 turns curved ones off", colour_at(no_curved, right_side, 1, 3) < 1.0, colour_at(no_curved, right_side, 1, 3))
	ProjectSettings.set_setting("rendering/reflections/true_reflection/max_curved_reflections", 2)
	for node in [sphere, inner, green, blue]:
		node.queue_free()

	# --- A tilted mirror: the plane is read from the mesh, whatever its transform. -
	floor_mesh.rotation_degrees = Vector3(0, 30, 0)
	var turned := await grab()
	check("a turned floor still mirrors the box", colour_at(turned, mirror_point, 0) > reflection * 0.8, colour_at(turned, mirror_point, 0))
	floor_mesh.rotation_degrees = Vector3.ZERO

	# --- The project setting turns the renders off. -------------------------------
	ProjectSettings.set_setting("rendering/reflections/true_reflection/max_reflections", 0)
	var none := await grab()
	check("max_reflections 0 turns them off", colour_at(none, mirror_point, 0) < reflection * 0.05, colour_at(none, mirror_point, 0))
	ProjectSettings.set_setting("rendering/reflections/true_reflection/max_reflections", 2)

	floor_material.true_reflection_enabled = false
	var back_off := await grab()
	check("turning it off again restores the old look", colour_at(back_off, mirror_point, 0) < reflection * 0.05, colour_at(back_off, mirror_point, 0))

	print("TRUE_REFLECTION fails=%d" % fails)
	get_tree().quit(1 if fails else 0)
"""


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--rendering-driver", default="", help="vulkan or d3d12; the project default when empty")
    parser.add_argument("--temp-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="asosdot-true-reflection-", dir=args.temp_dir) as directory:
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
        (project / "main.tscn").write_text(
            '[gd_scene load_steps=2 format=3]\n\n[ext_resource type="Script" path="res://test.gd" id="1"]\n\n'
            '[node name="Main" type="Node3D"]\nscript = ExtResource("1")\n',
            encoding="utf-8",
        )
        (project / "project.godot").write_text(
            f'config_version=5\n[application]\nconfig/name="True reflection {work.name}"\nrun/main_scene="res://main.tscn"\n'
            "[display]\nwindow/size/viewport_width=640\nwindow/size/viewport_height=360\n",
            encoding="utf-8",
        )
        command = [str(isolated), "--path", str(project), "--rendering-method", "forward_plus"]
        if args.rendering_driver:
            command += ["--rendering-driver", args.rendering_driver]
        run(command, "TRUE_REFLECTION fails=0", work)
        log = (work / "TRUE_REFLECTION fails=0.log").read_text(encoding="utf-8", errors="replace")
        print("\n".join(line for line in log.splitlines() if line.startswith(("PASS", "FAIL"))), flush=True)
        print("TRUE_REFLECTION_TEST_OK", flush=True)


if __name__ == "__main__":
    main()

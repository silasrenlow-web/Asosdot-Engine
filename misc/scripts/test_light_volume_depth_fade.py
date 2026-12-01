#!/usr/bin/env python3
"""Check LightVolume3D on screen: the shaft shows without any scene light, and its depth
fade dims it where a wall sits just behind its surface, while a wall far behind changes
nothing. Renders, so it needs a GPU: run it with the editor binary, not --headless:
  python misc/scripts/test_light_volume_depth_fade.py --engine bin/asosdot.windows.editor.x86_64.console.exe
and again with --rendering-driver vulkan, and --rendering-method mobile / gl_compatibility."""

from __future__ import annotations

import argparse
import shutil
import tempfile
from pathlib import Path

from test_blender_roundtrip import run

TEST = r"""
extends Node3D

var fails := 0
var volume: LightVolume3D
var wall: MeshInstance3D


func check(p_name: String, p_ok: bool, p_detail: Variant = "") -> void:
	print(("PASS " if p_ok else "FAIL ") + p_name + "  " + str(p_detail))
	if not p_ok:
		fails += 1


# Brightness in the middle of the screen, with the wall at p_wall_z.
func shaft_at(p_wall_z: float, p_depth_fade: bool) -> float:
	wall.position.z = p_wall_z
	volume.depth_fade = p_depth_fade
	for i in 4:
		await get_tree().process_frame
	await RenderingServer.frame_post_draw
	var image := get_viewport().get_texture().get_image()
	var centre := Vector2i(image.get_width(), image.get_height()) / 2
	var total := 0.0
	for y in range(-3, 4):
		for x in range(-3, 4):
			total += image.get_pixel(centre.x + x, centre.y + y).srgb_to_linear().get_luminance()
	return total / 49.0


func _ready() -> void:
	var env := Environment.new()
	env.background_mode = Environment.BG_COLOR
	env.background_color = Color.BLACK
	env.ambient_light_source = Environment.AMBIENT_SOURCE_COLOR
	env.ambient_light_color = Color.BLACK
	env.tonemap_mode = Environment.TONE_MAPPER_LINEAR
	var world_env := WorldEnvironment.new()
	world_env.environment = env
	add_child(world_env)

	var camera := Camera3D.new()
	camera.position = Vector3(0, 0, 5)
	add_child(camera)
	camera.make_current()

	# A cylinder of light lying across the view: its near surface is at z = 1,
	# its far one at z = -1.
	volume = LightVolume3D.new()
	volume.shape = LightVolume3D.SHAPE_CYLINDER
	volume.start_radius = 1.0
	volume.end_radius = 1.0
	volume.length = 4.0
	volume.intensity = 0.4
	volume.noise_amount = 0.0 # The noise drifts with time.
	volume.depth_fade_distance = 1.0
	volume.position = Vector3(2, 0, 0)
	volume.rotation_degrees = Vector3(0, 90, 0)
	add_child(volume)

	var black := StandardMaterial3D.new()
	black.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	black.albedo_color = Color.BLACK
	var quad := QuadMesh.new()
	quad.size = Vector2(40, 40)
	quad.material = black
	wall = MeshInstance3D.new()
	wall.mesh = quad
	add_child(wall)
	run.call_deferred()


func run() -> void:
	var open_off := await shaft_at(-6.0, false)
	check("the shaft shows with no light in the scene", open_off > 0.2, open_off)
	var open_on := await shaft_at(-6.0, true)
	check("a wall far behind does not fade it", absf(open_on - open_off) < open_off * 0.05, [open_on, open_off])

	# The wall cuts the cylinder 0.1 m behind its near surface, so that surface is
	# all that is left to see, a tenth of the way into the fade distance.
	# (Half the light; Compatibility adds in sRGB, so about a fifth in linear terms.)
	var cut_off := await shaft_at(0.9, false)
	check("the wall hides the far side of the shaft", cut_off < open_off * 0.75 and cut_off > open_off * 0.15, [cut_off, open_off])
	var cut_on := await shaft_at(0.9, true)
	check("depth fade dims the shaft next to the wall", cut_on < cut_off * 0.4, [cut_on, cut_off])
	check("without cutting it away entirely", cut_on > 0.0, cut_on)

	print("LIGHT_VOLUME_DEPTH_FADE fails=%d" % fails)
	get_tree().quit(1 if fails else 0)
"""


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--rendering-driver", default="", help="vulkan, d3d12 or opengl3; the default when empty")
    parser.add_argument("--rendering-method", default="", help="forward_plus, mobile or gl_compatibility")
    parser.add_argument("--temp-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="asosdot-light-volume-fade-", dir=args.temp_dir) as directory:
        work = Path(directory)
        runtime = work / "runtime"
        runtime.mkdir()
        isolated = runtime / args.engine.name
        shutil.copy2(args.engine.resolve(), isolated)
        if args.engine.name.endswith(".console.exe"):
            main_exe = args.engine.resolve().with_name(args.engine.name.replace(".console.exe", ".exe"))
            shutil.copy2(main_exe, runtime / main_exe.name)
            for library in args.engine.resolve().parent.glob("*.dll"):  # The D3D12 runtime.
                shutil.copy2(library, runtime / library.name)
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
            f'config_version=5\n[application]\nconfig/name="Light Volume Fade {work.name}"\nrun/main_scene="res://main.tscn"\n'
            "[display]\nwindow/size/viewport_width=640\nwindow/size/viewport_height=480\n",
            encoding="utf-8",
        )
        command = [str(isolated), "--path", str(project), "--audio-driver", "Dummy"]
        if args.rendering_driver:
            command += ["--rendering-driver", args.rendering_driver]
        if args.rendering_method:
            command += ["--rendering-method", args.rendering_method]
        run(command, "LIGHT_VOLUME_DEPTH_FADE fails=0", work)
        log = (work / "LIGHT_VOLUME_DEPTH_FADE fails=0.log").read_text(encoding="utf-8", errors="replace")
        print("\n".join(line for line in log.splitlines() if line.startswith(("PASS", "FAIL"))), flush=True)
        if "SHADER ERROR" in log:
            raise RuntimeError(log)
        print("LIGHT_VOLUME_DEPTH_FADE_TEST_OK", flush=True)


if __name__ == "__main__":
    main()

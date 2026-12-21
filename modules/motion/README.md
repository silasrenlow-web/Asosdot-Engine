# Motion: cutscenes as .maa files

A `.maa` file ("Motion Animated Animation") is a cutscene: the things it moves, their animation, which camera is on screen when, sounds (3D ones ride on a character or sit at a point), subtitles, and on/off switches. A `MotionPlayer` plays it in a level and gives everything back when it ends.

This is the first part of the Motion Editor. The Motion tab, where a cutscene is laid out and posed, comes next. Until then a `.maa` is made from an AnimationPlayer animation, from code, or edited in the Inspector.

## Play one

From a level's script, in one line:

```gdscript
await MotionPlayer.play_file("res://cutscenes/outro.maa", self).finished
```

`self` is the context: the node the cutscene's elements are found from, usually the level. The player is added at the end of the frame, so this works from a trigger's signal. It frees itself when the cutscene ends. To give an element a node yourself:

```gdscript
MotionPlayer.play_file("res://cutscenes/outro.maa", self, {"Player": $Player})
```

Or add a **MotionPlayer** node to the level, set its **Motion**, and call `play()` or turn on **Autoplay**. Its signals: `started`, `finished(skipped)`, `stopped`, `shot_changed(index, camera)`, `subtitle_shown(text, speaker, duration)`, `subtitle_hidden`, `marker_reached(marker)`, `skip_hold_changed(progress)`.

## Make one from an AnimationPlayer

Select an AnimationPlayer. At the top of the Inspector, **Save as Cutscene (.maa)...** lists its animations. Pick one, then choose where to save. The new file holds:

- **An element for each thing the animation moves**, found by its path from the edited scene's root. That is the nearest instanced scene around the thing (a character, a prop), or the node itself. Track paths then start with the element's name: `Grandma/Skeleton3D:HandIK.L`.
- **Shots** made from the keys of a Camera3D's `current` (the Animation workspace's camera cuts).
- **Sound clips** made from audio tracks, with their player's volume, bus, unit size and distance.
- **Everything else as it was:** method tracks, Transmit tracks, values, Bezier curves and markers.

## What a cutscene holds

| Part | What it does |
| --- | --- |
| Elements | What the cutscene moves or uses. **Found** in the level by path (a `%UniqueName` works), by group, or given from code; or **owned** by the cutscene: a camera, a point, or an instance of a scene, made when it plays and freed when it ends. |
| Animation | An ordinary Animation whose track paths start with an element's name. Method keys call, Transmit keys transmit, markers are reached. |
| Shots | From each start on, a camera element is on screen. With a blend, the view glides there from the shot before. |
| Sounds | Clips of your own streams: 3D on an element, 3D at a point, or plain. Clip in, length, volume, pitch, fades. |
| Subtitles | Lines with a speaker, start and duration. |
| Switches | On/off keys per element: shown/hidden, processing/stopped, or both. |

Each element can be set to:

- **Restore:** put back what the cutscene changed on it (on by default).
- **Take over:** pause its own AnimationPlayers and AnimationTrees while the cutscene plays, so they don't fight it for its bones (on by default).
- **Hide:** hidden while the cutscene plays, such as the player's body.
- **Stop processing:** not processed while the cutscene plays.

## When it ends

The MotionPlayer:

1. Gives the screen back to the camera that had it, after a glide of **Camera Blend Out** seconds if you set one.
2. Puts back positions, bone poses, properties and visibility.
3. Unpauses the animations it paused.
4. Frees what the cutscene made.

The cutscene's cameras exist only while it plays, so none of them can be left saved as the current camera of a level.

## Skipping

The **Skip Action** (`ui_cancel` by default) skips, after **Skip Hold Time** seconds if it is held. A skip:

- Lands on the animation's `skip` marker if the cutscene hasn't passed it yet, and plays on from there. Otherwise it goes to the end.
- Fires the method and Transmit keys it passes only for the tracks listed in the cutscene's **Fire On Skip**.
- Always fires the keys at the very end when it lands there.
- Stops sounds and subtitles.

`seek()` never calls methods or transmits.

## The file

A `.maa` is written in Godot's text resource syntax, with its uid in the header, so it diffs well and its dependencies move with it. Lists are saved the way an Animation saves its tracks (`sounds/0/volume_db = -6.0`), and only fields that differ from their defaults are written. `maa_version` says which version wrote the file. Fields from a newer version are skipped when an older engine reads it.

## Tests

`misc/scripts/test_motion_player.py --engine bin/asosdot.windows.editor.x86_64.console.exe` runs 76 headless checks of the resource, the file and the player at a fixed 60 fps. It then opens the editor headless to check that a saved `.maa` gets its uid and that the AnimationPlayer button works.

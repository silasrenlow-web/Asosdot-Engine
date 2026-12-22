# Motion: cutscenes as .maa files

A `.maa` file ("Motion Animated Animation") is a cutscene: the things it moves, their animation, which camera is on screen when, sounds (3D ones ride on a character or sit at a point), subtitles, and on/off switches. A `MotionPlayer` plays it in a level and gives everything back when it ends.

A cutscene is made in the **Motion** tab, over the level it plays in. It can also be made from an AnimationPlayer animation or from code, and baked back into one. **Cutscene > Guide** in the tab walks through making one.

## Make one in the Motion tab

Open the level, then the **Motion** tab at the top of the editor. The tab takes the whole window: the side docks and the bottom panel make way, except the Inspector, and come back when you leave.

- **The viewer** in the middle is the 3D editor. Move, rotate and pose things there as usual.
- **The toolbar** above it: the cutscene menu (New, Open, Save, Save As, Settings), rewind, play, the timecode, **Key** and **Shot View** (look through the shot's camera, with its subtitles).
- **Elements** on the left: what the cutscene moves or uses. **Bind** adds the nodes selected in the viewer, found in the level by their path. With nothing selected it lets you pick one from the scene. **+** adds the cutscene's own camera, point or scene instance, made when it plays and freed when it ends. Double-click an element for its settings in the Inspector.
- **The timeline** under the viewer: fixed lanes for shots, sounds, subtitles and events, then the tracks of the selected elements (or of all with **Show All**). Each lane's **+** adds at the playhead. Drag a clip's middle or ends, drag keys, Ctrl+wheel to zoom, middle-drag to pan, Delete to remove. Click a key to select it (Shift or Ctrl+click adds or takes one away), or drag a box on empty space to select every key in it (Shift or Ctrl adds them; Esc while dragging goes back). A box over an element's top row takes all its keys at those times. A click on empty space selects nothing. Then drag any of the selected keys to move them all, or Delete them. Drop audio files on it for sounds.
- **The Inspector** edits whatever is picked: the cutscene's settings, a clip, a key, an element.

## Keyboard shortcuts

| Key | Does |
| --- | --- |
| Space | Play / pause (pausing stops on a frame) |
| Shift+Space | Play from the start |
| Home / End | Go to the start / the end |
| Left / Right | A frame back / on (hold to keep stepping) |
| Down / Up | The key before / after (of the tracks the timeline shows, and shot starts) |
| K | Key the selection (the shot camera while piloting) |
| Shift+K | Auto Key on / off |
| [ / ] | The time selection's hold starts / ends at the playhead (makes one if there is none) |
| Shift+[ / Shift+] | The ramp starts / ends at the playhead |
| Alt+[ | Clear the time selection |
| Alt+S | Smooth (in the time selection, or the whole cutscene) |
| Alt+H | Stop (across the time selection's hold, or half a second from the playhead) |
| Shift+wheel | Widen / narrow the time selection's falloff (Ctrl+Shift+wheel: one side) |
| C | Shot View |
| Shift+C | Pilot |
| Ctrl+Tab | Graph view |

Monitor, Show All, Motion Path, Onion Skin and Auto Smooth have none at first. Every one can be rebound or given one in **Editor Settings > Shortcuts > Motion Editor**, which **Cutscene > Keyboard Shortcuts** opens. A rebound key works at once and shows in the button's tooltip.

They work wherever the mouse is in the tab, except where something else needs the key: typing in a text box, flying through the view (WASD), the middle of a move or a drag, the Graph Editor's own keys while it has the focus (its Up/Down and Ctrl+Tab), and the arrows in a list of another panel.

To key, move or pose something at the playhead. With **Auto Key** on (the key button with the dot, next to **Key**; on at first, Shift+K) every move, turn or bone pose is keyed at the playhead as soon as you let go, as one undo step with the move. Keys go on frames, and pausing stops on one, so what you pose is what is keyed. With it off, press **Key** (or a key button in the Inspector, or bone keys in the skeleton editor). A change not keyed yet stays while you select, pose and key other things, the motion path is drawn or the cutscene changes, and goes when you go to another time. Keys go into the cutscene, not the scene's AnimationPlayer. With no time selection, a key is a plain key.

A node with a Skeleton3D of its own binds as an actor. A skeleton inside another element is that element's: a helicopter carrying a character binds as a node and the character as the actor, whichever is bound first.

**Any property** of a node in an element (or a child of one, such as a helicopter's SpinningMotion3D blades) is keyed with the key button next to it in the Inspector, while the Motion tab is open: set the value, move the playhead, press the key. Auto Key doesn't key Inspector edits. A property that can't blend (a checkbox, a choice) changes at its key; a number or a color blends between keys. A value track holds its first key's value before it, so key the starting value too (blades `active` on at 0 s, off at the landing). The level gets the property back when the cutscene ends.

**The element list** marks the element the selection is in: the nearest one, so a character riding in a helicopter marks the character, not the helicopter. Clicking empty space in the list, or clicking off in the viewer, selects nothing.

The preview never changes the level. A moved element goes back where it was at each change, and the keys say where it goes. Saving the scene saves it as the level has it, and leaving the tab puts everything back. Each change in the tab is one undo step. Saving the scene also saves the cutscene if it has a file.

## Pose a character

Bind a node with a Skeleton3D in it (an actor) and select it: the **Controls** list under the elements fills with what you pose, and the viewer shows them as handles. You don't need the skeleton's edit mode.

- **Controls** are what drives the rig, found from the skeleton's modifiers. An IK solver's target bone is drawn as a box, its pole as a diamond with a dashed line to the joint it bends, and a target that one bone looks at or copies as three rings. A bone posed by hand (FK) is a ring. Bones a solver drives are not controls. Neither are mechanism bones such as `MCH-`, `ORG-`, `DEF-` or `twist` (on a rigged skeleton). A skeleton without modifiers is posed bone by bone. Left-side controls are blue, right-side red, the middle yellow.
- **The chips** (Body, Arms, Hands, Legs, Face) narrow the list and the handles to one part of the body, guessed from the bone names. **Filter** finds a control by name. **(whole)** at the top selects the actor itself, to move the whole character.
- **Selecting a control** in the list or in the viewer selects it in both. The move gizmo sits on it, and the timeline shows only its tracks (**Show All** shows every track).
- **IK/FK**: an IK control's checkbox switches its chain at the playhead. Turned off, the chain keeps the pose the solver gave it, as keys of its own. Turned on, the control moves to where the hand-posed chain ends. The solver's influence is keyed both ways, so nothing jumps.
- **Blend shapes** of the actor's meshes are sliders at the end of the list. Dragging one keys it at the playhead, and one drag is one undo step.

**Motion Path** (on the toolbar) draws where the selected controls and nodes go over the whole cutscene: a dot each frame (at most 150, so a long cutscene gets one every few frames), a bigger dot on each key, a ring at the playhead. It follows edits, so a key moved in the timeline moves the path. It is worked out a few points each frame, so it never stalls the editor, and waits for a drag to end. **Onion Skin** draws the posed character three times before the playhead (orange) and after it (green), four frames apart. Both show in the work view, not in Shot View.

Any SkeletonModifier3D can say what it drives: override `_get_rig_links()` in a script modifier (see the class reference). TwoBoneIK3D, ChainIK3D, the iterate IK solvers, LookAtModifier3D, the bone constraints, BlenderConstraint3D, ModifierBoneTarget3D, AnchoredPoseModifier3D and SkeletonIK3D already do. `Skeleton3D.get_modified_bone_global_poses()` gives the solved pose at once, which is what the path and the onion skin use.

## Change the motion, not one frame (falloff)

A **time selection** makes a key change the motion around the playhead instead of one frame: Source Filmmaker's falloff. Shift+drag on the ruler to make one (Shift+click clears it), or build it at the playhead: **[** starts the hold there and **]** ends it (the first one makes a selection held at the playhead with half-second ramps), **Shift+[** and **Shift+]** put the ramp's ends there, **Alt+[** clears it. The same are in the **Time Selection** menu. It has four handles: the two filled triangles are the **hold**, where an edit counts fully, and the two hollow ones are where its **ramps** end, the edit fading to nothing between them. Dragging a hold handle takes its ramp along. **Shift+wheel** over the timeline widens the falloff (wheel up) or narrows it (wheel down), both ramps by about 8 pixels a notch and at least a frame, the hold staying put; **Ctrl+Shift+wheel** changes only the ramp on the mouse's side of the hold. Without a time selection, Shift+wheel scrolls the timeline. The curve on the ruler shows how much an edit counts at each time. **Time Selection > Falloff** picks the ramp's shape (Linear, Smooth, Ease In, Ease Out).

With a time selection around the playhead, pose a control and key it as usual. The change you made at the playhead (the new pose minus the old one) goes to every key in the hold and fades through the ramps. Positions add, rotations turn by the same turn, scales multiply. The motion before and after the selection stays as it was. Keys are put at the four handles and every frame of the ramps so the fade keeps its shape, and the ramp keys the fade doesn't need are thinned again. A first key on something not keyed yet keeps where the level has it outside the selection. One edit is one undo step. A key outside a time selection, or with none, is a plain key.

The time selection is made for the motion of what you were working on: selecting another element clears it. Adding an element to the selection, clicking off in the viewer or coming back to the same element keeps it.

The **Time Selection** menu also works on the tracks the timeline shows (the selected controls', or all with **Show All**), over the time selection or the whole cutscene without one, each one undo step:

- **Hold the Pose** keeps the pose at the playhead across the hold, faded through the ramps.
- **Blend to Rest** takes bones back to their rest pose and nodes back to where the level has them.
- **Smooth** (Alt+S) softens the motion: the curve is blurred over about a fifth of a second either way, so sudden starts, stops and turns round off and jitter goes. It counts fully in the hold and fades through the ramps, so the motion outside stays; without a time selection it smooths the whole cutscene, the first and last frame staying. Again smooths more. It keys every frame it changed, then thins the keys the curve doesn't need.
- **Thin Keys** removes the keys the keys around them give anyway (within 1 mm, 0.1 degree or 0.001).

## Smooth motion and stops

**Auto Smooth** (in the timeline bar) makes the whole cutscene move smoothly, any time, as one undo step. Every motion track (positions, rotations, scales, blend shapes and blending values, of every element) goes from straight lines between its keys to a curve through them: things speed up and slow down instead of turning sharp corners at each key, and between two keys they ease in and out. The keys stay exactly where you put them. Where two keys in a row hold the same value (something standing still), keys a frame inside each end keep it still, so the curve doesn't drift or wobble there. Tracks made after it are curves too. Press it again after more keying: what it smoothed before is left exactly as it was (a stop already kept still gets nothing more), and only what is new is reached, such as a new stop or a track that isn't a curve yet. With nothing new it says so and makes no undo step.

**Stop** (Alt+H, also in the timeline bar and the **Time Selection** menu) makes what the timeline shows (the selected elements or controls, everything with **Show All**) come to rest and set off again. It holds still across the time selection's hold, at the pose it has at the playhead (or where the hold starts, with the playhead outside it), and eases into the stop through the ramp before it and out of it through the ramp after, always smoothly whatever the falloff's shape. The motion outside the selection stays as it was. Without a time selection it makes one: a half-second stop from the playhead, easing over a quarter second each side, left on screen to widen with Shift+wheel and press again. A helicopter landing: select it, make a time selection whose hold starts at touchdown, press Stop, and it settles onto the ground instead of bouncing through the key.

## Shape the curves

**Graph** (in the timeline bar) shows the numbers of the shown tracks as curves: the selected controls' and elements', or every element's with **Show All**. The timeline shrinks to its ruler, which stays in charge of time: the playhead, zoom, scroll and the time selection work there as before, and the curves line up with it. The time selection is drawn behind the curves too, and its falloff edits and menu work as in the key rows.

It is the same Graph Editor as the Animation panel's, with its View, Select, Channel and Key menus and Blender's keys: G to grab, S to scale, T for interpolation, V for handles, N for the key's numbers, I to key every curve at the playhead. An edit there is one undo step in the cutscene's history, like the rest of the tab, and the viewer follows a drag while it happens. Ctrl+Tab in the curves, or the Graph button, goes back to the keys.

## Shots: Pilot and Monitor

A shot puts a camera element on screen from its start on: select the camera element and press the Shots lane's **+**. Three ways to see it:

- **Shot View** (the camera button) looks through the shot's camera, with its subtitles.
- **Pilot** flies the shot's camera with the view's own navigation (orbit, pan, freelook), as SFM's pilot does. The view starts where the camera is. **Key** then keys the camera, not the selection. Seeking, a cut to another shot, a key or an undo takes the view to where the camera is there, and turning Pilot off gives the view back as it was. The view has no roll, so a camera moved by the pilot loses any roll it had. Shot View turns the pilot off.
- **Monitor** (on by default) shows what the shot's camera sees under the controls while you work in the view, as the game would see it: no gizmos or grid. It hides in Shot View and while piloting, which look through the camera already.

## Bake to an AnimationPlayer

**Cutscene > Bake to AnimationPlayer** turns the cutscene into an ordinary animation, named after its file, in the AnimationPlayer selected in the level, or in a new **CutscenePlayer** under the scene's root. Baking again replaces it. It is one undo step of the scene, which it changes.

- Tracks get the paths of what their elements find in the level, from the AnimationPlayer's root node. Method and Transmit keys and markers come along.
- Shots become keys of the cameras' `current`, on/off switches keys of `visible` and `process_mode`, and sound clips on an AudioStreamPlayer or AudioStreamPlayer3D element audio keys.
- What an AnimationPlayer can't do is left out and listed when it's done: the cutscene's own elements (cameras, points, scenes it makes), sounds on anything else, sound fades, subtitles and camera blends.

From code, `MotionAnimation.bake_animation(animation_root, context)` does the same.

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

An export converts it to binary, as it does `.tres` files, when **Convert Text Resources to Binary** is on (the default). The game loads `res://….maa` as before, through the export's remap.

## Tests

`misc/scripts/test_motion_player.py --engine bin/asosdot.windows.editor.x86_64.console.exe` runs the headless checks of the resource, the file and the player at a fixed 60 fps. It then opens the editor headless to check that a saved `.maa` gets its uid and that the AnimationPlayer button works.

`misc/scripts/test_motion_editor.py --engine bin/asosdot.windows.editor.x86_64.exe` drives the Motion tab in a headless editor. It checks the full-space layout, binding, an own camera with a gizmo, keys and the preview, a shot, a subtitle, a sound, an on/off key, undo, saving the .maa, the level saved unchanged, leaving the tab, and opening the .maa again. Give it the main exe: stopping the console wrapper leaves the editor running.

`misc/scripts/test_motion_rig.py --engine bin/asosdot.windows.editor.x86_64.exe` makes a small rigged arm (a TwoBoneIK3D aimed at a ModifierBoneTarget3D, with a pole) and checks what the modifiers say about the rig. It checks that the solved pose is read without changing anything and that the skeleton keeps updating after. Then, in the tab, it checks the controls found, the motion path (a point each frame, from key to key, the playhead put back), the timeline showing the selected control's tracks, the onion skin's ghosts, and the switch to FK (influence and arm keyed, one undo step).

`misc/scripts/test_motion_falloff.py --engine bin/asosdot.windows.editor.x86_64.exe` checks the time selection: the four falloff shapes against fixed numbers, a raise made inside a selection (full in the hold, half mid-ramp, nothing outside, the ramp keys thinned, one undo step, undo and redo), a first key on an unkeyed node staying local, and Hold, Rest, Smooth and Thin on the values they leave (Smooth rounding a spike off, more each time, and in a selection only the corner inside it). It checks Auto Smooth (curves through the same keys, a stop kept still, new tracks curves too, one undo step, pressed again changing nothing already smoothed and then reaching only a new stop) and Stop (still across the hold at the playhead's pose, the outside untouched, eased by the hold's ends, a half-second stop without a selection).

`misc/scripts/test_motion_graph.py --engine bin/asosdot.windows.editor.x86_64.exe` checks the Graph view: the timeline shrinking to its ruler, only the selected element's curves (all with Show All), a click on the ruler above a key landing on that key's time, a key dragged up changing that number only while the viewer follows, one undo step that the curves follow after the undo puts in another Animation, redo, and Ctrl+Tab back to the key rows. `misc/scripts/test_graph_editor.py` covers the same Graph Editor in the Animation panel.

`misc/scripts/test_motion_keys.py --engine bin/asosdot.windows.editor.x86_64.exe` presses the keys for real: Space plays and pauses, Shift+Space, Home, End, a frame each way, the next and previous key, K keying, C and Shift+C, a text box keeping its keys, a key rebound at once (the old one freed, the tooltip following), and the menu entry opening the Shortcuts tab.

`misc/scripts/test_motion_posing.py --engine bin/asosdot.windows.editor.x86_64.exe` checks posing with a character riding in a helicopter: the element list marking the nearest element and deselecting on an empty click or a cleared selection; with Auto Key off, a turned bone kept while the path is drawn and another bone keyed, and dropped on a seek; with Auto Key on, a bone and a node keyed at the playhead when moved, kept through seeks, the rider following, and one undo taking the key away without keying it again; a pose made between two frames keyed once on the nearest frame (it used to key forever and freeze the editor) and not again by a later edit; Space pausing on a frame; typing in the Inspector's boxes for a subtitle keeping the letters in order (the Inspector was rebuilt after each letter, putting the caret back at the start); the path filling in to a point each frame; Shift+K, [, ], Shift+[, Alt+[, Alt+S, Alt+H and Shift+wheel on the falloff (both sides, one side with Ctrl, clamped at the cutscene's start); a box dragged on the timeline with the mouse selecting keys and a click on empty space selecting none; the time selection cleared on going to another element but kept when one is added, on clicking off and on coming back; and a SpinningMotion3D's `active` keyed with the Inspector's key button, the preview following it and the level getting it back on leaving the tab.

`misc/scripts/test_motion_shots.py --engine bin/asosdot.windows.editor.x86_64.exe` checks Pilot (the view going to the shot's camera, navigating moving the camera, Key keying it, a seek taking camera and view to the key, the view given back, Shot View turning it off, a cut to the cutscene's own camera), the Monitor showing and hiding, Bake (a new AnimationPlayer, the level's paths, camera cuts, on/off keys, an audio track, what was left out, one undo step, paths from a player under a node, a second bake replacing the first), a save as binary, and an exported pack that a game loads the .maa from.

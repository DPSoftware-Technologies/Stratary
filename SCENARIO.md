# Scenario Editor - design

Status: **plan only** (agreed with the user 2026-11-24, not started). Comes after Garuda Redact's
VFX Layer 1 and after the Stratary editor build is split from `SIMTARY_DEV_BUILD` (see "Releasing the
editor" below).

A scenario is a timeline that animates a scene: cameras, objects, animation clips, things switching
on and off, scripted events, sound and baked physics runs. One scenario plays the same in three places:

- in the game: cutscenes, mission intros / briefings, scripted mission events, replays (kill-cam);
- in the editor: authoring, scrubbing, previewing;
- for Garuda Redact: a "Stratary clip" in GR renders a scenario frame by frame (movie render mode) into
  an EXR sequence (Live / Cached / Baked in GR's render cache).

## Why this UI

The model everyone already knows: time runs left to right, one row per object, diamonds are keyframes,
a red record button. Unity Timeline, Unreal Sequencer, Premiere, After Effects and Roblox's Animation
Editor all work that way, so nobody needs to learn a new idea.

- **Structure: Unity Timeline.** The Stratary editor is already Unity-shaped (Hierarchy, Properties,
  Edit / Play mode, uGUI-style components): tracks bound to scene entities fit it.
- **Look and keys: Garuda Redact's timeline.** Same clip / keyframe drawing, the same easing curves
  (cubic bezier like CSS / After Effects: `Keyframe::ease`), J / K / L, snapping, zoom. The user moves
  between GR and Stratary without relearning. The keyframe maths (evaluate, ease, hold) becomes a small
  shared library (no UI in it).
- Not chosen: Unreal Sequencer (powerful but deep per-actor property trees, too heavy for v1); Roblox
  Studio (no scene sequencer, only a rig Animation Editor and scripted tweens); Blender's dope sheet /
  graph editor / NLA (powerful, the hardest for newcomers - only its graph editor idea is used, which GR
  already has).

## Layout

A dockable panel in the Stratary editor, next to Hierarchy / Properties.

```
+---------------------------------------------------------------------------------------+
| > || [] ( Record )  Snap  Zoom -/+   00:00:04:12 / 00:00:30:00    Scenario: intro_01  |
+----------------------+----------------------------------------------------------------+
| Tracks               | 0s        5s        10s       15s       20s       25s          |
| [cam] Camera Cuts  L |[ cam_A ----------][ cam_B --------][ cam_A ----------------]   |
| [obj] HMMWV_1  L M > |   <>        <>              <>          <>                     |
|    Position          |   <>        <>              <>                                 |
|    Rotation          |             <>                          <>                     |
| [ani] Soldier_3      |      [ walk -------][ salute ---]                              |
| [on ] Smoke_FX       |                 [=========]                                    |
| [evt] Events         |        |explode         |door_open                             |
| [snd] Sound          |   [ engine_idle ----------------]                              |
| [sim] Crash run 2    |          [ recorded physics ----------]                        |
+----------------------+----------------------------------------------------------------+
| curve editor of the selected keys (optional, closed by default)                       |
+---------------------------------------------------------------------------------------+
```

- **Tracks (left):** drag an entity from the Hierarchy onto the timeline = its track. Each track: type
  icon, name, lock (L), mute (M), expand (>) into its keyed properties.
- **Record:** while on, moving / turning / scaling an object in the viewport (gizmo) or editing a value in
  Properties sets a keyframe at the playhead (Unity / After Effects). Off: edits change the scene as usual.
- **Top bar:** play / pause / stop, record, snapping, zoom, the playhead's time (timecode or frames).
- **Curve editor (bottom, optional):** the eases of the selected keys, like GR's graph editor.

## Track types

v1:

| Track | Bound to | What it does |
|---|---|---|
| Camera Cuts | cameras | which camera is the shot when; each camera's lens / FOV / depth of field keyed on its own track |
| Transform | an entity | position / rotation / scale keyframes (eased, holds) |
| Activation | an entity | the entity is on during its bars, off elsewhere |
| Event | the scenario | markers that call a Taipan function at their time (explosion, door, light, spawn) |

v2:

| Track | Bound to | What it does |
|---|---|---|
| Animation | a model | plays animation clips at their times; overlapping clips blend |
| Sound | an entity / the scene | plays a sound at its time (GR mixes the final sound anyway) |
| Sim Recording | entities | a baked physics run (see Recorder): their transforms per frame, played back exactly |
| Property | any component value | a generic keyed value (light intensity, material colour, a native component field) |

## Recorder (physics -> keyframes)

Physics and scripts do not repeat frame by frame, so a scenario never runs them live when it must be
exact (GR renders, replays). The Recorder:

1. **Simulate & Record:** Play the scene at a fixed timestep (1 / fps, with substeps), record every moving
   entity's transform per frame (rigid bodies, vehicle body + wheels + suspension, ragdolls, debris; the
   pieces spawned by destruction with their ids), and the seeds / start times of particle emitters.
2. The run becomes a **Sim Recording** clip on its track; playback reads it (no physics): deterministic
   and scrubbable.
3. **Performance capture:** drive the vehicle yourself with a gamepad while recording; the run is the
   shot, cameras are placed afterwards.
4. Change the setup and record again; GR marks its clips Stale.

Size: 1000 bodies x 60 fps x 30 s x ~28 bytes is about 50 MB raw; quantise + delta-code it.
JSBSim flight models follow the same rule (fixed dt, the recorded output is what plays).

## Time and determinism

- The scenario has its own time (seconds; frames at the project's rate for keys). Scripts called by
  Event tracks read scenario time, never the wall clock. Random numbers are seeded per scenario.
- Seeking backwards = evaluate keys at that time (no simulation). Sim Recordings are evaluated the same.
- In GR's movie render mode Stratary steps the scenario frame by frame at a fixed dt and waits for TAA,
  streaming and shader compiles to settle before taking each frame.

## Saved as

A scenario asset next to the scene (`.stscn`, the engine's archive like scenes and templates): tracks
with their bound entity ids (renumbering on load handled like templates), clips, keys and eases, events,
recordings (a separate binary blob per recording). Several scenarios per scene. Undo through the
editor's history; Play-mode snapshot / restore covers what a scenario changed.

## Garuda Redact link

Live view DONE 2026-11-28 ahead of the scenario work, against a dev build (dev/LiveLink: `live.open`,
shared-memory camera / time / pictures; GR's "Stratary Live" clip, free or stepped through
PlayControl). GR's own env: `Projects/GarudaEnv` (Stratary only, started by GR when no env runs). Still to do: scenario / camera selection by name, Edit Scene, plate background,
`render_range` bake.

- GR's Stratary clip names a scene + scenario + camera; GR's playhead drives the scenario time over the
  editor bridge when "Edit Scene" opened the editor from GR.
- GR can send the shot camera (keyframed or tracked in GR) to a locked Camera track, and the live
  footage frame as the viewport background (lining CGI up with real shots).
- Render: `render_range {scenario, from, to, fps, size, passes}` writes EXR (beauty + alpha, optional
  depth / motion vectors / object ids) for GR's bake.

## Releasing the editor

Needed for GR users (and Stratary's own users) without a dev build:

1. Split `SIMTARY_EDITOR` (editor + bridge) from `SIMTARY_DEV_BUILD` (mirroring saves into a project's
   source assets, stpack sync at launch). Games ship with both off.
2. A standalone "Stratary Editor" target: no game code, opens any scene with its resources, its own save
   place.
3. Bridge commands for GR: set time, lock camera, plate background, render a range (movie render mode).
4. Packaged as an optional download (editor exe + shader cache).

## Built (2026-11-29, v1)

Saved in a **.gr3ds** (not a separate .stscn - user's choice): one file = scene + embedded resources
+ scenarios. Layout in `Framework/io/Gr3ds.h` ("GR3D", version 1, small NBT header first - name,
scenarios, cameras {guid, name} - then zstd(.wiscene with EMBED_FILE_DATA)). Garuda Redact reads the
header alone to list scenarios / cameras.

- `Framework/scenario/Scenario.*` - pure model (no engine): Track types Transform (pos / quat slerp /
  scale), Camera Cuts, Activation, Event, Lens (fov / focal / aperture), Light (colour / intensity);
  keys in seconds with GR's cubic-bezier ease + hold; bindings by EntityGUID; NBT save / load.
  `tests/scenario_test.cpp` (ctest `scenario_test`).
- `Framework/scenario/ScenarioPlayer.*` - applies the active scenario: an AppSystem ("scenario",
  order -100), PreUpdate evaluates before the scene update (only when time / data changed), Update
  drives the game camera through the cut camera (`CameraManager::SetOverride` makes `Main()` return
  nullptr so stMainCamera / stChaseCamera stand down; `DriveFromEntity`). Preview originals kept by
  GUID and put back by `StopPreview` (editor save of .stsd / .wiscene, scenario switch). Events fire
  only in Play mode, playing forward, via `ScriptComponent::CallEvent`.
- `Framework/scenario/Gr3dsScene.*` - SaveGr3ds / LoadGr3ds (blob through a temp .wiscene into
  LoadModel), OpenGr3dsScene (register FileScene + load). `SceneFile` accepts .gr3ds (also
  `--scene-file=x.gr3ds`); `ResolveSceneFile` keeps a .gr3ds path as given.
- `Framework/devui/imscenario.*` - the Scenario panel (docked with Resources): scenario picker /
  New / Rename / Delete, play / stop / loop, Record (gizmo release keys the transform), Key (K),
  + Track, Snap, Pilot cut, length, fps, timecode; rows with diamonds / cut bars / activation bars /
  event markers; scrub on ruler or empty row; drag keys (snap to frames); Del; right-click eases
  (Linear / In / Out / In-Out / Hold), Update from scene, cut camera, bar end, marker function;
  drag an entity from the Hierarchy = Transform track. Every edit = one undo step (PushCustom).
  File > Open GR Scene / Save As GR Scene; Ctrl+S goes back to the open .gr3ds.
- Bridge (`Framework/scenario/ScenarioBridge.*`): gr3ds.open / save / info, scenario.list / new /
  activate / delete / set_time / play / key / cut / bar / marker.
- Checked: scenario_test; bridge probe against GarudaEnv (keys, scrub both ways exact, save,
  info, reopen in a fresh env = same values). Not yet: Camera Cuts on a real camera, the panel by
  hand, Event markers in Play mode.

## Garuda Redact link v2 (2026-11-29)

`dev/LiveShared.h` version 2: up to 4 views per link (several cameras of one scene state each frame), time
mode Scenario (ScenarioPlayer set to the requested scenario + time, game held paused, exact both ways),
camera modes Entity (EntityGUID) and Cuts (the scenario's cut camera), a .gr3ds path the env opens, and
env->client transport (the Scenario panel / bridge scenario.play / set_time drive Garuda's playhead when it
links in Scenario time). Stepped pictures on the way to the target are published too (flagged stepping).
Bridge app.quit / app.show / camera.create. Flags --background (no window) and --parent-pid (quits with its
starter). Garuda side: Stratary Scene + Stratary Camera sources (continue.md in Garuda Redact, 2026-11-29).

## Recorder built (2026-11-29)

Simulate & Record (Scenario panel; bridge `scenario.record_physics`): from Edit mode, Play mode stepped one
frame at a time (1 / fps, physics on) while the scenario's other tracks play; every dynamic rigid body
(mass > 0, not kinematic, without a hand-keyed Transform track) is captured per frame; Stop puts the
scene back; one `recorded` Transform track per body (one key per frame, drawn as a bar) replaces earlier
recordings. Playback = normal key evaluation: exact, scrubbable, the same in Garuda Redact. A Scenario-time
link holds the game in PlayingNoPhysics (the scene ticks, physics off). The day / night clock is saved in
the .gr3ds header. Not yet: particles / ragdolls / vehicles as separate recorded parts, compression of
the per-frame keys.

## Order

1. Camera Cuts + Transform + Activation + Event tracks, Record mode, save / load, play in game. (DONE v1, above)
2. Animation track, Sound track, the Recorder (Sim Recording).
3. Property tracks, curve editor.
4. The GR link (time sync, camera, plate, render range) - with the editor release above.

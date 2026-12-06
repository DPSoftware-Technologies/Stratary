# CLAUDE.md

Guidance for Claude Code (claude.ai/code) when working in **Stratary**, the engine.

Stratary is the shared, general-purpose game engine (Wicked Engine fork + this framework)
for every project in this workspace (`../Projects/Milistry`, `../Projects/template`, and any
new one). It was called Simtary until 2026-10-27; the internal names (`SimtaryBootstrap.cmake`,
`simtary_add_app`, `SIMTARY_*`, the `simtary` MCP server) are unchanged for now. Nothing
project-specific belongs here — if a change only serves one game, it goes in that game's `src/`.

**Simtary** is now the simulation layer on top (`../Simtary`, a separate private repo): flight
dynamics on JSBSim and the optics (projectors, lasers, mirrors, lenses) today; sensors/ROS2 later. It is a Stratary EXTENSION
(`cmake/SimtaryExtension.cmake`): a game opts in with `stratary_add_extension(<dir>)` +
`simtary_add_app(... EXTENSIONS Simtary)`, and its `Framework/` is compiled in beside this
one. **The dependency goes one way**: Simtary includes Stratary headers; Stratary's
`Framework/` never includes Simtary's, and the boundary build step fails if it does
(`cmake/SimtaryRenderBoundary.cmake`, end of file). When Stratary code needs to reach
extension behaviour, give it a hook instead - `damage/Damage.h` `DamageHooks` (per-entity) and
`stAppSystem.h` (frame systems) are the patterns.
The `template` project builds without the extension; that is the proof the line holds.

**Plugins** (`plugins/<Name>/`) are the same mechanism for Stratary's own optional features -
anything with its own SDK (licence, platform, size) that a game should opt into rather than
always carry. A plugin folder has a `CMakeLists.txt` that finds or fetches its SDK and calls
`stratary_define_extension(NAME <Name> ...)`, plus a `Framework/` compiled in with the
engine's; `simtary_add_app(... PLUGINS <Name>)` adds it. Its code talks to the core only
through hooks (`st::AppSystem` for frame-level services) and the core never names it - the
same boundary check covers plugins. A plugin's code is MIT like the rest; its SDK may not be
(EOS's is Epic's), which is exactly why it is fetched separately and not part of the core.
Next candidates: OpenXR, BHS, GNS, then ONNX / Luau / PhysX as they arrive.

| Plugin | What it is |
|---|---|
| `EOS` (`online/EosPlatform.*`, `EosConfig.h`, `EosAppSystem.cpp`) | **Epic Online Services** (`ONLINE.md`). The project calls `st::online::EosPlatform::Get().Configure(EosConfig)` from its main() before `st::Run` (product/sandbox/deployment/client ids; empty productId = off); the engine holds no ids. `EosAppSystem` creates the platform in `Start` (after NetSession), ticks it in `PreUpdate` (callbacks on the main thread), shuts it down on exit, Device ID Connect login on clients (create device id / create user as needed) -> ProductUserId; a headless `--server` is created as a server and logs nobody in, with its own client from `--eos-client-id=`/`--eos-client-secret=` or `EOS_CLIENT_ID`/`EOS_CLIENT_SECRET`. SDK in `deps/eos-sdk`, found by `plugins/EOS/CMakeLists.txt` (`SIMTARY_HAS_EOS`, stub without). C++ sees the SDK's enums as `enum class` (`EOS_EResult::EOS_Success`). Bridge `eos.status`, `eos.login`. |

Workspace layout: `HMMWV4/Stratary`, `HMMWV4/Simtary`, `HMMWV4/Projects/<game>`. Projects
find the engine through `STRATARY_ROOT` (cache or environment) or that layout.

## Layout

```
Stratary/
├── Engine/         engine core, a Wicked Engine fork: wi*.cpp/h, st* additions, Jolt,
│                   LUA, Utility, shaders/ (HLSL source), offlineshadercompiler
├── Framework/      the layer this workspace adds on top of the core (see below)
├── libs/           vendored third-party. ImGui/ImGuizmo/libzmq/SDL2/RmlUi/Taipan/filament are
│                   git submodules, libgfx and faust are checked in. packlib is OUR
│                   standalone asset-pack library (placeholder name), kept engine-free
├── include/        vendored headers: faust ABI, stb_image
├── assets/         engine-side assets: ImGui + StLensFlare shaders, faust_arch.h
├── shaders/        COMPILED engine shader cache, committed. Staged into every game's
│                   output so no project pays the ~360-shader cold compile
├── deps/           gitignored git clones of sentry-native, openal-soft, tinygltf, ufbx (and
│                   Simtary's JSBSim), reused by every project's FetchContent
├── crashreporter/  SimtaryCrashReporter — one reporter GUI for all games
├── cmake/          SimtaryBootstrap, SimtaryApp, SimtaryExtension, SimtaryPlatform, IncrementBuild
├── plugins/        optional features with their own SDK, one folder each (EOS so far) - a game
│                   picks them with simtary_add_app(PLUGINS ...)
├── tests/ tools/   nbt_test, asset_pack_test, model_import_test, stpack, stshaderc,
│                   make_player_descriptor, mcp/simtary_mcp.py (MCP server over the editor bridge)
└── CMakeLists.txt
```

## Framework — what a game gets for free

Everything in `Framework/` is compiled INTO each game (not linked as a shared static
library) because each app needs its own generated `version.h` and `AppConfig`.

| File | Role |
|---|---|
| `stApp.h/.cpp` | `st::App` (a `wi::Application`) + `st::AppConfig` + `st::DevUIMode` + `st::LoadingState`. Owns the scene manager, ImGui (context, style, SDL input), Faust, ZMQ, settings, and `renderer_` (`render/detroit`), which owns the game path (`st::GameRenderPath`), lens flare, graphics options and the ImGui GPU backend - reached through `GamePath()`, `LensFlare()`, `Graphics()` (Detroit types). Extensions' frame systems are `st::AppSystem`s (`stAppSystem.h`), not members. Project hook surface is listed below. |
| `stAppSystem.*` | **App systems** - how an EXTENSION adds a frame-level system without st::App knowing it. `struct X : st::AppSystem` + `ST_REGISTER_APP_SYSTEM(X)` (static registration): `Init(GameRenderPath&)` once the game path exists (after `OnRenderPathSetup`, from `DetroitRenderer::Initialize`), `LoadFrom`/`SaveTo` the options.stad sub-compound `Name()`, `Update(scene, dt)` every frame after the scene update and before the renderer's own effects, in `Order()`, `Start(AppInfo)` once the app's services are up (device, XR, network session - where EOS used to be initialised), `PreUpdate(dt)` every frame before the scene (with the network session - where EOS ticks), `RenderOverlay(Draw2D&, image, camera)` for every rendered view - the game path (game camera) and each VR eye (that eye's camera, via `XRSystem::RenderEyes`' overlay callback, before the copy to the runtime) - after its 3D and before the game UI (2D through `render::Draw2D` - Simtary's HUD; project with `camera`, never `GetCamera()`), `SettingsGUI()` as a Graphics Settings > Content section titled `Label()`, `Shutdown()` on exit in REVERSE order while the device exists. Users: Simtary's optics (100), projectors (110), lasers (120); the EOS plugin. |
| `render/GameRenderPath.h` | `st::GameRenderPath` - the game's `wi::RenderPath3D` (was `st::ProjectorRenderPath`): `forcedResolution` (editor Game Viewport > Resolution, re-applied in `PreUpdate` because `wi::Application::Update` calls `init(canvas)` every frame) and `beforePostprocess`, passes recorded at the top of the post process chain where this frame's render data is already uploaded (Simtary's projector shadow maps). Detroit-only (render boundary list). |
| `stProject.h.in` | Template for the generated `stProject.h` (`ST_PROJECT_NAME` / `_ORGANIZATION` / `_COPYRIGHT` / `_VERSION`), filled from the `.stpd` manifest at configure time. |
| `stRun.h/.cpp` | `st::Run(argc, argv, config, app)` — window, splash, SDL event loop, input routing, shutdown. The project owns `main()`; this owns everything after it. |
| `stScene.h/.cpp` | `Scene` base class: `Load` / `Update` / `OnGUI` / `OnDevGUI` / `Unload`, plus `ReportProgress()`. |
| `SceneManager.*` | Named scene registry with deferred transitions + load/unload callbacks. Also `DiscoverScenes(folder)` (register every map in the scene folder as a scene of its own), `NewScene(name)` (an empty `st::RuntimeScene`) and `OriginOf(name)` (C++ / folder / runtime). |
| `scene/SceneFile.*` | `st::LoadSceneFileFlat()` - load a `.stsd` / `.wiscene` so its own top-level nodes land at the ROOT of the hierarchy instead of under one wrapper entity, and hand back every entity it created so `st::UnloadSceneFile()` can remove the lot. `ResolveSceneFile()` picks the packed `.stsd` over the source `.wiscene`. |
| `scene/ObjectTemplate.*` | **Templates** (`.sttd`): one object - its subtree plus every mesh/material/armature/animation it references - saved on its own so any scene can place copies. Same container as a `.stsd` (resources referenced, never embedded), marked by a `"template"` tag under the descriptor's `project`. The save normalises the root (origin, no rotation, world scale kept), parents pulled-in dependencies under it and clears native-component GUID refs that leave it. `ObjectTemplate::Instantiate` gives every copy fresh entity ids AND fresh `EntityGUID`s with internal `NCA_` refs re-pointed. Loads prefer the loose file over the package (a re-save this session is not shadowed by the launch pack). Editor: Hierarchy row "Save as Template..." (to `assets/templates/`, dev build mirrors to `contents/templates/`), drop on a viewport = placed under the cursor, double-click in the Resource Explorer = `devui/imtemplatepreview.*`. Bridge `template.save` / `template.place` / `template.open` / `template.preview_shot`. |
| `scene/TemplatePool.*` | **Object pool** on top of templates. `TemplatePools::Get().Acquire(path)` gives one pool per template path (scripts, components and the bridge share it); `Prewarm(scene, n)` instantiates up front, `Spawn` reuses a parked copy, `Release` parks it. A parked copy stays in the scene but is inert: every LayerComponent at mask 0 (not drawn, no shadows/lights, not picked), rigid bodies teleported to a parking cell at y = -50000 and put to sleep (`START_DEACTIVATED` set so a body built while parked starts asleep), native components off via `NCE_<id>` (OnDisable/OnEnable fire), Lua scripts/animations/sounds stopped, emitters paused, characters inactive - all restored exactly on Spawn, bodies teleported and woken. Component state survives a park, so reset in OnEnable. `maxActive` + `recycleOldest` cap it. Dead handles (scene unloaded) are dropped lazily. Taipan: `Pool.Prewarm/Spawn/Release/Active/Parked`; bridge `pool.prewarm/spawn/release/stats`; editor `View > Template Pools`. |
| `render/MeshLOD.*` | **LOD generation.** The engine always supported LODs (`MeshComponent::subsets_per_lod`, picked per view - main camera, shadow cascades, reflections - as log2(1/screen fraction) + `lod_bias`) but nothing made them. `GenerateMeshLODs` builds levels with the engine's vendored meshoptimizer (each level keeps `reduction` = 0.5 of the previous, per subset so materials stay put; sloppy fallback when the edge collapser stalls; stops when a level saves < 15%). Only the index buffer grows. Imports generate them by default (meshes >= 300 triangles, `ImportOptions::generateLODs`); `Scene > Generate LODs (all meshes)` does an existing map (one undo step); Mesh inspector > Levels of detail per mesh; bridge `mesh.generate_lods`. Scene1: 141k triangles at LOD0 -> 18.5k at the lowest levels. Saved with the map/template. |
| `devui/imtemplatepreview.*` | The template preview window ("prefab mode"): own `Scene`, own `RenderPath3D`, orbit camera, Hierarchy/Properties scoped to the template root, own undo history, Save / Revert / Place in Scene, templates dropped on its view are copied in. Nothing runs: native components are built but never started (`NativeComponentManager::lifecycleEnabled = false`). It is stepped by 1e-6 s, not 0, because **a scene only ever updated with dt = 0 draws no meshes at all** (the main scene always gets real steps, so nothing else hits it); physics is switched off and scripts/animations/sounds/videos are paused for the length of that call. It also sets `scene.camera` before the update - Scene::Update picks LODs from it. |
| `scene/FileScene.*` | `st::FileScene` - a scene that is nothing but a map file, loaded flat. What `DiscoverScenes()` registers for each map it finds. |
| `scene/RuntimeScene.*` | `st::RuntimeScene` - the empty scene the Scene Manager's "New scene" creates: a sun and a sky, and an `Unload()` that removes everything added while it was active. |
| `ImguiHelper.cpp` | ImGui context, theme, SDL platform backend and the per-frame UI ordering. The GPU half (font atlas, pipeline, draw) is `DetroitRenderer::CreateImGuiObjects` / `RenderImGui` in `render/detroit/DetroitHost.cpp`. |
| `render/api/Renderer.*` | **The render interface** (EDITIONS.md Phase 1). `st::render::Get()` is the active renderer: `Caps`, `GameImage()` / `GameResolution()`, `SaveImage`, `ToResource` (a renderer texture where scene data keeps textures: materials, emitters), `ImGuiTexture` (ImTextureID for a TextureRef or a `wi::Resource`), `PickRay(x, y, viewW, viewH, camera?)`, thread-safe `DebugLine/Box/Sphere` (queued, drawn next frame), `DebugOverlays`, `PipelinesCompiling`, `AdapterName`, `VideoMemory`, frame `Update(dt)`, `Load/SaveSettings`. `Draw2D` (`Get().UI()`) is the game UI's 2D: `LoadTexture`/`FromResource`/`CreateTexture`/`CreateRenderTarget`/`LoadFont`, `Begin(target)`..`End`, `SetScissor`, `DrawImage` (9-slice via source rect, rounding, gradient, pivot/rotation), `DrawString`, `CompileGeometry`/`DrawGeometry` (RmlUi), `DrawTriangles` (geometry rebuilt every frame - Detroit uploads it into `AllocateGPU` per-frame memory instead of creating two buffers per call, which hitched the HUD in VR; the base-class default falls back to compile + draw). Handles are `shared_ptr` to backend subclasses (`TextureRef`, `GeometryRef`). **Framework code uses this, not `wi::renderer` / `wi::graphics` / `wi::image` / `wi::font` - enforced by `cmake/SimtaryRenderBoundary.cmake`**, a build step that fails on device/renderer use (headers, `wi::renderer::`, `GetDevice()`, GPU object types, image/font drawing) outside its `SIMTARY_DETROIT_ONLY` list (the backend; the `wi::Application` host `stApp.*`/`stRun.cpp`; lens flare, framebuffer, GameRenderPath, GraphicsAPI; XR; streaming; the editor's viewports, template preview, terrain panel, graphics options). Scene DATA types from renderer headers (sprite/font params, shading rate) stay allowed. Game code is scanned too, as warnings. |
| `render/api/Backend.*`, `render/hurricanes/*` | **Renderer choice + the Hurricanes (Filament) renderer** (EDITIONS.md, Phase 3 spike). CMake `SIMTARY_RENDERERS` (default `Detroit`; `"Detroit;Hurricanes"` links `deps/filament-install`, built once by `tools/build_filament.ps1` from PowerShell - Filament refuses Git Bash's MSYS2) decides what a build carries; `--renderer=hurricanes` what a run uses (restart to change). A Hurricanes run: Wicked on `GraphicsDevice_Null` (like `--server`), `HurricanesRenderer` on the window, mirroring `wi::scene` into Filament each frame (Z-mirrored; LOD-0 meshes, `materials/StLit.mat` compiled by matc into `shaders/filament/`, sun, camera, terrain layer blend as vertex colour). Its TUs build as C++20 (Filament headers). 2D (game UI, RmlUi, ImGui) is `HurricanesUI.*`: one batch per frame drawn in an orthographic overlay view (`materials/StUi.mat`; stb_truetype text). Filament samples v bottom-up - both materials flip v. **Play-only by decision**: editor mode is refused on a Hurricanes run (`EditorUI::SetEnabled`, `--edit` ignored) - authoring is Detroit's. No debug shapes/skinning/point lights/UI world canvases yet - see EDITIONS.md "Phase 3 spike as built". |
| `render/detroit/*` | `DetroitRenderer` - `st::render` on Wicked. `DetroitRenderer.cpp` (interface), `DetroitDraw2D.*` (wi::image, wi::font, the `StUi{VS,PS}` geometry pipeline; each `Begin` records its own command list), `DetroitHost.cpp` (the host half st::App drives: `Initialize(app, hooks)` - effects, game path, `OnRenderPathSetup`, saved options, `mobile_minimal`; `BeginFrame` flushes queued debug shapes; `RenderXREyes`; `Compose(cmd, Game/EditorOnly/XRMirror)` with `OnPreCompose`/`OnCompose`; the ImGui GPU backend). `detroit::Active()` gives Detroit-only code the concrete renderer; `detroit::Native(TextureObject)` the `wi::graphics::Texture`. Created with the app, `render::Install`ed in Initialize after the device. |
| `devui.cpp`, `devui/` | **DevUI** — developer tooling, not game UI: menu bar, backlog, graphics settings, hierarchy/properties, scene manager, About. Gated by `AppConfig::devUI`. |
| `ui/UIComponents.*` | **Game UI, Unity-uGUI shaped.** UI is entities in the scene: `UICanvasComponent` (Screen = over the game image, World = rendered into a texture set as base colour of the canvas object's materials; ConstantPixel / ScaleWithScreen with Unity's log-space width/height match), `UIRectComponent` (anchors/pivot/position/size, y-DOWN, (0,0) top left; `order` = saved sibling index, because entity ids are renumbered on load and changed by a Play-mode restore), `UIImageComponent` (wi::image: texture, tint, 9-slice, filled H/V, rounded corners, gradient), `UITextComponent` (wi::font, SDF, wrap, shadow), `UIButtonComponent` (state tint on a target graphic + click), `UIToggleComponent`, `UISliderComponent` (drive a fill rect's anchors / handle anchor), `UILayoutComponent` (H/V/grid, padding, spacing, alignment, expand, fit), `UIDocumentComponent` (an RmlUi page in the rect). They are REAL component managers ("st::ui::*"), added to every Scene by `wi::scene::AddSceneComponentRegistrar` (SIMTARY engine hook; `InstallUIComponents()` first thing in `st::Run`) - so save/load, undo, templates, merge and the Play snapshot need nothing special. Every UI entity also has a Transform (hierarchy/re-parent need one). `ui::Create(scene, Preset, parent)` builds the presets (Create > UI, bridge, UI Editor). |
| `ui/UISystem.*` | Per frame from `st::App::UpdateGameUI` (after the scene update, scripts and OnUpdate): pointer (window, or the editor's Game Viewport image rect; not while the game holds the cursor) -> layout -> input (Play mode only: hover/press/click/drag bubbles to the nearest Button/Toggle/Slider) -> events. Events call `func <name>(GameObject sender[, bool|float|str])` in every stScript on the component's `eventTarget` (itself when unset) via `ScriptComponent::CallEvent`, plus C++ `AddListener` / `WasClicked`. `PointerOverUI()` tells the game to ignore a click. Render (through `render::Draw2D`, no device code): screen canvases are drawn straight ONTO `render::Get().GameImage()` (the game path's last postprocess RT, its own resting layout kept), right after `wi::Application::Render` - so the HUD is in fullscreen, the Game Viewport and bridge screenshots alike; world canvases into their own RGBA8 targets. Known limits: drawn at the internal resolution (render scale blurs it), no world-canvas input, no gamepad navigation, rotation only rotates an element's own image/text. Taipan `UI.SetText/GetText/SetVisible/SetColor/SetFill/SetOpacity/SetPosition/SetSize/GetValue/SetValue/IsOn/SetOn/Clicked/SetInteractable/PointerOver/DocSetRml/DocSetClass/DocSetProperty/DocSetAttribute/DocGetValue`, getters `GetPosition/GetSize/GetScreenPosition/GetScreenSize/GetColor/GetOpacity/GetFill/IsHovered/IsPressed`, tree `GetParent/ChildCount/GetChild/Find/SetParent`, `Create(type, parent?, name?)/Destroy`, and `UI.On(element, event, target, handler)/UI.Off` - code subscriptions for click, value, enter, exit, down, up (enter/exit/down/up exist only this way); dropped when the element goes or the target's stScript is destroyed. Bridge `ui.create/set/get/list/click/pick/reload/doc`. |
| `ui/UIRml.*` | **RmlUi** (`libs/RmlUi`, submodule pinned at tag 6.3; FreeType 2.13.3 fetched, cached in `deps/freetype`). Built after the /EHsc- /GR- flags - RmlUi checks `_CPPRTTI` and uses its own type ids. One `Rml::Context` per UIDocument entity, sized to its rect in pixels, dp ratio = canvas scale (use `dp` units to scale with the canvas). Its Rml::RenderInterface is a thin adapter over `render::Draw2D` geometry/textures/scissor/transform (Detroit draws it with `assets/shaders/StUi{VS,PS}.hlsl`, premultiplied; file textures are premultiplied in the shader, generated glyph textures already are), files through `wi::helper::FileRead` (pages load out of the asset package by logical path, e.g. `ui/hud.rml`), log to the backlog, fallback font = the engine's embedded Liberation Sans as family `LiberationSans`. `on<event>="Name"` attributes call script handlers. **RmlUi has no default stylesheet: `div`, `p`, `h1` are inline until a .rcss says `display: block`.** Keys reach a focused text field from `st::Run`'s event loop before anything else. No clip masks/filters/layers yet (border-radius clipping of children, CSS filters). |
| `devui/imuieditor.*` | **UI Editor** panel (tab beside the Game Viewport, which stays play-only): shows the game image, click = select the WIDGET under the cursor (nearest Button/Toggle/Slider/Document above the visible hit, so a Button's Text selects the Button), double-click = one level into it, Ctrl+click = deepest, drag = move, 8 handles = resize from that edge, wheel zoom, middle/space drag pan, arrows nudge, Snap, Create menu, drop an image -> UI Image / an .rml -> UI Document at the drop point. Draws the selection, pivot and anchor ticks on the parent. One undo step per drag. UI component inspectors are `devui/imuiinspectors.inl` (included by imcomponentinspectors.cpp; anchor presets popup); Add Component has a "UI components" section. An existing imgui.ini needs `Reset Editor Layout` to dock the new panel. |
| `devui/imviewcube.cpp` | **View cube + orthographic view** of the Editor Viewport (`EditorUI` members). Hand-drawn, not `ImGuizmo::ViewManipulate` (no labels; its top view spins 180 degrees in a left-handed engine). Faces / edges / corners snap the view, arrows orbit and roll 15 degrees, drag orbits, dot toggles ortho, small cube = home; see-through until hovered. It orbits around the selection's depth, else what is at the view centre. Ortho: wheel and W/S change the view height, middle drag pans (both modes). The drawn eye is pulled back along the view (`RenderEditorView`), but not far: fog is measured from the eye, and 2500 m turned the frame into fog. Toolbar Persp/Ortho; bridge `editor.view`. |
| `io/LogFormat.*`, `devui/imbacklog.*` | **Log.** `wi::backlog` entries carry a wall-clock `time` and a `serial`, and `wi::backlog::AddListener` / `GetEntries` (engine) expose them. `LogFormat::Parse` splits an entry into level, source tag (`[script] ...` or `PlayMode: ...`) and message. `InstallConsoleLog()` (first thing in `st::Run`, Windows only - elsewhere the engine already writes stdout) prints every entry to the process console with time, ANSI colour by level and the tag in cyan. The Backlog Viewer is Unity's Console: Info/Warn/Error toggles with counts, text and tag filters, Collapse (identical level+text folded into one row with a count), detail pane with the full selectable text, row menu Copy / Hide tag. It keeps its own rows from the listener (capped at 20k) instead of re-splitting the whole backlog text each frame. A listener must not post. |
| `devui/imassets.*` | **Resource Explorer** — browse a mounted package (which part, what offset, which codec, what hash), and edit one: add / remove / rename / recompress assets and write it back. Lives ONLY in Editor mode, docked along the bottom. Reached through `App::Resources()`. Also lists LOOSE files under `<exe>/assets` that no package holds (all of them in a project that does not pack; rescanned every 3 s). |
| `devui/imcomponentinspectors.*` | **The Properties field editors** — one function per `wi::scene::Scene` component manager, every option each component has. All 38 managers are covered, so the inspector's "no inline editor" list is a missing-table report, not a normal state. `imcomponents.*` stays the ADD/REMOVE catalogue; this is the EDIT surface. Name and Transform are drawn by `imhierarchy.cpp` instead, because they carry panel behaviour (shared row, euler cache, drift check) rather than a field list. |
| `stLoading.cpp` | Default `RenderLoadingScreen` — the pipeline warm-up overlay plus whatever `LoadingState` carries. |
| `SubWinStatus.*` splash art, `SubWinSplashCanvas.*`, `fonts/` | **Startup splash modes** (`AppConfig::splashMode`, `--splash=desktop\|inwindow`). **Desktop** (Auto default on Windows/Linux): `App::BeginDesktopSplash` (from `st::Run`, right after the mounts, before SDL init) reads `desktopSplashImage` (`assets/dsplash.bmp`, 1440 x 810, shown at half size x display scale) and raises the loading window in its borderless look; the game window is created `SDL_WINDOW_HIDDEN`, frames run hidden while `UpdateDesktopSplash` judges the world (`SplashWorldReady`), then `splash_` starts the intro and `RevealGameWindow` shows the window 2 frames later. The art holds the logos; the canvas draws only title (DINish Bold), status (Light) and bar, on the CPU, so X11 and Win32 share one picture. **InWindow** (Android, `--stream`, gamescope, or a missing image): `splashImage` + the overlay, as before. Hurricanes and `--no-splash` never use Desktop. `introVideo` is skipped in the editor. Art templates: `tools/splash_template/`. DINish is compiled in (`fonts/DinishFonts.cpp`, OFL in `fonts/OFL.txt` and `LICENSE3rd.txt`). |
| `render/detroit/DetroitSplash.*` | **In-engine startup splash** (`st::App::splash_`), after the SDL BMP splash and the native loading window: plays `AppConfig::splashVideo` (.tjc, skippable, audio through `st::audio::StreamPlayer`), then holds the last frame / the BMP until `App::SplashWorldReady` - scene loaded, `PipelinesCompiling()` idle 10 frames (RenderMeshes skips draws with no PSO yet, so objects were missing), terrain generation idle, 8 warm frames - or `splashMaxWaitSeconds`, then fades. The game runs underneath; `st::Run` swallows input while it blocks. Off for headless / Hurricanes / `--no-splash`; `--no-splash-video` or env `SIMTARY_SPLASH_VIDEO=0` drops only the video. Video frames upload on their own command list from `App::Render` (staging ring of BUFFERCOUNT+1), drawn in `App::Compose` over ImGui. |
| `video/TjcVideo.*`, `video/tjc.h` | CPU player for TJC streams (tiled-JPEG + motion comp + QOA, vendored single header from `E:/tjc`, decoder only; the vendored copy's try/catch go through `TJC_TRY`/`TJC_CATCH_ALL` for `-fno-exceptions`). Converts only the tiles a frame carried to RGBA8 (BT.709 from 720 lines up). Audio is lifted out by a parse-only pass at Open and served as an `IAudioDecoder` - NOT through the engine's QOA reader, which assumes fixed 5120-sample frames while TJC writes one short QOA frame per video frame. |
| `io/` | `Nbt` (the `.stad`/`.stcd` format), `NbtStore`, `SettingsManager`, `SaveGame`, `PlayerPrefs`, `UserData` (LocalLow path resolver). |
| `io/model/` | **Model import**: `.gltf`/`.glb` through tinygltf v3, `.fbx` and `.obj`/`.mtl` through ufbx. `st::model::Import()` builds nodes, meshes, PBR materials, skins and animations straight into a `wi::scene::Scene`. Images embedded in a `.glb` are registered as `embedded/<stem>/<name>_<hash>.<ext>` with the extension sniffed from the bytes (the resource manager types resources by extension; Blender names images without one, which imported white) and held in `ImportContext::embeddedResources` with their file data until the materials load them (the manager holds resources weakly). Both loaders are C — this workspace is `_HAS_EXCEPTIONS=0`, and a throwing C++ parser would need its own exception settings behind a C boundary. Every byte reaches them through `wi::helper::FileRead`, so a model inside a mounted asset package imports like one on disk. |
| `io/asset/` | **The asset package**: `.strd` index + `.stafp<N>` payload parts + `.stsd` maps. The CONTAINER (index, parts, reader, writer, XXH64, app identity, encryption) is **packlib** (`libs/packlib`, namespace `pk`, a standalone library with its own CMake, CLI and tests - it must never include engine or Framework headers; its CMakeLists fails the build if it does). `AssetFormat.h` / `AssetPack.h` / `AssetPackWriter.h` / `StHash.h` here are thin forwarders that pull `pk` into `st::asset`, so engine code keeps its spelling; `AssetFormat.h` also holds Stratary's own `.stsd` layout and `AssetFlag_FromScene` (= `pk::AssetFlag_App0`). `SceneDescriptor` splits and rebuilds `.wiscene` and registers Stratary's extensions (wiscene/stsd/sttd/staod/tp) with `pk::RegisterExtension` at static init. `AssetSystem` is the only engine-aware file: it mounts packages (with the app identity and key provider st::Run gives it - see below) and installs `wi::helper::SetAssetSourceOverride` so every engine read resolves through them. Android serves packs out of the APK through `pk::SetMapFallback` (installed by `io/ApkFiles.cpp` Init). Reach it anywhere via `st::AssetSystem::Get()`, or `App::Assets()`. |
| `script/` | **Taipan scripting** (Lua stays in the engine). `ScriptSystem` owns the one VM (main thread, created on first use, coroutines stepped on scene time after the scene update), `ScriptBindings.cpp` is the engine API scripts see (`scene.find`, `log.*`, `Entity`), `ScriptComponent` is `stScript` - one script instance per entity. Talks to Taipan only through `libs/TaipanBridge/StTaipan.h`. |
| `script/InputBindings.*` | **Taipan input by control name** (2026-11-26): `Input.GetControl/GetControlDown/GetControlUp/GetStick` read `"e"`, `"pad a"`, `"pad leftstick"`, `"xr right trigger"`...; `Input.UseMap/Bind/BindAxis/BindVector/Unbind` edit the action map `Input.GetButton/GetAxis` read (restored when the VM shuts down, i.e. on Stop); `XR.ControllerTracked/Position/Rotation/Vibrate`. |
| `input/InputActions.*` | **The action-map input model**, in the shape Unity's Input System uses: `Registry` (every map the game registered) → `ActionMap` ("Player", "UI") → `Action` (a name plus a control type: Button / Axis / Vector2) → `Binding` (one control, optionally a composite arm, with scale/invert processors). `ActionRuntime` evaluates one map for one player index. Bindings cover keyboard, mouse (button, delta, wheel), gamepad (button, axis, stick) and touch. |
| `input/Motion.*` | **Pad motion controls** (2026-11-22): the SDL backend now enables a pad's gyro + accelerometer on open (`SDL_GameControllerSetSensorEnabled`) and polls them each frame into `ControllerState::gyro/accel/has_motion` (SIMTARY, `wi::input::GetMotion`); the DualSense/DS4 touchpad click is mapped to `GAMEPAD_BUTTON_14` (= PLAYSTATION_TOUCHPAD; unmapped SDL buttons used to `assert(0)`). `motion::Update` (from `BeginFrame`) learns the gyro bias while the pad is still, runs a complementary tilt filter (gyro + gravity, ~0.5 s), and feeds two action sources: `Source::GamepadGyro` (rate, yaw right / pitch up, rad/s x sensitivity) and `Source::GamepadTilt` (roll right / pitch forward from the recentred pose, -1..1 at `tiltRange`, deadzone). `Mode` Off / Look / Steer gates them (only the named one reads non-zero). Builders `.Gyro(scale, MotionComponent)` / `.Tilt(...)`. SDL axes assumed: +X right, +Y up, +Z toward the player - **untested on a real pad**; `invertTilt*` exist for a mirrored model. |
| `input/InputComponent.*` | The `"stInput"` NATIVE COMPONENT — Simtary's `PlayerInput`. Attach it to the entity that should receive input (`NCA_0_actionMap`, `NCA_0_playerIndex`), and sibling components read the actions off it as a local component instead of out of a singleton. |
| `input/InputSystem.*` | Owns the `Registry` (`Actions()`), the ImGui/editor device gating, and SDL relative-mouse ownership. Also still carries the ORIGINAL flat keymap (`Down("Sprint")`, `Axis("MoveX")`, `MoveVector()`) unchanged, for the scenes written against it. |
| `crash/CrashHandler.*` | sentry-native + Crashpad, offline only; launches `SimtaryCrashReporter`. |
| `render/LensFlare.*` | Procedural screen-space flare (`assets/shaders/StLensFlare*`). Hidden by whatever stands in front of the sun: the vertex shader takes nine taps of the render path's depth copy at the sun's screen position and the fraction that is still sky fades the whole flare. |
| `scene/Ray.*` | `st::Raycast` / `st::RayHit` / `st::RayQuery` — one raycast over either backend: `Mesh` (`Scene::Intersects`, hits anything drawn, no body needed), `Physics` (`wi::physics::Intersects`, Jolt bodies only), `Both` (nearer wins) or `None`. Also `st::LocalAxes` — the ONE forward-axis table, shared by the projector, laser, ray and optics. |
| `scene/DayNight.*` | `st::DayNight` - the daylight / time-of-day system. One clock drives one directional light plus the scene's weather: the sun's arc, its colour and intensity, the ambient level, the stars and the sky exposure. The sun is placed ASTRONOMICALLY by default (NOAA solar position from latitude, longitude, time zone and day of year), so it rises in the east and the day is the right length for the place and season; `geographic` off falls back to the simple overhead hoop a hand-rolled cycle usually is. `AppConfig::dayNight` (Off / Adopt / Create) decides what a scene load binds it to. Reach it anywhere via `st::DayNight::Get()`, panel in `Simtary > Day / Night & Weather`. It also owns the WEATHER: `WeatherState` is the continuous half (cloudiness, cloud darkness, fog density/start/band, wind speed/heading/turbulence, rain, exposure and ambient scaling) and seven named `WeatherPreset`s expand into it. `SetWeather(preset)` eases from what is on screen into the new state over `transitionSeconds`; `Weather()` is what the scene is showing this frame and is what gameplay should read. `autoWeather` re-rolls a preset every `autoIntervalHours` of GAME time from a seeded LCG, so the same seed gives the same weather everywhere. |
| `scene/SceneSnapshot.*` | **Edit / Play mode (Unity's).** `PlayControl` carries the mode: in **Edit** the scene is drawn but nothing runs - `SceneManager::Update(dt, editing)` skips the scene class's `Update()` and calls `StepSceneFrozen` (1e-6 s step, physics off, scripts/animations/sounds/videos paused for the call; a scene only ever updated at dt = 0 draws no meshes), and `nativeComponents.lifecycleEnabled = false` (instances built for the inspector, never started). **Play** (`Play()`/`Step()` from Edit, F5 with the editor open) takes a `SceneSnapshot` - every entity in its own archive, ids kept, ~8 ms / 6 MB for Scene1. **Stop** restores it as a diff: play-made entities removed, each captured entity re-serialized and byte-compared, only changed ones read back (unchanged meshes are never rebuilt), all native instances destroyed, physics reset, day/night clock restored, pools forgotten, Taipan VM shut down (Unity's domain reload: module globals reset; `Time.time` is `PlayControl::SceneTime`, 0 at Play). Terrain is excluded both ways (kept like Unity's TerrainData). Transitions are applied by `App::ApplyPlayModeTransition` at the top of a frame. A game launched playing has no snapshot: Stop reloads the scene file into Edit. `--edit` (dev build) opens in the editor in Edit mode; closing the editor in Edit mode presses Play. The editor keeps a separate undo history per mode, refuses Save in Play mode, frames the viewport orange while playing; pools work only in Play. Bridge: `play {state: play|stop|...}`, `ping.mode`. |
| `scene/PlayControl.*` | `st::PlayControl` - the scene transport. `st::App::Update` hands it the real frame delta and passes what comes back to the scene and the daylight system, so ONE place decides how much time the world sees: `Playing` (realtime x `timeScale`), `PlayingNoPhysics` (animation and logic run, `wi::physics::SetSimulationEnabled(false)`), `Paused` (dt = 0, physics off, `Step()` lets single frames through at `stepDelta`). `Reset()` is a real `SceneManager::Reload()` - Unload + Load - because a scene made of native components holding their own state cannot be rewound. The transport row is drawn on the EDITOR TOOLBAR, beside the gizmo buttons - `GUI(compact)` is the SmallButton form that fits a menu-bar row. It is not on the DevUI menu bar: that is the application's menus, and five buttons plus a slider across it pushed Help and the fps readout off the end. `Simtary > Play/Pause/...` and F5/F6/F7/F8 reach the same transport with no editor open. |
| `scenario/` | **Scenarios** (timelines) + **.gr3ds** (Garuda Redact's 3D scene: scene + embedded resources + scenarios in one file). Pure model `Scenario.*` (tracks Transform / Camera Cuts / Activation / Event / Lens / Light, eased keys, GUID bindings, NBT; `tests/scenario_test.cpp`), `ScenarioPlayer.*` (AppSystem "scenario": evaluate before the scene update, Camera Cuts through `CameraManager::SetOverride` + `DriveFromEntity`, preview put back by `StopPreview`), `Gr3dsScene.*` (save / load / open; `io/Gr3ds.*` is the file layout), `ScenarioBridge.*` (gr3ds.* / scenario.* bridge commands). Editor panel `devui/imscenario.*`. Design + status: SCENARIO.md. |
| `dev/DevBuild.*` | **Dev build mode** (`-DSIMTARY_DEV_BUILD=ON`, or a game's `win_x86-64-dev` preset). Editor saves under the game's `assets/` are mirrored into the project's source `assets/` (`MirrorToSource`), Resource Explorer edits to the dev package are written back as source files (`AssetExplorer::ExportEditsToSource`, removals go to `assets/.trash/`), and `st::Run` re-runs the build's stpack conversion at launch when the source tree changed (`SyncAssets`, before anything is mounted). `--devsync` forces, `--no-devsync` skips. No-ops in a normal build. |
| `vehicle/` | **Drivable vehicles** on the engine's Jolt vehicle. `VehiclePreset` is real vehicles as data (HMMWV M1097A2: published specs, estimates marked). `VehicleComponent` is the `"stVehicle"` native component: applies a preset to its entity's rigid body (`applyPreset` off keeps hand tuning), binds visual wheels by name, turns an `stInput` "Vehicle" map into driver input (rate-limited steering, brake-to-reverse) and reads `wi::physics::GetVehicleTelemetry` back every frame. `FitVisual()` (inspector button, bridge `vehicle.fit_visual`) scales a child model to the preset wheelbase, turns its front to +Z and puts its wheel centres on the simulated ones - an authoring step, saved with the map. `VehicleHudComponent.cpp` is `"stVehicleHud"`: speed/gear/rpm, simulated-vs-published table (top speed, 0-48, 0-80, braking 50-0), telemetry and the terrain layer under each tyre, drawn through `GuiHooks`. The seam the tyre, drivetrain and soil models plug into. |
| `scene/CameraManager.*` | **Main camera** (2026-11-26). `stMainCamera` and `stChaseCamera` derive from `st::GameCameraComponent` (`priority`, `xrHeadRotation`) and write the game camera only while `CameraManager::Main` is them: highest priority among enabled + usable, ties lower entity id. `xrUseFov` (default off) shows the camera's field of view in the headset (zoom; eye projections' tangents scaled, compositor told the headset's own; untested in a headset). Taipan `Camera.SetFov/GetFov` (degrees) / `SetFocus(obj, distance, aperture)`. `xrDepthOfField` keeps blur on in the eyes. `HoldLens/RestoreLens`: the game camera gets its lens back when an stMainCamera hands over to a camera that sets none. A disabled `stInput` reads zero. `SetMain(entity)` raises its metadata priority (saved with the map; adds an stMainCamera if there is none), `Next()`. Inspector "Set as main camera" (Camera component and both components), Taipan `Camera.SetMain/Main/Next`, bridge `camera.main`. `xrHeadRotation` off = head-locked VR view: eyes keep the camera's whole orientation, frames submitted in the OpenXR VIEW space; `xrHeadPosition` off = eyes stay around the camera position, only their spacing kept (both untested in a headset). Editor Viewport draws the headset's frustum (cyan) and head yaw/pitch/roll (Debug > Headset view). |
| `scene/SceneSnapshot` `KeepPlayState` | **Save State** (transport button / `play {state: keep}`): Stop without restoring. Native instances destroyed, entities that are neither the scene's own at Play (or at load, launched playing) nor created through the editor's history are removed, physics bodies rebuilt from current transforms. In memory only - Ctrl+S writes. Systems holding entity ids must tolerate their entities vanishing (Simtary's GeoStream does since this). |
| `scene/ChaseCameraComponent.cpp` | `"stChaseCamera"`: the game camera follows its entity from behind (+Z forward), eased, right mouse orbits, wheel zooms, never below authored ground. Runs on `PlayControl::RealDelta()`. |
| `scene/MainCameraComponent.cpp` | `"stMainCamera"`: Unity's MainCamera - the game view looks through the entity it is on (+Z forward, +Y up), lens from its CameraComponent. The world matrix is re-orthonormalised, so a camera under a scaled or mirrored imported node still gives a straight view. Several in a scene: highest enabled `priority` wins. LateUpdate; carries the audio listener. Do not run it beside an active `stChaseCamera` - both write the game camera. |
| `scene/GuiHooks.*` | `st::GuiHooks::Get().Add(fn)` / `Remove(id)`: GAME UI a native component draws, called from `SceneManager::OnGUI` after the scene's own. Add in `Start`, remove in `Destroy`. |
| `dev/EditorBridge.*`, `dev/Json.*` | **Editor bridge** (dev build only, `--no-devbridge` to skip): newline-JSON over TCP 127.0.0.1:57230, token in `<cwd>/devbridge.json`, every request run on the main thread in `Pump()` (from `st::App::Update` after input). Commands: scene, entity, metadata, native, rigidbody, model import, terrain create/generate/brush/sample, play transport, input injection (`st::input::InjectAction`, works unfocused), camera, screenshot, editor mode, Taipan, vehicle fit/reset/telemetry - `help` lists them. `Json` is exception-free (array access via `At(i)`). |
| `damage/` | **Breakable parts** - `"stDamage"` (`DamageComponent.cpp`, API `Damage.h`). `parts` = comma list of node names under the entity, each with `partHealth`. At 0 a part BREAKS: it moves under a new root `Debris_<part>` (world pose kept) that gets a dynamic CONVEX_HULL rigid body whose geometry is a hidden proxy mesh `DebrisHull_<part>` built from the part's own vertices (`mesh_source = ProxyEntity`), mass = surface area x `debrisDensity` (15 kg/m2: a UH-60 blade ~140 kg, tail rotor ~67). The body gets its velocity once Jolt has built it (the vehicle's + a kick, plus the spin a `DamageHooks::debrisSpin` reports, capped at `maxEjectSpeed`). **`DamageHooks`** (`SetHooks/ClearHooks`, kept by (scene, owner) so start order does not matter) are how whatever simulates the vehicle takes part without stDamage knowing it: `debrisSpin` (a rotor's spin for its parts), `partBroken`, `destroyed`. Simtary's stFlight registers them and also owns crash detection (touchdown sink rate, rotor strikes) - see `../Simtary/CLAUDE.md`. `st::damage::ApplyExplosion(scene, at, kg)` damages parts within 4 x kg^(1/3) m (Milistry's DetonateHere calls it when not a client); `DestroyVehicle(scene, owner, why)` breaks everything quietly and raises one `crash` event; `Parts()` lists them; `SetPartBrokenHandler` lets the game add effects (Milistry: a small effects-only explosion, no push/damage so breaks do not chain). Input action `BreakPart` (Milistry Helicopter map: K) breaks the next intact part; inspector Break buttons; bridge `damage.break/hit/status`. The component removes its debris in `Destroy()` (a scene reload unloads only map entities). Not yet: repair, persistence, networking. |
| `terrain/` | **Authored terrain** - what `wi::terrain` lacked: data you can edit. `TerrainData` is a sparse tiled grid (128² samples per tile, height + normalised paint weights per layer, `SoilParams` per layer for tyres/soil). `TerrainGenerate` writes biomes or a heightmap INTO it once. `TerrainSystem` installs a `wi::terrain::Source` on the engine terrain so every chunk (mesh, Jolt heightfield, blend layers, grass) is built from the data, runs edits only while the generator is idle, writes the data into `Terrain::authored_data` on `Flush()` (the editor calls it before every save), and is the ground query physics reads (`Sample`, `Soil`, `Raycast`). Panel: `devui/imterrain.*`, the docked **Terrain** window (Create / Edit / Layers, Roblox-style brushes in the Editor Viewport). **Layer textures**: `SetLayerTextures` puts colour / normal (+Y up) / ARM maps on a layer's material plus a tile size in metres, stored as the material's `texMulAdd` = whole repeats per chunk (>= 2; 1 means "engine rule"), which `terrainVirtualTextureUpdateCS.hlsl` `LayerUV` honours at every distance - the engine's own rule changed the pattern size with distance. **Anti-tiling** (same shader, `SampleLayer`): such layers are sampled twice - at the tile size and at 0.43x with an offset - and blended by world-space gradient noise (3 patches per chunk), and the colour gets slow light/dark macro variation (0.85-1.12). World position = chunk + uv in chunk units; the chunk reaches the shader packed into `TerrainVirtualTexturePush::chunk_xz` (16 + 16 bits signed - the push block is at the engine's 12-dword root-constant limit). It is a bake into the virtual texture, so it costs nothing per frame. Not solved: steep faces stretch (top-down projection; the bake has no slope to do triplanar). `FindTextureSets` lists every `<name>_diff` in the packages with its `_nor_gl`/`_arm` siblings (Poly Haven naming); Layers tab > Texture set / Tile size; bridge `terrain.texture_sets`, `terrain.layer_textures`. **Grass**: `SetGrass` (card atlas columns x rows, height, variation, density, view distance, crossed cards) writes the engine terrain's `grass_properties`/`grass_material` AND its scene grass entity (what `Generation_Restart` reads back), alpha-tested double-sided cards; Layers tab > Grass; bridge `terrain.grass`. An atlas needs its transparent pixels colour-padded or mips bleed black into the edges. A card's width is its atlas cell's aspect x height, so wide clumps want wide cells (Milistry's atlas is 2 x 4 cells of 2:1) - a square cell around a wide clump is half empty and still pays the overdraw. **Distance thinning** (SIMTARY, `HairParticleSystem::thinDistance` -> `xHairThinDistance` in `hairparticle_simulateCS.hlsl`): terrain grass keeps every strand out to a quarter of the view distance and (thin / d)^2 of them beyond, the kept ones shrinking in as they near their cut (never below 10 %, and a culled strand keeps full length: a zero-length strand normalises a zero vector, stores a NaN tail in the simulation buffer and later draws as a smeared flat card - stripes seen from above; the sim also resets NaN tails now). Terrain grass turns the engine's CAMERA_BEND off (it laid wide cards down in parallel rows when looking down) and has a `stiffness` setting (default 3, engine 0.5). Flighttest: density 6 at 80 m costs ~1.3 ms on an RTX 5050 laptop (16 % at 120 fps), against ~4 ms for the old density 2 / 60 m without it. **Props** (trees, bushes, rocks): `AddProp(modelPath, PropSettings)` imports the model, keeps its biggest object as ONE serialized entity (rotation + scale only, large-world flag clear) in the engine terrain's `props`, parks its mesh (LODs generated) and materials under the terrain, and the engine scatters copies chunk by chunk around the camera, all sharing that mesh. `Prop::region` is the PAINT LAYER here: `wi::terrain::Source::Paint` (SIMTARY) gives the real normalised weight - the chunk blend weights are stacked, so layer 0 read 1 wherever it had any paint. Engine fix in the placement: a transform read from an archive comes back LARGE_WORLD with the absolute it was saved with, so `UpdateTransform` put every copy at its chunk origin - the prop code now clears the flag. `GetProps`/`UpdateProp`/`DeleteProp` (not Set/RemoveProp - Win32 macros); Layers tab > Trees and props; bridge `terrain.props`. Test: `tests/terrain_data_test.cpp`. |
| `net/` | **Multiplayer** (dedicated, authoritative) - `Transport` (the library seam), `GnsTransport.cpp` (UDP, GameNetworkingSockets prebuilt by `tools/build_gns.ps1` / `.sh`), `TcpTransport.cpp` (plain sockets, newest-only unreliable), `NetMessage.h` (bounds-checked codec), `NetSession` (`--server` / `--connect` / `--transport` / `--server-config`, handshake, reconnect, kick, stdin console, game message handlers >= 64), `VehicleSync` (every machine simulates every vehicle; server input + 30 Hz snapshots, soft correction). `--server` runs HEADLESS (`st::IsHeadless`, engine `GraphicsDevice_Null`). Portable Linux server build + packaging: `MULTIPLAYER.md`. Bridge `net.status`, `net.console`. |
| `net/Replication.*`, `net/NetObjectComponent.cpp` | **Generic replication** (MULTIPLAYER.md v2): `stNetObject` (syncTransform, ownerAuthority) or `Replication::Spawn(template, pos, rot, owner)` makes an entity networked. Placed objects matched by EntityGUID / name path; spawned ones by template path. Server sends changed local transforms at 20 Hz (keyframe 1 s), clients interpolate 100 ms behind; owner-authority objects are driven by their client; whatever a machine does not drive is a kinematic proxy. Messages 20..29; state (layer/light/metadata/name components at 10 Hz when changed) and NetVars (`SetVar/GetVar`). Since 2026-11-29: `factory:<name>` spawns (`RegisterFactory`, C++-built objects), per-object `SetStream` live data (msgs 28/29, from whoever drives it), `SetWorldFrame` (large-world roots in a shared frame - Simtary fills it with ECEF on geo maps; `RefreshPoses` after a re-centre), and client-driven objects played back smoothed on a host. Bridge `net.objects/spawn/despawn/owner/var`. Taipan side: `script/NetBindings.*` - `Net.FireServer/FireClient/FireAllClients` + `Net.OnServer/OnClient` (messages 30/31, delivered in place offline / on a host), `Net.Spawn/Despawn/Owner/SetOwner/SetVar/GetVar/OnVar` (Spawn also takes ownerAuthority + localOnly, 2026-11-29), `Net.ObjectCount/ObjectAt/TemplateOf` (walk the replicated objects), player queries, `OnPlayerJoined/Left` on server scripts; stScript `runOn` = Everywhere / Server only / Client only. `stNetObject.localOnly` = components only the owner's machine runs (NCE_ flags are per machine). `stNetPlayerSpawn` (template, spacing, localOnly) spawns one owned copy per joining player. Editor "Net Play" / bridge `net.play` = `dev/NetPlay.*` (server + N clients of the open scene via `--scene-file=`). |
| `stream/StreamHost.*` | **Streaming (BHS)** - `--stream[=port]` (+ `--stream-size=`, `--stream-fps=`, `--stream-kbps=`, `--stream-bind=`, `--stream-window`): hidden stream-sized window, every finished frame copied into a shared texture ring and handed to the prebuilt `bhs.dll` (hardware H.264 + WebRTC), the browser viewer's input injected back (`wi::input::InjectButton`, ImGui events). A connected viewer counts as window focus (input gate, standby cap). DirectX 12 / Windows only; compiled to a stub without `deps/bhs-install` (`SIMTARY_HAS_BHS`). `Simtary/bhs/` is the standalone library + protocol (`PROTOCOL.md`), `CLOUD.md` the design. |
| `stream/SharedTextureCache.*` | **Shared texture cache** (2026-11-28). With `bhs_texcache.exe` running (bhs, `deps/bhs-install/bin`), every DX12 Stratary process connects at start (`--no-texcache` skips; no broker = nothing changes) and installs itself as `wi::resourcemanager::SharedTextureProvider` (SIMTARY engine hook). A block-compressed image import (material textures by default, GeoStream/GeoTerrain tiles) is keyed by a 128-bit hash of the FILE BYTES + import flags + `sizeof(TextureDesc)` + adapter LUID, so the same image under another name or from another game matches. Hit: `GraphicsDevice::OpenSharedTexture` (DX12: `CreateTexture` with an imported handle, `OpenSharedHandle`) - no decode, no upload. Miss: the BC texture is created `ResourceMiscFlag::SHARED` and offered to the broker BUFFERCOUNT+2 frames later (GPU compression done). The broker holds the NT handles (no GPU: a handle keeps the memory alive after the creator exits), refcounts per client, drops a client's refs when its pipe closes, keeps up to `--keep-mb` (1024) of unused entries LRU. Only BC textures are shared (read-only, no render-target compression state between processes); uncompressed and streamed (DDS) imports stay private. Measured TFW Nellis: first session 1029 MB, every further one 719 MB instead of 902; the creator pays ~130 KB extra per shared tile (committed allocations), so it pays off from the 2nd session. Bridge `texcache.status`. |
| `xr/XRSystem.*` | **VR (OpenXR)** - `st::xr::XRSystem`: instance, headset, D3D12 session on the engine's device, session state machine, frame loop. `SetAnchor(Heading|Full)` (2026-11-22): Heading = the head gets only the game camera's heading (horizon level - walking, driving); Full = the head rides with the camera's whole orientation (cockpits: a rolling aircraft rolls the view). TestFlightWorld picks Full while the camera is within 6 m of the aircraft. **Stereo clouds** (2026-11-23): volumetric clouds were ray marched per eye (own quarter-res noise + temporal history), so the eyes saw different clouds. The right eye path now has `RenderPath3D::cloudStereoSource` = the left eye (SIMTARY): instead of `Postprocess_VolumetricClouds` it runs `Postprocess_VolumetricClouds_Stereo` (`volumetricCloud_stereoCS.hlsl`), filling its half-res cloud buffer from the left eye's finished one by view DIRECTION (left VP in `MiscCB::g_xTransform`, w = 0); where near geometry blocked the left eye or the direction is outside its view it uses the scene cloudmap; never over its own nearer geometry. One cloud march per frame instead of two. **Hand controllers through OpenXR actions only** (2026-11-22, user: PS Move via PSMoveServiceEx, "read input via OpenXR only"): action set "gameplay" created with the instance (aim/grip pose, trigger, squeeze, stick, stick click, primary, secondary, menu, haptic; both hands as subaction paths), suggested bindings for khr/simple, htc/vive, valve/index, oculus/touch (a rejected profile is logged and skipped), attached + aim spaces per session, `xrSyncActions` each frame after `xrLocateViews` (FOCUSED only). `Controller(hand)` = values + aim pose in seat space + tilt against the recentred pose in degrees (`tiltForward` / `tiltRight` / `twist`); `RecenterControllers()` (also on head recenter), `Vibrate(hand, amp, s)`; profile logged on INTERACTION_PROFILE_CHANGED. Action source `Source::XRController` + `.XR(hand, XRInput::...)` (tilt values scaled by motion::Settings tiltRange / deadzone). Untested in a headset. Opt-in per run with `--xr` (which also picks DX12); inert otherwise. Loader fetched by CMake (`SIMTARY_ENABLE_OPENXR`). Step 1 of `VR.md` - nothing rendered to the headset yet. Bridge `xr.status`. |
| `xr/XRComponents.cpp` | **VR native components** (category XR, 2026-11-23): `"oxrHead"` (was oxrRotator; `MigrateXRComponents` renames old maps on load, position off) publishes the head in seat space - `Pose()` with `posX/Y/Z`, `yaw/pitch/roll` filters, read every frame - and with `applyToObject` moves its entity: rest pose + head, in `Update` so children follow the same frame. C++: `xr/XRComponents.h` (`XRHeadComponent`, `ReadHead()`). Taipan: `XR.IsRunning/HeadTracked/HeadPosition/HeadRotation/HeadAngles(obj?)/Recenter`. `"oxrController"` places its entity at a hand controller in `LateUpdate`: `hand` left/right, `pose` aim/grip, `space` Seat (local to the parent - put it under the seat/cockpit) or Camera (world, `XRSystem::SeatToWorld(GetCamera())` - the same anchor the eyes use), `showModel` = a 4 x 4 x 14 cm stand-in cube child, hidden while untracked; attach hand models / tools under it. Both inert without a session. XRSystem gained `Head()`, `SeatToWorld(camera)`, grip pose per controller (`gripValid/gripPosition/gripOrientation`), the anchor maths shared (`AnchorOf`). TestFlightWorld no longer flies with VR controllers (user: disable as flight controller). |
| `scene/DayNightComponent.cpp` | The `"sticDayNight"` NATIVE COMPONENT - the same system attached from the editor, so place, date, clock speed, look and weather are scene data that saves with the map and needs no game code. `NCA_*_weatherPreset` names the sky, so a map opens in the weather it was designed for. |
| `scene/RayComponent.*` | The `"sticRay"` native component: a raycast bolted to an entity, re-cast every frame. The shared seam for a laser sight, a rangefinder, an interaction prompt and an “am I aiming at it” HUD. |
| `render/Framebuffer.*` | `st::gfx::Framebuffer` — an off-screen surface you draw into and hand to a material, a light mask or a projector. CPU mode wraps libgfx (`GFXcanvas`) and owns the staging texture, row pitch and flip; GPU mode is a render target you draw into with `wi::image`/`wi::font` between `Begin()`/`End()`. Detroit-only (render boundary list). |
| `render/GraphicsAPI.*` | `st::GraphicsAPI` (Auto / DirectX12 / Vulkan) - which backend the process runs on, resolved once at startup from the command line, `options.stad`, `AppConfig::graphicsAPI` and the platform default, with a fallback when the chosen runtime is not installed. `CreateGraphicsDevice()` builds the device and points the shader path at the matching cache folder; `ActiveGraphicsAPI()` is what actually came up. |
| `display/DisplaySettings.*` | Player-facing video options: window mode, monitor, resolution, refresh rate, v-sync, frame cap, render scale, and the graphics backend for the next launch. NOT DevUI — `st::App::Display().GUI(app)` drops into a game's own options menu, and DevUI renders the same panel in its Display tab. Sole owner of v-sync and the frame cap; `GraphicsSettings` deliberately no longer carries them. |
| `audio/faust/` | `FaustManager` (OpenAL DSP host) + `FaustProcessor<T>`. Starts with no processors — games register their own AOT instruments. |
| `SubWinStatus.*` | The native (Win32/X11) loading window, on its own thread, because a blocking `Scene::Load()` means no ImGui frame can be drawn. Two text lines - a phase and a dimmed, middle-elided detail line - plus a progress bar. Every setter is thread-safe; the detail line is written from loading workers. |
| `anim/`, `eventBus.*`, `ZmqHandler.*` | Animation descriptors (`.staod`, NBT — read through `wi::helper::FileRead`, so they resolve out of a mounted asset package), main-thread event bus, ZMQ bridge, native (Win32/X11) loading window. |

### Project hook surface (`st::App`)

Content: `RegisterScenes`, `OnKeyRegister`, `OnInitialize`, `OnExit`.
Frame: `OnUpdate(dt)`, `OnFixedUpdate()`.
UI: `RenderUI()` (game UI, always), `RenderDevUI()` + `OnDevUIMenu()` (dev only),
`RenderLoadingScreen(state)`.
Render: `OnRenderPathSetup(path)`, `OnRender()`, `OnPreCompose(cmd)`, `OnCompose(cmd)`.
Input: `OnEvent(SDL_Event) -> bool` (true = consumed).
Scenes: `OnSceneLoaded(name)`, `OnSceneUnloaded(name)`.
Instance methods: `Audio()`, `Assets()`, `RequestQuit()`,
`IsDevUIVisible()/SetDevUIVisible()/ToggleDevUI()`, `Loading()`,
`SetLoadingStatus(text, percent)`.
Also `HandleDroppedFile(path)` — `st::Run` calls it for `SDL_DROPFILE` after `OnEvent`
declines, and the default hands it to the DevUI Asset Explorer.

**DevUI vs game UI is the important distinction.** Anything in `devui/` is tooling and
must stay behind `IsDevUIVisible()`. `AppConfig::devUI` is `Visible` (dev default),
`Hidden` (compiled in, `devUIToggleKey` opens it) or `Disabled` (never drawn;
`SetDevUIVisible(true)` is a deliberate no-op so a shipped build cannot be opened up).
When adding a panel, ask whether a player should ever see it — if not, it belongs in
`devui/` and behind that gate, or in `Scene::OnDevGUI()` rather than `Scene::OnGUI()`.

Namespace is `st::` throughout (`st::App`, `st::InputSystem`, `st::nbt`,
`st::userdata`, `st::crash`). `st` is also the file prefix used by the engine core
for its own additions (`stAudio`, `stNativeComponent`).

## Build

```powershell
cmake --preset win_x86-64            # -> build/win_x86-64
cmake --build --preset win_x86-64
```

Also builds every sibling game with `-DSIMTARY_BUILD_PROJECTS=ON` — the fast way to
check a framework change still compiles everywhere.

Out-of-source only; in-source builds are blocked. Presets are in `CMakePresets.json`;
`SIMTARY_PLATFORM_ARCH` (`cmake/SimtaryPlatform.cmake`) derives the `win_x86-64` tag
that keys the build directory.

Tests: `ctest` in the build dir (currently `nbt_test`).

`build_number.txt` is project-level. The `SIMTARY_BUILD_PROJECTS` sweep forces
`SIMTARY_BUMP_BUILD_NUMBER=OFF` so a workspace compile-check never advances a game's
counter; only a build of that project does.

## The CMake API games use

`cmake/SimtaryBootstrap.cmake` is the single include a game needs; it pulls this
whole workspace in with `add_subdirectory(... EXCLUDE_FROM_ALL)` and exposes:

- `simtary_add_app(NAME ... ORGANIZATION ... ICON ... [SOURCE_DIR] [ASSETS_DIR] [CONTENT_SUBDIR] [SCENE_SUBDIR] [RESOURCE_SUBDIR] [EXTRA_SOURCES|INCLUDES|LIBS] [NO_SHADER_WARM] [NO_CRASH_REPORTER] [PACK_ASSETS] [PACK_ONLY] [PACK_NAME] [PACK_PART_SIZE] [PACK_LEVEL] [PACK_ON_CONFLICT] [MODULE] [MODULE_NAME])`
- `simtary_pack_assets(TARGET ... CONTENT_DIR ... [SCENE_SRC_DIR] [RESOURCE_DIR ...] [ON_CONFLICT] [NAME] [PART_SIZE] [LEVEL] [PACK_SUBDIR] [SCENE_SUBDIR])`
- `simtary_compile_shader(TARGET ... SOURCE ... PROFILE ... [ENTRY] [OUTPUT_NAME])`
- `simtary_faust_regen(NAME ... CLASS ... DSP ... OUTPUT ...)`
- `Simtary::AppFlags` — the exceptions-off / RTTI-off contract as an INTERFACE target.
  Games are sibling directories, so they do NOT inherit this workspace's
  `add_compile_options`; `simtary_add_app` links the target for them. Any new app-side
  target must link it too, or its objects will not be ABI-compatible with the engine.

Changing the flags means changing them in ONE place: `SIMTARY_APP_OPTIONS` /
`SIMTARY_APP_DEFINITIONS` in `CMakeLists.txt`, which feeds both the directory-scope
`add_compile_options` and `Simtary::AppFlags`.

## Design details worth knowing before changing things

**Third-party build order is load-bearing.** sentry, libzmq and openal-soft are added
*before* the project-wide `/EHsc- /GR- /_HAS_EXCEPTIONS=0` flags, because they use
exceptions/RTTI internally and must build with their own defaults. libgfx is added
*after*, because it uses neither and must stay ABI-consistent with the engine.
"Before" only protects a target that lives in a SUBDIRECTORY: `add_compile_definitions`
reaches every target in its own directory whenever it was declared, so a library
declared in this top-level file still gets `_HAS_EXCEPTIONS=0` (SimtaryModelIO does - check
the generated `.vcxproj`). (JSBSim, which has the same need, now lives in the Simtary extension.) That is why `SimtaryScript` comes in
through `add_subdirectory(libs/TaipanBridge)`.

**Taipan is the framework's scripting language; Lua stays the engine's.** The two never
meet: `wi::lua` (ScriptComponent, `startup.lua`, the backlog console) is untouched, and
Taipan lives in `Framework/script/` on top of `libs/Taipan` (a git submodule of
TaipanLang, unpatched - pin and bump steps in `libs/TaipanBridge/TAIPAN.md`). Taipan throws for every script error, so only
`libs/TaipanBridge/StTaipan.cpp` includes `taipan.h`; everything else uses `StTaipan.h`, a
POD, non-throwing surface whose natives record errors and let the bridge raise them after
they return. `tests/script_bridge_test.cpp` builds like a game (exceptions off) and fails
if any script error escapes. Scripts are `stScript` components (one instance per entity,
`onStart/onUpdate/onFixedUpdate/onDestroy(Entity self, ...)` - `start` is a Taipan
keyword), read from `assets/scripts/` through `wi::helper::FileRead` so they load out of
the asset package; the engine API they see is `Framework/script/ScriptBindings.cpp`.
`Simtary > Taipan Console` runs code and writes the `.tpi` stub for the language server.


**A blocking `Scene::Load()` is why there are two loading screens.** No ImGui frame
can be drawn while the main thread is inside `Load()`, so `st::App::Update` raises the
native `SubWinStatus` window (its own thread, Win32/X11, no SDL) around any scene
transition, and `Scene::ReportProgress()` writes into it. The ImGui
`RenderLoadingScreen` overlay only covers the non-blocking cases — chiefly the
first-launch pipeline warm-up. Do not "simplify" one into the other.

**A project's `assets/` has two content folders, and the split is what keeps the rules
simple.** `assets/contents/` is "everything in here becomes a packed resource" — no
exception list, no per-extension carve-out. `assets/scenes/` holds the `.wiscene`
SOURCES, which are not resources at all: they are what a `.stsd` is converted FROM, and
a map left inside `contents/` would be packed AND copied loose, ~37 MB of duplicate each.
`simtary_add_app(SCENE_SUBDIR ...)` names the folder, `stpack pack --scene-src` is what
reads it, and its maps' textures still land in the same package. Maps left inside
`contents/` are still converted, so an older layout keeps working.

**A `.stsd` among the sources is passed through, never converted.** It already IS the
converted form — the resource block a `.wiscene` carries was lifted out when it was
made — so the packer copies it to `<exe>/assets/scenes/` byte for byte and reads only
its reference list, to report which of the resources it names the package will not
hold. This is what makes "drop a new map in and rebuild" a swap of one map rather than
a build that silently ships a map with no textures.

**`assets/resources/` is where a swapped map's resources come from.** A `.stsd` is
metadata plus an entity blob; the textures and meshes it references live in the package
its `.wiscene` was converted alongside, so a map brought in from elsewhere references
things this project has never seen. Files under `assets/resources/` are merged into the
package under their relative names — `assets/resources/textures/wall.dds` becomes
`textures/wall.dds`, exactly the name the map asks for. `resource/` (singular) is
accepted as the folder name too. `stpack pack --resource-dir` is the flag;
`--on-conflict` decides who wins when such a file collides with a resource a map already
embedded:

| policy | what happens |
| --- | --- |
| `override` (default) | the loose file is added FIRST, so the map's embedded copy is skipped by the existing dedup and every reference to that path — in every map — resolves to the new bytes |
| `add` | both are kept; the loose file is packed as `<name>.<n>.<ext>`. Existing objects keep pointing at the embedded copy, because the names inside a map's entity blob cannot be rewritten from outside the engine |
| `keep` | the loose file is ignored |

`simtary_add_app(PACK_ON_CONFLICT add)` sets it per project. `stpack pack --strict`
turns a passed-through map's missing resources from a warning into a failed build.

**Swapping in a map the editor saved.** A `.stsd` references resources by name and holds
none of them — anything the mounted packages already held stays in those packages. An
editor save now writes the map's own resources into `assets/resources/` as it goes (see
"A native save ALSO writes the map's raw resources" below), so a map saved by THIS editor
carries its dressing into the next build on its own. A map that arrived from somewhere
else does not: copying only that map into `assets/scenes/` and deleting the `.wiscene`
leaves the pack with nothing to resolve against, and the map loads white. The recipe:

```
stpack resources assets/scenes/s1map.wiscene --out assets/resources
```

which writes the resource block straight out of the map's own source, under the names it
uses — the layout `--resource-dir` reads. Then the `.wiscene` is free to go. If the
source has already left, the same command takes the `.stsd` plus the package it was
packed alongside instead:

```
stpack resources assets/scenes/s1map.stsd \
    --pack <exe>/assets/resources/content.strd --out assets/resources
```

Since the packer MIRRORS as it converts (below), a project that has built once already
has these files and the recipe is only for a map that arrived from elsewhere.

**Every build mirrors a converted map's resources into `assets/resources/`, and so does
every editor save.** `simtary_pack_assets(MIRROR_DIR ...)` - wired to the same folder as
`RESOURCE_DIR` by `simtary_add_app`, which now CREATES `assets/resources/` rather than
merely detecting it. The editor writes into the same folder when it saves a `.stsd` (see
"A native save ALSO writes the map's raw resources" below), which is what covers the
resources the packer never sees because they came from an in-editor model import.
A resource of a `.wiscene` exists in exactly one place, inside that file, so a project
that never copies it out is one `move` away from a package that cannot dress its own map.
Mirroring costs a stat() per resource on a normal build - the descriptor lists the names,
a file already present is never rewritten (it may be a deliberate override), and the
`.wiscene` is re-read only when something is genuinely missing. The first build that
mirrors a new map writes under a `CONFIGURE_DEPENDS` glob, so CMake re-configures and
packs once more; the second pass writes nothing and produces the same package.

Moving the `.wiscene` out of the project without either of those is what empties the map. The
packer builds the package from what it can see; those resources were only ever inside
that one file, and nothing else in the project holds a copy. The build says so —
`stpack: ... needs 14 resources the package does not have` — and `--strict` turns that
warning into a failed build rather than a shipped map with no textures. Keeping both the `.wiscene`
and the `.stsd` in `assets/scenes/` also works: the map is converted for its resources
and the hand-placed `.stsd` then passes through over the converted one, so the editor's
map is what ships.

**A pack sweeps the part files an older, larger pack left behind.** `AssetPackWriter::
Finish` deletes `<name>.stafp<N>` above the part count it just wrote. Without it a build
whose content shrank left megabytes of orphan next to a smaller index - no reader would
ever open them, but an output folder that still looks full is exactly how a package that
has LOST assets goes unnoticed.

**Assets sync on a custom target, not on POST_BUILD.** `<APP>_Assets` copies
`assets/` to `<build>/assets` and `assets/contents/` to `<exe>/assets`, and the app
target depends on it. It has to be a custom target: a POST_BUILD command only runs
when the executable is actually relinked, so editing nothing but a scene or a texture
left the stale copy in the output and the build reported success. Custom targets are
always out of date, so `cmake --build` re-syncs content either way.

`assets/scenes/` is copied to `<exe>/assets/scenes/` only when the project does NOT
pack — with `PACK_ASSETS` the packer writes the converted `.stsd` there instead, and the
`.wiscene` never ships.

The copy is `copy_directory_if_different` — it adds and overwrites, it never deletes.
After removing or renaming content, build `<APP>_AssetsResync`, which wipes both
output copies first; otherwise the old file is still sitting next to the exe and the
game happily keeps loading it.

**The `.stpd` manifest is build-time only, and identity only.** `assets/project.stpd`
is read by CMake at configure time and never at runtime; it lives in `assets/` rather
than `assets/contents/` precisely because `contents/` is what ships next to the exe.
It carries name/organization/copyright/version/icon and nothing else — a window size
or a DevUI mode in there would make every tweak a rebuild, so those stay in
`st::AppConfig`. Adding a manifest field means: a flag plus an `EmitCMake` line in
`tools/make_project_descriptor.cpp`, a hoist in `simtary_read_project_descriptor`, and
a use in `simtary_add_app`.

**The descriptor reader is bootstrapped, not a normal target.** CMake cannot parse NBT
and needs the values *while* a project is configuring, before its targets exist — so
`SimtaryProject.cmake` configures and builds `tools/descriptor-bootstrap` into
`<build>/_descriptor` and caches the path in `SIMTARY_DESCRIPTOR_TOOL`. That bootstrap
deliberately links only `Nbt.cpp`, which depends on nothing beyond the standard
library; keep it that way or configure time balloons.

**Presets pin the generator on purpose.** Leaving `generator` unset in
`CMakePresets.json` lets the CLI and the IDE configure the same `build/<arch>` with
different toolchains — one Visual Studio, one Ninja+mingw — and the second poisons the
cache (`CMAKE_C_COMPILE_OBJECT` errors on the next regenerate). The Windows preset is
pinned to the Visual Studio generator; `win_x86-64-ninja` is the separate opt-in.

**Input is registered in code, evaluated per entity, and disambiguated rather than
summed.** `st::App::OnKeyRegister(st::input::Registry&)` runs once at Initialize,
before `RegisterScenes`, so a scene's `stInput` components find their map already
built. Three things about the model are deliberate:

- **Maps are switched, not merged.** "Player" and "UI" can both bind A/Enter without
  fighting, because one component reads one map at a time (`SwitchMap`).
- **A Vector2 action picks ONE candidate, it does not sum its bindings.** Each binding
  group proposes a value and the largest magnitude wins - Unity calls this control
  disambiguation. Without it, a stick half over plus W held reads as 1.5. A composite
  (the four keys of a WASD 2D vector) counts as one group and is normalized, so
  walking diagonally on the keyboard is not 1.41x faster than walking forwards.
- **Sampling happens in `Compute()`, not `Update()`.** `Compute` is a barriered stage:
  every component's `Compute` finishes before any component's `Update` starts, so a
  sibling reading `stInput` in its `Update` always sees a fully evaluated frame.
  Sampling in `Update` would race whichever component the job system ran first.

The frame's pointer delta, wheel and touch list are latched ONCE on the main thread by
`InputSystem::Update` (`st::input::BeginFrame`) because SDL's relative-mouse delta is a
single-consumer read - a binding that called `SDL_GetRelativeMouseState` itself would
both race and steal the delta from every other reader. Device gating crosses the same
seam as `st::input::Gate()`: the action model knows nothing about ImGui and just asks
the table per binding.

`LoadDefaults()` seeds a default "Player" and "UI" map before the hook runs, so a
project that registers nothing still has something to attach. `Map()`/`Action()` return
the EXISTING entry when the name is taken, so re-registering over a default appends
bindings - call `input.Clear()` first to start from empty.

**A map loaded AS THE SCENE goes in flat; a model IMPORTED into one keeps its root.**
`wi::scene::LoadModel(..., attached = true)` parents everything it reads to one fresh
entity, which is right for the editor's import path (it is the thing you then select,
move or undo) and wrong for a scene's own map - the Hierarchy showed the whole world as
a single nameless "Entity 3" row that had to be expanded before anything was visible.
`st::LoadSceneFileFlat` loads with `attached = false` instead, so the map's own top-level
nodes ARE the hierarchy's top-level rows. The cost is that there is no single handle to
delete on the way out, which is why it returns EVERY entity the file created rather than
just the roots: a map also brings in mesh, material and animation-data entities that have
no transform and therefore no parent.

**A map in the scene folder is a scene, unless C++ already speaks for it.**
`SceneManager::DiscoverScenes()` runs after `RegisterScenes()` and registers one
`st::FileScene` per `.stsd` / `.wiscene` it finds, named after the file, so dropping a map
into `assets/scenes/` makes it loadable with no code. Two things stop it: a scene of that
name already exists (case-insensitively), so the C++ class overrides the file; or a
registered scene declares it through `Scene::SceneFiles()`, so the map a C++ scene already
loads is not offered a second time under its own name. Declaring is by STEM, which is why
`"assets/scenes/s1map"` covers both the packed `.stsd` and the source `.wiscene`.
`AppConfig::sceneFolder` / `sceneAutoDiscover` control it; the Scene Manager window can
rescan on demand.

**The daylight system runs BEFORE the scene update, and that ordering is the feature.**
`Scene::Update` is what runs the engine's light update system, and that is where a
directional light's `direction` is recomputed from its world matrix and copied into
`WeatherComponent::sunDirection`. So `st::DayNight::Update` aims the sun in
`st::App::Update` ahead of `sceneManager.Update`; aiming it afterwards leaves the sky
lit by the previous frame's sun, which is invisible at noon and obvious at dawn. It
writes the light's TRANSFORM, not `LightComponent::direction`, for the same reason -
the direction field is overwritten from the transform on the next scene update.

A directional light shines along its entity's local **+Y** (`RunLightUpdateSystem` in
`wiScene.cpp`), so the rotation that puts the sun at an elevation and an azimuth is
`RollPitchYaw(90 deg - elevation, azimuth, 0)`. World axes are the engine's: +Y up, and
the system treats +Z as north, with `northYaw` to turn the compass for a map that was
built facing some other way.

**`AppConfig::dayNight` defaults to Off on purpose.** Adopt would take over the first
directional light of every scene that loads - including a map whose sun was aimed by
hand in the editor, which would be silently re-aimed to whatever the clock said. A game
opts in (Milistry does), a scene can call `Create()`/`Adopt()` itself, or a
`"sticDayNight"` component in the map can bind the system with the map's own settings.

**Weather is a blend between two states, and the flags are deliberately outside it.**
`WeatherState` holds only floats, because a weather change is a lerp: `SetWeather()`
records where the sky is NOW as the start, so changing your mind half way through a
transition carries on from what is on screen instead of snapping back. The switches
that cannot be half-applied - volumetric clouds on, cloud shadows, height fog - live in
`Settings` next to it. Two mappings in `ApplyWeather` are worth knowing before touching
them: cloud cover needs BOTH `coverageAmount` and `coverageMinimum` (amount alone never
closes the sky, there are always holes where the weather-map noise is low, so only the
top of the cloudiness range lifts the floor), and `WeatherComponent::windDirection` is a
vector whose LENGTH is part of the force - emitters use `direction * speed` and springs
use its magnitude - so the heading becomes a unit vector scaled by `speed / 20`.

**One pad, one player slot - `wi::input::GamepadBackend` decides which backend gets
it.** On Windows every backend is compiled in and they overlap. XInput and SDL overlap
is resolved by matching user indices (`sdlinput::GetControllerXInputUserIndex`), but
RawInput has no handle to match on - it is a generic HID parser that cannot know which
SDL joystick is the same physical device - so a plain HID pad registers TWICE, and
RawInput takes the lower slot because its registration loop runs first. Player 0 then
reads an unmapped HID parse with its own axis signs and deadzones while SDL's mapped
copy sits at player 1. `GamepadBackend::Auto` (the default, `AppConfig::gamepadBackend`)
allows RawInput only while XInput and SDL have found nothing, which is the case RawInput
is actually good for. `All` restores the original behaviour; `SdlOnly` / `RawInputOnly`
force one. Changing it clears the slot list so it rebuilds in backend order the same
frame - marking the dead slot disconnected would leave the good pad stranded at player 1,
which is the bug. The combo is in `Simtary > Gamepad Analog`, saved under `input`.

**The right stick is DOWN-positive on purpose, and that is a trap worth knowing.**
Every backend stores `thumbstick_L` up-positive and `thumbstick_R` down-positive, so the
same physical push reads with opposite signs on the two sticks. The reason is camera
code: mouse delta Y is down-positive, so a look routine can add stick and mouse into one
pitch with one sign (`PlayerMovement.cpp` does exactly that). Anything that treats the
right stick as a DIRECTION instead gets it backwards - which is what
`GAMEPAD_ANALOG_THUMBSTICK_R_AS_BUTTON_UP` did, being a copy of the left stick's test:
"Right Stick Up" fired when the stick was pushed down. `AnalogSettings::
right_stick_up_positive` (off by default, `AppConfig::rightStickUpPositive`, saved under
`input`) flips it at the `GetAnalog` boundary for every backend at once; turn it on and
look code that mixes stick with mouse needs its pitch sign flipped. For one action
instead of the whole game, `ActionBuilder::InvertedY()` negates only the Y of the binding
added last - Milistry's drone `Cyclic` is `.StickBinding(Stick::Right).InvertedY()`. The Gamepad Analog
gates always draw thumb-side up whatever the stored sign is, and say which sign that is.

**Pause is dt = 0, not a skipped update, and the DevUI keeps the real delta.**
`PlayControl::Apply()` returns the scene's delta; `st::App::Update` gives that to
`DayNight::Update` and `SceneManager::Update` and nothing else. Input, the standby cap,
the loading screen and every DevUI window stay on the real frame time, so a paused world
is one you can still look around, click on and drive the editor camera through - a scene
that moves a camera from its own `Update()` should use
`PlayControl::Get().RealDelta()` for it (Scene1's fly camera does). Stepping runs the
same update path a played frame does, at a fixed `stepDelta`, because a step that took
the real frame time would advance the world by however long the paused frame happened to
take. The physics switch is global (`wi::physics::SetSimulationEnabled`), so PlayControl
writes it only when its own answer changes and a game that turns physics off for its own
reasons keeps that until the transport actually moves.

**With the editor open, the game path renders only while something shows it.** The Editor Viewport is a second full render of the scene, so rendering the game path behind a hidden Game Viewport tab halved the frame rate (flighttest 41 -> 120 fps). `EditorUI::GameImageWanted()` is true while the Game Viewport or UI Editor window is on screen (or the editor did not draw last frame); otherwise `st::App::Update` sets `pathOff_` and the path is neither updated nor rendered. The bridge's `screenshot` calls `App::HoldGamePath(30 s)` so tools still get fresh frames - the first shot after a while may be a frame stale.

**The chase camera rides with its target and eases only the OFFSET** (2026-11-22). It used to ease its absolute position with `k = dt * follow`, which trails a moving target by speed x (1/follow - dt): 55 m behind a jet instead of 24, and the frame-time jitter in that lag shook the jet on screen at speed. Now `offset_` (camera - target) eases with `1 - exp(-follow * dt)` and the camera is target + offset, so speed adds no lag; teleports / geo re-centres need no special case.

**Scene update runs exactly once per frame.** `st::App::Initialize` calls
`renderPath.setSceneUpdateExternal(true)`; scenes call `scene.Update(dt)` themselves
from `SceneManager::Update`. A second update per frame swaps `MeshComponent`'s
`so_pos`/`so_pre` streamout views twice, which cancels out — skinned meshes then get
garbage velocity (broken motion blur, TAA, FSR2).

`setSceneUpdateExternal` is a SIMTARY flag on `RenderPath3D`: the path skips only
`scene->Update`. It used to be `setSceneUpdateEnabled(false)`, which also renders the scene
as FROZEN — frame `delta_time` 0 (GPU emitted particles burst and then hang in place
forever), no env probe / lightmap / decal refresh, no acceleration-structure update
requests (ray tracing, DDGI), no video or camera render-target swaps. The editor's
viewport and camera-view paths still use `setSceneUpdateEnabled(false)` (so particles
freeze in editor mode, and a second path would otherwise simulate them twice).

**A vehicle is a wheel ARRAY, and `rigidbodies` is serialization version 7.**
`RigidBodyPhysicsComponent::Vehicle` used to be four wheels hardcoded inside
`wiPhysics_Jolt.cpp`; it is now `wi::vector<Wheel>` plus `differentials` and
`anti_roll_bars` vectors that index into it, so a 6x6 is data. The `chassis_*` /
`wheel_*` / `*_suspension` fields survive as the LAYOUT INPUT `Vehicle::GenerateWheels()`
lays an axle set out from — plus `chassis_half_height`, which still sets how far the
centre of mass is dropped and therefore still matters to a hand-placed vehicle. A scene
written before version 7 carries no array, so `Serialize` calls
`Vehicle::MigrateLegacyWheels()` on load and rebuilds the two-axle layout the old fields
described; the legacy `wheel_entity_*` slots and `car.four_wheel_drive` are kept for
exactly that and are read nowhere else. Car and motorcycle now share one builder — a
motorcycle is the same code with `MotorcycleControllerSettings`, and it is the one shape
that is still fixed at two wheels, because Jolt's controller indexes wheel 0 and 1
directly to balance the bike.

Steering has no count limit either, and never did — `WheeledVehicleController::PreCollide`
walks every wheel and sets `-mRightInput * mMaxSteerAngle`, so a wheel steers if and only
if its own `max_steer_angle` is non-zero. A **negative** angle is legal (Jolt asserts on
`abs(angle) > 90°`, not on the sign) and steers that wheel against the input, which is
what rear-axle counter-steering is. `Vehicle::SteeringLayout` only decides what a freshly
generated vehicle starts with; the per-wheel angles stay editable afterwards.

**A dev build closes the save loop and the sync loop; a normal build does neither.** In
a normal build `assets/` is build INPUT and `<exe>/assets` is output, so anything the game
saves lands in output and an edited asset waits for the next build. `SIMTARY_DEV_BUILD`
bakes the source folders and `$<TARGET_FILE:stpack>` into the framework (definitions on
the framework target only, so flipping it recompiles nothing else). Three rules hold it up:

- **The sync runs before the mounts, in `st::Run`.** A mounted package is memory-mapped and
  Windows will not replace a mapped file. The check is a hash of every source file's
  (path, size, mtime) against `<exe>/assets/.devsync`, so a deletion or a file restored from
  an older copy counts as a change; nothing changed costs one stat per file. The stamp is
  written from a SECOND hash taken after stpack ran, because `--mirror-resources` writes into
  the source tree and that must not trigger a sync on every launch. zstd level 3, not the
  build's 9: someone is waiting for the window.
- **The source tree is the truth, so in-game edits must reach it or be undone.** That is why
  saving the dev package in the Resource Explorer exports first - the next launch would
  otherwise rebuild the old package from source. Codec choices made there are not carried;
  the packer re-decides from the file.
- **Nothing is deleted.** A removal from inside the game moves the source file to
  `assets/.trash/<session>/`. A build tool writing into a developer's tree should never be
  the reason work is lost.

**The editor bridge is how tools (and Claude) drive a running dev build.** `dev/EditorBridge`
listens on 127.0.0.1 only, starts only in a dev build, and refuses a request without the token
the game writes to `<cwd>/devbridge.json` on start (deleted on exit). Requests are queued from the
socket thread and executed in `Pump()` on the main thread, so a command can touch the scene, the
physics and ImGui state exactly as editor code does. `tools/mcp/simtary_mcp.py` (stdlib only) is
an MCP stdio server that maps each command to a tool, returns `screenshot` as an image, and adds
`game_launch` / `game_stop` / `game_wait` / `game_build`; `E:/HMMWV4/.mcp.json` registers it as
`simtary`. Two things to know: attaching a native component is a metadata write, so its instance
(and `vehicle.*` on it) exists from the NEXT frame; and `screenshot` is the last post-processed
frame, without ImGui. Scenes authored this way are plain maps - Milistry's `vehicletest.stsd` was
built entirely through the bridge (terrain, pad, model, `stInput`/`stVehicle`/`stChaseCamera`/
`stVehicleHud`) and replaced a C++ scene.

**The bridge also registers the game where tools can find it, and serves a live view.** Besides
`<cwd>/devbridge.json`, `EditorBridge::Start` writes `%LOCALAPPDATA%/Stratary/bridges/<pid>.json`
(same fields + `dir`; removed in Stop, so a crashed game leaves one behind - readers check the pid).
**Live link v2 (2026-11-29):** 4 views per block (time global, camera per view: Game / Custom / Entity GUID / scenario Cuts), time mode Scenario, `scene` path, env->client transport, `app.quit` / `app.show` / `camera.create`, `--background` + `--parent-pid`; SCENARIO.md "Garuda Redact link v2". The text below describes v1 details that still hold (readback, stepping).

`dev/LiveLink` answers `live.open {width, height}` with a shared-memory block (`dev/LiveShared.h`,
layout version 1 - Garuda Redact's `src/media/StrataryLink.cpp` holds a copy with offset asserts:
change both and bump the version). After that nothing goes over the socket: the tool writes camera /
time into the block (seqlock), the game renders its OWN `RenderPath3D` (the game camera is never
touched; graphics settings, layer mask and custom passes mirrored from the game path) and copies it
back through a GPU readback ring into a triple-buffered RGBA8 slot. Stepped time pauses the transport
and steps it (`stepDelta` = 1 / fps), going back is `Reset()` + steps; a pause the link made is
released when the tool stops its heartbeat (3 s) or asks for free time. Detroit only (it is in
`SIMTARY_DETROIT_ONLY`); `live.status` reports the game camera in absolute world coordinates.
A slot's `settled` stays 0 while pipelines compile or a scene loads (RenderMeshes skips draws whose PSO
is not built: a first run showed sky without objects), so the tool's "settled >= 3" never takes such
a frame. GR's own env is `../Projects/GarudaEnv` (Stratary only; GR starts it with its own
`--devbridge-port` when no env runs).

**Saving a C++ scene into its own map leaves the code-made objects out.** A scene like
Milistry's Scene1 loads a map AND builds objects in `Load()`. Saving everything into the
map made those objects exist twice on the next load (a moved cube became two cubes).
`SceneManager` brackets every `Scene::Load()` (plus the loaded hooks) with the map-entity
log in `scene/SceneFile.h`: whatever is new afterwards and did not come out of a
`LoadSceneFileFlat()` is `CodeEntities()`. `EditorUI::SaveScene` strips exactly those,
for the length of the save only, when the target is the scene's own map, and lays them
back down the way undo does (component managers, not `Entity_Remove`). Objects code
spawns AFTER load are not tracked. A scene that wants an object to be editable makes it
only when the map has none (`Entity_FindByName` first), as Scene1 does for TaipanDemo.

**Authored terrain drives the engine's generator; it does not replace it.** `wi::terrain`
builds good chunks (LOD meshes, the blended virtual texture, grass, props, heightfield
physics) but from noise re-evaluated per chunk, so nothing it made was editable. The
`Source` hook in `wiTerrain.h` (SIMTARY EXTENSION) swaps the noise for `Framework/terrain`'s
data: height in metres, and one blend weight per `materialEntities` entry. Four things about
it are load-bearing:

- **The data only changes while the generator is idle.** The generator reads it from job
  threads, so `TerrainSystem::Edit()` queues and runs the op in `Update()` (before the scene
  update) only when `IsGenerationBusy()` is false. Never write `TerrainData` from anywhere else.
- **Brushes refresh chunks in place; only region edits rebuild them.** A full rebuild
  (`InvalidateChunksInRegion`) replaces the chunk's entity and material, which throws its
  virtual texture away - with a dab every frame the chunk under the brush never got its
  texture back and rendered BLACK. `RefreshChunksInRegion` rewrites heights, normals, the
  heightfield shape and the blend map on the existing chunk and re-renders only the resident
  texture tiles the edit touched. `Edit(..., rebuild = true)` is for Generate / Import /
  Clear / Fill / layer changes, where rebuilding on the generator's threads is cheaper.
- **Paint is stored normalised and converted on the way out.** The blend shader stacks layers
  top-down like decals; `StackedWeights` turns Unity-style weights (sum to 1) into that.
  A terrain always carries at least four blend layers because prop placement indexes four.
- **`authored_data` is only as new as the last `Flush()`.** When the engine drops the source
  (a load, or an undo that rewrote the component), `TerrainSystem` compares the bytes' hash
  with what it last wrote: the same bytes mean memory is the same or newer, so it keeps
  memory - undoing an unrelated property edit must not throw a sculpt away. A brush stroke is
  undone through `EditorHistory::PushCustom` with tile snapshots, not through an entity archive.
- **The source is bound straight after a load, not only in `Update()`.** `TerrainSystem::Update`
  runs before `sceneManager.Update`, and a scene that loads also updates in that same frame, so
  the engine generated the first chunks from its own noise before the authored source existed -
  a raised, untextured plateau with its own heightfield, which pushed a spawned vehicle under
  the world. `st::App`'s scene-loaded callback calls `TerrainSystem::BindAll()`, and a decode
  that finds chunks already built resets the terrain to not-generated so they are rebuilt.
  `stVehicle` additionally holds its body where it was placed until a physics ray finds ground
  under it, and puts it back on top if it ever ends up 5 m below an authored terrain.
- **A save leaves the chunks out.** Everything under the terrain's "chunks" group and the
  per-chunk data in `Terrain::chunks` are rebuilt from `authored_data`, so `EditorUI::SaveScene`
  strips them for the length of the save (archive + restore, like code-made objects) and writes
  the terrain as not-generated; the load regenerates them. Chunk materials are restored BY VALUE
  afterwards - their virtual-texture binding is runtime state the archive loses, and the engine
  only re-binds it on a resolution change, so an archive-restored chunk renders black.
- **Chunks are built around ONE point.** In the editor that has to be the free camera
  (`Terrain::focus_override`, set by `EditorUI::Draw`), or you would sculpt ground that does not
  exist; it falls back to the game camera when the Game Viewport has input. While paused
  (`sceneDt == 0`) `Scene::Update` skips terrain generation, so `TerrainSystem` pumps it.

Also fixed on the way: `wi::terrain`'s priority invalidation queue passed ABSOLUTE chunk
coordinates to `request_chunk`, which takes an offset from the centre chunk - spline edits
away from the origin regenerated the wrong chunks.

**Collision geometry does not have to be what is drawn, and the loader is a HOOK.**
`RigidBodyPhysicsComponent::mesh_source` picks between the mesh on the entity, a
`ProxyEntity` holding a low-poly mesh, and an `ExternalFile` collision model. Reading a
model file is `Framework/io/model`'s job and the engine sits below it, so the engine
publishes `wi::physics::SetCollisionMeshLoader()` and `st::App::Initialize` fills it in
(`LoadCollisionModel` in `stApp.cpp`, dispatching `.stsd` / `.wiscene` / the interchange
formats). With no loader installed an `ExternalFile` body logs and is skipped.

The loader is **main thread only** and that is not incidental: importing builds render
data and registers resources, neither of which survives being called from a physics job.
`RunPhysicsUpdateSystem` therefore walks the rigid bodies and primes the model cache
BEFORE it dispatches any body-creation job, and `AddRigidBody` only ever reads the cache
— a miss re-requests a refresh and lets the next frame build the body. Loaded geometry is
held by `shared_ptr` so its address is stable, which is what lets the existing shape cache
keep keying on the vertex/index pointer.

**`AddRigidBody` must never assume it got a shape.** Every shape path can legitimately
fail — a mesh shape on an entity with no mesh, a collision model that would not load, an
entity scaled to zero on one axis, a mesh whose subset offsets outrun its index buffer.
The vehicle and character branches then dereferenced `physicsobject.shape` unconditionally
and the whole engine went down with a read from address 0 on a job thread, which
symbolizes as a stack with no obvious cause. A failed shape is now a logged skip; a
vehicle additionally falls back to a plain box built from its own `chassis_half_*`, on the
grounds that a car driving on a box is easier to diagnose than one that never appears. A
failed shape is also never written into the shape cache — caching the null made every
later body sharing that geometry fail too, permanently.

**ImGui integration is hand-rolled** on the engine's graphics device.
`ImGui::Render()` runs in `Update()` (not `Compose()`) so draw data is ready before
any GPU pass; `Compose()` submits it with `device->AllocateGPU()` transient buffers.
Its shaders live in `assets/shaders/ImGui{VS,PS}.hlsl` and are compiled by
`simtary_add_app`.

**Lens flare shaders are named `StLensFlare*`, not `LensFlare*`** — the engine ships
its own `lensFlareVS/PS.hlsl` and both land in the same output folder, which is
case-insensitive on Windows.

**A framework shader that includes `globals.hlsli` needs `ENGINE_ENV`.**
`simtary_compile_shader(... ENGINE_ENV ...)` adds the engine's shader include paths.
The rest of that environment - the DX12 default root signature, the Vulkan binding
shifts, the descriptor set numbers - comes from `wi::shadercompiler` itself, per format,
built out of `GraphicsDevice_Vulkan`'s own constants; CMake used to carry a hand-written
copy of them that could drift. Runtime compilation is not a fallback here:
`dxcompiler.dll` is not shipped next to the exe, so `wi::renderer::LoadShader` can only
ever load a `.cso` that the build already produced. Extensions add theirs
with `stratary_define_extension(ENGINE_SHADERS cs_6_0:<file> ...)` - Simtary's `StProjectorCS`
and `StLaserCS` are the shaders in this category.

**Framework shaders are compiled by `stshaderc`, not by `dxc.exe`, and on Windows they
are compiled TWICE.** Twice because a Windows build can start on either backend, so
every framework shader has to exist as DXIL in `shaders/hlsl6/` and as SPIR-V in
`shaders/spirv/` - a Vulkan run with only the DX12 set comes up with no ImGui, which is
no UI at all. And by `stshaderc` (`tools/stshaderc.cpp`, a CLI over `wi::shadercompiler`)
because dxc.exe cannot be relied on for the SPIR-V half: the copy that ships with the
Windows 10/11 SDK is DXIL only ("SPIR-V CodeGen not available"), so the build needed a
Vulkan SDK installed to produce a complete game. The `dxcompiler` vendored in `Engine/`
has both, and is what the engine's own shaders already go through. It links the engine,
so its runtime DLLs are staged beside it and its build steps run from its own directory
- on Linux `wi::shadercompiler` loads `./libdxcompiler.so`, which is relative to the
working directory rather than to the executable.

**The lens flare is occluded on the GPU, in the VERTEX shader, and both halves of that
matter.** A flare is light that reached the LENS, so it must not survive the object
standing in front of the sun - drawn additively over the composed frame with no test, it
painted a sun straight through a vehicle. The test is nine `Load()` taps of
`RenderPath3D::depthBuffer_Copy` in a small aspect-corrected disc at the sun's screen
position: depth is reverse-Z, so the far plane and therefore the sky read exactly 0 and
anything greater is geometry in the way, which is why this needs no camera matrices and no
linearisation. Nine taps rather than one because a single tap pops the entire flare on and
off as an edge crosses it.

It happens in the vertex shader and arrives at the pixel shader as a `nointerpolation`
interpolant, so the taps cost three invocations a frame instead of one set per pixel of a
fullscreen triangle. The depth copy rests in `SHADER_RESOURCE_COMPUTE` - the post-process
chain reads it from compute - so `Draw()` brackets itself with a barrier to
`SHADER_RESOURCE` and back; a graphics-stage read of it is a different state on DX12.
`settings.depthOcclusion` off restores the old draw-over-everything behaviour, and with no
depth texture passed the shader never touches `t0` at all.

**Forward-axis numbering is append-only.** `0 +Z, 1 -Z, 2 -Y, 3 +Y, 4 +X, 5 -X`, in
`st::LocalAxes` (`Framework/scene/Ray.h`). X was appended rather than inserted where it
would read better because scene metadata already stores these as plain integers, so
renumbering 0-3 would silently re-aim every projector, laser and mirror already placed.
`Projector::Forward` is defined against the same table rather than carrying a second
copy of it.

**The asset package is three formats, and the split between them is the whole point.**
`.strd` is the INDEX, `.stafp<N>` are the PAYLOAD parts, `.stsd` is one MAP. They are
separate files because they answer different questions at different times.

- `.strd` is deliberately **not** NBT. NBT is a linear self-describing tree: finding
  one asset means walking every tag before it and allocating a node for each, which is
  fine for a 40-key options file and wrong for a 100,000-entry index consulted during a
  load screen. The index is a flat, fixed-stride, memory-mapped table behind a
  power-of-two open-addressed bucket array, so a lookup is `id & (bucketCount-1)`, a
  linear probe, and one 80-byte struct read - no parse, no allocation. The mapped bytes
  ARE the data structure.
- `.stsd` keeps NBT for the metadata a person or a tool reads (name, source, the asset
  ID list) and keeps the megabytes OUT of it: the entity payload is an out-of-band,
  page-aligned blob, so opening a map to read its name does not parse a tag tree the
  size of the map.
- Asset IDs are XXH64 of the lower-cased path; the name heap stores the ORIGINAL case.
  Both are needed: the engine asks materials for the exact string they saved (case
  sensitive on Linux), while a lookup must not care whether someone typed
  `Textures/Wall.DDS`. See `StHash.h` - `NormalizePath` vs `CanonicalPath`.

**Converting a `.wiscene` is a header patch, not a re-encode, and that is why it is
reversible.** From archive version 90 on, `wi::scene::Scene::Serialize` writes
`jump_before`/`jump_after` right after its `reserved` word: absolute offsets bracketing
the embedded resource block. So the split copies bytes `[0, jumpBefore)` verbatim,
appends a `uint64_t 0` resource count, and rewrites `jumpAfter` - the entity bytes are
never interpreted, so nothing can be lost in a component format this build does not
understand. Merging reverses it. Both of Milistry's maps round-trip **byte-identically**
(`asset_pack_test` asserts this, and `stpack unpack --rebuild-scenes` proves it on the
real 37/39 MB files). Transcribing ~40 versioned component managers into NBT instead
would have to be re-done on every engine merge and would make the conversion lossy;
moving bytes is exact by construction.

**Codec choice is per asset and is driven by the EXTENSION, not just the type.** A
`.dds`/`.png`/`.ogg` is already entropy-coded: zstd buys 1-3%, costs a decompress on
every read, and - the real cost - gives up the zero-copy mapped read that mip and audio
streaming depend on. So those stay `Codec::None`. Raw-sample files that land on the same
*types* (`.bmp`, `.tga`, `.hdr`, `.wav`) do compress, which is why
`DefaultCodecFor(path, type, size)` exists alongside the type-only overload. Everything
large and compressible gets `ZstdChunked`: fixed 256 KB frames plus an offset table, so
a ranged read decodes only the frames it overlaps and stays seekable. Whole-frame
`Zstd` is the one codec that is NOT streamable, and the writer clears
`AssetFlag_Streamable` when it picks it.

**A pack is mounted by installing ONE override, not by teaching the engine about it.**
`wi::helper::SetAssetSourceOverride` already sits under every `FileRead`/`FileExists`
the engine performs, so `st::AssetSystem::Install()` redirects the resource manager,
streaming, video and scripts at once, and any path the packs do not hold falls through
to the real filesystem - which is what keeps shader caches, save data and loose
development assets working beside a packed game. Mount before `wi::initializer`;
`st::Run` does it from `AppConfig::assetPacks`. Later mounts shadow earlier ones, which
is how a patch pack works.

**`FileExists` was hooked and `FileTimestamp` was not, and that combination was fatal.**
`FileTimestamp` asked the (overridden) `FileExists`, was told yes for a packaged path,
then called `std::filesystem::last_write_time` on a path with no file behind it. With
`/EHsc-` the resulting `filesystem_error` is a `__fastfail`, so the process died with
`STATUS_STACK_BUFFER_OVERRUN` and nothing in the log. `AssetSourceOverride` now carries
an optional `file_stat` that answers both `FileSize` and `FileTimestamp`, and the
filesystem fallback uses the `error_code` overload. `AssetSystem` reports timestamp **0**
on purpose: a mounted package is immutable, and `wi::resourcemanager` reloads whenever
the timestamp it sees is newer than the one it cached, so a value that never rises is
exactly "this can never go stale".

**Every part is mapped at `Open()`, not on first touch.** The read path is `const` and
lock-free because `wi::helper`'s override is called from every loading job at once, and
a lazy map needs a lock there. Mapping is address space, not memory: a 40 GB package
costs 40 GB of a 128 TB address space and no RAM, with pages arriving from the page
cache on touch.

**Packs carry an app identity and may be encrypted (packlib, 2026-12-06).** A game's
packs are APP-SPECIFIC by default: `simtary_add_app` stamps them with the project's app ID
(`app_id` in `assets/project.stpd`, chosen once; fallback `organization.name` lower-cased)
and optional `family_id`, passes `--app-id/--family-id/--specific` to stpack, and bakes
`ST_PACK_APP_ID` / `ST_PACK_FAMILY_ID` into the framework; `st::Run` hands them to
`AssetSystem::SetIdentity` before mounting, and a pack built for another app is SKIPPED
(`OpenError::AppMismatch`), never fatal. `PACK_GENERIC` opts out. Encryption is opt-in:
`simtary_add_app(PACK_KEY_FILE <file outside the repo> [PACK_KEY_ID n])` (key from
`packlib keygen`); the GAME supplies the key at runtime through
`AppConfig::packKeyProvider` - the engine never holds or chooses keys. Encrypted packs
are format version 2 (unencrypted stay version 1, readable by older builds); a sealed
stored asset loses the zero-copy mapped pointer but keeps ranged reads. Dev-build syncs
stamp identity but never encrypt. stpack reads encrypted packs with
`--key-file/--key/--password/--password-env`; `stpack info` shows identity and
encryption without a key. Tests: `packlib_test` (identity, encryption, tamper) beside
`asset_pack_test`.

**The packer is a build step, so it links no engine.** `tools/stpack` builds from
`libs/packlib` + `Framework/io/asset/SceneDescriptor.cpp` + `Framework/io/Nbt.cpp` + its own copy of zstd
(`tools/stpack_zstd.cpp`, the same `extern "C" { #include zstd.c }` trick as
`Engine/Utility/utility_common.cpp`). It is a normal target rather than a configure-time
bootstrap like the `.stpd` reader, because it is needed while a game BUILDS, not while
one configures - and it is defined outside `SIMTARY_BUILD_TESTS` because a game adds
this workspace `EXCLUDE_FROM_ALL` and pulls the tool in through its pack target's
`add_dependencies`.

**Packing is incremental; asset copying is not.** `<APP>_Pack` is a real
`add_custom_command` with `DEPENDS` on a `CONFIGURE_DEPENDS` glob of the content tree,
unlike `<APP>_Assets`, which is deliberately always out of date. It has to be:
re-running zstd over 76 MB of maps on every build, changed or not, is tens of seconds
each time. `<APP>_Repack` forces it; `<APP>_AssetsResync` drops the stamp so the next
ordinary build regenerates the package it just wiped.

**Packing and copying loose are ALTERNATIVES, not companions.** With `PACK_ASSETS` the
content directory is NOT copied to `<exe>/assets` at all — the package is the shipped
form. `stpack` takes every regular file under it (the only thing it skips is `*.wiscene`,
which it has already converted to `.stsd`), so a loose copy beside the package is a
second copy of every asset. And it is a copy nothing reads: `AssetSystem::Install()` puts
the packs in front of the filesystem, so a path the package holds always resolves out of
the package.

For Milistry that was 56 MB of dead weight beside a 90 MB package — `<exe>/assets` went
from 156.6 MB to 100.9 MB — most of it one 53 MB `.wav`. It is also a staleness hazard in
the one case the loose copy IS read: SDL loads the splash straight off disk before the
override exists (`Framework/stRun.cpp`), so an out-of-date loose `splash.bmp` wins over
the packed one. Removing it is safe because that code already falls back to reading the
splash through `AssetSystem`.

This replaced an older rule that copied the whole tree and then deleted only the
`.wiscene` and `.staod` files back out. That left every other packed asset duplicated,
and it re-copied them on EVERY build — `copy_if_different` sees the destination missing,
because the previous build had just deleted it. `PACK_ONLY` now describes what
`PACK_ASSETS` already does and is kept only as an accepted spelling.

**The loading window carries two lines because two different things report.**
`SubWinStatus` has a `status` (the PHASE - "Loading materials", "Processing assets",
pushed from the main thread by `st::App::SetLoadingStatus`) and a `detail` (WHAT is in
flight - the asset, its size, and n-of-total, pushed from the LOADING WORKER THREADS by
`st::AssetSystem`'s progress callback). One field cannot serve both: the fast producer
fires several times per frame and would overwrite the slow one, so the phase would never
be readable. Setting the status clears the detail, because a phase change retires
whatever belonged to the previous phase. The detail line is elided in the MIDDLE
(`SS_PATHELLIPSIS`, hand-rolled on X11) - it is a path, and dropping the tail leaves
every texture in a folder looking identical.

**Per-asset progress exists because there is a dead spot the engine cannot report.**
`Scene::Serialize` reports per component manager, and then waits for every texture the
scene referenced to finish loading. On a real map that wait IS the load, and nothing
reports during it - the bar sits still. Every one of those loads is a read through
`st::AssetSystem`, so that is the one place that knows which asset is in flight;
`SetLoadProgressCallback` fires there. It runs on job-system workers while the main
thread is blocked inside `Scene::Load()`, which rules out `loading_`, the `EventBus`
(main-thread only by contract), ImGui and the scene - `SubWinStatus` is the only sink
built for it, and while a scene loads it is the only thing that can paint anyway. The
callback deliberately does NOT move the progress bar: the engine owns it for the whole
load, and a second writer would make it jump backwards. `assetsExpected` comes from the
`.stsd`'s own reference list minus whatever is missing, which is what makes the count a
real "13 of 14" rather than a running total with no denominator.

**The Resource Explorer edits a WORKING SET, not the package.** A mounted package is
memory-mapped and, on Windows, locked — it cannot be written in place. "Edit" therefore
builds one row per asset that remembers only WHERE its bytes are (still in the source
package, a file on disk, or a buffer the window built), and copies nothing until Save.
Opening a 40 GB package to rename one texture costs a few hundred KB of rows, and every
untouched row is copied straight from the old package into the new one.

Save writes the complete new package into a staging folder FIRST — reading the untouched
rows out of the still-mounted original, which is why the unmount cannot happen any
earlier — and only then unmounts, deletes the old files, swaps the staged ones in and
remounts. A crash or a full disk at any point leaves the original intact. Old parts are
deleted by PATTERN rather than by count: the new package may have fewer parts than the
old one, and an orphaned `.stafpN` beside a new index is a mismatched UUID that makes the
reader refuse the whole set.

**The Resource Explorer is Editor-mode only, and that is a safety property.** Everything
it can do writes files. A plain DevUI session and a shipped build both ignore dropped
files entirely (`st::App::HandleDroppedFile` returns unless `IsEditorMode()`), so
dragging something onto a running game can never quietly start rewriting content. The
panel is a docked editor window rather than a floating DevUI one for the same reason
Hierarchy/Properties have `##editor` copies: docking one must not disturb the other.

**Everything the editor creates lands in front of the free camera.** `EditorUI::SpawnPoint()`
is six metres down the free camera's forward axis, and it is the one placement rule:
`Scene > Create` uses it, `Scene > Import model...` uses it, and so does a model dropped on
the viewport. Placement always goes through `PlaceEntityAt` (`devui/imcomponents.h`), which
writes the 64-bit ABSOLUTE position as well as `translation_local` — an object placed only in
local space comes back at the world origin after a save/load or an undo.

**Four interchange formats import; `.wiscene` is not one of them.** `wi::scene::LoadModel`
reads a `wi::Archive` and nothing else, which is the right SHIPPING format and the wrong
authoring one — nothing exports it. `Framework/io/model` is the other half: `.gltf`, `.glb`,
`.fbx` and `.obj` convert into components on load. `EditorUI::ImportModelAtSpawn` dispatches
on extension across all three loaders (`.stsd` → `AssetSystem`, `.wiscene` → `LoadModel`,
everything else → `st::model::Import`), and the editor's dialog filter and drop test are
generated from `st::model::SupportedExtensions()`, so adding a backend is one edit.

Handedness is converted in one place per backend and never twice: ufbx does it during load
(`target_axes` + `MODIFY_GEOMETRY`, so no node is left with a negative scale), and the glTF
importer mirrors Z per-vertex and reverses winding. `tests/model_import_test` covers the
third-party half — API shapes, parse options, accessor layout, external-buffer callbacks —
with no engine and no graphics device, which is the half that breaks on a dependency bump.

**Import options are an ImGui panel, not a file-dialog extension.** A native dialog can
only carry custom controls through a platform hook (a Win32 `OFNHookProc`), which would make
the options Windows-only — so the OS dialog picks the FILE and `EditorUI::DrawImportOptions`
asks everything else, as a modal, before anything is built. The dialog's filter LABEL is
built by `ImportFilterDescription()` from `st::model::SupportedExtensions()`, because the
Win32 helper shows `FileDialogParams::description` verbatim and never derives one from the
extension list: a bare "Model or scene" would tell the user nothing about what opens.

**"Import into a Hierarchy group" is not cosmetic.** A load creates the model's nodes AND its
mesh, material and animation-data entities — and those carry no `TransformComponent`, so they
get no parent, and the Hierarchy renders anything parentless as a top-level row. Importing one
character therefore adds hundreds of loose rows next to the model. With the option on, every
entity the import created is attached to the one root, which also makes the import a single
thing to select, move, hide or delete. `Component_Attach` only rebases a transform when BOTH
sides have one, so attaching a material is the pure metadata edit it looks like, and
`RunHierarchyUpdateSystem` skips a child with neither transform nor layer.

**Two things are called "import" and they are not the same.** The Resource Explorer imports
a file into the asset PACKAGE (`AssetExplorer::QueueImport`). `EditorUI::ImportModelAtSpawn`
merges a `.stsd` / `.wiscene` into the LIVE SCENE. `HandleDroppedFile` routes between them by
extension: a model goes into the world, everything else goes into the package. The package
side loses nothing by that — it has its own `Add files...` / `Add folder...` buttons.
An import is one undo step even though a model creates hundreds of entities: the set is found
by diffing the scene's entity list around the load and pushed through
`EditorHistory::RecordCreatedMany`. A step that owned only the root would delete it and orphan
every mesh and material behind it.

**Drag and drop, in one table.** Two payload types, several destinations:

| Payload | Dragged from | Dropped on | Result |
|---|---|---|---|
| `SIMTARY_ENTITY_PAYLOAD` | a Hierarchy row | another Hierarchy row | re-parent (`Component_Attach`, which rebases the transform so nothing jumps) |
| `SIMTARY_ENTITY_PAYLOAD` | a Hierarchy row | the strip under the tree | un-parent (`Component_Detach`) |
| `SIMTARY_ENTITY_PAYLOAD` | a Hierarchy row | an `EntityField` in Properties | bind a native component's entity reference (GUID, survives reload) |
| `SIMTARY_ASSET_PAYLOAD` | a Resource Explorer row | an asset field in Properties | set that texture / sound / script / sky map to the asset's logical path |
| `SIMTARY_ASSET_PAYLOAD` | a Resource Explorer row | the editor viewport | import the model at the spawn point (declined for non-models) |
| `SIMTARY_ASSET_PAYLOAD` (`.sttd`) | a Resource Explorer row | a viewport | place a copy of the template ON what is under the cursor (else the ground plane), one undo step |
| `SIMTARY_ASSET_PAYLOAD` (`.sttd`) | a Resource Explorer row | a template preview's view | copy that template INTO the open one (flattened, not linked) |

A re-parent target is only opened when the drop would be LEGAL — never onto itself or one of
its own descendants — so an illegal row simply does not highlight, which reads as "not here"
without a separate rejection cue. `AssetPayload` carries the logical path and type, not just
the id, so a drop site needs to know nothing about the explorer's working set: a mounted
package resolves its own logical paths (`"textures/wall.dds"`) through the asset-source
override exactly as the engine stored them.

**A new editor panel does not appear in an existing layout.** `BuildDefaultLayout` runs
once and is then restored from `imgui.ini`, so a window added later comes up floating for
anyone with a saved layout. `Simtary > Editor > Reset Editor Layout` is the fix, and is
why that menu item exists.

**The editor saves `.stsd` by default; `.wiscene` is an explicit export.** `Scene > Save`
and `Save As` write the native descriptor, and a bare filename gets `.stsd`;
`Scene > Export .wiscene...` is the one that writes a self-contained `wi::Archive`, for
the standalone Wicked editor. `EditorUI::SaveScene` dispatches on the extension, so
either is reachable by typing one.

**The native save turns resource embedding ON for one serialize, and not for the bytes.**
`wi::resourcemanager`'s mode is `NO_EMBEDDING` throughout this workspace (nothing calls
`SetMode`), so a scene serializes with its resource block empty — which is already the
shape a `.stsd` blob wants. But the resource block is also the ONLY place the engine
records WHICH files a scene uses, and the descriptor needs that list: without it nothing
can report "13 of 14 assets" during a load, and `MissingAssetsFor()` cannot warn before
the world comes up untextured. So `SaveSceneDescriptor` flips to `EMBED_FILE_DATA`
around the one `Scene::Serialize` call, restores the previous mode immediately, and lets
`SplitWiscene` lift the block straight back out — the same code path the build-time
packer uses, and the one the tests prove byte-exact.

**A native save writes a sidecar package only for what is not already mounted.** Every
resource the mounted packages already hold is a reference and costs nothing; whatever is
left is content that session introduced, which lives nowhere the next run would look, so
it goes into `<name>.strd` beside the map and is mounted immediately. Skipping that step
gives a map that saves "successfully" and reloads grey.

**A native save ALSO writes the map's raw resources into the project's
`assets/resources/`, and the two halves answer different questions.** The sidecar package
above is for NOW: it makes the map reload in this session. The loose export is for the
next BUILD - `stpack pack --resource-dir` merges that folder into the game package, so a
model imported in the editor becomes shipped content instead of living in a stray `.strd`
beside the map. Without it the sidecar is the only copy, nothing mounts it on the next
launch, and the map that saved fine comes up untextured tomorrow.

It is the same write the build-time mirror does, and deliberately the same code:
`st::asset::ExportSceneResources` (`Framework/io/asset/SceneDescriptor.h`) is what both
`stpack --mirror-resources` and the editor call, because two copies of "write these
resources out under the names the map uses" would drift. What the editor adds is the case
the packer cannot see - resources that never came from a `.wiscene` on disk, because an
in-editor import brought them in from a model file.

Four rules the shared function carries, all of them load-bearing:

- **A file already in the folder is never overwritten.** It may be a deliberate override
  (`--on-conflict`), and rewriting tens of megabytes to reproduce bytes already on disk is
  time spent for nothing. A repeat export therefore costs one stat() per resource.
- **A name that escapes the folder is refused.** Resource names come out of a scene file
  and this writes into the developer's own source tree, so an absolute path, a drive
  letter or a `..` segment is counted and dropped rather than followed.
- **A resource with no bytes is not written.** That is what an embedded resource whose
  source file has since moved looks like (`Serialize_WRITE` re-reads from
  `container_filename` and gets nothing), and a 0-byte file here would be worse than
  none: the packer would merge it in as the texture, and every later export would skip
  it as already present.

- **A resource that is already a source file in `assets/contents/` is not copied** (the editor passes `st::dev::SourceContentDir()`). The packer packs it from there; a copy in `assets/resources/` would OVERRIDE it, so the next edit of the original (a repainted texture) silently never shipped.

Where it writes: `AppConfig::editorResourceDir` if the project set one, otherwise the
`assets/resources` the build baked in as `ST_PROJECT_RESOURCE_DIR`. It has to be baked -
the running game sits in the build output and the folder the packer merges from is beside
the project's sources, so the editor cannot find it by looking around itself. `Scene >
Export resources on save` turns it off; the setting is saved with the other editor
preferences. A failure to write does NOT fail the save - the `.stsd` and the sidecar are
what the map needs to exist, and losing a save over the next build's folder is the worse
trade.

**A zero `packUuid` in a `.stsd` is not a mismatch.** It means the map was never bound to
one package build, which is exactly what an editor save is when every resource it
references was already mounted. `stpack scene` only warns about a UUID that is set AND
different.

**`simtary_add_app(MODULE)` ships the game as a DLL beside the engine executable, and
the rules that make it safe are not optional.** `<NAME>.exe` holds engine + framework +
a loader `main()`; `application.dll` holds the project's `src/`. One source tree serves
both — `ST_APP_ENTRY` (`Framework/stModule.h`) expands to a `main()` normally and to the
module's exported descriptor with `MODULE`. What the split buys is relink time: editing
a scene relinks ~800 KB instead of 12 MB.

`MODULE_NAME` is free-form — `application` (the default, so the host needs to know
nothing about the project), the project's own name, or anything else; `--module=<name>`
overrides it at runtime with no rebuild. Naming it after the project is handled rather
than merely allowed: the module's import library, its `.exp` and its PDB would otherwise
collide with the host's, so the first two go to `<build>/module/` (nothing links them —
the host uses `LoadLibrary`/`GetProcAddress`) and the PDB gains a `_module` suffix.
dbghelp resolves a PDB by the name recorded in the image, so the suffix costs nothing.
Renaming leaves the previously-named DLL sitting in the output directory — delete it, or
a stale `--module=` still finds it.

It is a **matched-version** boundary, not a stable ABI. Host and module share C++ types
and must come from one build; `ST_ENGINE_BUILD_ID` encodes the version, the compiler and
every layout-affecting option (`SIMTARY_LARGE_WORLD` alone changes
`sizeof(TransformComponent)` by 12 bytes) and the loader refuses a mismatched pair rather
than reading a scene at the wrong stride.

The module links **no** static library the host already has. SDL2 and OpenAL are shared
and safe to link twice; ImGui, the engine and every other archive stay host-side, or the
module gets a second ImGui context and a second engine.

Exports are DERIVED, not annotated. `Simtary.lib` publishes ~64,700 symbols and a PE
export table holds 65,535, so `WINDOWS_EXPORT_ALL_SYMBOLS` cannot work here.
`cmake/simtary_module_def.ps1` intersects the module's undefined externals with what the
host defines and writes a `.def` — about 100 symbols for the template. Its "defined" side
must walk the link graph **transitively**: `Utility`, `Jolt` and `LUA` are separate
archives that `Simtary.lib` does not absorb, and missing them means the module fails to
link against symbols the host demonstrably has.

**Five header-static bugs had to be fixed before any of this could run, and they are all
the same bug.** A `static` inside an `inline` function or an inline variable is one
instance per BINARY, not per process. A DLL therefore gets its OWN copy of state the
engine assumes is global, and nothing warns you:

- `wi::ecs::CreateEntity()` — the id counter. Host and module each had one starting at 1,
  so both issued the SAME entity ids. Two entities sharing an id means attaching one to a
  root can attach it to itself, and `Scene::Entity_IsDescendant` walks parents with **no
  cycle guard**, so it spun forever. Now declared in `wiECS.h`, defined in `wiECS.cpp`.
- `wi::scene::GetScene()` / `GetCamera()` — the module got its own world. It would load a
  map into a scene the executable never renders. Now defined in `wiScene.cpp`.
- `wi::graphics::GetDevice()` — the module's copy stayed `nullptr` forever, because it is
  the executable's `Application::SetWindow` that assigns it. Now defined in
  `wiGraphicsDevice.cpp`.
- `wi::allocator::shared_allocators` was an inline variable — two 256-entry tables, two id
  counters both starting at 0, so a `wi::shared_ptr` released on the other side was freed
  through a block allocator built for a different type. Now a non-inline
  `shared_allocator_table()` in `Engine/wiAllocator.cpp`.
- `ska::flat_hash_map`'s `empty_default_table()` sentinel is a function-local static in a
  class template, and `deallocate_data` guarded with `begin != empty_default_table()`. A
  map default-constructed in the module and grown by host code failed that guard and
  called `free()` on a static array. It now recognises the empty state STRUCTURALLY
  (`max_lookups < min_lookups`, which `compute_max_lookups` can never return for a real
  allocation).

The symptoms were `0xC0000374` heap corruption at an unrelated `free`, and an infinite
spin inside a hash lookup — in both cases pages of stack with nothing pointing at the
cause. **The rule: state the engine treats as process-global must be declared in a header
and defined in exactly one `.cpp`.** Two known survivors are per-module by design and
sound: `make_shared_single`'s heap allocator and the `shared_block_allocator<T>` template
variable each register their own id in the now-shared table, so an object is always freed
through the allocator that made it. `wiPlatform.h`'s `SetWindowFullScreen` keeps a
per-binary `WINDOWPLACEMENT`, which only matters if both halves toggle fullscreen.

`Scene::Entity_IsDescendant` still has no cycle guard. Nothing produces a cycle now that
ids are unique, but a corrupt scene file would hang the app with no diagnostic.

**One CRT for the whole workspace, and `project()` must name every language.** `LUA` and
`SimtaryModelIO` are C targets; while `project()` declared `LANGUAGES CXX` only, CMake
never initialised the C runtime-library abstraction and MSBuild gave those two its own
default — the STATIC CRT — while every C++ target used the dynamic one. Two CRTs in one
link is two heaps. The visible symptom was only `LNK4098`; the invisible one was fatal at
a module boundary. Fixed by `LANGUAGES C CXX` plus an explicit
`CMAKE_MSVC_RUNTIME_LIBRARY`.

**Shader cache.** `Simtary/shaders/` holds `hlsl6/` and `spirv/` and is staged into
every game's output before the incremental `offlineshadercompiler` pre-pass, so first
launch is never cold. Windows warms BOTH, since either backend can be the one that
launches - not twice the work in practice, because the shipped cache covers both and the
pre-pass only recompiles what an edit invalidated. After a shader-heavy change, publish
the result back with the `simtary_shadercache_update` target, which now publishes every
backend it warmed. **The warm does not notice an edit to an ENGINE shader**: the shipped `.wishadermeta` files record their sources relative to the Simtary tree (`../../Simtary/shaders/...`), which do not exist from the game's output folder, so `IsShaderOutdated` finds no newer dependency. After editing an `Engine/shaders/*.hlsl`, delete its `.cso` in `<exe>/shaders/hlsl6` and `spirv`, run `offlineshadercompiler hlsl6 spirv strip_reflection quiet` there, then build `simtary_shadercache_update` - or the next build's staging copies the old cache back.

**Exceptions and RTTI are off everywhere** (`/EHsc-`, `/GR-`; `-fno-exceptions`,
`-fno-rtti`). Do not introduce `throw`, `dynamic_cast` or `typeid` in engine or app
code. Native components use address-based `GetNativeTypeID<T>()` for type identity
for exactly this reason.

**One physical gamepad must not take two player slots.** On Windows this workspace
defines `SDL2=1` *and* `PLATFORM_WINDOWS_DESKTOP`, so `wi::input` compiles the XInput,
RawInput and SDL backends all at once and an Xbox pad is enumerated twice - once by
XInput, once by SDL - with the two copies deadzoned and signed independently.
`wiInput.cpp` now checks SDL's player index (which IS the XInput user index on Windows,
via `sdlinput::GetControllerXInputUserIndex`) against the already-registered XInput
slots and skips the duplicate. RawInput is a third enumeration in principle, but
`rawinput::ParseMessage()` is called from nowhere in this workspace - SDL2 owns the
message loop and there is no WndProc - so that path is inert and non-XInput pads
(DualShock/DualSense) reach the engine through SDL.

Deadzoning is ONE shared rule (`wi::input::ApplyStickDeadzone` /
`ApplyTriggerDeadzone`, tunable through `GetAnalogSettings()`), radial and rescaled.
It used to be three different per-axis constants - 0.24 in XInput, 0.26 in RawInput,
0.20 in SDL - none of which rescaled, so an axis snapped from 0 straight to the
deadzone value and flickered whenever the stick rested near that line. `ControllerState`
carries the pre-deadzone values alongside the processed ones purely so the DevUI scope
(`Simtary > Gamepad Analog`) can draw both on one axis; nothing in the game reads them.

**Native Components** (`Engine/stNativeComponent.{h,cpp,_inl.h}`) are an engine-core
feature, not a framework one: a Unity-like C++ component model attached data-driven
through the engine `MetadataComponent`, so it stays editable in the Wicked Editor.

- `NCI_<LocalID>` (string) = `"ComponentName"` — attaches the registered component.
  `LocalID` lets you stack the same component several times on one entity.
- `NCA_<LocalID>_<ArgName>` (bool/int/float/string) = a parameter for that instance.

```cpp
struct Spinner : wi::scene::NativeComponent {
    float speed = 45.0f;
    void Start() override { Bind(speed, "speed"); }       // reads NCA_<id>_speed
    void Update(float dt) override {
        if (auto* t = GetComponent<TransformComponent>())
            t->RotateRollPitchYaw(XMFLOAT3(0, wi::math::DegreesToRadians(speed)*dt, 0));
    }
};
ST_REGISTER_NATIVE_COMPONENT(Spinner)                     // self-registers at static init
```

Runtime state lives in `Scene::nativeComponents` (not serialized — rebuilt from
metadata each `Update`); the system runs single-threaded via
`Scene::RunNativeComponentUpdateSystem`, right after the script system.

**`LateUpdate(dt)` runs after physics and the hierarchy** (`Scene::Update` calls
`RunNativeComponentLateUpdateSystem` after `RunHierarchyUpdateSystem`), main thread, every
frame including paused ones. Anything that FOLLOWS a physics body belongs there - a camera
that read a vehicle's pose in `Update` saw the previous step's, and trailed the interpolated
vehicle by a varying amount (visible judder at 110 fps render / 60 Hz physics).
`stChaseCamera` uses it.

**Dependencies are declared, not hand-rolled.** `ST_REQUIRE_COMPONENTS(TransformComponent,
Health)` in a component body is Unity's `[RequireComponent]`: the manager creates whatever
is missing during the same reconcile that built the instance, *before* `Awake()`, so
`Start()` can assume `GetComponent<T>()` returns non-null. Engine and native types mix
freely in the list, and requirements are transitive up to `REQUIRE_MAX_ROUNDS` (8) deep —
`CreateMissingInstances` and `ResolveRequirements` alternate until nothing new is attached,
which is why a required NATIVE component is live the same frame rather than one later.
A cycle settles instead of spinning because `requiredResolved` is set before the
requirements are applied, not after. Override `DescribeRequired()` by hand when a
registration NAME is needed rather than a type (`RequiredComponent::Native("stAudioEmitter")`
— a type registered under several names, as the audio components are, cannot be resolved by
type alone). Nothing is ever auto-REMOVED: detaching the requirer leaves what it pulled in,
because the dependency may be holding state.

`Require<T>()` is the imperative half, for a conditional dependency. Main thread only. An
engine component comes back usable immediately; a native one returns the existing instance
or, if there is none, attaches it and returns **nullptr** — attaching is only a metadata
write, so the instance appears on the next reconcile.

**An inspector edit only persists if it goes back through the metadata.** The scene saves
`MetadataComponent`, not the live instance, so a `DrawDebug()` widget writing straight into
a member changes the frame and nothing else — the value is gone on the next load. `Bind()`
now RECORDS every field it binds, and `SaveBoundParams()` writes them all back to their
`NCA_` keys; a hand-drawn `DrawDebug()` calls it once its widgets report a change
(`if (dirty) { Apply(); SaveBoundParams(); }`, which is what every component in
`Framework/` does). Parameters exposed through `DescribeParams()` instead need none of
this: the shared inspector writes each edit back through `Set*()` itself.

**The Add Component list is grouped and categorized, and both are part of the
registration.** A registration carries a `group` (section title), a `tag` (a badge in
front of it) and a `category` (a sub-tree inside the group), so the picker is sections
rather than one flat scroll of everything the executable linked in.
`ST_REGISTER_NATIVE_COMPONENT(_AS)` files a component under **Project** with no
category; `ST_REGISTER_FRAMEWORK_COMPONENT(_AS)(TYPE, NAME, CATEGORY)` — and the explicit
`RegisterNativeComponent(..., "Framework", "ST", "Audio")` the audio components use —
puts it under **[ST] Framework** in that category;
`ST_REGISTER_NATIVE_COMPONENT_IN(TYPE, NAME, GROUP, TAG, CATEGORY)` invents any other
section a game wants. The framework's categories are **Audio** (emitter, collector,
speaker, microphone, geometry/wall/room) and **Scene** (ray, day/night); Simtary adds
**Optical** (laser, mirror, lens, projector).

Only Project is open by default; categories inside an opened group are open but
collapsible; typing in the search box forces open exactly the sections and categories
that have a hit and hides the rest. Engine components (the 38 `Scene` managers) sit last
and closed. An empty category means "directly under the group header", which is what a
project that never names one gets, so the plain list still looks plain.
`GetRegisteredNativeComponentGroups()` is what the editor reads — each group carries both
the flat `components` list and the `categories` split of the same names;
`GetRegisteredNativeComponentNames()` still returns everything as one list.

**Steam Audio hears nothing until something registers geometry, and `stAudioGeometry` is
that something.** `Spatializer::AddStaticMesh` existed from the start and nothing called
it, so occlusion, transmission, reflections and pathing were all inert no matter what an
emitter asked for. `Engine/stAudioGeometry.{h,cpp}` is one component under three names —
`stAudioRoom` (a hollow box of up to six slabs around an interior), `stAudioWall` (one
slab) and `stAudioGeometry` (a solid Box, or Mesh: the entity's own rendered triangles) —
with Steam Audio's material table as presets plus Custom. The name only picks the default
shape; the dropdown can change it afterwards.

Two things about it are load-bearing. Every shape is a CLOSED solid with real
`thickness`, because transmission is computed through the material — a zero-thickness
wall leaks everything — and because a closed slab presents a real surface to a listener
on either side whichever way the tracer orients a normal. And geometry is registered in
ORIGIN-RELATIVE space like every other audio coordinate, so a large-world rebase
invalidates a mesh that has not moved a millimetre: the component re-registers on an
origin change even when `staticGeometry` is on. Otherwise static geometry is registered
once at `Start` and never re-read; a door sets `staticGeometry` off and pays a rebuild
(and a scene re-commit) at `rebuildRateHz`.

**The graphics backend is chosen at STARTUP and both are in the Windows build.**
`st::ResolveGraphicsAPI` (`Framework/render/GraphicsAPI.h`) picks it from, highest
first: the command line (`vulkan` / `dx12`), the player's saved choice (`options.stad`,
`display` -> `graphicsAPI`, written by the Display panel), `AppConfig::graphicsAPI`, and
finally the platform default - DirectX 12 on Windows, Vulkan elsewhere. A backend whose
runtime is not installed falls back to the other rather than failing to start, which is
also why the command line outranks the saved choice: a machine that saved a backend it
cannot run is still startable.

Three things about it are load-bearing:

- **The device is created by the FRAMEWORK, before `Application::SetWindow`.**
  `st::App::CreateGraphicsDevice()` is called from `st::Run`; SetWindow only builds a
  device when none exists, which is the seam the engine documents for exactly this. Doing
  it there is also what lets the shader path be pointed at `shaders/hlsl6/` or
  `shaders/spirv/` to match, since SetWindow appends nothing when it did not create the
  device.
- **`wi::arguments::Parse` must run before that.** It used to be called AFTER SetWindow,
  so `vulkan`, `dx12`, `debugdevice` and the GPU preference flags were all read from an
  empty argument set and did nothing at all; the device was always the platform default.
- **`SDL_WINDOW_VULKAN` is only asked for on a Vulkan run.** SDL loads the Vulkan loader
  for that flag and fails window creation when there is none, so passing it
  unconditionally made a DirectX 12 build refuse to start on a machine with no Vulkan
  driver.

Switching is a RESTART, not a live toggle: a device owns every texture, buffer, pipeline
and shader the engine has. `st::RequestRestart()` (`stRun.h`) shuts the game down
normally - so `App::Exit` writes `options.stad` first - and starts the same command line
again; the Display panel's "Restart Now" is its one caller.

Other useful args: `debugdevice`, `gpuvalidation`, `gpu_verbose`, `igpu`, `nvidiagpu`,
`amdgpu`, `intelgpu`.

## Git

This folder is one repository, `DPSoftware-Technologies/Stratary` (public, MIT), started
fresh on 2026-10-27; the history before that is the archived `Simtary-OLD`. `Engine/` is a
folder of it, not a repository of its own. `libs/ImGui`, `libs/ImGuizmo`, `libs/libzmq`,
`libs/SDL2`, `libs/RmlUi`, `libs/Taipan` and `libs/filament` are submodules of THIS
repository. Simtary (`../Simtary`) and the games are separate repositories.

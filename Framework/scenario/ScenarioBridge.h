#pragma once
// Editor bridge commands for scenarios and .gr3ds files (dev builds; Garuda Redact and tests
// drive them):
//
//   gr3ds.open {path}            open a .gr3ds as the scene (queued, like scene.load)
//   gr3ds.save {path?}           save the scene as .gr3ds (default: the one it came from)
//   gr3ds.info {path}            header only: name, scenarios, cameras (no scene load)
//   scenario.list                scenarios, the active one, time, cameras
//   scenario.new {name?, duration?, fps?}       (made active)
//   scenario.activate {name}     "" = none (preview stops, the scene is put back)
//   scenario.delete {name}
//   scenario.set_time {t, name?} jump (name: activate first)
//   scenario.play {on, loop?}
//   scenario.key {id|name, type?, t?, position?, rotation?, scale?, fov?, intensity?, color?}
//                                key the entity's current values (after applying any given)
//   scenario.cut {t, camera}     camera = entity id or name
//   scenario.bar {id|name, start, end}
//   scenario.marker {id|name, t, function}

namespace st { class App; }
namespace st::dev { class EditorBridge; }

namespace st::scenario {

void RegisterBridgeCommands (st::dev::EditorBridge& bridge, st::App& app);

} // namespace st::scenario

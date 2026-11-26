#pragma once
// Taipan input beyond Unity's Input.Get*: any control by name, and bindings made by a script.
//
// A CONTROL NAME says one physical thing:
//     keys / mouse    "e", "space", "left shift", "mouse 0"           (button)
//     pad buttons     "pad a" "pad b" "pad x" "pad y" "pad lb" "pad rb" "pad l3" "pad r3"
//                     "pad back" "pad start" "pad touchpad" "pad up/down/left/right"
//                     (PlayStation spellings too: cross circle square triangle l1 r1 share options)
//     pad analog      "pad lt" "pad rt" (0..1)  "pad leftx" "pad lefty" "pad rightx" "pad righty"
//     pad sticks      "pad leftstick" "pad rightstick"                 (Vector2)
//     VR controller   "xr left trigger" "xr right grip" "xr right primary / secondary / menu /
//                     stickclick"  "xr right stick" "xr right tilt"    (the last two Vector2)
// Up and right are positive on every stick.
//
// Reading:  Input.GetControl / GetControlDown / GetControlUp, Input.GetStick
// Binding:  Input.UseMap, Input.Bind / BindAxis / BindVector / Unbind - into the map
//           Input.GetButton / GetAxis / GetAxis2 read. Stop puts the game's bindings back.
// VR pose:  XR.ControllerTracked / ControllerPosition / ControllerRotation, XR.Vibrate
//
// Reads follow the same gating as actions: nothing while another window has focus, or while
// the editor owns that device.

#include "input/InputActions.h"

#include <string>

namespace st::taipan { struct VM; }

namespace st::script {

// A keyboard / mouse name to a button, BUTTON_NONE when unknown (ScriptBindings' table).
using KeyLookup = wi::input::BUTTON (*)(std::string name);

// `actions` is the runtime behind Input.GetButton / GetAxis; UseMap re-points it.
void RegisterInputBindings (st::taipan::VM* vm, KeyLookup keys, st::input::ActionRuntime* actions);
// Once a frame, after st::InputSystem::Update.
void UpdateInputControls (float dt);
// The VM is going away (Stop): restore every map a script changed.
void ResetInputBindings ();

} // namespace st::script

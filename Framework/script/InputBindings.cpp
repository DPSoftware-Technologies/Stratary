#include "script/InputBindings.h"

#include "input/InputSystem.h"
#include "xr/XRSystem.h"

#include "StTaipan.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <vector>

namespace tb = st::taipan;
using namespace st::input;

namespace st::script {

namespace {

KeyLookup keyLookup = nullptr;
ActionRuntime* scriptActions = nullptr;

// A control read directly: a one-binding action evaluated every frame, so Down / Up edges work.
struct Watch {
    Action action;
    ActionState state;
};
std::map<std::string, Watch> watches;

// Maps as the game had them, taken before a script first changed one.
std::vector<ActionMap> originals;

struct Control {
    Binding binding;
    ControlType type = ControlType::Button;
};

std::string Lower (std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

bool ParsePad (const std::string& name, Control& out) {
    using namespace wi::input;
    // The right stick is stored DOWN-positive (engine rule) unless the setting says otherwise.
    const bool flipRight = !GetAnalogSettings().right_stick_up_positive;
    struct AxisName { const char* name; GamepadAxis axis; };
    static const AxisName axes[] = {
        { "leftx", GamepadAxis::LeftX }, { "lefty", GamepadAxis::LeftY }, { "rightx", GamepadAxis::RightX },
        { "righty", GamepadAxis::RightY }, { "lt", GamepadAxis::TriggerL }, { "rt", GamepadAxis::TriggerR },
        { "l2", GamepadAxis::TriggerL }, { "r2", GamepadAxis::TriggerR },
    };
    for (const AxisName& a : axes) {
        if (name != a.name) continue;
        out.binding.source = Source::GamepadAxis;
        out.binding.axis = a.axis;
        out.binding.invert = a.axis == GamepadAxis::RightY && flipRight;
        out.type = ControlType::Axis;
        return true;
    }
    if (name == "leftstick" || name == "rightstick") {
        out.binding.source = Source::GamepadStick;
        out.binding.stick = name == "leftstick" ? Stick::Left : Stick::Right;
        out.binding.invertY = name == "rightstick" && flipRight;
        out.type = ControlType::Vector2;
        return true;
    }
    static const std::map<std::string, BUTTON> buttons = {
        { "a", GAMEPAD_BUTTON_2 }, { "cross", GAMEPAD_BUTTON_2 }, { "b", GAMEPAD_BUTTON_3 }, { "circle", GAMEPAD_BUTTON_3 },
        { "x", GAMEPAD_BUTTON_1 }, { "square", GAMEPAD_BUTTON_1 }, { "y", GAMEPAD_BUTTON_4 }, { "triangle", GAMEPAD_BUTTON_4 },
        { "lb", GAMEPAD_BUTTON_5 }, { "l1", GAMEPAD_BUTTON_5 }, { "rb", GAMEPAD_BUTTON_6 }, { "r1", GAMEPAD_BUTTON_6 },
        { "l3", GAMEPAD_BUTTON_7 }, { "r3", GAMEPAD_BUTTON_8 }, { "back", GAMEPAD_BUTTON_9 }, { "share", GAMEPAD_BUTTON_9 },
        { "start", GAMEPAD_BUTTON_10 }, { "options", GAMEPAD_BUTTON_10 }, { "touchpad", GAMEPAD_BUTTON_14 },
        { "up", GAMEPAD_BUTTON_UP }, { "down", GAMEPAD_BUTTON_DOWN }, { "left", GAMEPAD_BUTTON_LEFT },
        { "right", GAMEPAD_BUTTON_RIGHT },
    };
    const auto it = buttons.find(name);
    if (it == buttons.end()) return false;
    out.binding.source = Source::Button;
    out.binding.button = it->second;
    out.type = ControlType::Button;
    return true;
}

bool ParseXR (int hand, const std::string& name, Control& out) {
    struct Part { const char* name; XRInput input; ControlType type; };
    static const Part parts[] = {
        { "trigger", XRInput::Trigger, ControlType::Axis }, { "grip", XRInput::Squeeze, ControlType::Axis },
        { "stick", XRInput::Stick, ControlType::Vector2 }, { "tilt", XRInput::Tilt, ControlType::Vector2 },
        { "stickclick", XRInput::StickClick, ControlType::Button }, { "primary", XRInput::Primary, ControlType::Button },
        { "secondary", XRInput::Secondary, ControlType::Button }, { "menu", XRInput::Menu, ControlType::Button },
    };
    for (const Part& p : parts) {
        if (name != p.name) continue;
        out.binding.source = Source::XRController;
        out.binding.xrHand = uint8_t(hand);
        out.binding.xrInput = p.input;
        out.type = p.type;
        return true;
    }
    return false;
}

bool Parse (const std::string& text, Control& out) {
    const std::string name = Lower(text);
    out = Control();
    if (name.rfind("pad ", 0) == 0) return ParsePad(name.substr(4), out);
    if (name.rfind("xr left ", 0) == 0) return ParseXR(0, name.substr(8), out);
    if (name.rfind("xr right ", 0) == 0) return ParseXR(1, name.substr(9), out);
    const wi::input::BUTTON b = keyLookup != nullptr ? keyLookup(name) : wi::input::BUTTON_NONE;
    if (b == wi::input::BUTTON_NONE) return false;
    out.binding.source = Source::Button;
    out.binding.button = b;
    return true;
}

bool ControlArg (tb::Call* call, int index, std::string& name, Control& out) {
    name = tb::ArgString(call, index);
    if (tb::Failed(call)) return false;
    if (Parse(name, out)) return true;
    tb::Fail(call, ("unknown control '" + name + "' (examples: \"e\", \"pad a\", \"pad leftstick\", \"xr right trigger\")").c_str());
    return false;
}

Action MakeAction (const std::string& name, ControlType type) {
    Action a;
    a.name = name;
    a.controlType = type;
    a.actionType = type == ControlType::Button ? ActionType::Button : ActionType::Value;
    return a;
}

// ------------------------------------------------------------------ direct reads

const ActionState* Read (tb::Call* call, bool stick) {
    std::string name;
    Control c;
    if (!ControlArg(call, 0, name, c)) return nullptr;
    if ((c.type == ControlType::Vector2) != stick) {
        tb::Fail(call, stick ? ("'" + name + "' is not a stick - use Input.GetControl").c_str()
                             : ("'" + name + "' is a stick - use Input.GetStick").c_str());
        return nullptr;
    }
    auto it = watches.find(name);
    if (it == watches.end()) {
        Watch w;
        w.action = MakeAction(Lower(name), c.type);
        w.action.bindings.push_back(c.binding);
        w.state = EvaluateAction(w.action, 0, 0.0f, ActionState());
        w.state.pressed = false;   // already held when first asked about is not a press
        it = watches.emplace(name, std::move(w)).first;
    }
    return &it->second.state;
}

void GetControl (tb::Call* call, void*) {
    if (const ActionState* s = Read(call, false)) tb::ReturnFloat(call, s->value.x);
}
void GetControlDown (tb::Call* call, void*) {
    if (const ActionState* s = Read(call, false)) tb::ReturnBool(call, s->pressed);
}
void GetControlUp (tb::Call* call, void*) {
    if (const ActionState* s = Read(call, false)) tb::ReturnBool(call, s->released);
}
void GetStick (tb::Call* call, void*) {
    if (const ActionState* s = Read(call, true)) tb::ReturnVector2(call, tb::Vec2{ s->value.x, s->value.y });
}

// ------------------------------------------------------------------ binding

Registry& Maps () { return st::InputSystem::Get().Actions(); }

void KeepOriginal (const ActionMap& map) {
    for (const ActionMap& m : originals)
        if (m.name == map.name) return;
    originals.push_back(map);
}

ActionMap* ScriptMap (tb::Call* call) {
    ActionMap* map = scriptActions != nullptr ? Maps().FindMap(scriptActions->MapName()) : nullptr;
    if (map == nullptr) tb::Fail(call, "Input: no action map yet - call Input.UseMap(\"name\") first");
    return map;
}

// The action `name` in the map, made if missing. A button action grows into an axis when an
//	analog control joins it; a stick and a scalar do not mix.
Action* ActionFor (tb::Call* call, ActionMap& map, const std::string& name, ControlType type) {
    KeepOriginal(map);
    const int i = map.IndexOf(name);
    if (i < 0) {
        map.actions.push_back(MakeAction(name, type));
        return &map.actions.back();
    }
    Action& a = map.actions[i];
    if ((a.controlType == ControlType::Vector2) != (type == ControlType::Vector2)) {
        tb::Fail(call, ("action '" + name + "' mixes a stick and a button / axis - Input.Unbind it first or use another name").c_str());
        return nullptr;
    }
    if (a.controlType == ControlType::Button && type == ControlType::Axis) {
        a.controlType = ControlType::Axis;
        a.actionType = ActionType::Value;
    }
    return &a;
}

// A script binds in onStart, which runs again on every hot reload: no duplicates.
void Add (Action& a, const Binding& b) {
    for (const Binding& have : a.bindings)
        if (have.source == b.source && have.button == b.button && have.axis == b.axis && have.stick == b.stick &&
            have.xrHand == b.xrHand && have.xrInput == b.xrInput && have.part == b.part && have.scale == b.scale &&
            have.invert == b.invert && have.invertY == b.invertY)
            return;
    a.bindings.push_back(b);
}

void UseMap (tb::Call* call, void*) {
    const std::string name = tb::ArgString(call, 0);
    if (tb::Failed(call) || scriptActions == nullptr || name.empty()) return;
    if (Maps().FindMap(name) == nullptr) {
        Maps().Map(name);
        KeepOriginal(*Maps().FindMap(name));   // empty: what Stop leaves of a script-made map
    }
    scriptActions->Bind(&Maps(), name, 0);
}

void Bind (tb::Call* call, void*) {
    const std::string action = tb::ArgString(call, 0);
    std::string name;
    Control c;
    if (!ControlArg(call, 1, name, c)) return;
    const double scale = tb::ArgCount(call) > 2 ? tb::ArgFloat(call, 2) : 1.0;
    if (tb::Failed(call)) return;
    ActionMap* map = ScriptMap(call);
    if (map == nullptr) return;
    Action* a = ActionFor(call, *map, action, c.type);
    if (a == nullptr) return;
    c.binding.scale = (float)scale;
    Add(*a, c.binding);
    tb::ReturnBool(call, true);
}

// Composite bindings are made of buttons only.
bool ButtonArg (tb::Call* call, int index, Binding& out, Part part) {
    std::string name;
    Control c;
    if (!ControlArg(call, index, name, c)) return false;
    if (c.type != ControlType::Button) {
        tb::Fail(call, ("'" + name + "' is not a button - use Input.Bind for analog controls").c_str());
        return false;
    }
    out = c.binding;
    out.part = part;
    return true;
}

void Composite (tb::Call* call, ControlType type, const Part* parts, int count) {
    const std::string action = tb::ArgString(call, 0);
    Binding bindings[4];
    for (int i = 0; i < count; ++i)
        if (!ButtonArg(call, 1 + i, bindings[i], parts[i])) return;
    ActionMap* map = ScriptMap(call);
    if (map == nullptr) return;
    Action* a = ActionFor(call, *map, action, type);
    if (a == nullptr) return;
    for (int i = 0; i < count; ++i) Add(*a, bindings[i]);
    tb::ReturnBool(call, true);
}

void BindAxis (tb::Call* call, void*) {
    static const Part parts[] = { Part::Left, Part::Right };             // negative, positive
    Composite(call, ControlType::Axis, parts, 2);
}
void BindVector (tb::Call* call, void*) {
    static const Part parts[] = { Part::Up, Part::Down, Part::Left, Part::Right };
    Composite(call, ControlType::Vector2, parts, 4);
}

void Unbind (tb::Call* call, void*) {
    const std::string action = tb::ArgString(call, 0);
    if (tb::Failed(call)) return;
    ActionMap* map = ScriptMap(call);
    if (map == nullptr) return;
    const int i = map->IndexOf(action);
    if (i >= 0) {
        KeepOriginal(*map);
        map->actions[i].bindings.clear();   // the action stays: components hold its index
    }
    tb::ReturnBool(call, i >= 0);
}

// ------------------------------------------------------------------ VR controller pose

int HandArg (tb::Call* call) {
    const std::string hand = Lower(tb::ArgString(call, 0));
    if (tb::Failed(call)) return -1;
    if (hand == "left") return 0;
    if (hand == "right") return 1;
    tb::Fail(call, "XR: the hand is \"left\" or \"right\"");
    return -1;
}

void ControllerTracked (tb::Call* call, void*) {
    const int h = HandArg(call);
    if (h < 0) return;
    const st::xr::XRController& c = st::xr::XRSystem::Get().Controller(h);
    tb::ReturnBool(call, c.active && c.poseValid);
}
void ControllerPosition (tb::Call* call, void*) {
    const int h = HandArg(call);
    if (h < 0) return;
    const XMFLOAT3 p = st::xr::XRSystem::Get().Controller(h).position;
    tb::ReturnVector3(call, tb::Vec3{ p.x, p.y, p.z });
}
void ControllerRotation (tb::Call* call, void*) {
    const int h = HandArg(call);
    if (h < 0) return;
    const XMFLOAT4 q = st::xr::XRSystem::Get().Controller(h).orientation;
    tb::ReturnQuaternion(call, tb::Quat{ q.x, q.y, q.z, q.w });
}
void Vibrate (tb::Call* call, void*) {
    const int h = HandArg(call);
    if (h < 0) return;
    const double amplitude = tb::ArgFloat(call, 1);
    const double seconds = tb::ArgFloat(call, 2);
    if (tb::Failed(call)) return;
    st::xr::XRSystem::Get().Vibrate(h, std::clamp((float)amplitude, 0.0f, 1.0f), (float)seconds);
}

} // namespace

void RegisterInputBindings (tb::VM* vm, KeyLookup keys, ActionRuntime* actions) {
    keyLookup = keys;
    scriptActions = actions;
    tb::RegisterFunction(vm, "Input.GetControl", &GetControl, nullptr, "(str) -> float");
    tb::RegisterFunction(vm, "Input.GetControlDown", &GetControlDown, nullptr, "(str) -> bool");
    tb::RegisterFunction(vm, "Input.GetControlUp", &GetControlUp, nullptr, "(str) -> bool");
    tb::RegisterFunction(vm, "Input.GetStick", &GetStick, nullptr, "(str) -> Vector2");
    tb::RegisterFunction(vm, "Input.UseMap", &UseMap, nullptr, "(str)");
    tb::RegisterFunction(vm, "Input.Bind", &Bind, nullptr, "(str, str, float=) -> bool");
    tb::RegisterFunction(vm, "Input.BindAxis", &BindAxis, nullptr, "(str, str, str) -> bool");
    tb::RegisterFunction(vm, "Input.BindVector", &BindVector, nullptr, "(str, str, str, str, str) -> bool");
    tb::RegisterFunction(vm, "Input.Unbind", &Unbind, nullptr, "(str) -> bool");
    tb::RegisterFunction(vm, "XR.ControllerTracked", &ControllerTracked, nullptr, "(str) -> bool");
    tb::RegisterFunction(vm, "XR.ControllerPosition", &ControllerPosition, nullptr, "(str) -> Vector3");
    tb::RegisterFunction(vm, "XR.ControllerRotation", &ControllerRotation, nullptr, "(str) -> Quaternion");
    tb::RegisterFunction(vm, "XR.Vibrate", &Vibrate, nullptr, "(str, float, float)");
}

void UpdateInputControls (float dt) {
    for (auto& kv : watches)
        kv.second.state = EvaluateAction(kv.second.action, 0, dt, kv.second.state);
}

void ResetInputBindings () {
    // Maps are restored, never removed: runtimes address them by index.
    for (const ActionMap& original : originals)
        if (ActionMap* map = Maps().FindMap(original.name)) *map = original;
    originals.clear();
    watches.clear();
    if (scriptActions != nullptr) *scriptActions = ActionRuntime();
}

} // namespace st::script

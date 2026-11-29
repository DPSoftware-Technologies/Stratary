#include "input/InputSystem.h"
#include "stream/StreamHost.h"

#include <SDL.h>
#include "imgui.h"

#include <algorithm>
#include <cmath>

using wi::input::BUTTON;

namespace st {

InputSystem& InputSystem::Get() {
	static InputSystem instance;
	return instance;
}

// source classification (for gating)
namespace {
	bool IsMouseButton(BUTTON b) {
		return b >= wi::input::MOUSE_BUTTON_LEFT && b <= wi::input::MOUSE_SCROLL_AS_BUTTON_DOWN;
	}
}

bool InputSystem::gated(const InputBinding& b) const {
	// Gamepad first, and it answers to uiMouseLook_ alone. A pad cannot type into a panel -
	//	ImGui's gamepad navigation is off, ImguiHelper.cpp never sets NavEnableGamepad - so no
	//	ImGui window has a claim on it, and an editor panel merely having focus is not a reason
	//	to take it away. The freecam is the one exception: it is already flying the camera and
	//	does not want a second driver.
	//	(The checks below used to sit AFTER the uiInputCaptured_ test, which short-circuited
	//	first and made "gamepad: never gated" dead code.)
	if (b.IsAnalog() || wi::input::IsGamepadButton(b.button))
		return uiMouseLook_;
	if (uiInputCaptured_)
		return true;                        // Editor mode: keyboard and mouse go to the tooling
	if (IsMouseButton(b.button))
		return mouseSuspended_;             // mouse: gated while ImGui owns the mouse
	return keyboardSuspended_;              // keyboard: gated while ImGui owns kb / unfocused
}

// analog reads
float InputSystem::analogValue(InputBinding::Analog a) const {
	using A = InputBinding::Analog;
	switch (a) {
		case A::ThumbLX:  return wi::input::GetAnalog(wi::input::GAMEPAD_ANALOG_THUMBSTICK_L).x;
		case A::ThumbLY:  return wi::input::GetAnalog(wi::input::GAMEPAD_ANALOG_THUMBSTICK_L).y;
		case A::ThumbRX:  return wi::input::GetAnalog(wi::input::GAMEPAD_ANALOG_THUMBSTICK_R).x;
		case A::ThumbRY:  return wi::input::GetAnalog(wi::input::GAMEPAD_ANALOG_THUMBSTICK_R).y;
		case A::TriggerL: return wi::input::GetAnalog(wi::input::GAMEPAD_ANALOG_TRIGGER_L).x;
		case A::TriggerR: return wi::input::GetAnalog(wi::input::GAMEPAD_ANALOG_TRIGGER_R).x;
		default:          return 0.0f;
	}
}

// digital reads (gated)
bool InputSystem::buttonActive(const InputBinding& b) const {
	if (gated(b))
		return false;
	if (b.IsAnalog())
		return std::fabs(analogValue(b.analog) * b.scale) > 0.5f;
	return wi::input::Down(b.button);
}
bool InputSystem::buttonPressed(const InputBinding& b) const {
	if (gated(b) || b.IsAnalog())
		return false;
	return wi::input::Press(b.button);
}
bool InputSystem::buttonReleased(const InputBinding& b) const {
	if (gated(b) || b.IsAnalog())
		return false;
	return wi::input::Release(b.button);
}
float InputSystem::bindingAxis(const InputBinding& b) const {
	if (gated(b))
		return 0.0f;
	if (b.IsAnalog())
		return analogValue(b.analog) * b.scale;
	return wi::input::Down(b.button) ? b.scale : 0.0f;
}

// per-frame update
void InputSystem::Update(float dt) {
	// Injected tooling input (InputActions.h) ages on the real frame clock.
	st::input::TickInjectedActions(dt);

	// Source gating from ImGui + window focus. GetIO() is valid here because this is
	// called after ImguiUpdate() (NewFrame) in st::App::Update.
	//	While the cursor is captured (FPS mode) the player is driving the game, not typing
	//	into ImGui, so keyboard/mouse go to the game regardless of WantCapture* - otherwise
	//	an open debug window (ImGui keyboard nav) would silently eat WASD. Focus is still
	//	required so we don't read keys while another OS window is active.
	const ImGuiIO& io = ImGui::GetIO();
	// A connected stream viewer is the player: the (hidden) window never has focus, but the input
	//	that arrives through the stream (Framework/stream) is exactly as live as a local keyboard.
	const bool unfocused = (SDL_GetKeyboardFocus() == nullptr) && !st::stream::StreamHost::Get().HasViewer();
	//	uiMouseLook_ is the developer-tooling override: the editor's free camera is flying,
	//	so nothing reaches the game at all until the look ends.
	//	Three-way ownership, in priority order:
	//	  1. developer tooling (Editor mode outside the Game Viewport, or a freecam look)
	//	  2. the Game Viewport, which bypasses the WantCapture* gating entirely
	//	  3. nobody in particular - the original WantCapture* behaviour
	const bool toolingOwns = uiMouseLook_ || uiInputCaptured_;
	const bool kbToGame    = gameViewKeyboard_ && !toolingOwns && !io.WantTextInput;
	const bool mouseToGame = gameViewMouse_ && !toolingOwns;

	keyboardSuspended_ = unfocused || toolingOwns ||
		(!kbToGame && !mouseCaptured_ && io.WantCaptureKeyboard);
	mouseSuspended_    = toolingOwns ||
		(!mouseToGame && !mouseCaptured_ && io.WantCaptureMouse);

	// While developer tooling owns input, also raise ImGui's own capture flags. This is the
	//	only gate that reaches EVERY reader:
	//
	//	  - on Windows wi::input takes the keyboard from Raw Input and the mouse from
	//	    GetCursorPos/VK_LBUTTON, neither of which passes through the SDL event queue, so
	//	    filtering events in st::Run cannot suppress them;
	//	  - game code is already written against WantCapture* (that is the documented contract
	//	    for "the UI has the keyboard"), so raising it makes an existing fly camera or
	//	    native component back off with no change on the game's side.
	//
	//	SetNextFrame* applies from the following frame, and this runs every frame the capture
	//	is held, so the flags stay raised for as long as it lasts and are released with it.
	if (toolingOwns)
	{
		ImGui::SetNextFrameWantCaptureKeyboard(true);
		ImGui::SetNextFrameWantCaptureMouse(true);
	}
	else
	{
		// ...and force them LOW when the Game Viewport has input, for the same reason: game
		// code that checks WantCapture* has to see "the UI does not want this" or it backs
		// off inside the very panel that is meant to be playing.
		if (kbToGame)    ImGui::SetNextFrameWantCaptureKeyboard(false);
		if (mouseToGame) ImGui::SetNextFrameWantCaptureMouse(false);
	}

	// Relative-mouse delta: only meaningful while captured. SDL accumulates motion
	// between calls, so reading once per frame here is the single consumer.
	if ((relativeActive_ || uiMouseLook_) && !remoteOnly_) {
		int dx = 0, dy = 0;
		SDL_GetRelativeMouseState(&dx, &dy);
		mouseDelta_ = XMFLOAT2((float)dx, (float)dy);
	} else {
		mouseDelta_ = XMFLOAT2(0, 0);
	}
	// A stream viewer only sends relative motion while it holds a pointer lock, i.e. while it
	//	is looking around: that counts whether or not this (hidden) window captured the mouse.
	mouseDelta_.x += remoteDelta_.x;
	mouseDelta_.y += remoteDelta_.y;
	remoteDelta_ = XMFLOAT2(0, 0);

	// Publish this frame to the action-map evaluator. Two things cross here, and both
	//	have to happen on the MAIN thread before any scene component samples:
	//
	//	1. The gate. Which device classes the UI owns right now. The action model has
	//	   no idea what ImGui is; it asks this table per binding.
	//	2. The frame snapshot. The relative-mouse delta above is a single-consumer read
	//	   (SDL clears it), and the touch list is refreshed per frame by the engine, so
	//	   a binding cannot read either directly - it reads the latched copy.
	//
	//	st::InputComponent evaluates in the barriered Compute stage, which runs after
	//	this and before any component's Update, so every reader sees one stable frame.
	{
		using DC = st::input::DeviceClass;
		st::input::DeviceGate& gate = st::input::Gate();
		gate.suppressed[(int)DC::Keyboard] = keyboardSuspended_;
		gate.suppressed[(int)DC::Mouse]    = mouseSuspended_;
		// Gamepad: same rule gated() applies to the legacy keymap, and for the same reason -
		//	ImGui never consumes a pad (no ImGuiConfigFlags_NavEnableGamepad anywhere), so a
		//	focused panel has no claim on it. Gating it on the editor capture meant a pad went
		//	dead the moment the inspector was clicked, with the very panel showing the action
		//	values being what zeroed them. Only the freecam takes it, because it is already
		//	flying the camera.
		gate.suppressed[(int)DC::Gamepad]  = uiMouseLook_;
		gate.suppressed[(int)DC::Touch]    = mouseSuspended_;
		// Focus is the one gate a diagnostic reader cannot waive, and the only one that
		//	reaches the gamepad when no editor capture is up: XInput polls by user index
		//	with no notion of window focus, so without this a pad keeps driving the game
		//	from behind another application.
		gate.windowUnfocused = unfocused;

		st::input::BeginFrame(dt, mouseDelta_, wi::input::GetMouseState().delta_wheel);
	}
}

// mouse capture (single owner of SDL relative mode)
void InputSystem::SetMouseCaptured(bool captured) {
	if (uiMouseLook_) {
		// Developer tooling owns the cursor. Remember what the game wanted so releasing the
		// override hands it straight back, instead of the scene having to ask again.
		gameCaptureWanted_ = captured;
		return;
	}
	mouseCaptured_ = captured;
	if (remoteOnly_) {
		relativeActive_ = captured;   // the game's view of it; SDL is left alone
		return;
	}
	if (captured && !relativeActive_) {
		SDL_SetRelativeMouseMode(SDL_TRUE);
		SDL_GetRelativeMouseState(nullptr, nullptr); // flush the first-frame jump
		relativeActive_ = true;
	} else if (!captured && relativeActive_) {
		SDL_SetRelativeMouseMode(SDL_FALSE);
		relativeActive_ = false;
		mouseDelta_ = XMFLOAT2(0, 0);
	}
}

void InputSystem::SetUIMouseLook(bool on) {
	if (on == uiMouseLook_)
		return;

	if (on) {
		gameCaptureWanted_ = mouseCaptured_;
		uiMouseLook_ = true;
		if (!relativeActive_) {
			SDL_SetRelativeMouseMode(SDL_TRUE);
			SDL_GetRelativeMouseState(nullptr, nullptr); // flush the first-frame jump
			relativeActive_ = true;
		}
		return;
	}

	// Releasing: restore whatever the game had asked for in the meantime. SDL puts the
	// cursor back where it was when relative mode started.
	uiMouseLook_ = false;
	mouseCaptured_ = gameCaptureWanted_;
	if (relativeActive_ && !mouseCaptured_) {
		SDL_SetRelativeMouseMode(SDL_FALSE);
		relativeActive_ = false;
		mouseDelta_ = XMFLOAT2(0, 0);
	}
}

void InputSystem::SetUIInputCapture(bool on) {
	uiInputCaptured_ = on;
}

void InputSystem::SetGameViewportInput(bool keyboard, bool mouse) {
	gameViewKeyboard_ = keyboard;
	gameViewMouse_ = mouse;
}

void InputSystem::SetUIMouseConfined(bool on) {
	if (on == uiMouseConfined_)
		return;
	uiMouseConfined_ = on;

	if (on) {
		// SDL_GetKeyboardFocus() is the window the user is actually on; the app only ever
		// has one. If nothing is focused there is nothing to confine to.
		grabbedWindow_ = SDL_GetKeyboardFocus();
		if (grabbedWindow_ != nullptr)
			SDL_SetWindowMouseGrab(grabbedWindow_, SDL_TRUE);
		return;
	}

	// Release the SAME window we grabbed: focus may have moved on in the meantime, and SDL
	// drops the grab by itself on focus loss, so re-releasing a different window is wrong.
	if (grabbedWindow_ != nullptr) {
		SDL_SetWindowMouseGrab(grabbedWindow_, SDL_FALSE);
		grabbedWindow_ = nullptr;
	}
}

// keybinding configuration
void InputSystem::ClearAction(const std::string& action) {
	actions_.erase(action);
}
void InputSystem::BindButton(const std::string& action, BUTTON b, bool negative) {
	InputAction& a = actions_[action];
	(negative ? a.negative : a.positive).push_back(InputBinding::Button(b));
}
void InputSystem::BindAnalog(const std::string& action, InputBinding::Analog an, float scale, bool negative) {
	InputAction& a = actions_[action];
	(negative ? a.negative : a.positive).push_back(InputBinding::Stick(an, scale));
}
const InputAction* InputSystem::Find(const std::string& action) const {
	auto it = actions_.find(action);
	return it == actions_.end() ? nullptr : &it->second;
}

void InputSystem::LoadDefaults() {
	LoadDefaultActionMaps();

	actions_.clear();
	using A = InputBinding::Analog;

	// Horizontal move: WASD + left stick. X = strafe (right +), Y = forward (+).
	BindButton("MoveX", (BUTTON)'D');               BindButton("MoveX", (BUTTON)'A', /*negative*/true);
	BindAnalog("MoveX", A::ThumbLX);
	BindButton("MoveY", (BUTTON)'W');               BindButton("MoveY", (BUTTON)'S', /*negative*/true);
	BindAnalog("MoveY", A::ThumbLY);

	// Look (analog stick only; mouse look is read via MouseDelta()).
	BindAnalog("LookX", A::ThumbRX);
	BindAnalog("LookY", A::ThumbRY);

	// Buttons.
	BindButton("Sprint", wi::input::KEYBOARD_BUTTON_LSHIFT);
	BindButton("Sprint", wi::input::GAMEPAD_BUTTON_6);          // RB / R1
	BindButton("Jump",   wi::input::KEYBOARD_BUTTON_SPACE);
	BindButton("Jump",   wi::input::GAMEPAD_BUTTON_2);          // A / cross
	BindButton("ReleaseCursor", wi::input::KEYBOARD_BUTTON_ESCAPE);
	BindButton("CaptureCursor", wi::input::MOUSE_BUTTON_LEFT);

	// Interactive mode (FPS): toggle a free-cursor mode where you hold RMB to look.
	BindButton("ToggleInteractive", (BUTTON)'I');
	BindButton("LookDrag", wi::input::MOUSE_BUTTON_RIGHT);
}

// queries
bool InputSystem::Down(const std::string& action) const {
	const InputAction* a = Find(action);
	if (a == nullptr) return false;
	for (const InputBinding& b : a->positive) if (buttonActive(b)) return true;
	return false;
}
bool InputSystem::Pressed(const std::string& action) const {
	const InputAction* a = Find(action);
	if (a == nullptr) return false;
	for (const InputBinding& b : a->positive) if (buttonPressed(b)) return true;
	return false;
}
bool InputSystem::Released(const std::string& action) const {
	const InputAction* a = Find(action);
	if (a == nullptr) return false;
	for (const InputBinding& b : a->positive) if (buttonReleased(b)) return true;
	return false;
}
float InputSystem::Axis(const std::string& action) const {
	const InputAction* a = Find(action);
	if (a == nullptr) return 0.0f;
	float v = 0.0f;
	for (const InputBinding& b : a->positive) v += bindingAxis(b);
	for (const InputBinding& b : a->negative) v -= bindingAxis(b);
	return std::clamp(v, -1.0f, 1.0f);
}

XMFLOAT2 InputSystem::MoveVector() const {
	return XMFLOAT2(Axis("MoveX"), Axis("MoveY"));
}
XMFLOAT2 InputSystem::LookVector() const {
	return XMFLOAT2(Axis("LookX"), Axis("LookY"));
}

// Default action maps
//	Seeded before st::App::OnKeyRegister() runs, so a project that registers nothing
//	still has a working "Player" and "UI" map to point an st::InputComponent at. A
//	project that wants its own layout calls Actions().Clear() (or RemoveMap) first -
//	Map()/Action() return the EXISTING entry when the name is taken, so registering
//	over the top of these appends bindings rather than replacing them.
void InputSystem::LoadDefaultActionMaps() {
	using namespace st::input;
	Registry& reg = actions_registry_;
	reg.RemoveMap("Player");
	reg.RemoveMap("UI");

	MapBuilder player = reg.Map("Player");

	// Vector2 actions rather than the legacy pair of scalar axes: one action, one
	//	read, and the composite is normalized so walking diagonally on the keyboard is
	//	not 1.41x faster than walking forwards.
	player.Action("Move", ControlType::Vector2)
		.Scheme("Gamepad").StickBinding(Stick::Left)
		.Scheme("Keyboard&Mouse").Composite2D('W', 'S', 'A', 'D');

	// Look is PassThrough: the mouse arm is a pixel delta, and clamping that to 1
	//	would throw away everything past one pixel of motion.
	player.Action("Look", ControlType::Vector2)
		.Type(ActionType::PassThrough)
		.Scheme("Gamepad").StickBinding(Stick::Right)
		.Scheme("Keyboard&Mouse").MouseDelta(1.0f);

	player.Action("Sprint")
		.Scheme("Keyboard&Mouse").Button(wi::input::KEYBOARD_BUTTON_LSHIFT)
		.Scheme("Gamepad").Button(wi::input::GAMEPAD_BUTTON_6);

	player.Action("Jump")
		.Scheme("Keyboard&Mouse").Button(wi::input::KEYBOARD_BUTTON_SPACE)
		.Scheme("Gamepad").Button(wi::input::GAMEPAD_BUTTON_2)
		.Scheme("Touch").TouchPress();

	player.Action("Fire")
		.Scheme("Keyboard&Mouse").Button(wi::input::MOUSE_BUTTON_LEFT)
		.Scheme("Gamepad").Button(wi::input::GAMEPAD_ANALOG_TRIGGER_R_AS_BUTTON)
		.Scheme("Touch").TouchPress();

	// A Value action on a trigger: the analog pull, not just "past the press point".
	player.Action("Aim", ControlType::Axis)
		.Scheme("Gamepad").Axis(GamepadAxis::TriggerL)
		.Scheme("Keyboard&Mouse").Button(wi::input::MOUSE_BUTTON_RIGHT);

	MapBuilder ui = reg.Map("UI");
	ui.Action("Navigate", ControlType::Vector2)
		.Scheme("Gamepad").StickBinding(Stick::Left)
		.Scheme("Keyboard&Mouse").Composite2D(
			wi::input::KEYBOARD_BUTTON_UP, wi::input::KEYBOARD_BUTTON_DOWN,
			wi::input::KEYBOARD_BUTTON_LEFT, wi::input::KEYBOARD_BUTTON_RIGHT);
	ui.Action("Submit")
		.Scheme("Keyboard&Mouse").Button(wi::input::KEYBOARD_BUTTON_ENTER)
		.Scheme("Gamepad").Button(wi::input::GAMEPAD_BUTTON_2);
	ui.Action("Cancel")
		.Scheme("Keyboard&Mouse").Button(wi::input::KEYBOARD_BUTTON_ESCAPE)
		.Scheme("Gamepad").Button(wi::input::GAMEPAD_BUTTON_3);
	ui.Action("Scroll", ControlType::Axis)
		.Type(ActionType::PassThrough)
		.Scheme("Keyboard&Mouse").MouseScroll();
}

} // namespace st

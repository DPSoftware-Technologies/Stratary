#pragma once
#include "CommonInclude.h"
#include "wiPlatform.h"
#include "wiColor.h"
#include "wiVector.h"
#include "wiCanvas.h"

namespace wi::input
{
	// Do not alter order as it is bound to lua manually!
	enum BUTTON
	{
		BUTTON_NONE = 0,

		DIGIT_RANGE_START = 48, // digit 0

		CHARACTER_RANGE_START = 65, // letter A

		GAMEPAD_RANGE_START = 256, // do not use!

		GAMEPAD_BUTTON_UP,
		GAMEPAD_BUTTON_LEFT,
		GAMEPAD_BUTTON_DOWN,
		GAMEPAD_BUTTON_RIGHT,
		GAMEPAD_BUTTON_1,
		GAMEPAD_BUTTON_2,
		GAMEPAD_BUTTON_3,
		GAMEPAD_BUTTON_4,
		GAMEPAD_BUTTON_5,
		GAMEPAD_BUTTON_6,
		GAMEPAD_BUTTON_7,
		GAMEPAD_BUTTON_8,
		GAMEPAD_BUTTON_9,
		GAMEPAD_BUTTON_10,
		GAMEPAD_BUTTON_11,
		GAMEPAD_BUTTON_12,
		GAMEPAD_BUTTON_13,
		GAMEPAD_BUTTON_14,

		// Check analog presses like a button:
		GAMEPAD_ANALOG_THUMBSTICK_L_AS_BUTTON_UP,
		GAMEPAD_ANALOG_THUMBSTICK_L_AS_BUTTON_LEFT,
		GAMEPAD_ANALOG_THUMBSTICK_L_AS_BUTTON_DOWN,
		GAMEPAD_ANALOG_THUMBSTICK_L_AS_BUTTON_RIGHT,
		GAMEPAD_ANALOG_THUMBSTICK_R_AS_BUTTON_UP,
		GAMEPAD_ANALOG_THUMBSTICK_R_AS_BUTTON_LEFT,
		GAMEPAD_ANALOG_THUMBSTICK_R_AS_BUTTON_DOWN,
		GAMEPAD_ANALOG_THUMBSTICK_R_AS_BUTTON_RIGHT,
		GAMEPAD_ANALOG_TRIGGER_L_AS_BUTTON,
		GAMEPAD_ANALOG_TRIGGER_R_AS_BUTTON,

		// Xbox mapping of generic codes:
		GAMEPAD_BUTTON_XBOX_X = GAMEPAD_BUTTON_1,
		GAMEPAD_BUTTON_XBOX_A = GAMEPAD_BUTTON_2,
		GAMEPAD_BUTTON_XBOX_B = GAMEPAD_BUTTON_3,
		GAMEPAD_BUTTON_XBOX_Y = GAMEPAD_BUTTON_4,
		GAMEPAD_BUTTON_XBOX_L1 = GAMEPAD_BUTTON_5,
		GAMEPAD_BUTTON_XBOX_LT = GAMEPAD_ANALOG_TRIGGER_L_AS_BUTTON,
		GAMEPAD_BUTTON_XBOX_R1 = GAMEPAD_BUTTON_6,
		GAMEPAD_BUTTON_XBOX_RT = GAMEPAD_ANALOG_TRIGGER_R_AS_BUTTON,
		GAMEPAD_BUTTON_XBOX_L3 = GAMEPAD_BUTTON_7,
		GAMEPAD_BUTTON_XBOX_R3 = GAMEPAD_BUTTON_8,
		GAMEPAD_BUTTON_XBOX_BACK = GAMEPAD_BUTTON_9,
		GAMEPAD_BUTTON_XBOX_START = GAMEPAD_BUTTON_10,

		// Playstation mapping of generic codes:
		GAMEPAD_BUTTON_PLAYSTATION_SQUARE = GAMEPAD_BUTTON_1,
		GAMEPAD_BUTTON_PLAYSTATION_CROSS = GAMEPAD_BUTTON_2,
		GAMEPAD_BUTTON_PLAYSTATION_CIRCLE = GAMEPAD_BUTTON_3,
		GAMEPAD_BUTTON_PLAYSTATION_TRIANGLE = GAMEPAD_BUTTON_4,
		GAMEPAD_BUTTON_PLAYSTATION_L1 = GAMEPAD_BUTTON_5,
		GAMEPAD_BUTTON_PLAYSTATION_L2 = GAMEPAD_ANALOG_TRIGGER_L_AS_BUTTON,
		GAMEPAD_BUTTON_PLAYSTATION_R1 = GAMEPAD_BUTTON_6,
		GAMEPAD_BUTTON_PLAYSTATION_R2 = GAMEPAD_ANALOG_TRIGGER_R_AS_BUTTON,
		GAMEPAD_BUTTON_PLAYSTATION_L3 = GAMEPAD_BUTTON_7,
		GAMEPAD_BUTTON_PLAYSTATION_R3 = GAMEPAD_BUTTON_8,
		GAMEPAD_BUTTON_PLAYSTATION_SHARE = GAMEPAD_BUTTON_9,
		GAMEPAD_BUTTON_PLAYSTATION_OPTION = GAMEPAD_BUTTON_10,
		GAMEPAD_BUTTON_PLAYSTATION_TOUCHPAD = GAMEPAD_BUTTON_14,
		GAMEPAD_BUTTON_PLAYSTATION_SELECT = GAMEPAD_BUTTON_PLAYSTATION_TOUCHPAD,
		GAMEPAD_BUTTON_PLAYSTATION_START = GAMEPAD_BUTTON_PLAYSTATION_OPTION,

		GAMEPAD_RANGE_END = 512, // do not use!

		MOUSE_BUTTON_LEFT,
		MOUSE_BUTTON_RIGHT,
		MOUSE_BUTTON_MIDDLE,

		// Detect mouse scroll like a button:
		MOUSE_SCROLL_AS_BUTTON_UP,
		MOUSE_SCROLL_AS_BUTTON_DOWN,

		KEYBOARD_BUTTON_UP,
		KEYBOARD_BUTTON_DOWN,
		KEYBOARD_BUTTON_LEFT,
		KEYBOARD_BUTTON_RIGHT,
		KEYBOARD_BUTTON_SPACE,
		KEYBOARD_BUTTON_RSHIFT,
		KEYBOARD_BUTTON_LSHIFT,
		KEYBOARD_BUTTON_F1,
		KEYBOARD_BUTTON_F2,
		KEYBOARD_BUTTON_F3,
		KEYBOARD_BUTTON_F4,
		KEYBOARD_BUTTON_F5,
		KEYBOARD_BUTTON_F6,
		KEYBOARD_BUTTON_F7,
		KEYBOARD_BUTTON_F8,
		KEYBOARD_BUTTON_F9,
		KEYBOARD_BUTTON_F10,
		KEYBOARD_BUTTON_F11,
		KEYBOARD_BUTTON_F12,
		KEYBOARD_BUTTON_ENTER,
		KEYBOARD_BUTTON_ESCAPE,
		KEYBOARD_BUTTON_HOME,
		KEYBOARD_BUTTON_RCONTROL,
		KEYBOARD_BUTTON_LCONTROL,
		KEYBOARD_BUTTON_DELETE,
		KEYBOARD_BUTTON_BACKSPACE,
		KEYBOARD_BUTTON_PAGEDOWN,
		KEYBOARD_BUTTON_PAGEUP,
		KEYBOARD_BUTTON_NUMPAD0,
		KEYBOARD_BUTTON_NUMPAD1,
		KEYBOARD_BUTTON_NUMPAD2,
		KEYBOARD_BUTTON_NUMPAD3,
		KEYBOARD_BUTTON_NUMPAD4,
		KEYBOARD_BUTTON_NUMPAD5,
		KEYBOARD_BUTTON_NUMPAD6,
		KEYBOARD_BUTTON_NUMPAD7,
		KEYBOARD_BUTTON_NUMPAD8,
		KEYBOARD_BUTTON_NUMPAD9,
		KEYBOARD_BUTTON_MULTIPLY,
		KEYBOARD_BUTTON_ADD,
		KEYBOARD_BUTTON_SEPARATOR,
		KEYBOARD_BUTTON_SUBTRACT,
		KEYBOARD_BUTTON_DECIMAL,
		KEYBOARD_BUTTON_DIVIDE,
		KEYBOARD_BUTTON_TAB,
		KEYBOARD_BUTTON_TILDE,
		KEYBOARD_BUTTON_INSERT,
		KEYBOARD_BUTTON_ALT,
		KEYBOARD_BUTTON_ALTGR,
		KEYBOARD_BUTTON_LCOMMAND,
		KEYBOARD_BUTTON_RCOMMAND,

		// must be the last entry
		BUTTON_ENUM_SIZE
	};
	enum GAMEPAD_ANALOG
	{
		GAMEPAD_ANALOG_THUMBSTICK_L,
		GAMEPAD_ANALOG_THUMBSTICK_R,
		GAMEPAD_ANALOG_TRIGGER_L,
		GAMEPAD_ANALOG_TRIGGER_R,
	};

	struct KeyboardState
	{
		bool buttons[BUTTON_ENUM_SIZE] = {}; // it contains pressed buttons as "keyboard/typewriter" like, so no continuous presses
	};
	struct MouseState
	{
		XMFLOAT2 position = XMFLOAT2(0, 0);
		XMFLOAT2 delta_position = XMFLOAT2(0, 0);
		float delta_wheel = 0;
		float pressure = 1.0f;
		bool left_button_press = false;
		bool middle_button_press = false;
		bool right_button_press = false;
	};
	struct ControllerState
	{
		uint32_t buttons = 0;
		// Processed values: deadzoned and rescaled. This is what the game reads.
		//	Sign convention, the same for every backend: X is right-positive,
		//	thumbstick_L.y is UP-positive and thumbstick_R.y is DOWN-positive.
		XMFLOAT2 thumbstick_L = XMFLOAT2(0, 0);
		XMFLOAT2 thumbstick_R = XMFLOAT2(0, 0);
		float trigger_L = 0;
		float trigger_R = 0;

		// The same values straight off the device, before the deadzone, in the same
		//	sign convention. Only diagnostics reads these (the DevUI analog scope) -
		//	they are what makes a bad deadzone or a drifting stick visible.
		XMFLOAT2 thumbstick_L_raw = XMFLOAT2(0, 0);
		XMFLOAT2 thumbstick_R_raw = XMFLOAT2(0, 0);
		float trigger_L_raw = 0;
		float trigger_R_raw = 0;

		// SIMTARY: motion sensors (DualSense, DualShock 4, Switch Pro, ... through SDL).
		//	SDL's axes for a pad held in front of you: +X right, +Y up, +Z toward you.
		//	gyro = angular velocity, rad/s, right-handed about those axes; accel = m/s^2,
		//	reading about +9.8 on +Y when the pad lies flat. Raw: no bias removal, no filter.
		bool has_motion = false;
		XMFLOAT3 gyro = XMFLOAT3(0, 0, 0);
		XMFLOAT3 accel = XMFLOAT3(0, 0, 0);
	};
	struct ControllerFeedback
	{
		float vibration_left = 0;	// left vibration motor (0: no vibration, 1: maximum vibration)
		float vibration_right = 0;	// right vibration motor (0: no vibration, 1: maximum vibration)
		wi::Color led_color;			// led color
	};

	// call once at app start
	void Initialize();

	// call once per frame
	void Update(wi::platform::window_type window, const wi::Canvas& canvas);

	// Some things need to be cleared for next frame, like touches and delta states
	//	These things can occasionally be updated outside engine's loop, depending on operating system messages
	void ClearForNextFrame();

	const KeyboardState& GetKeyboardState();
	const MouseState& GetMouseState();
	
	// check if a button is down
	bool Down(BUTTON button, int playerindex = 0);
	// check if a button is pressed once
	bool Press(BUTTON button, int playerindex = 0);
	// SIMTARY: a button held by something that is not a local device - a remote viewer (BHS
	//	streaming) or tooling. Down() answers true for it on player 0 until it is released.
	void InjectButton(BUTTON button, bool down);
	// SIMTARY: a virtual gamepad (on-screen touch controls). Merged into player 0 on every
	//	Update - buttons OR'd, each stick the larger of the real and the virtual one,
	//	triggers the max - so every gamepad binding works from the touch screen. nullptr
	//	turns it off.
	void SetVirtualController(const ControllerState* state);
	// SIMTARY: a remote viewer's gamepad (BHS streaming), merged into player 0 the same way
	//	as the virtual one but in its own slot, so touch controls and a stream never clobber
	//	each other. Give it processed values (deadzoned, engine sign convention). nullptr = off.
	void SetRemoteController(const ControllerState* state);
	// SIMTARY: false = ignore this machine's keyboard, mouse and pads entirely; only injected input
	//	(InjectButton, AddMouseMoveDeltaEvent / AddMouseScrollEvent, the virtual and remote pads)
	//	counts. A streamed session (BHS) runs in a hidden window while someone uses the machine for
	//	other things - Windows reads keys globally (GetAsyncKeyState, Raw Input) and XInput ignores
	//	focus, so without this whatever they typed elsewhere drove the game.
	void SetLocalDevicesEnabled(bool enabled);
	bool LocalDevicesEnabled();
	// check if a button has been just released
	bool Release(BUTTON button, int playerindex = 0);
	// check if a button is held down
	bool Hold(BUTTON button, uint32_t frames = 30, bool continuous = false, int playerIndex = 0);
	// get pointer position (eg. mouse pointer) (.xy) + scroll delta (.z) + pressure (.w)
	XMFLOAT4 GetPointer();
	// set pointer position (eg. mouse pointer)
	void SetPointer(const XMFLOAT4& props);
	// hide pointer
	void HidePointer(bool value);
	// read analog input from controllers, like thumbsticks or triggers
	XMFLOAT4 GetAnalog(GAMEPAD_ANALOG analog, int playerIndex = 0);
	// SIMTARY: the pad's motion sensors (see ControllerState::gyro / accel). False when the
	//	player has no pad or the pad has no gyro (Xbox pads, any pad on XInput).
	bool GetMotion(int playerIndex, XMFLOAT3* gyro, XMFLOAT3* accel);

	// Deadzone / response shaping, shared by EVERY controller backend (XInput,
	//	RawInput, SDL, PS5, Apple). It used to live as three separate hardcoded
	//	constants inside the backends - 0.24 in XInput, 0.26 in RawInput, 0.20 in SDL -
	//	so the same physical pad behaved differently depending on which backend
	//	happened to own its slot, and none of them rescaled: the axis snapped from 0
	//	straight to the deadzone value instead of easing out of it.
	struct AnalogSettings
	{
		float stick_deadzone   = 0.16f; // radial, applied to both axes of a stick together
		float stick_saturation = 0.95f; // magnitude treated as full deflection (worn sticks rarely reach 1)
		float trigger_deadzone = 0.06f;
		float trigger_saturation = 0.98f;

		// Which way is up on the RIGHT stick.
		//
		//	The backends store the left stick up-positive and the right stick
		//	DOWN-positive, and that asymmetry is deliberate: the right stick drives the
		//	camera, mouse delta Y is down-positive, and matching them lets look code add
		//	both into one pitch with one sign. It is also a trap - the same physical push
		//	reads with opposite signs on the two sticks, and anything that treats the
		//	right stick as a direction rather than as a mouse gets it backwards.
		//
		//	Turn this on and the right stick reads up-positive like the left one, at the
		//	GetAnalog boundary, for every backend at once. Look code that was adding
		//	stick.y into pitch alongside mouse delta then needs its sign flipped (in
		//	Milistry that is PlayerMovement's `pitchSign`).
		bool right_stick_up_positive = false;
	};
	AnalogSettings& GetAnalogSettings();

	// Radial deadzone with rescaling.
	//	Radial, not per-axis: a per-axis cut squares off the corner of the stick gate,
	//	so a diagonal push registers a different magnitude than a straight one, and an
	//	axis resting near the threshold flickers on and off independently of its twin.
	//	Rescaling maps [deadzone, saturation] back onto [0, 1], so movement starts from
	//	0 continuously instead of jumping to the deadzone value.
	XMFLOAT2 ApplyStickDeadzone(const XMFLOAT2& value);
	float ApplyTriggerDeadzone(float value);

	// Diagnostics: what the engine currently believes is plugged in. Player index is
	//	the same index Down()/GetAnalog() take.
	int GetControllerCount();
	// Backend that owns this slot ("XInput", "RawInput", "SDL", "PS5", "Apple",
	//	"disconnected"), or nullptr when the index is out of range.
	const char* GetControllerBackend(int playerindex);

	// Which low-level backends are allowed to claim a gamepad.
	//
	//	On Windows every one of them is compiled in, and they overlap: an XInput pad is
	//	seen by XInput and by SDL, and a plain HID pad is seen by RawInput and by SDL.
	//	The XInput/SDL overlap is resolved by matching user indices; RawInput has no such
	//	handle to match on - it is a generic HID parser that knows nothing about which SDL
	//	joystick is the same physical device - so one pad ends up in two player slots,
	//	with RawInput taking the LOWER one because it registers first. Player 0 then reads
	//	the generic HID parse (no mapping database, its own axis signs and deadzones)
	//	instead of SDL's mapped controller.
	//
	//	Auto is the fix and the default: RawInput is used only when neither XInput nor SDL
	//	found anything, so it stays what it is useful as - a fallback for a pad SDL has no
	//	mapping for - instead of shadowing the good backend.
	enum class GamepadBackend
	{
		Auto,          // XInput + SDL, and RawInput only when those two find nothing
		All,           // every backend claims what it sees (the original behaviour)
		SdlOnly,       // ignore XInput and RawInput pads
		RawInputOnly,  // ignore XInput and SDL pads
	};
	// Changing this rebuilds the player slots from scratch on the next Update(), so a pad
	//	that was player 1 behind a RawInput duplicate becomes player 0.
	void SetGamepadBackend(GamepadBackend policy);
	GamepadBackend GetGamepadBackend();
	const char* ToString(GamepadBackend policy);
	// Full state of a slot, processed AND raw. Returns false for an out-of-range index.
	bool GetControllerState(ControllerState* state, int playerindex);
	// send various feedback to the controller
	void SetControllerFeedback(const ControllerFeedback& data, int playerindex = 0);

	// returns BUTTON_NONE if currently nothing is pressed, or the first pressed button otherwise
	BUTTON WhatIsPressed(int playerindex = 0);

	// Returns true if the button belongs to gamepad, false otherwise
	inline constexpr bool IsGamepadButton(BUTTON button) { return button > GAMEPAD_RANGE_START && button < GAMEPAD_RANGE_END; }

	// Check if left mouse button was double clicked in the current frame:
	bool IsDoubleClicked();

	struct Pen
	{
		XMFLOAT2 position = {};
		float pressure = 0;
	};
	// Set pen params, this will override mouse params
	void SetPen(const Pen& pen);

	struct Touch
	{
		enum TOUCHSTATE
		{
			TOUCHSTATE_PRESSED,
			TOUCHSTATE_RELEASED,
			TOUCHSTATE_MOVED,
			TOUCHSTATE_COUNT,
		} state;
		// current position of touch
		XMFLOAT2 pos;
	};
	const wi::vector<Touch>& GetTouches();

	enum CURSOR
	{
		CURSOR_DEFAULT,
		CURSOR_TEXTINPUT,
		CURSOR_RESIZEALL,
		CURSOR_RESIZE_NS,
		CURSOR_RESIZE_EW,
		CURSOR_RESIZE_NESW,
		CURSOR_RESIZE_NWSE,
		CURSOR_HAND,
		CURSOR_NOTALLOWED,
		CURSOR_CROSS,

		CURSOR_COUNT
	};
	void SetCursor(CURSOR cursor);

	// Replaces the specified cursor from a cursor image file
	//	(file type must be a .cur or .ani (.ani only works on Windows))
	void SetCursorFromFile(CURSOR cursor, const char* filename);

	// Resets specified cursor to the original:
	void ResetCursor(CURSOR cursor);

	// Resets all cursors to original:
	void ResetCursors();

	// Notify the engine's input system that the OS changed the cursor from outside
	void NotifyCursorChanged();

	BUTTON StringToButton(const char* str);

	enum CONTROLLER_PREFERENCE
	{
		CONTROLLER_PREFERENCE_GENERIC,
		CONTROLLER_PREFERENCE_PLAYSTATION,
		CONTROLLER_PREFERENCE_XBOX,
	};
	struct ShortReturnString
	{
		char text[32] = {};
		constexpr ShortReturnString() = default;
		constexpr ShortReturnString(const char* str)
		{
			int i = 0;
			while (str[i] && i < arraysize(text))
			{
				text[i] = str[i];
				i++;
			}
		}
		constexpr operator const char*() const { return text; }
	};
	ShortReturnString ButtonToString(BUTTON button, CONTROLLER_PREFERENCE preference = CONTROLLER_PREFERENCE_GENERIC);


	void AddMouseScrollEvent(float value);
	void AddMouseMoveDeltaEvent(XMFLOAT2 value);
};


# BHS key codes

The `code` field of key events (PROTOCOL.md 2.1) is the **USB HID usage id** of the key (page 0x07,
"Keyboard/Keypad"), which is also what SDL calls a scancode. It names the physical key, not the
character it types, exactly like the W3C `KeyboardEvent.code` the browser reports.

| W3C `code` | HID |
|---|---|
| `KeyA` .. `KeyZ` | 4 .. 29 |
| `Digit1` .. `Digit9`, `Digit0` | 30 .. 38, 39 |
| `Enter`, `Escape`, `Backspace`, `Tab`, `Space` | 40, 41, 42, 43, 44 |
| `Minus`, `Equal`, `BracketLeft`, `BracketRight`, `Backslash` | 45, 46, 47, 48, 49 |
| `Semicolon`, `Quote`, `Backquote`, `Comma`, `Period`, `Slash` | 51, 52, 53, 54, 55, 56 |
| `CapsLock` | 57 |
| `F1` .. `F12` | 58 .. 69 |
| `PrintScreen`, `ScrollLock`, `Pause` | 70, 71, 72 |
| `Insert`, `Home`, `PageUp`, `Delete`, `End`, `PageDown` | 73, 74, 75, 76, 77, 78 |
| `ArrowRight`, `ArrowLeft`, `ArrowDown`, `ArrowUp` | 79, 80, 81, 82 |
| `NumLock`, `NumpadDivide`, `NumpadMultiply`, `NumpadSubtract`, `NumpadAdd`, `NumpadEnter` | 83 .. 88 |
| `Numpad1` .. `Numpad9`, `Numpad0`, `NumpadDecimal` | 89 .. 97, 98, 99 |
| `IntlBackslash`, `ContextMenu`, `NumpadEqual` | 100, 101, 103 |
| `F13` .. `F24` | 104 .. 115 |
| `ControlLeft`, `ShiftLeft`, `AltLeft`, `MetaLeft` | 224, 225, 226, 227 |
| `ControlRight`, `ShiftRight`, `AltRight`, `MetaRight` | 228, 229, 230, 231 |

A key event names the physical key only. The character it typed (the viewer's layout, shift, IME)
is sent as a separate text event (kind 9), so a game reads WASD by position on any layout and a text
field still gets the right letters.

The reference viewer (`web/index.html`) holds this table in JavaScript. The engine side
(`Framework/stream/StreamHost.cpp`) needs no table: the HID code IS the SDL scancode, so it pushes a
real SDL key event (ImGui, RmlUi, the project's OnEvent) and holds the matching `wi::input` button
(`sdlinput::ButtonFromScancode`) with a US-layout keycode, so the host machine's own keyboard layout
never moves keys around.

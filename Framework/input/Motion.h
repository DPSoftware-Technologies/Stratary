#pragma once
// Motion controls: a pad's gyro and accelerometer (DualSense, DualShock 4, Switch Pro, ... -
// whatever SDL exposes, wi::input::GetMotion) turned into two action sources:
//
//   Source::GamepadGyro  Vector2, how fast the pad turns: x = yaw right, y = pitch up, in
//                        rad/s x lookSensitivity - gyro aiming / looking, like a mouse
//   Source::GamepadTilt  Vector2, how far the pad is tilted from where it was recentred:
//                        x = roll right, y = pitch forward (top away from you), -1..1 at
//                        +-tiltRange - flying / steering by tilting the pad
//
// What makes raw sensors usable:
//   - gyro BIAS: every gyro reads a small rotation when still and it drifts with
//     temperature. Learned continuously while the pad is still (slow average), so a pad
//     put down on the desk stops creeping the view within a second or two.
//   - TILT is a complementary filter: the gyro (fast, drifts) integrated, pulled toward the
//     accelerometer's gravity direction (noisy, no drift).
//   - MODE: Off / Look / Steer. Tilting a pad you are just holding must not fly the
//     aircraft, so only the source the mode names gives anything; the other reads 0.
//   - RECENTRE: the tilt neutral is wherever the pad is when Recenter() is called (the
//     "GyroRecenter" action - touchpad by default in TestFlightWorld).
//
// Main thread: Update() runs from st::input::BeginFrame, once per frame, every player.

#include <DirectXMath.h>

#include <cstdint>

namespace st::input::motion {

enum class Mode : uint8_t { Off, Look, Steer };

struct Settings {
    Mode  mode = Mode::Look;
    float lookSensitivity = 1.0f;   // multiplies the gyro rate
    float tiltRange = 35.0f;        // degrees of tilt for full deflection
    float tiltDeadzone = 2.0f;      // degrees around neutral that read 0
    bool  invertLookY = false;
    bool  invertTiltX = false;      // per-pad quirks: flip if a model reads mirrored
    bool  invertTiltY = false;
};

Settings& Get ();

void Update (float dt);
bool Available (int player);
DirectX::XMFLOAT2 Rate (int player);   // Source::GamepadGyro
DirectX::XMFLOAT2 Tilt (int player);   // Source::GamepadTilt
void Recenter (int player);
void CycleMode ();                     // Off -> Look -> Steer -> Off
const char* ModeName (Mode mode);

} // namespace st::input::motion

#include "input/Motion.h"

#include "wiInput.h"

#include <algorithm>
#include <cmath>

using namespace DirectX;

namespace st::input::motion {

namespace {

constexpr int kPlayers = 4;
constexpr float kRad = 3.14159265358979f / 180.0f;

struct PlayerState {
    bool  available = false;
    XMFLOAT3 bias = XMFLOAT3(0, 0, 0);   // gyro at rest, rad/s
    bool  biasKnown = false;
    float stillTime = 0.0f;
    XMFLOAT2 rate = XMFLOAT2(0, 0);      // yaw right, pitch up, rad/s (bias removed)
    float roll = 0.0f, pitch = 0.0f;     // filtered absolute tilt, radians
    float roll0 = 0.0f, pitch0 = 0.0f;   // neutral
    bool  tiltInit = false;
    bool  recenterWanted = true;         // first good sample becomes the neutral
};

Settings settings;
PlayerState players[kPlayers];

} // namespace

Settings& Get () { return settings; }

const char* ModeName (Mode mode) {
    switch (mode) {
    case Mode::Off:   return "Off";
    case Mode::Look:  return "Look";
    case Mode::Steer: return "Steer";
    }
    return "?";
}

void CycleMode () {
    settings.mode = settings.mode == Mode::Off ? Mode::Look : settings.mode == Mode::Look ? Mode::Steer : Mode::Off;
}

void Recenter (int player) {
    if (player >= 0 && player < kPlayers) players[player].recenterWanted = true;
}

void Update (float dt) {
    if (dt <= 0.0f) return;
    for (int i = 0; i < kPlayers; ++i) {
        PlayerState& p = players[i];
        XMFLOAT3 g, a;
        p.available = wi::input::GetMotion(i, &g, &a);
        if (!p.available) {
            p.rate = XMFLOAT2(0, 0);
            continue;
        }

        // Bias: learn while the pad is still - small rotation and gravity alone on the
        //	accelerometer. Fast at first (a fresh pad), slow afterwards (drift).
        const float gx = g.x - p.bias.x, gy = g.y - p.bias.y, gz = g.z - p.bias.z;
        const float spin = std::sqrt(gx * gx + gy * gy + gz * gz);
        const float aLen = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
        const bool still = spin < 0.06f && std::fabs(aLen - 9.81f) < 0.6f;
        p.stillTime = still ? p.stillTime + dt : 0.0f;
        if (p.stillTime > 0.3f || !p.biasKnown) {
            const float k = std::min(1.0f, dt * (p.biasKnown ? 0.5f : 4.0f));
            p.bias.x += (g.x - p.bias.x) * k;
            p.bias.y += (g.y - p.bias.y) * k;
            p.bias.z += (g.z - p.bias.z) * k;
            if (p.stillTime > 0.3f) p.biasKnown = true;
        }
        const XMFLOAT3 w(g.x - p.bias.x, g.y - p.bias.y, g.z - p.bias.z);

        // SDL axes (pad in front of you): +X right, +Y up, +Z toward you, right-handed.
        //	Turning the pad to the right is a negative rotation about +Y; tipping its top
        //	toward you (pitch up) a positive one about +X.
        p.rate = XMFLOAT2(-w.y, w.x);

        // Tilt from gravity: the accelerometer reads +Y up at rest. Right side down tips
        //	+X downward (a.x < 0); top away from you tips +Z up (a.z > 0).
        if (aLen > 1.0f) {
            const float accRoll = std::atan2(-a.x, a.y);
            const float accPitch = std::atan2(a.z, a.y);
            if (!p.tiltInit) {
                p.roll = accRoll;
                p.pitch = accPitch;
                p.tiltInit = true;
            } else {
                // Gyro for the motion (roll right = -Z rotation, top away = -X rotation),
                //	gravity pulling out the drift with a ~0.5 s time constant.
                const float k = std::min(1.0f, dt * 2.0f);
                p.roll += -w.z * dt;
                p.pitch += -w.x * dt;
                p.roll += (accRoll - p.roll) * k;
                p.pitch += (accPitch - p.pitch) * k;
            }
            if (p.recenterWanted) {
                p.roll0 = p.roll;
                p.pitch0 = p.pitch;
                p.recenterWanted = false;
            }
        }
    }
}

bool Available (int player) {
    return player >= 0 && player < kPlayers && players[player].available;
}

XMFLOAT2 Rate (int player) {
    if (settings.mode != Mode::Look || !Available(player)) return XMFLOAT2(0, 0);
    const XMFLOAT2 r = players[player].rate;
    return XMFLOAT2(r.x * settings.lookSensitivity,
                    (settings.invertLookY ? -r.y : r.y) * settings.lookSensitivity);
}

XMFLOAT2 Tilt (int player) {
    if (settings.mode != Mode::Steer || !Available(player) || !players[player].tiltInit) return XMFLOAT2(0, 0);
    const PlayerState& p = players[player];
    auto shape = [](float radians) {
        const float deg = radians / kRad;
        const float dz = settings.tiltDeadzone;
        const float m = std::fabs(deg) <= dz ? 0.0f : (std::fabs(deg) - dz) / std::max(1.0f, settings.tiltRange - dz);
        return std::clamp(deg < 0 ? -m : m, -1.0f, 1.0f);
    };
    const float x = shape(p.roll - p.roll0), y = shape(p.pitch - p.pitch0);
    return XMFLOAT2(settings.invertTiltX ? -x : x, settings.invertTiltY ? -y : y);
}

} // namespace st::input::motion

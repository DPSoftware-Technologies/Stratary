#include "TouchControls.h"

#include "wiInput.h"
#include "imgui.h"

#include <algorithm>
#include <cmath>

namespace st::input {

namespace {

using wi::input::BUTTON;

constexpr float kStickRadius  = 0.13f;   // fraction of screen height
constexpr float kButtonRadius = 0.055f;  // fraction of screen height
constexpr float kStickLMaxX   = 0.45f;   // a touch left of this (and on no button) is the left stick

enum Kind { Digital = 0, TriggerL = 1, TriggerR = 2 };

struct ButtonDef { const char* label; float x, y; int kind; BUTTON button; };

// Normalised screen positions (x of width, y of height).
const ButtonDef kButtons[] = {
    { "LB",    0.62f, 0.20f, Digital,  wi::input::GAMEPAD_BUTTON_XBOX_L1 },
    { "RB",    0.71f, 0.20f, Digital,  wi::input::GAMEPAD_BUTTON_XBOX_R1 },
    { "LT",    0.80f, 0.20f, TriggerL, wi::input::BUTTON_NONE },
    { "RT",    0.89f, 0.20f, TriggerR, wi::input::BUTTON_NONE },
    { "X",     0.62f, 0.40f, Digital,  wi::input::GAMEPAD_BUTTON_XBOX_X },
    { "Y",     0.71f, 0.40f, Digital,  wi::input::GAMEPAD_BUTTON_XBOX_Y },
    { "B",     0.80f, 0.40f, Digital,  wi::input::GAMEPAD_BUTTON_XBOX_B },
    { "A",     0.89f, 0.40f, Digital,  wi::input::GAMEPAD_BUTTON_XBOX_A },
    { "Back",  0.44f, 0.09f, Digital,  wi::input::GAMEPAD_BUTTON_XBOX_BACK },
    { "Start", 0.56f, 0.09f, Digital,  wi::input::GAMEPAD_BUTTON_XBOX_START },
};
constexpr int kButtonCount = int(sizeof(kButtons) / sizeof(kButtons[0]));

uint32_t ButtonBit (BUTTON b) {
    return 1u << (uint32_t(b) - uint32_t(wi::input::GAMEPAD_RANGE_START) - 1u);
}

// Stick value from a drag: x right-positive, y DOWN-positive (screen), length <= 1.
void StickValue (float ox, float oy, float x, float y, float w, float h, float& vx, float& vy) {
    const float r = kStickRadius * h;
    vx = (x - ox) * w / r;
    vy = (y - oy) * h / r;
    const float len = std::sqrt(vx * vx + vy * vy);
    if (len > 1.0f) { vx /= len; vy /= len; }
}

} // namespace

TouchControls& TouchControls::Get () {
    static TouchControls instance;
    return instance;
}

TouchControls::TouchControls () {
#ifdef __ANDROID__
    enabled_ = true;
#endif
}

void TouchControls::SetEnabled (bool on) {
    if (enabled_ == on) return;
    enabled_ = on;
    if (!on) {
        ReleaseAll();
        wi::input::SetVirtualController(nullptr);
    }
}

int TouchControls::HitButton (float x, float y) const {
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    const float r = kButtonRadius * size.y * 1.15f;   // a little generous for thumbs
    for (int i = 0; i < kButtonCount; ++i) {
        const float dx = (x - kButtons[i].x) * size.x;
        const float dy = (y - kButtons[i].y) * size.y;
        if (dx * dx + dy * dy <= r * r) return i;
    }
    return -1;
}

void TouchControls::ReleaseAll () {
    for (Finger& f : fingers_) f = Finger{};
}

bool TouchControls::HandleEvent (const SDL_Event& event) {
    if (!enabled_ || !visible_) return false;
    if (event.type != SDL_FINGERDOWN && event.type != SDL_FINGERMOTION && event.type != SDL_FINGERUP)
        return false;

    const SDL_TouchFingerEvent& t = event.tfinger;
    Finger* finger = nullptr;
    for (Finger& f : fingers_)
        if (f.used && f.id == t.fingerId) { finger = &f; break; }

    if (event.type == SDL_FINGERDOWN) {
        if (finger == nullptr)
            for (Finger& f : fingers_)
                if (!f.used) { finger = &f; break; }
        if (finger == nullptr) return false;
        int control = None;
        const int button = HitButton(t.x, t.y);
        if (button >= 0)                          control = ButtonFirst + button;
        else if (t.x < kStickLMaxX)               control = StickL;
        else if (t.y > 0.5f)                      control = StickR;
        if (control == None) return false;
        *finger = Finger{ t.fingerId, control, t.x, t.y, t.x, t.y, true };
        return true;
    }
    if (finger == nullptr) return false;
    if (event.type == SDL_FINGERMOTION) {
        finger->x = t.x;
        finger->y = t.y;
        return true;
    }
    *finger = Finger{};   // SDL_FINGERUP
    return true;
}

void TouchControls::Update (bool visible) {
    if (!enabled_) return;
    if (!visible) {
        if (visible_) {
            ReleaseAll();
            wi::input::SetVirtualController(nullptr);
        }
        visible_ = false;
        return;
    }
    visible_ = true;

    const ImVec2 size = ImGui::GetIO().DisplaySize;
    const float w = size.x, h = size.y;
    if (w <= 0 || h <= 0) return;

    // 1. The virtual gamepad.
    wi::input::ControllerState pad;
    bool pressed[kButtonCount] = {};
    const Finger* stickL = nullptr;
    const Finger* stickR = nullptr;
    for (const Finger& f : fingers_) {
        if (!f.used) continue;
        if (f.control == StickL) {
            stickL = &f;
            float vx, vy;
            StickValue(f.ox, f.oy, f.x, f.y, w, h, vx, vy);
            pad.thumbstick_L = XMFLOAT2(vx, -vy);      // left stick is UP-positive
        } else if (f.control == StickR) {
            stickR = &f;
            float vx, vy;
            StickValue(f.ox, f.oy, f.x, f.y, w, h, vx, vy);
            pad.thumbstick_R = XMFLOAT2(vx, vy);       // right stick is DOWN-positive (wiInput.h)
        } else if (f.control >= ButtonFirst) {
            const int i = f.control - ButtonFirst;
            pressed[i] = true;
            switch (kButtons[i].kind) {
                case TriggerL: pad.trigger_L = 1.0f; break;
                case TriggerR: pad.trigger_R = 1.0f; break;
                default:       pad.buttons |= ButtonBit(kButtons[i].button); break;
            }
        }
    }
    pad.thumbstick_L_raw = pad.thumbstick_L;
    pad.thumbstick_R_raw = pad.thumbstick_R;
    pad.trigger_L_raw = pad.trigger_L;
    pad.trigger_R_raw = pad.trigger_R;
    wi::input::SetVirtualController(&pad);

    // 2. Drawing, over everything.
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImU32 ring   = IM_COL32(255, 255, 255, 70);
    const ImU32 fill   = IM_COL32(255, 255, 255, 25);
    const ImU32 active = IM_COL32(255, 255, 255, 110);
    const ImU32 text   = IM_COL32(255, 255, 255, 170);
    const float stickR_px  = kStickRadius * h;
    const float buttonR_px = kButtonRadius * h;

    auto drawStick = [&](const Finger* f, float hintX, float hintY) {
        const ImVec2 base = f ? ImVec2(f->ox * w, f->oy * h) : ImVec2(hintX * w, hintY * h);
        dl->AddCircleFilled(base, stickR_px, fill, 48);
        dl->AddCircle(base, stickR_px, ring, 48, 2.0f);
        ImVec2 knob = base;
        if (f) {
            float vx, vy;
            StickValue(f->ox, f->oy, f->x, f->y, w, h, vx, vy);
            knob = ImVec2(base.x + vx * stickR_px, base.y + vy * stickR_px);
        }
        dl->AddCircleFilled(knob, stickR_px * 0.42f, f ? active : ring, 32);
    };
    drawStick(stickL, 0.16f, 0.74f);
    drawStick(stickR, 0.80f, 0.76f);

    for (int i = 0; i < kButtonCount; ++i) {
        const ImVec2 c(kButtons[i].x * w, kButtons[i].y * h);
        const float r = (kButtons[i].button == wi::input::GAMEPAD_BUTTON_XBOX_BACK ||
                         kButtons[i].button == wi::input::GAMEPAD_BUTTON_XBOX_START) ? buttonR_px * 0.7f : buttonR_px;
        dl->AddCircleFilled(c, r, pressed[i] ? active : fill, 32);
        dl->AddCircle(c, r, ring, 32, 2.0f);
        const ImVec2 ts = ImGui::CalcTextSize(kButtons[i].label);
        dl->AddText(ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), text, kButtons[i].label);
    }
}

} // namespace st::input

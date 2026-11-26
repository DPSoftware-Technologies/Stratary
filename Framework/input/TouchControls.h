#pragma once

// On-screen touch controls: a virtual gamepad drawn over the game on a touch screen.
//
// Two floating sticks and a block of buttons, fed into the engine as player 0's gamepad
// (wi::input::SetVirtualController). Nothing game-specific lives here: whatever a map binds
// to the gamepad - drive, fly, walk - works from the screen as it does from a pad.
//
//   left 45% of the screen ...... left stick, centred where the thumb lands (move)
//   lower right ................. right stick, centred where the thumb lands (look / cyclic)
//   upper right ................. LB RB LT RT / X Y B A
//   top centre .................. Back, Start
//
// Off while the DevUI is visible (its panels take the touches), and on Android only by
// default (Enabled()).

#include <SDL.h>

namespace st::input {

class TouchControls {
public:
    static TouchControls& Get ();

    bool Enabled () const { return enabled_; }
    void SetEnabled (bool on);

    // SDL_FINGERDOWN / MOTION / UP. Returns true when a control took the touch.
    bool HandleEvent (const SDL_Event& event);

    // Every frame, inside the ImGui frame: draws the controls (foreground draw list) and
    // publishes the virtual gamepad. `visible` false hides them and releases everything.
    void Update (bool visible);

private:
    TouchControls ();

    enum Control { None = -1, StickL = 0, StickR, ButtonFirst };
    struct Button { const char* label; float x, y; int kind; int value; };
    struct Finger { SDL_FingerID id = 0; int control = None; float ox = 0, oy = 0, x = 0, y = 0; bool used = false; };

    int  HitButton (float x, float y) const;
    void ReleaseAll ();

    bool   enabled_ = false;
    bool   visible_ = false;
    Finger fingers_[10];
};

} // namespace st::input

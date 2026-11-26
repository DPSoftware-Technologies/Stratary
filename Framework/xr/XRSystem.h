#pragma once
// XRSystem - the OpenXR (VR) session, on the engine's own graphics device. Design and the
// step plan: Simtary/VR.md.
//
// Opt-in per run: --xr on the command line (which also selects DirectX 12). Without it - or
// in a build without the loader (SIMTARY_HAS_OPENXR, CMake option SIMTARY_ENABLE_OPENXR) -
// every call is a no-op and the runtime is never touched.
//
// Session: instance (XR_KHR_D3D12_enable) -> system (a head-mounted display; polled every
// 2 s while none is connected) -> D3D12 session on the engine's device + graphics queue ->
// LOCAL (seated) reference space -> one sRGB colour swapchain per eye -> session state
// machine (begin on READY, end on STOPPING, rebuild after a loss).
//
// One frame, spread over the engine's frame because each half needs a different moment:
//   Update()      st::App::Update      events; xrWaitFrame (paces the main loop to the
//                                      headset) + xrBeginFrame + xrLocateViews
//   RenderEyes()  st::App::Render      each eye: its own RenderPath3D + camera (the game
//                                      camera's position and heading + the head pose, the
//                                      headset's asymmetric FOV), then the result copied
//                                      into that eye's acquired swapchain image
//   EndFrame()    st::Run, after the   release the images + xrEndFrame with the projection
//                 frame was SUBMITTED  layer - the runtime waits on the queue, so the copy
//                                      must already be on it
// While a session runs the desktop v-sync is turned off by st::App (two blocking waits per
// frame halve the rate).
//
// Hand controllers go through OpenXR ACTIONS only (no device SDKs): whatever the runtime
// binds - Index, Touch, Vive, a PS Move through PSMoveServiceEx's SteamVR driver - shows up
// as XRController per hand. Suggested bindings exist for khr/simple, htc/vive, valve/index
// and oculus/touch; SteamVR's binding UI can remap any device onto them.
//
// Main thread only. Initialize() once the graphics device exists, Shutdown() before the
// device is destroyed. Dev build: bridge command `xr.status`.

#include <DirectXMath.h>

#include <cstdint>
#include <functional>
#include <string>

namespace wi { class RenderPath3D; }
namespace wi::graphics { struct Texture; }
namespace wi::scene { struct CameraComponent; }

namespace st::xr {

// The head in seat space (engine axes): relative to the recentred "sitting straight" pose.
struct XRHead {
    bool valid = false;
    DirectX::XMFLOAT3 position = DirectX::XMFLOAT3(0, 0, 0);
    DirectX::XMFLOAT4 orientation = DirectX::XMFLOAT4(0, 0, 0, 1);
};

// One hand controller, read through OpenXR actions. Hand 0 = left, 1 = right.
struct XRController {
    bool active = false;            // the runtime has a device bound for this hand
    bool poseValid = false;
    DirectX::XMFLOAT3 position = DirectX::XMFLOAT3(0, 0, 0);       // aim pose, seat space (engine axes, m)
    DirectX::XMFLOAT4 orientation = DirectX::XMFLOAT4(0, 0, 0, 1); // aim pose, seat space
    bool gripValid = false;
    DirectX::XMFLOAT3 gripPosition = DirectX::XMFLOAT3(0, 0, 0);   // grip pose (where the palm holds it)
    DirectX::XMFLOAT4 gripOrientation = DirectX::XMFLOAT4(0, 0, 0, 1);
    float trigger = 0.0f, squeeze = 0.0f;
    DirectX::XMFLOAT2 stick = DirectX::XMFLOAT2(0, 0);  // thumbstick / trackpad, up +
    bool stickClick = false, primary = false, secondary = false, menu = false;
    // The aim pose against where it was at the last recentre, degrees: tip down / forward +,
    //	roll to the right +, twist (yaw) to the right +. A hand-held flight stick.
    float tiltForward = 0.0f, tiltRight = 0.0f, twist = 0.0f;
    std::string profile;            // the interaction profile the runtime picked
};

struct XRStatus {
    bool compiled = false;        // built against the OpenXR loader
    bool requested = false;       // --xr was given
    bool instance = false;        // talking to a runtime
    bool system = false;          // a headset is connected
    bool session = false;         // session created on the engine's device
    bool running = false;         // between xrBeginSession and xrEndSession
    bool adapterMatches = true;   // the runtime wants the GPU the engine is running on
    std::string runtime;          // runtime name + version, e.g. "SteamVR/OpenXR 2.11.2"
    std::string systemName;       // the headset, as the runtime names it
    std::string state;            // session state: IDLE, READY, SYNCHRONIZED, VISIBLE, FOCUSED, ...
    std::string error;            // last failure; empty when all is well
    std::string swapchainFormat;  // what the eyes are submitted as
    uint32_t eyeWidth = 0, eyeHeight = 0;         // per-eye image size in use (recommended)
    uint32_t maxEyeWidth = 0, maxEyeHeight = 0;   // the most the runtime accepts
    uint64_t framesSubmitted = 0; // xrEndFrame calls
    uint64_t framesWithImage = 0; // ... of which carried the eyes (a projection layer)
};

class XRSystem {
public:
    static XRSystem& Get ();

    // appName is what the runtime shows (SteamVR's dashboard, the Link app list).
    void Initialize (const std::string& appName);
    void Update ();
    // configure: called on each eye's render path every frame before it renders, so the
    // eyes get the game's graphics settings (st::App mirrors its own path into it).
    // `overlay` (optional) draws onto each eye's finished image with that eye's camera
    //	(HUDs: AppSystem::RenderOverlay), before the image is copied to the runtime.
    using EyeOverlay = std::function<void(const wi::scene::CameraComponent& camera, const wi::graphics::Texture& image)>;
    void RenderEyes (float dt, const std::function<void(wi::RenderPath3D&)>& configure,
                     const EyeOverlay& overlay = {});
    void EndFrame ();
    void Shutdown ();

    // Make where the head is NOW the seat: its position and heading become the anchor's.
    // Done automatically on the first tracked frame of a session; F9 / bridge xr.recenter.
    void Recenter ();

    // The head pose this frame (seat space), for oxrRotator and game code.
    const XRHead& Head () const;
    // Seat space -> world, the way the eyes are placed this frame: the game camera's position
    //	and, per the anchor mode, its heading or whole orientation. Row-vector matrix.
    DirectX::XMMATRIX SeatToWorld (const wi::scene::CameraComponent& gameCamera) const;

    // Hand controllers (OpenXR actions). Valid while a session runs; inactive otherwise.
    const XRController& Controller (int hand) const;
    // The controllers' current poses become "neutral" for the tilt values (Recenter() too).
    void RecenterControllers ();
    // Haptic pulse, amplitude 0..1.
    void Vibrate (int hand, float amplitude, float seconds);

    // The desktop window stopped rendering its own view (st::App, while a session runs):
    // the LEFT eye then does the scene's per-frame GPU work (particle simulation, probe and
    // decal refresh) that the game path otherwise does, and the right eye only draws.
    void SetEyesOwnScene (bool value) { eyesOwnScene_ = value; }

    // How the head is mounted on the game camera (the anchor):
    //   Heading - the camera's heading only; the head supplies pitch and roll, so the horizon
    //             stays level (walking, driving)
    //   Full    - the camera's whole orientation: the head rides with the vehicle, a rolling
    //             aircraft rolls the view (cockpits). The game camera should then carry no
    //             look offset of its own.
    enum class Anchor { Heading, Full };
    void SetAnchor (Anchor anchor) { anchor_ = anchor; }
    Anchor GetAnchor () const { return anchor_; }
    // The main camera has `xrHeadRotation` off (st::CameraManager): the eyes keep the game
    //	camera's whole orientation whatever the head does, and the anchor above is ignored.
    bool HeadLocked () const { return headLocked_; }
    // The main camera has `xrHeadPosition` off: the eyes stay around the game camera's
    //	position (their spacing kept) wherever the head moves.
    bool HeadPositionIgnored () const { return positionIgnored_; }
    // Magnification of the last rendered frame: 1 unless the main camera has `xrUseFov`
    //	and a field of view narrower (> 1) or wider (< 1) than the headset's.
    float Zoom () const;
    // Where the headset looked in the last rendered frame, as one camera between the eyes
    //	with its far plane at `farDistance` (the editor viewport draws its frustum). False
    //	without a running session.
    bool HeadCamera (wi::scene::CameraComponent& out, float farDistance) const;
    // What the desktop shows instead: the left eye's output, or nullptr before one exists.
    const wi::graphics::Texture* MirrorTexture () const;

    // Dev: write both eye images (as sent to the headset) to <prefix>_L.png / _R.png after
    // the next submitted frame. Bridge: xr.capture {path}.
    void CaptureEyes (const std::string& prefix) { capturePrefix_ = prefix; }

    const XRStatus& Status () const { return status_; }
    bool IsRunning () const { return status_.running; }

private:
    struct Impl;                  // OpenXR handles; the headers stay inside XRSystem.cpp
    Impl* impl_ = nullptr;
    XRStatus status_;
    std::string capturePrefix_;
    bool eyesOwnScene_ = false;
    bool headLocked_ = false;
    bool positionIgnored_ = false;
    Anchor anchor_ = Anchor::Heading;
};

} // namespace st::xr

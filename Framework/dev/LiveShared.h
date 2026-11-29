#pragma once
// The shared-memory block of a Live link (dev/LiveLink): what an outside tool (Garuda Redact's
// "Stratary Live" clip) and the game exchange every frame without a socket round trip.
//
// Layout version 1. Garuda Redact keeps a copy of this struct (src/media/StrataryLive.h): change
// both, and bump kLiveVersion, or the two stop agreeing silently.
//
//   [LiveShared header, kLiveHeaderBytes]  [slot 0 pixels] [slot 1 pixels] [slot 2 pixels]
//
// Each slot is width x height RGBA8, top row first, straight alpha (255: the game frame has no
// transparency), display-referred (after the game's tone mapper - what a screenshot shows).
//
// Who writes what:
//   the tool  - the request (camera, time), between reqBegin / reqEnd (a seqlock: reqBegin is
//               bumped first, reqEnd set equal last; the game copies until the two match), the
//               heartbeat and `reading` (the slot it is copying, +1; 0 none)
//   the game  - the slots and their meta, `latest` (+1; 0 none) once a slot is complete
//
// Triple buffering: the game always writes a slot that is neither `latest` nor `reading`. The tool
// takes `latest`, stores it in `reading`, then checks `latest` once more (a slot that stopped being
// latest in between may be about to be written: it retries), copies, and compares the slot's
// serial before / after (a changed serial = torn copy, dropped).

#include <atomic>
#include <cstdint>

namespace st::dev::live {

constexpr uint32_t kLiveMagic = 0x564C5453;   // "STLV"
constexpr uint32_t kLiveVersion = 1;
constexpr uint32_t kLiveSlots = 3;
constexpr uint32_t kLiveHeaderBytes = 4096;

enum class TimeMode : int32_t {
    Free = 0,      // the game runs at its own pace; the newest frame is shown
    Stepped = 1,   // the game is paused and stepped to targetFrame (1 / fps per step)
};

enum class CameraMode : int32_t {
    Game = 0,      // the game's own main camera (its lens, at the link's size)
    Custom = 1,    // eye / forward / up / intrinsics below
};

struct LiveSlot {
    std::atomic<uint64_t> serial;   // 0 while being written; then a new number
    uint32_t reqSeq;                // the request (reqEnd) it was rendered for
    uint32_t settled;               // renders in a row with the same request and scene frame
    int64_t sceneFrame;             // PlayControl::SceneFrames() it shows
    double sceneTime;               // PlayControl::SceneTime()
    uint32_t width;
    uint32_t height;
    int32_t stepping;               // 1: still on its way to the target frame
    int32_t pad;
};

struct LiveShared {
    uint32_t magic;
    uint32_t version;
    uint32_t width;          // slot picture size
    uint32_t height;
    uint32_t slotCount;
    uint32_t slotBytes;      // width * height * 4
    uint32_t headerBytes;    // offset of slot 0's pixels
    uint32_t pid;            // the game's process

    // ---- the tool writes
    std::atomic<uint32_t> reqBegin;
    std::atomic<uint32_t> reqEnd;
    int32_t timeMode;        // TimeMode
    int32_t cameraMode;      // CameraMode
    int64_t targetFrame;     // Stepped: the scene frame wanted (frames since Play)
    double fps;              // Stepped: the step rate
    double eye[3];           // Custom: absolute world position (metres; not render-origin relative)
    float forward[3];        // unit, world
    float up[3];             // unit, world, at right angles to forward
    float fx, fy;            // focal lengths, px of width x height
    float cx, cy;            // principal point, px (y down from the top)
    float skew;              // px
    float zNear, zFar;       // metres
    std::atomic<uint64_t> clientTickMs;   // GetTickCount64 of the tool's last look; stale after 3 s
    std::atomic<uint32_t> reading;        // slot + 1 the tool copies now (0 none)
    uint32_t pad0;

    // ---- the game writes
    std::atomic<uint32_t> latest;         // slot + 1 last completed (0 none)
    uint32_t pad1;
    std::atomic<uint64_t> published;      // pictures published so far
    LiveSlot slots[kLiveSlots];
    // the game's camera of the last render (absolute world), so a tool can line its own up with it
    double gameEye[3];
    float gameForward[3];
    float gameUp[3];
    float gameFovY;          // radians, vertical
    float pad2;
    char status[128];        // a short line: "ok", "stepping 120 / 300", "no camera" ...
};

static_assert(sizeof(LiveShared) <= kLiveHeaderBytes, "LiveShared outgrew its header");

} // namespace st::dev::live

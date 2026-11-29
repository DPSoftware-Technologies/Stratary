#pragma once
// The shared-memory block of a Live link (dev/LiveLink): what an outside tool (Garuda Redact's
// Stratary clips) and the game exchange every frame without a socket round trip.
//
// Layout version 2. Garuda Redact keeps a copy of this file (src/media/StrataryLive.h /
// StrataryLink.cpp): change both, and bump kLiveVersion, or the two stop agreeing silently.
//
//   [LiveShared header, kLiveHeaderBytes]
//   [view 0 slot 0][view 0 slot 1][view 0 slot 2][view 1 slot 0] ... [view N-1 slot 2]
//
// Up to kLiveViews views (cameras) are rendered every frame from ONE scene state: the time is
// global (the scene has one), each view has its own camera and size (<= the block's maxWidth x
// maxHeight). Each slot holds maxWidth * maxHeight * 4 bytes; a picture uses width x height of it
// (RGBA8, top row first, rows tightly packed, alpha 255, display-referred = after the tone mapper).
//
// Who writes what:
//   the tool  - the request (time + every view's camera), between reqBegin / reqEnd (a seqlock:
//               reqBegin bumped first, reqEnd set equal last; the game copies until they match),
//               the heartbeat, each view's `reading` (slot + 1 it copies; 0 none), and
//               transportAck
//   the game  - the slots and their meta, each view's `latest` (+1; 0 none) once a slot is
//               complete, the status lines, the transport messages
//
// Triple buffering per view: the game writes a slot that is neither `latest` nor `reading`. The
// tool takes `latest`, stores it in `reading`, checks `latest` once more (retries if it moved),
// copies, and compares the slot's serial before / after (changed = torn copy, dropped).
//
// Transport (game -> tool): the user drove the Scenario panel (play / pause / seek) while a tool
// links in Scenario time. transportSerial is bumped LAST after the other fields; the tool acts once
// per new serial and writes it back to transportAck.

#include <atomic>
#include <cstdint>

namespace st::dev::live {

constexpr uint32_t kLiveMagic = 0x564C5453;   // "STLV"
constexpr uint32_t kLiveVersion = 2;
constexpr uint32_t kLiveSlots = 3;
constexpr uint32_t kLiveViews = 4;
constexpr uint32_t kLiveHeaderBytes = 8192;

enum class TimeMode : int32_t {
    Free = 0,       // the game runs at its own pace; the newest frame is shown
    Stepped = 1,    // the game is paused and stepped to targetFrame (1 / fps per step; physics)
    Scenario = 2,   // the scenario `scenario` is set to `scenarioTime` (no stepping; the game is paused)
};

enum class CameraMode : int32_t {
    Game = 0,       // the game's own main camera (its lens, at the view's size)
    Custom = 1,     // eye / forward / up / intrinsics below
    Entity = 2,     // the camera entity whose EntityGUID is `camera` (its transform + lens)
    Cuts = 3,       // the active scenario's Camera Cuts camera (the game camera when none)
};

enum class TransportCmd : int32_t {
    None = 0,
    Play = 1,       // play from `time`
    Pause = 2,      // pause at `time`
    Seek = 3,       // jump to `time` (playing state unchanged)
};

struct LiveViewRequest {
    int32_t active;          // 1: render this view
    int32_t cameraMode;      // CameraMode
    uint32_t width;          // <= maxWidth
    uint32_t height;         // <= maxHeight
    char camera[64];         // Entity: the camera's EntityGUID
    double eye[3];           // Custom: absolute world position (metres; not render-origin relative)
    float forward[3];        // unit, world
    float up[3];             // unit, world, at right angles to forward
    float fx, fy;            // focal lengths, px of width x height
    float cx, cy;            // principal point, px (y down from the top)
    float skew;              // px
    float zNear, zFar;       // metres (0 = the camera's own, Entity mode)
};

struct LiveSlot {
    std::atomic<uint64_t> serial;   // 0 while being written; then a new number
    uint32_t reqSeq;                // the request (reqEnd) it was rendered for
    uint32_t settled;               // renders in a row with the same request and scene state
    int64_t sceneFrame;             // PlayControl::SceneFrames() it shows
    double sceneTime;               // PlayControl::SceneTime() (Scenario mode: the scenario time)
    uint32_t width;
    uint32_t height;
    int32_t stepping;               // 1: still on its way to the target (a preview picture)
    int32_t pad;
};

struct LiveViewOut {
    std::atomic<uint32_t> latest;   // the game: slot + 1 last completed (0 none)
    std::atomic<uint32_t> reading;  // the tool: slot + 1 it copies now (0 none)
    std::atomic<uint64_t> published;
    LiveSlot slots[kLiveSlots];
    char status[96];                // "ok", "no camera 'xyz'", ...
};

struct LiveShared {
    uint32_t magic;
    uint32_t version;
    uint32_t maxWidth;       // slot capacity
    uint32_t maxHeight;
    uint32_t viewCount;      // kLiveViews
    uint32_t slotCount;      // kLiveSlots
    uint32_t slotBytes;      // maxWidth * maxHeight * 4
    uint32_t headerBytes;    // offset of view 0 slot 0's pixels
    uint32_t pid;            // the game's process
    uint32_t pad0;

    // ---- the tool writes
    std::atomic<uint32_t> reqBegin;
    std::atomic<uint32_t> reqEnd;
    int32_t timeMode;        // TimeMode
    int32_t pad1;
    int64_t targetFrame;     // Stepped: the scene frame wanted (frames since Play)
    double fps;              // Stepped: the step rate
    double scenarioTime;     // Scenario: seconds
    char scenario[64];       // Scenario: its name ("" = keep the active one)
    char scene[512];         // a .gr3ds the game should have open (UTF-8 path; "" = whatever is open)
    LiveViewRequest views[kLiveViews];
    std::atomic<uint64_t> clientTickMs;   // GetTickCount64 of the tool's last look; stale after 3 s
    std::atomic<uint32_t> transportAck;   // the last transportSerial the tool acted on
    uint32_t pad2;

    // ---- the game writes
    LiveViewOut out[kLiveViews];
    double gameEye[3];       // the game camera of the last render (absolute world)
    float gameForward[3];
    float gameUp[3];
    float gameFovY;          // radians, vertical
    float pad3;
    char status[128];        // the link: "ok", "stepping 120 / 300", "loading scene" ...
    char openScene[512];     // the .gr3ds open now ("" none)
    // transport (Scenario panel -> tool)
    int32_t transportCmd;    // TransportCmd
    int32_t transportPad;
    double transportTime;    // scenario seconds
    char transportScenario[64];
    std::atomic<uint32_t> transportSerial;   // bumped last
};

static_assert(sizeof(LiveShared) <= kLiveHeaderBytes, "LiveShared outgrew its header");

inline uint64_t SlotOffset (const LiveShared& h, uint32_t view, uint32_t slot) {
    return uint64_t(h.headerBytes) + (uint64_t(view) * h.slotCount + slot) * uint64_t(h.slotBytes);
}

} // namespace st::dev::live

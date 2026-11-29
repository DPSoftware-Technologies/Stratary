#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "dev/LiveLink.h"
#include "dev/LiveShared.h"
#include "dev/EditorBridge.h"

#include "stApp.h"
#include "scene/PlayControl.h"
#include "scene/CameraManager.h"
#include "scenario/Gr3dsScene.h"
#include "scenario/ScenarioPlayer.h"
#include "devui/imgraphicsettings.h"
#include "render/GameRenderPath.h"
#include "render/api/Renderer.h"

#include "wiScene.h"
#include "wiRenderPath3D.h"
#include "wiBacklog.h"
#include "wiArguments.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <filesystem>

using st::json::Value;

namespace st::dev {

namespace {

constexpr uint32_t kInFlight = wi::graphics::GraphicsDevice::GetBufferCount() + 1;   // readbacks per view
constexpr uint64_t kClientTimeoutMs = 3000;
constexpr uint64_t kViewIdleMs = 3000;   // an unrequested view keeps its targets this long
constexpr int kMaxSide = 8192;

uint64_t NowMs () {
#ifdef _WIN32
    return GetTickCount64();
#else
    return 0;
#endif
}

// 11- / 10-bit unsigned floats (R11G11B10_FLOAT) -> 8-bit, clamped like wi::helper's PNG save
uint8_t SmallFloatTo8 (uint32_t bits, int mantissaBits) {
    const uint32_t e = bits >> mantissaBits;
    const uint32_t m = bits & ((1u << mantissaBits) - 1u);
    float v;
    if (e == 0) {
        v = std::ldexp(float(m) / float(1u << mantissaBits), -14);
    } else if (e == 31) {
        v = 1.0f;   // inf / nan
    } else {
        v = std::ldexp(1.0f + float(m) / float(1u << mantissaBits), int(e) - 15);
    }
    return uint8_t(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

float HalfToFloat (uint16_t h) {
    const uint32_t e = (h >> 10) & 31u;
    const uint32_t m = h & 1023u;
    float v;
    if (e == 0) v = std::ldexp(float(m) / 1024.0f, -14);
    else if (e == 31) v = 1.0f;
    else v = std::ldexp(1.0f + float(m) / 1024.0f, int(e) - 15);
    return (h & 0x8000u) ? -v : v;
}

std::string FixedString (const char* s, size_t cap) {
    size_t n = 0;
    while (n < cap && s[n] != 0) ++n;
    return std::string(s, n);
}

struct ViewRequest {
    bool active = false;
    live::CameraMode camera = live::CameraMode::Game;
    uint32_t width = 0, height = 0;
    std::string guid;
    double eye[3] = {};
    float forward[3] = { 0, 0, 1 };
    float up[3] = { 0, 1, 0 };
    float fx = 0, fy = 0, cx = 0, cy = 0, skew = 0;
    float zNear = 0.1f, zFar = 5000.0f;
};

struct Request {
    uint32_t seq = 0;
    live::TimeMode time = live::TimeMode::Free;
    int64_t target = 1;
    double fps = 60.0;
    double scenarioTime = 0.0;
    std::string scenario;
    std::string scene;
    ViewRequest views[live::kLiveViews];
};

} // namespace

struct LiveLink::Impl {
    App* app = nullptr;

    // the shared block
#ifdef _WIN32
    HANDLE mapping = nullptr;
#endif
    live::LiveShared* shared = nullptr;
    uint8_t* base = nullptr;
    std::string name;
    uint32_t maxWidth = 0, maxHeight = 0;
    int generation = 0;

    struct Readback {
        wi::graphics::Texture tex;
        bool busy = false;
        uint64_t frame = 0;       // device frame the copy was recorded in
        uint32_t reqSeq = 0;
        int64_t sceneFrame = 0;
        double sceneTime = 0.0;
        uint32_t settled = 0;
        bool stepping = false;
        uint32_t width = 0, height = 0;
    };

    // one camera's view
    struct View {
        std::unique_ptr<wi::RenderPath3D> path;
        wi::scene::CameraComponent cam;
        std::array<Readback, kInFlight> ring;
        uint32_t lastSeq = ~0u;
        int64_t lastFrame = -1;
        double lastTime = -1e300;
        uint32_t settled = 0;
        uint64_t serial = 0;
        uint64_t lastActiveMs = 0;
        std::string status = "idle";
    };
    std::array<View, live::kLiveViews> views;

    Request req;
    bool haveRequest = false;
    bool alive = false;

    // stepping
    bool ownPause = false;       // the link paused the scene (released when it lets go)
    int64_t planned = -1;        // the scene frame the steps asked for end on
    bool resetPending = false;
    uint64_t resetSince = 0;
    bool atTarget = false;

    std::string sceneAsked;      // the last .gr3ds the tool asked for (opened once per change)
    bool creating = false;       // making that .gr3ds (it did not exist yet)
    std::string status = "idle";
    uint32_t transportSerial = 0;

    bool OpenBlock (uint32_t w, uint32_t h, std::string& err);
    void CloseBlock ();
    void ReleaseView (View& v);
    bool ReadRequest (Request& out) const;
    void SetStatus (const std::string& s);
    void SetViewStatus (uint32_t index, const std::string& s);
    void StepTo (const Request& r);
    void HoldPause ();
    void Release ();
    void BuildCamera (View& v, uint32_t index, const ViewRequest& r);
    void Publish (uint32_t index, Readback& rb);
};

bool LiveLink::Impl::OpenBlock (uint32_t w, uint32_t h, std::string& err) {
#ifdef _WIN32
    if (!st::render::Installed() || st::render::Get().GetCaps().backend != st::render::Backend::Detroit) {
        err = "the live view needs the Detroit renderer";
        return false;
    }
    CloseBlock();
    const uint64_t slotBytes = uint64_t(w) * h * 4u;
    const uint64_t bytes = uint64_t(live::kLiveHeaderBytes) + uint64_t(live::kLiveViews) * live::kLiveSlots * slotBytes;
    char buf[96];
    std::snprintf(buf, sizeof(buf), "Local\\StrataryLive_%lu_%d", (unsigned long)GetCurrentProcessId(), ++generation);
    mapping = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, DWORD(bytes >> 32), DWORD(bytes & 0xFFFFFFFFu), buf);
    if (mapping == nullptr) {
        err = "CreateFileMapping failed (" + std::to_string(GetLastError()) + ")";
        return false;
    }
    void* view = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    if (view == nullptr) {
        err = "MapViewOfFile failed (" + std::to_string(GetLastError()) + ")";
        CloseHandle(mapping);
        mapping = nullptr;
        return false;
    }
    std::memset(view, 0, live::kLiveHeaderBytes);
    shared = static_cast<live::LiveShared*>(view);
    base = static_cast<uint8_t*>(view);
    shared->maxWidth = w;
    shared->maxHeight = h;
    shared->viewCount = live::kLiveViews;
    shared->slotCount = live::kLiveSlots;
    shared->slotBytes = uint32_t(slotBytes);
    shared->headerBytes = live::kLiveHeaderBytes;
    shared->pid = uint32_t(GetCurrentProcessId());
    shared->timeMode = int32_t(live::TimeMode::Free);
    shared->targetFrame = 1;
    shared->fps = 60.0;
    shared->clientTickMs.store(NowMs());
    shared->version = live::kLiveVersion;
    std::atomic_thread_fence(std::memory_order_seq_cst);
    shared->magic = live::kLiveMagic;   // last: a reader that sees the magic sees the rest
    name = buf;
    maxWidth = w;
    maxHeight = h;
    haveRequest = false;
    for (View& v : views) {
        v.lastSeq = ~0u;
        v.lastFrame = -1;
        v.lastTime = -1e300;
        v.settled = 0;
    }
    SetStatus("open");
    return true;
#else
    (void)w; (void)h;
    err = "the live link is Windows only for now";
    return false;
#endif
}

void LiveLink::Impl::ReleaseView (View& v) {
    bool gpu = v.path != nullptr;
    for (Readback& r : v.ring) gpu = gpu || r.busy;
    if (gpu) wi::graphics::GetDevice()->WaitForGPU();   // copies / targets may still be in flight
    for (Readback& r : v.ring) r = Readback{};
    v.path.reset();
    v.settled = 0;
    v.lastSeq = ~0u;
    v.status = "idle";
}

void LiveLink::Impl::CloseBlock () {
    Release();
    for (View& v : views) ReleaseView(v);
#ifdef _WIN32
    if (shared != nullptr) {
        UnmapViewOfFile(shared);
    }
    if (mapping != nullptr) {
        CloseHandle(mapping);
    }
    mapping = nullptr;
#endif
    shared = nullptr;
    base = nullptr;
    name.clear();
    maxWidth = maxHeight = 0;
    alive = false;
    status = "closed";
}

bool LiveLink::Impl::ReadRequest (Request& out) const {
    for (int attempt = 0; attempt < 8; ++attempt) {
        const uint32_t b = shared->reqBegin.load(std::memory_order_acquire);
        Request r;
        r.seq = b;
        r.time = live::TimeMode(shared->timeMode);
        r.target = shared->targetFrame;
        r.fps = shared->fps;
        r.scenarioTime = shared->scenarioTime;
        r.scenario = FixedString(shared->scenario, sizeof(shared->scenario));
        r.scene = FixedString(shared->scene, sizeof(shared->scene));
        for (uint32_t i = 0; i < live::kLiveViews; ++i) {
            const live::LiveViewRequest& s = shared->views[i];
            ViewRequest& v = r.views[i];
            v.active = s.active != 0;
            v.camera = live::CameraMode(s.cameraMode);
            v.width = s.width;
            v.height = s.height;
            v.guid = FixedString(s.camera, sizeof(s.camera));
            for (int k = 0; k < 3; ++k) {
                v.eye[k] = s.eye[k];
                v.forward[k] = s.forward[k];
                v.up[k] = s.up[k];
            }
            v.fx = s.fx; v.fy = s.fy; v.cx = s.cx; v.cy = s.cy; v.skew = s.skew;
            v.zNear = s.zNear; v.zFar = s.zFar;
        }
        std::atomic_thread_fence(std::memory_order_acquire);
        if (shared->reqEnd.load(std::memory_order_acquire) == b) {
            out = std::move(r);
            return true;
        }
    }
    return false;   // the tool is writing right now: keep the last one
}

void LiveLink::Impl::SetStatus (const std::string& s) {
    status = s;
    if (shared != nullptr) {
        std::snprintf(shared->status, sizeof(shared->status), "%s", s.c_str());
    }
}

void LiveLink::Impl::SetViewStatus (uint32_t index, const std::string& s) {
    views[index].status = s;
    if (shared != nullptr) {
        std::snprintf(shared->out[index].status, sizeof(shared->out[index].status), "%s", s.c_str());
    }
}

void LiveLink::Impl::HoldPause () {
    // Scenario time: the scene keeps updating (objects added in the editor get built, particles move) but physics
    //	is off, so bodies stay where the scenario's keys (recorded physics included) put them. A full pause froze the
    //	scene update too: an object added then was never drawn until the scene advanced.
    PlayControl& pc = PlayControl::Get();
    if (!pc.IsEditing() && pc.State() != PlayState::PlayingNoPhysics) {
        pc.PlayWithoutPhysics();
        ownPause = true;
    }
}

void LiveLink::Impl::Release () {
    if (ownPause) {
        PlayControl& pc = PlayControl::Get();
        if (!pc.IsEditing() && pc.State() != PlayState::Playing) pc.Play();
        ownPause = false;
    }
    planned = -1;
    resetPending = false;
    atTarget = false;
}

// Stepped time: bring the scene to r.target (frames since Play) by pausing and stepping it.
void LiveLink::Impl::StepTo (const Request& r) {
    PlayControl& pc = PlayControl::Get();
    const int64_t target = std::max<int64_t>(1, r.target);
    pc.stepDelta = float(1.0 / std::clamp(r.fps, 1.0, 1000.0));
    atTarget = false;

    if (pc.IsEditing()) {
        // Step from Edit mode enters Play mode paused and takes the frames from frame 0.
        if (planned != target) {
            pc.Step(int(target));
            planned = target;
            ownPause = true;
        }
        SetStatus("entering play");
        return;
    }
    const int64_t cur = int64_t(pc.SceneFrames());
    if (resetPending) {
        // the restart is not taken yet while the clock still reads past the target
        if (cur > target && NowMs() - resetSince < 10000) {
            SetStatus("restarting");
            return;
        }
        resetPending = false;
    }
    if (!pc.IsPaused()) {
        pc.Pause();   // (also drops steps not taken yet)
        ownPause = true;
        planned = cur;
    }
    if (!pc.Stepping()) {
        planned = cur;   // nothing left in flight: the clock is the truth (someone else may have stepped)
    }
    if (target < cur) {
        // back in time: from the start (the Play-mode snapshot, or the scene reloaded) and step again
        pc.Reset();
        pc.Pause();
        pc.Step(int(target));
        planned = target;
        ownPause = true;
        resetPending = true;
        resetSince = NowMs();
        SetStatus("restarting");
        return;
    }
    if (planned != target) {
        pc.Pause();   // drops the steps asked for before
        if (target > cur) pc.Step(int(target - cur));
        planned = target;
    }
    atTarget = !pc.Stepping() && cur == target;
    char buf[96];
    if (atTarget) std::snprintf(buf, sizeof(buf), "ok frame %lld", (long long)cur);
    else std::snprintf(buf, sizeof(buf), "stepping %lld / %lld", (long long)cur, (long long)target);
    SetStatus(buf);
}

void LiveLink::Impl::BuildCamera (View& v, uint32_t index, const ViewRequest& r) {
    wi::scene::CameraComponent& cam = v.cam;
    const float keepW = cam.width, keepH = cam.height;
    auto gameCamera = [&] () {
        cam = wi::scene::GetCamera();   // a copy: the path writes width / height into it
        cam.width = keepW;
        cam.height = keepH;
        cam.SetCustomProjectionEnabled(false);
    };
    wi::scene::Scene& scene = wi::scene::GetScene();
    if (r.camera == live::CameraMode::Game) {
        gameCamera();
        SetViewStatus(index, "ok game camera");
        return;
    }
    if (r.camera == live::CameraMode::Entity || r.camera == live::CameraMode::Cuts) {
        wi::ecs::Entity e = wi::ecs::INVALID_ENTITY;
        if (r.camera == live::CameraMode::Entity) {
            e = scenario::ScenarioPlayer::Get().Resolve(scene, r.guid);
        } else {
            e = scenario::ScenarioPlayer::Get().CutCamera();
        }
        if (e == wi::ecs::INVALID_ENTITY || !CameraManager::CameraFromEntity(scene, e, cam)) {
            gameCamera();
            SetViewStatus(index, r.camera == live::CameraMode::Entity ? "no camera '" + r.guid + "' (game camera shown)"
                                                                     : "no cut camera (game camera shown)");
            return;
        }
        cam.width = keepW;
        cam.height = keepH;
        if (r.zNear > 0.0f) cam.zNearP = r.zNear;
        if (r.zFar > cam.zNearP) cam.zFarP = r.zFar;
        SetViewStatus(index, "ok");
        return;
    }
    // GR's camera: absolute world eye -> the render-local float world
    const wi::scene::RenderOrigin& origin = wi::scene::GetRenderOrigin();
    cam.Eye = XMFLOAT3(float(r.eye[0] - origin.x), float(r.eye[1] - origin.y), float(r.eye[2] - origin.z));
    cam.SetWorldPosition(r.eye[0], r.eye[1], r.eye[2]);
    XMVECTOR f = XMVector3Normalize(XMVectorSet(r.forward[0], r.forward[1], r.forward[2], 0));
    XMVECTOR u = XMVectorSet(r.up[0], r.up[1], r.up[2], 0);
    u = XMVector3Normalize(XMVectorSubtract(u, XMVectorScale(f, XMVectorGetX(XMVector3Dot(u, f)))));
    XMStoreFloat3(&cam.At, f);
    XMStoreFloat3(&cam.Up, u);
    cam.zNearP = std::max(0.001f, r.zNear);
    cam.zFarP = std::max(cam.zNearP * 2.0f, r.zFar);
    cam.SetOrtho(false);
    const float W = float(r.width), H = float(r.height);
    const float fy = r.fy > 0.0f ? r.fy : H;
    const float fx = r.fx > 0.0f ? r.fx : fy;
    const bool plain = std::fabs(r.cx - W * 0.5f) < 0.01f && std::fabs(r.cy - H * 0.5f) < 0.01f && std::fabs(r.skew) < 1e-3f
                       && std::fabs(fx - fy) < 1e-4f * fy;
    cam.fov = 2.0f * std::atan(H * 0.5f / fy);
    cam.SetCustomProjectionEnabled(!plain);   // a plain lens keeps the engine's own projection (and TAA jitter)
    if (!plain) {
        // pixels (u right, v down) = K * (x, -y, z) / z in view space (LH, y up); reverse Z like the engine's
        const float n = cam.zNearP, fr = cam.zFarP;
        const float A = n / (n - fr);
        const float B = -fr * n / (n - fr);
        XMFLOAT4X4 P = {};
        P._11 = 2.0f * fx / W;
        P._21 = -2.0f * r.skew / W;
        P._22 = 2.0f * fy / H;
        P._31 = 2.0f * r.cx / W - 1.0f;
        P._32 = 1.0f - 2.0f * r.cy / H;
        P._33 = A;
        P._34 = 1.0f;
        P._43 = B;
        cam.Projection = P;
    }
    SetViewStatus(index, "ok");
}

// a finished readback -> a free slot of its view
void LiveLink::Impl::Publish (uint32_t index, Readback& rb) {
    using namespace wi::graphics;
    rb.busy = false;
    if (shared == nullptr || rb.tex.mapped_data == nullptr || rb.tex.mapped_subresource_count == 0) return;
    live::LiveViewOut& out = shared->out[index];
    const uint32_t latest = out.latest.load();
    const uint32_t reading = out.reading.load();
    uint32_t slot = 0;
    while (slot + 1 == latest || slot + 1 == reading) ++slot;
    if (slot >= live::kLiveSlots) return;

    live::LiveSlot& meta = out.slots[slot];
    meta.serial.store(0);
    std::atomic_thread_fence(std::memory_order_seq_cst);

    const uint32_t width = std::min(rb.width, maxWidth), height = std::min(rb.height, maxHeight);
    const TextureDesc& d = rb.tex.GetDesc();
    const SubresourceData& src = rb.tex.mapped_subresources[0];
    const uint8_t* srcBase = static_cast<const uint8_t*>(src.data_ptr);
    uint8_t* dst = base + live::SlotOffset(*shared, index, slot);
    const uint32_t sw = d.width, sh = d.height;

    static std::array<uint8_t, 2048> lut11 = [] { std::array<uint8_t, 2048> t{}; for (uint32_t i = 0; i < 2048; ++i) t[i] = SmallFloatTo8(i, 6); return t; }();
    static std::array<uint8_t, 1024> lut10 = [] { std::array<uint8_t, 1024> t{}; for (uint32_t i = 0; i < 1024; ++i) t[i] = SmallFloatTo8(i, 5); return t; }();

    for (uint32_t y = 0; y < height; ++y) {
        const uint32_t sy = sh == height ? y : std::min(sh - 1, uint32_t((uint64_t(y) * sh + sh / 2) / height));
        const uint8_t* row = srcBase + size_t(sy) * src.row_pitch;
        uint8_t* o = dst + size_t(y) * width * 4u;
        for (uint32_t x = 0; x < width; ++x, o += 4) {
            const uint32_t sx = sw == width ? x : std::min(sw - 1, uint32_t((uint64_t(x) * sw + sw / 2) / width));
            switch (d.format) {
            case Format::R11G11B10_FLOAT: {
                uint32_t p;
                std::memcpy(&p, row + sx * 4u, 4);
                o[0] = lut11[p & 2047u];
                o[1] = lut11[(p >> 11) & 2047u];
                o[2] = lut10[(p >> 22) & 1023u];
                o[3] = 255;
                break;
            }
            case Format::R10G10B10A2_UNORM: {
                uint32_t p;
                std::memcpy(&p, row + sx * 4u, 4);
                o[0] = uint8_t(((p & 1023u) * 255u + 511u) / 1023u);
                o[1] = uint8_t((((p >> 10) & 1023u) * 255u + 511u) / 1023u);
                o[2] = uint8_t((((p >> 20) & 1023u) * 255u + 511u) / 1023u);
                o[3] = 255;
                break;
            }
            case Format::R8G8B8A8_UNORM:
            case Format::R8G8B8A8_UNORM_SRGB:
                std::memcpy(o, row + sx * 4u, 3);
                o[3] = 255;
                break;
            case Format::B8G8R8A8_UNORM:
            case Format::B8G8R8A8_UNORM_SRGB: {
                const uint8_t* p = row + sx * 4u;
                o[0] = p[2];
                o[1] = p[1];
                o[2] = p[0];
                o[3] = 255;
                break;
            }
            case Format::R16G16B16A16_FLOAT: {
                uint16_t p[4];
                std::memcpy(p, row + sx * 8u, 8);
                for (int k = 0; k < 3; ++k) o[k] = uint8_t(std::clamp(HalfToFloat(p[k]), 0.0f, 1.0f) * 255.0f + 0.5f);
                o[3] = 255;
                break;
            }
            default:
                o[0] = 255; o[1] = 0; o[2] = 255; o[3] = 255;   // a format this does not read: magenta
                break;
            }
        }
    }

    meta.reqSeq = rb.reqSeq;
    meta.settled = rb.settled;
    meta.sceneFrame = rb.sceneFrame;
    meta.sceneTime = rb.sceneTime;
    meta.width = width;
    meta.height = height;
    meta.stepping = rb.stepping ? 1 : 0;
    std::atomic_thread_fence(std::memory_order_seq_cst);
    meta.serial.store(++views[index].serial);
    out.latest.store(slot + 1);
    out.published.fetch_add(1);
}

// ------------------------------------------------------------------------------------------

LiveLink& LiveLink::Get () {
    static LiveLink instance;
    return instance;
}

LiveLink::LiveLink () : impl_(std::make_unique<Impl>()) {}
LiveLink::~LiveLink () = default;

bool LiveLink::Open () const { return impl_->shared != nullptr; }

bool LiveLink::ScenarioClient () const {
    const Impl& im = *impl_;
    return im.shared != nullptr && im.alive && im.haveRequest && im.req.time == live::TimeMode::Scenario;
}

void LiveLink::SendTransport (int cmd, const std::string& scenario, double time) {
    Impl& im = *impl_;
    if (im.shared == nullptr || !im.alive) return;
    im.shared->transportCmd = cmd;
    im.shared->transportTime = time;
    std::snprintf(im.shared->transportScenario, sizeof(im.shared->transportScenario), "%s", scenario.c_str());
    std::atomic_thread_fence(std::memory_order_seq_cst);
    im.shared->transportSerial.store(++im.transportSerial);
}

void LiveLink::RegisterCommands (EditorBridge& bridge, App& app) {
    impl_->app = &app;
    Impl* im = impl_.get();
    bridge.Register("live.open", "{width, height} -> {name, bytes, width, height, views, slots, version}: a shared-memory live link (dev/LiveShared.h; width x height = the largest view); again to resize",
        [im](const Value& a, std::string& err) {
        const int64_t w = a["width"].AsInt(0), h = a["height"].AsInt(0);
        if (w < 16 || h < 16 || w > kMaxSide || h > kMaxSide) { err = "width and height must be 16 .. 8192"; return Value(); }
        if (!im->OpenBlock(uint32_t(w), uint32_t(h), err)) return Value();
        Value o = Value::Object();
        o.Set("name", im->name);
        o.Set("bytes", uint64_t(live::kLiveHeaderBytes) + uint64_t(live::kLiveViews) * live::kLiveSlots * uint64_t(w) * uint64_t(h) * 4u);
        o.Set("width", int64_t(w));
        o.Set("height", int64_t(h));
        o.Set("views", int64_t(live::kLiveViews));
        o.Set("slots", int64_t(live::kLiveSlots));
        o.Set("version", int64_t(live::kLiveVersion));
        return o;
    });
    bridge.Register("live.close", "{} -> closes the live link (a pause it made is released)", [im](const Value&, std::string&) {
        im->CloseBlock();
        return Value(true);
    });
    bridge.Register("live.status", "{} -> {open, name, width, height, status, client, views[{active, status, published}], scene_frame, game_camera}",
        [im](const Value&, std::string&) {
        Value o = Value::Object();
        o.Set("open", im->shared != nullptr);
        o.Set("name", im->name);
        o.Set("width", int64_t(im->maxWidth));
        o.Set("height", int64_t(im->maxHeight));
        o.Set("status", im->status);
        o.Set("client", im->alive);
        uint64_t published = 0;
        Value views = Value::Array();
        for (uint32_t i = 0; i < live::kLiveViews; ++i) {
            Value v = Value::Object();
            v.Set("active", im->haveRequest && im->req.views[i].active);
            v.Set("status", im->views[i].status);
            const uint64_t p = im->shared != nullptr ? im->shared->out[i].published.load() : uint64_t(0);
            v.Set("published", p);
            published += p;
            views.push_back(std::move(v));
        }
        o.Set("published", published);
        o.Set("views", std::move(views));
        o.Set("scene_frame", uint64_t(PlayControl::Get().SceneFrames()));
        o.Set("gr3ds", scenario::CurrentGr3dsPath());
        const wi::scene::CameraComponent& c = wi::scene::GetCamera();
        const wi::scene::RenderOrigin& origin = wi::scene::GetRenderOrigin();
        Value cam = Value::Object();
        Value eye = Value::Array();
        eye.push_back(origin.x + c.Eye.x); eye.push_back(origin.y + c.Eye.y); eye.push_back(origin.z + c.Eye.z);
        Value fwd = Value::Array();
        fwd.push_back(c.At.x); fwd.push_back(c.At.y); fwd.push_back(c.At.z);
        Value up = Value::Array();
        up.push_back(c.Up.x); up.push_back(c.Up.y); up.push_back(c.Up.z);
        cam.Set("eye", std::move(eye));
        cam.Set("forward", std::move(fwd));
        cam.Set("up", std::move(up));
        cam.Set("fov_y_deg", double(XMConvertToDegrees(c.fov)));
        o.Set("game_camera", std::move(cam));
        return o;
    });
    bridge.Register("app.quit", "{} -> the app quits at the top of the next frame", [&app](const Value&, std::string&) {
        app.Quit();
        return Value(true);
    });
    bridge.Register("app.show", "{visible=true, editor=true} -> shows (and raises) or hides the window (--background starts hidden); editor: in Editor mode (F2)",
        [&app](const Value& a, std::string&) {
        const bool visible = a["visible"].AsBool(true);
        app.ShowWindow(visible);
        if (visible && a["editor"].AsBool(true)) {
            app.SetDevUIVisible(true);
            app.Editor().SetEnabled(true);
        }
        Value o = Value::Object();
        o.Set("visible", app.WindowVisible());
        o.Set("editor", app.Editor().IsEnabled());
        return o;
    });
}

void LiveLink::Update () {
    Impl& im = *impl_;
#ifdef _WIN32
    // --parent-pid=<pid> (Garuda Redact starting GarudaEnv in the background): the env goes when its starter is gone,
    //	even if that one crashed or was killed and never said app.quit
    {
        static const DWORD parent = [] {
            std::string v;
            return wi::arguments::GetArgumentValue("--parent-pid=", v) && !v.empty() ? DWORD(std::strtoul(v.c_str(), nullptr, 10)) : DWORD(0);
        }();
        static uint64_t nextCheck = 0;
        if (parent != 0 && im.app != nullptr && NowMs() >= nextCheck) {
            nextCheck = NowMs() + 1000;
            HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, parent);
            const bool gone = h == nullptr || WaitForSingleObject(h, 0) != WAIT_TIMEOUT;
            if (h != nullptr) CloseHandle(h);
            if (gone) {
                wi::backlog::post("LiveLink: the app that started this env (pid " + std::to_string(parent) + ") is gone - quitting");
                im.app->Quit();
            }
        }
    }
#endif
    if (im.shared == nullptr) return;
    Request r;
    if (im.ReadRequest(r)) {
        im.req = std::move(r);
        im.haveRequest = true;
    }
    const uint64_t tick = im.shared->clientTickMs.load();
    const uint64_t now = NowMs();
    im.alive = now >= tick ? now - tick < kClientTimeoutMs : true;
    {
        const std::string& open = scenario::CurrentGr3dsPath();
        std::snprintf(im.shared->openScene, sizeof(im.shared->openScene), "%s", open.c_str());
    }
    if (!im.alive) {
        im.Release();
        im.SetStatus("no client");
        return;
    }
    if (!im.haveRequest) return;

    // the scene the tool wants (a .gr3ds): opened once per change of the request; a path with no file yet = a new
    //	scene made and saved there (Garuda's "Stratary > Scene")
    if (im.creating) {
        std::string st;
        im.creating = im.app != nullptr && scenario::CreateGr3dsStep(im.app->sceneManager, im.sceneAsked, &st);
        im.SetStatus(st);
        if (im.creating) return;
    } else if (!im.req.scene.empty() && im.req.scene != im.sceneAsked) {
        im.sceneAsked = im.req.scene;
        if (im.req.scene != scenario::CurrentGr3dsPath() && im.app != nullptr) {
            std::error_code ec;
            im.app->EnterEditForNewScene();   // (the new scene is built in Edit mode, so Stop / Save State keep it)
            if (!std::filesystem::exists(std::filesystem::u8path(im.req.scene), ec)) {
                std::string st;
                im.creating = scenario::CreateGr3dsStep(im.app->sceneManager, im.req.scene, &st);
                im.SetStatus(st);
                if (im.creating) return;
            } else {
                std::string err;
                if (!scenario::OpenGr3dsScene(im.app->sceneManager, im.req.scene, &err)) {
                    im.SetStatus("cannot open scene: " + err);
                }
            }
        }
    }
    if (im.app != nullptr && im.app->sceneManager.HasPendingLoad()) {
        im.atTarget = false;
        im.SetStatus("loading scene");
        return;
    }

    if (scenario::ScenarioPlayer::Get().Recording()) {
        // Simulate & Record owns Play mode and the time until it is done
        char buf[96];
        std::snprintf(buf, sizeof(buf), "recording physics %.0f %%", scenario::ScenarioPlayer::Get().RecordingProgress() * 100.0f);
        im.SetStatus(buf);
        im.ownPause = false;
        im.planned = -1;
        im.atTarget = true;
        return;
    }
    switch (im.req.time) {
        case live::TimeMode::Stepped:
            im.StepTo(im.req);
            break;
        case live::TimeMode::Scenario: {
            // the scenario's time is set directly (ScenarioPlayer evaluates it before the scene update,
            //	this frame); the game is paused so physics / scripts do not drift between pictures
            // The env is in Edit mode (--background starts it there), where nothing simulates; if the user pressed Play
            //	in the env, that is a real Play (physics, scripts) - the link does not override it. Only a pause the link
            //	made for stepped time is let go.
            im.Release();
            scenario::ScenarioPlayer& p = scenario::ScenarioPlayer::Get();
            wi::scene::Scene& scene = wi::scene::GetScene();
            if (!im.req.scenario.empty() && im.req.scenario != p.ActiveName()) {
                if (p.Set().Find(im.req.scenario)) p.SetActive(scene, im.req.scenario);
            }
            if (p.Active() == nullptr) {
                im.SetStatus(im.req.scenario.empty() ? "no active scenario" : "no scenario '" + im.req.scenario + "'");
            } else {
                p.Play(false);
                p.SetTime(std::max(0.0, im.req.scenarioTime));
                char buf[128];
                std::snprintf(buf, sizeof(buf), "ok scenario %s %.3f s", p.ActiveName().c_str(), p.Time());
                im.SetStatus(buf);
            }
            im.atTarget = true;
            break;
        }
        default:
            im.Release();
            im.atTarget = true;
            im.SetStatus("ok free");
            break;
    }
}

void LiveLink::Render (float dt) {
    using namespace wi::graphics;
    Impl& im = *impl_;
    if (im.shared == nullptr) return;
    GraphicsDevice* device = GetDevice();
    const uint64_t now = NowMs();

    // finished copies first (oldest first per view), into the shared block
    for (uint32_t vi = 0; vi < live::kLiveViews; ++vi) {
        Impl::View& v = im.views[vi];
        for (;;) {
            Impl::Readback* oldest = nullptr;
            for (Impl::Readback& rb : v.ring) {
                if (rb.busy && device->GetFrameCount() >= rb.frame + GraphicsDevice::GetBufferCount() && (oldest == nullptr || rb.frame < oldest->frame)) {
                    oldest = &rb;
                }
            }
            if (oldest == nullptr) break;
            im.Publish(vi, *oldest);
        }
    }

    // the game camera, for a tool lining its own up with it
    {
        const wi::scene::CameraComponent& c = wi::scene::GetCamera();
        const wi::scene::RenderOrigin& origin = wi::scene::GetRenderOrigin();
        im.shared->gameEye[0] = origin.x + c.Eye.x;
        im.shared->gameEye[1] = origin.y + c.Eye.y;
        im.shared->gameEye[2] = origin.z + c.Eye.z;
        im.shared->gameForward[0] = c.At.x; im.shared->gameForward[1] = c.At.y; im.shared->gameForward[2] = c.At.z;
        im.shared->gameUp[0] = c.Up.x; im.shared->gameUp[1] = c.Up.y; im.shared->gameUp[2] = c.Up.z;
        im.shared->gameFovY = c.fov;
    }

    if (!im.alive || !im.haveRequest) return;
    // Stepped: pictures on the way to the target are published too (flagged stepping, settled 0) - a
    //	tool playing shows the newest one; an export waits for the target and settled pictures.
    if (im.app != nullptr && im.app->sceneManager.HasPendingLoad()) return;

    const PlayControl& pc = PlayControl::Get();
    const int64_t sceneFrame = int64_t(pc.SceneFrames());
    const bool scenarioMode = im.req.time == live::TimeMode::Scenario;
    const double sceneTime = scenarioMode ? scenario::ScenarioPlayer::Get().Time() : pc.SceneTime();
    const bool stepping = (im.req.time == live::TimeMode::Stepped && !im.atTarget) || pc.Stepping();
    // Objects whose pipeline is still compiling are simply not drawn (RenderMeshes skips them): such a
    //	picture is never "settled", whatever the frame says.
    const bool unready = st::render::Get().PipelinesCompiling() > 0;

    for (uint32_t vi = 0; vi < live::kLiveViews; ++vi) {
        Impl::View& v = im.views[vi];
        const ViewRequest& vr = im.req.views[vi];
        if (!vr.active) {
            if (v.path && now - v.lastActiveMs > kViewIdleMs) im.ReleaseView(v);
            continue;
        }
        v.lastActiveMs = now;
        const uint32_t w = std::clamp<uint32_t>(vr.width ? vr.width : im.maxWidth, 16u, im.maxWidth);
        const uint32_t h = std::clamp<uint32_t>(vr.height ? vr.height : im.maxHeight, 16u, im.maxHeight);

        Impl::Readback* free = nullptr;
        for (Impl::Readback& rb : v.ring) {
            if (!rb.busy) { free = &rb; break; }
        }
        if (free == nullptr) continue;   // the tool's copies are behind: skip a frame rather than wait

        if (!v.path) {
            v.path = std::make_unique<wi::RenderPath3D>();
            v.path->camera = &v.cam;
            v.path->setSceneUpdateEnabled(false);       // the scene is updated once a frame by the game
            v.path->setOcclusionCullingEnabled(false);  // history means nothing for a view that comes and goes
            v.path->setMSAASampleCount(1);
            v.path->init(w, h, 96.0f);
            v.path->Start();
        }
        // the view: the game's renderer (graphics settings, layer mask, custom passes), SRGB output
        wi::RenderPath3D& path = *v.path;
        if (im.app != nullptr) {
            im.app->Graphics().MirrorTo(path, true);
            path.setlayerMask(im.app->GamePath().getLayerMask());
            path.custom_post_processes = im.app->GamePath().custom_post_processes;
        }
        im.BuildCamera(v, vi, vr);
        path.init(w, h, 96.0f);
        path.PreUpdate();
        path.Update(dt);   // resizes the targets and writes camera width / height
        path.PostUpdate();
        v.cam.UpdateCamera();
        path.PreRender();
        path.Render();
        path.PostRender();

        const Texture* rt = path.GetLastPostprocessRT();
        if (rt == nullptr || !rt->IsValid()) continue;
        const TextureDesc& rd = rt->GetDesc();
        if (!free->tex.IsValid() || free->tex.desc.width != rd.width || free->tex.desc.height != rd.height || free->tex.desc.format != rd.format) {
            TextureDesc sd = rd;
            sd.usage = Usage::READBACK;
            sd.layout = ResourceState::COPY_DST;
            sd.bind_flags = BindFlag::NONE;
            sd.misc_flags = ResourceMiscFlag::NONE;
            sd.mip_levels = 1;
            sd.array_size = 1;
            free->tex = {};
            if (!device->CreateTexture(&sd, nullptr, &free->tex)) continue;
        }
        CommandList cmd = device->BeginCommandList();
        {
            GPUBarrier b[] = { GPUBarrier::Image(rt, rt->desc.layout, ResourceState::COPY_SRC) };
            device->Barrier(b, 1, cmd);
        }
        device->CopyResource(&free->tex, rt, cmd);
        {
            GPUBarrier b[] = { GPUBarrier::Image(rt, ResourceState::COPY_SRC, rt->desc.layout) };
            device->Barrier(b, 1, cmd);
        }

        if (unready || stepping) v.settled = 0;
        // (Scenario time: the scene ticks without physics, so its frame counter moves; the scenario time is what counts)
        else if (im.req.seq == v.lastSeq && sceneTime == v.lastTime && (scenarioMode || sceneFrame == v.lastFrame)) ++v.settled;
        else v.settled = 1;
        v.lastSeq = im.req.seq;
        v.lastFrame = sceneFrame;
        v.lastTime = sceneTime;

        free->busy = true;
        free->frame = device->GetFrameCount();
        free->reqSeq = im.req.seq;
        free->sceneFrame = sceneFrame;
        free->sceneTime = sceneTime;
        free->settled = v.settled;
        free->stepping = stepping;
        free->width = w;
        free->height = h;
    }
}

void LiveLink::Shutdown () {
    impl_->CloseBlock();
}

} // namespace st::dev

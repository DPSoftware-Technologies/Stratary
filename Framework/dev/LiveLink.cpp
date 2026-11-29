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
#include "devui/imgraphicsettings.h"
#include "render/GameRenderPath.h"
#include "render/api/Renderer.h"

#include "wiScene.h"
#include "wiRenderPath3D.h"
#include "wiBacklog.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>

using st::json::Value;

namespace st::dev {

namespace {

constexpr uint32_t kInFlight = wi::graphics::GraphicsDevice::GetBufferCount() + 1;   // readbacks in the ring
constexpr uint64_t kClientTimeoutMs = 3000;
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

struct Request {
    uint32_t seq = 0;
    live::TimeMode time = live::TimeMode::Free;
    live::CameraMode camera = live::CameraMode::Game;
    int64_t target = 1;
    double fps = 60.0;
    double eye[3] = {};
    float forward[3] = { 0, 0, 1 };
    float up[3] = { 0, 1, 0 };
    float fx = 0, fy = 0, cx = 0, cy = 0, skew = 0;
    float zNear = 0.1f, zFar = 5000.0f;
};

} // namespace

struct LiveLink::Impl {
    App* app = nullptr;

    // the shared block
#ifdef _WIN32
    HANDLE mapping = nullptr;
#endif
    live::LiveShared* shared = nullptr;
    uint8_t* pixels = nullptr;   // slot 0
    std::string name;
    uint32_t width = 0, height = 0;
    int generation = 0;

    // the view
    std::unique_ptr<wi::RenderPath3D> path;
    wi::scene::CameraComponent cam;

    struct Readback {
        wi::graphics::Texture tex;
        bool busy = false;
        uint64_t frame = 0;       // device frame the copy was recorded in
        uint32_t reqSeq = 0;
        int64_t sceneFrame = 0;
        double sceneTime = 0.0;
        uint32_t settled = 0;
        bool stepping = false;
    };
    std::array<Readback, kInFlight> ring;

    Request req;
    bool haveRequest = false;
    bool alive = false;

    // stepping
    bool ownPause = false;       // the link paused the scene (released when it lets go)
    int64_t planned = -1;        // the scene frame the steps asked for end on
    bool resetPending = false;
    uint64_t resetSince = 0;
    bool atTarget = false;

    // settling: renders in a row with the same request and scene frame
    uint32_t lastSeq = ~0u;
    int64_t lastFrame = -1;
    uint32_t settled = 0;
    uint64_t serial = 0;
    std::string status = "idle";

    bool OpenBlock (uint32_t w, uint32_t h, std::string& err);
    void CloseBlock ();
    bool ReadRequest (Request& out) const;
    void SetStatus (const std::string& s);
    void StepTo (const Request& r);
    void Release ();
    void BuildCamera (const Request& r);
    void Publish (Readback& rb);
};

bool LiveLink::Impl::OpenBlock (uint32_t w, uint32_t h, std::string& err) {
#ifdef _WIN32
    if (!st::render::Installed() || st::render::Get().GetCaps().backend != st::render::Backend::Detroit) {
        err = "the live view needs the Detroit renderer";
        return false;
    }
    CloseBlock();
    const uint64_t bytes = uint64_t(live::kLiveHeaderBytes) + uint64_t(live::kLiveSlots) * w * h * 4u;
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
    pixels = static_cast<uint8_t*>(view) + live::kLiveHeaderBytes;
    shared->width = w;
    shared->height = h;
    shared->slotCount = live::kLiveSlots;
    shared->slotBytes = w * h * 4u;
    shared->headerBytes = live::kLiveHeaderBytes;
    shared->pid = uint32_t(GetCurrentProcessId());
    shared->timeMode = int32_t(live::TimeMode::Free);
    shared->cameraMode = int32_t(live::CameraMode::Game);
    shared->targetFrame = 1;
    shared->fps = 60.0;
    shared->zNear = 0.1f;
    shared->zFar = 5000.0f;
    shared->clientTickMs.store(NowMs());
    shared->version = live::kLiveVersion;
    std::atomic_thread_fence(std::memory_order_seq_cst);
    shared->magic = live::kLiveMagic;   // last: a reader that sees the magic sees the rest
    name = buf;
    width = w;
    height = h;
    haveRequest = false;
    lastSeq = ~0u;
    lastFrame = -1;
    settled = 0;
    SetStatus("open");

    // the view, at the link's size
    if (!path) {
        path = std::make_unique<wi::RenderPath3D>();
        path->camera = &cam;
        path->setSceneUpdateEnabled(false);       // the scene is stepped once a frame by the game
        path->setOcclusionCullingEnabled(false);  // history means nothing for a view that comes and goes
        path->setMSAASampleCount(1);
        path->init(w, h, 96.0f);
        path->Start();
    }
    return true;
#else
    (void)w; (void)h;
    err = "the live link is Windows only for now";
    return false;
#endif
}

void LiveLink::Impl::CloseBlock () {
    Release();
    if (path || std::any_of(ring.begin(), ring.end(), [](const Readback& r) { return r.busy; })) {
        wi::graphics::GetDevice()->WaitForGPU();   // copies / targets may still be in flight
    }
    for (Readback& r : ring) {
        r = Readback{};
    }
    path.reset();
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
    pixels = nullptr;
    name.clear();
    width = height = 0;
    alive = false;
    status = "closed";
}

bool LiveLink::Impl::ReadRequest (Request& out) const {
    for (int attempt = 0; attempt < 8; ++attempt) {
        const uint32_t b = shared->reqBegin.load(std::memory_order_acquire);
        Request r;
        r.seq = b;
        r.time = live::TimeMode(shared->timeMode);
        r.camera = live::CameraMode(shared->cameraMode);
        r.target = shared->targetFrame;
        r.fps = shared->fps;
        for (int k = 0; k < 3; ++k) {
            r.eye[k] = shared->eye[k];
            r.forward[k] = shared->forward[k];
            r.up[k] = shared->up[k];
        }
        r.fx = shared->fx;
        r.fy = shared->fy;
        r.cx = shared->cx;
        r.cy = shared->cy;
        r.skew = shared->skew;
        r.zNear = shared->zNear;
        r.zFar = shared->zFar;
        std::atomic_thread_fence(std::memory_order_acquire);
        if (shared->reqEnd.load(std::memory_order_acquire) == b) {
            out = r;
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

void LiveLink::Impl::Release () {
    if (ownPause) {
        PlayControl& pc = PlayControl::Get();
        if (pc.IsPaused() && !pc.IsEditing()) pc.Play();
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

void LiveLink::Impl::BuildCamera (const Request& r) {
    const wi::scene::RenderOrigin& origin = wi::scene::GetRenderOrigin();
    if (r.camera == live::CameraMode::Game) {
        const float w = cam.width, h = cam.height;
        cam = wi::scene::GetCamera();   // a copy: the path writes width / height into it
        cam.width = w;
        cam.height = h;
        cam.SetCustomProjectionEnabled(false);
        return;
    }
    // GR's camera: absolute world eye -> the render-local float world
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
    const float W = float(width), H = float(height);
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
}

// a finished readback -> a free slot of the shared block
void LiveLink::Impl::Publish (Readback& rb) {
    using namespace wi::graphics;
    rb.busy = false;
    if (shared == nullptr || rb.tex.mapped_data == nullptr || rb.tex.mapped_subresource_count == 0) return;
    const uint32_t latest = shared->latest.load();
    const uint32_t reading = shared->reading.load();
    uint32_t slot = 0;
    while (slot + 1 == latest || slot + 1 == reading) ++slot;
    if (slot >= live::kLiveSlots) return;

    live::LiveSlot& meta = shared->slots[slot];
    meta.serial.store(0);
    std::atomic_thread_fence(std::memory_order_seq_cst);

    const TextureDesc& d = rb.tex.GetDesc();
    const SubresourceData& src = rb.tex.mapped_subresources[0];
    const uint8_t* base = static_cast<const uint8_t*>(src.data_ptr);
    uint8_t* dst = pixels + size_t(slot) * width * height * 4u;
    const uint32_t sw = d.width, sh = d.height;

    static std::array<uint8_t, 2048> lut11 = [] { std::array<uint8_t, 2048> t{}; for (uint32_t i = 0; i < 2048; ++i) t[i] = SmallFloatTo8(i, 6); return t; }();
    static std::array<uint8_t, 1024> lut10 = [] { std::array<uint8_t, 1024> t{}; for (uint32_t i = 0; i < 1024; ++i) t[i] = SmallFloatTo8(i, 5); return t; }();

    for (uint32_t y = 0; y < height; ++y) {
        const uint32_t sy = sh == height ? y : std::min(sh - 1, uint32_t((uint64_t(y) * sh + sh / 2) / height));
        const uint8_t* row = base + size_t(sy) * src.row_pitch;
        uint8_t* out = dst + size_t(y) * width * 4u;
        for (uint32_t x = 0; x < width; ++x, out += 4) {
            const uint32_t sx = sw == width ? x : std::min(sw - 1, uint32_t((uint64_t(x) * sw + sw / 2) / width));
            switch (d.format) {
            case Format::R11G11B10_FLOAT: {
                uint32_t p;
                std::memcpy(&p, row + sx * 4u, 4);
                out[0] = lut11[p & 2047u];
                out[1] = lut11[(p >> 11) & 2047u];
                out[2] = lut10[(p >> 22) & 1023u];
                out[3] = 255;
                break;
            }
            case Format::R10G10B10A2_UNORM: {
                uint32_t p;
                std::memcpy(&p, row + sx * 4u, 4);
                out[0] = uint8_t(((p & 1023u) * 255u + 511u) / 1023u);
                out[1] = uint8_t((((p >> 10) & 1023u) * 255u + 511u) / 1023u);
                out[2] = uint8_t((((p >> 20) & 1023u) * 255u + 511u) / 1023u);
                out[3] = 255;
                break;
            }
            case Format::R8G8B8A8_UNORM:
            case Format::R8G8B8A8_UNORM_SRGB:
                std::memcpy(out, row + sx * 4u, 3);
                out[3] = 255;
                break;
            case Format::B8G8R8A8_UNORM:
            case Format::B8G8R8A8_UNORM_SRGB: {
                const uint8_t* p = row + sx * 4u;
                out[0] = p[2];
                out[1] = p[1];
                out[2] = p[0];
                out[3] = 255;
                break;
            }
            case Format::R16G16B16A16_FLOAT: {
                uint16_t p[4];
                std::memcpy(p, row + sx * 8u, 8);
                for (int k = 0; k < 3; ++k) out[k] = uint8_t(std::clamp(HalfToFloat(p[k]), 0.0f, 1.0f) * 255.0f + 0.5f);
                out[3] = 255;
                break;
            }
            default:
                out[0] = 255; out[1] = 0; out[2] = 255; out[3] = 255;   // a format this does not read: magenta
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
    meta.serial.store(++serial);
    shared->latest.store(slot + 1);
    shared->published.fetch_add(1);
}

// ------------------------------------------------------------------------------------------

LiveLink& LiveLink::Get () {
    static LiveLink instance;
    return instance;
}

LiveLink::LiveLink () : impl_(std::make_unique<Impl>()) {}
LiveLink::~LiveLink () = default;

bool LiveLink::Open () const { return impl_->shared != nullptr; }

void LiveLink::RegisterCommands (EditorBridge& bridge, App& app) {
    impl_->app = &app;
    Impl* im = impl_.get();
    bridge.Register("live.open", "{width, height} -> {name, bytes, width, height, slots, version}: a shared-memory live view (dev/LiveShared.h); again to resize",
        [im](const Value& a, std::string& err) {
        const int64_t w = a["width"].AsInt(0), h = a["height"].AsInt(0);
        if (w < 16 || h < 16 || w > kMaxSide || h > kMaxSide) { err = "width and height must be 16 .. 8192"; return Value(); }
        if (!im->OpenBlock(uint32_t(w), uint32_t(h), err)) return Value();
        Value o = Value::Object();
        o.Set("name", im->name);
        o.Set("bytes", uint64_t(live::kLiveHeaderBytes) + uint64_t(live::kLiveSlots) * uint64_t(w) * uint64_t(h) * 4u);
        o.Set("width", int64_t(w));
        o.Set("height", int64_t(h));
        o.Set("slots", int64_t(live::kLiveSlots));
        o.Set("version", int64_t(live::kLiveVersion));
        return o;
    });
    bridge.Register("live.close", "{} -> closes the live view (a pause it made is released)", [im](const Value&, std::string&) {
        im->CloseBlock();
        return Value(true);
    });
    bridge.Register("live.status", "{} -> {open, name, width, height, status, client, published, scene_frame, game_camera}",
        [im](const Value&, std::string&) {
        Value o = Value::Object();
        o.Set("open", im->shared != nullptr);
        o.Set("name", im->name);
        o.Set("width", int64_t(im->width));
        o.Set("height", int64_t(im->height));
        o.Set("status", im->status);
        o.Set("client", im->alive);
        o.Set("published", im->shared != nullptr ? im->shared->published.load() : uint64_t(0));
        o.Set("scene_frame", uint64_t(PlayControl::Get().SceneFrames()));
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
}

void LiveLink::Update () {
    Impl& im = *impl_;
    if (im.shared == nullptr) return;
    Request r;
    if (im.ReadRequest(r)) {
        im.req = r;
        im.haveRequest = true;
    }
    const uint64_t tick = im.shared->clientTickMs.load();
    const uint64_t now = NowMs();
    im.alive = now >= tick ? now - tick < kClientTimeoutMs : true;
    if (!im.alive) {
        im.Release();
        im.SetStatus("no client");
        return;
    }
    if (im.req.time == live::TimeMode::Stepped) {
        im.StepTo(im.req);
    } else {
        im.Release();
        im.atTarget = true;
        im.SetStatus("ok free");
    }
}

void LiveLink::Render (float dt) {
    using namespace wi::graphics;
    Impl& im = *impl_;
    if (im.shared == nullptr || !im.path) return;
    GraphicsDevice* device = GetDevice();

    // finished copies first (oldest first), into the shared block
    for (;;) {
        Impl::Readback* oldest = nullptr;
        for (Impl::Readback& rb : im.ring) {
            if (rb.busy && device->GetFrameCount() >= rb.frame + GraphicsDevice::GetBufferCount() && (oldest == nullptr || rb.frame < oldest->frame)) {
                oldest = &rb;
            }
        }
        if (oldest == nullptr) break;
        im.Publish(*oldest);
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

    if (!im.alive || !im.haveRequest || !im.atTarget) return;
    Impl::Readback* free = nullptr;
    for (Impl::Readback& rb : im.ring) {
        if (!rb.busy) { free = &rb; break; }
    }
    if (free == nullptr) return;   // the tool's copies are behind: skip a frame rather than wait

    // the view: the game's renderer (graphics settings, layer mask, custom passes), SRGB output
    wi::RenderPath3D& path = *im.path;
    if (im.app != nullptr) {
        im.app->Graphics().MirrorTo(path, true);
        path.setlayerMask(im.app->GamePath().getLayerMask());
        path.custom_post_processes = im.app->GamePath().custom_post_processes;
    }
    im.BuildCamera(im.req);
    path.init(im.width, im.height, 96.0f);
    path.PreUpdate();
    path.Update(dt);   // resizes the targets and writes camera width / height
    path.PostUpdate();
    im.cam.UpdateCamera();
    path.PreRender();
    path.Render();
    path.PostRender();

    const Texture* rt = path.GetLastPostprocessRT();
    if (rt == nullptr || !rt->IsValid()) return;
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
        if (!device->CreateTexture(&sd, nullptr, &free->tex)) return;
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

    const PlayControl& pc = PlayControl::Get();
    const int64_t sceneFrame = int64_t(pc.SceneFrames());
    // Objects whose pipeline is still compiling are simply not drawn (RenderMeshes skips them), and a
    // scene being loaded is half there: such a picture is never "settled", whatever the frame says.
    const bool unready = st::render::Get().PipelinesCompiling() > 0
                         || (im.app != nullptr && im.app->sceneManager.HasPendingLoad());
    if (unready) im.settled = 0;
    else if (im.req.seq == im.lastSeq && sceneFrame == im.lastFrame) ++im.settled;
    else im.settled = 1;
    im.lastSeq = im.req.seq;
    im.lastFrame = sceneFrame;

    free->busy = true;
    free->frame = device->GetFrameCount();
    free->reqSeq = im.req.seq;
    free->sceneFrame = sceneFrame;
    free->sceneTime = pc.SceneTime();
    free->settled = im.settled;
    free->stepping = pc.Stepping();
}

void LiveLink::Shutdown () {
    impl_->CloseBlock();
}

} // namespace st::dev

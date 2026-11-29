#include "stream/StreamHost.h"

#include "wiArguments.h"
#include "wiBacklog.h"

#ifdef SIMTARY_HAS_BHS

#include "bhs.h"

#include "imgui.h"
#include "wiApplication.h"
#include "wiEventHandler.h"
#include "wiGraphics.h"
#include "wiGraphicsDevice.h"
#include "wiInput.h"
#include "wiRenderer.h"
#include "stAudioEngine.h"
#include "wiSDLInput.h"
#include "input/InputSystem.h"
#include "input/TouchControls.h"

#include <SDL.h>
#include "stAudio.h"
#include "dev/DevBuild.h"
#include "dev/EditorBridge.h"
#include "dev/Json.h"

#include <atomic>
#include <cmath>
#include <memory>

#include <algorithm>
#include <mutex>
#include <vector>

using namespace wi::graphics;

namespace st::stream {

namespace {

constexpr int kRing = 3;

// The SDL keycode a key has on a US layout. The browser sends the PHYSICAL key (USB HID usage id =
// SDL scancode, keycodes.md); what it typed comes separately as text. Using the host's own layout
// here would make keys move with whatever keyboard layout the server machine has (a Thai layout
// turns KeyA into a Thai letter and the engine sees no A at all).
SDL_Keycode UsKeycode (int hid) {
    if (hid >= 4 && hid <= 29) return SDL_Keycode('a' + (hid - 4));
    if (hid >= 30 && hid <= 38) return SDL_Keycode('1' + (hid - 30));
    switch (hid) {
        case 39: return SDLK_0;
        case 40: return SDLK_RETURN;
        case 41: return SDLK_ESCAPE;
        case 42: return SDLK_BACKSPACE;
        case 43: return SDLK_TAB;
        case 44: return SDLK_SPACE;
        case 45: return SDLK_MINUS;
        case 46: return SDLK_EQUALS;
        case 47: return SDLK_LEFTBRACKET;
        case 48: return SDLK_RIGHTBRACKET;
        case 49: return SDLK_BACKSLASH;
        case 50: return SDLK_HASH;
        case 51: return SDLK_SEMICOLON;
        case 52: return SDLK_QUOTE;
        case 53: return SDLK_BACKQUOTE;
        case 54: return SDLK_COMMA;
        case 55: return SDLK_PERIOD;
        case 56: return SDLK_SLASH;
        case 100: return SDLK_BACKSLASH;   // ISO key between left shift and Z
        default: return SDL_SCANCODE_TO_KEYCODE(hid);   // F keys, arrows, numpad, modifiers, ...
    }
}

Uint16 SdlMods (int mods) {
    int m = KMOD_NONE;
    if (mods & BHS_MOD_SHIFT) m |= KMOD_LSHIFT;
    if (mods & BHS_MOD_CTRL) m |= KMOD_LCTRL;
    if (mods & BHS_MOD_ALT) m |= KMOD_LALT;
    if (mods & BHS_MOD_META) m |= KMOD_LGUI;
    return Uint16(m);
}

// W3C standard-mapping button bit -> the engine's gamepad button (wiInput.h: 2 = A/cross, ...).
// LT/RT (bits 6, 7) are analog here: the engine derives its trigger buttons from the axes.
const wi::input::BUTTON kPadButtons[16] = {
    wi::input::GAMEPAD_BUTTON_2, wi::input::GAMEPAD_BUTTON_3, wi::input::GAMEPAD_BUTTON_1, wi::input::GAMEPAD_BUTTON_4,
    wi::input::GAMEPAD_BUTTON_5, wi::input::GAMEPAD_BUTTON_6, wi::input::BUTTON_NONE, wi::input::BUTTON_NONE,
    wi::input::GAMEPAD_BUTTON_9, wi::input::GAMEPAD_BUTTON_10, wi::input::GAMEPAD_BUTTON_7, wi::input::GAMEPAD_BUTTON_8,
    wi::input::GAMEPAD_BUTTON_UP, wi::input::GAMEPAD_BUTTON_DOWN, wi::input::GAMEPAD_BUTTON_LEFT, wi::input::GAMEPAD_BUTTON_RIGHT,
};

// Touch device id pushed into SDL: one no real device uses, so code that asks SDL about the
// device finds nothing rather than someone else's screen.
constexpr SDL_TouchID kStreamTouchId = 0x42485301;

// stream.tone: beeps (440 Hz, a quarter second every half second) through the engine's own mix,
// so the audio path can be checked in a game that has no sound of its own.
struct ToneSource : wi::audio::DSPSource {
    int rate = 48000;
    uint64_t t = 0;
    uint64_t end = 0;
    double hz = 440.0;
    int GetNumOutputs () const override { return 1; }
    void Prepare (int sampleRate) override { rate = sampleRate; }
    void Compute (int frames, float** out) override {
        for (int i = 0; i < frames; ++i, ++t) {
            const bool on = t < end && (t % uint64_t(rate / 2)) < uint64_t(rate / 4);
            out[0][i] = on ? 0.3f * float(std::sin(6.283185307179586 * hz * double(t) / double(rate))) : 0.0f;
        }
    }
};

} // namespace

struct StreamHost::Impl {
    bhs_node* node = nullptr;
    wi::Application* app = nullptr;
    Options options;

    std::mutex lock;
    std::vector<bhs_input_event> pending;   // filled on bhs's threads, drained in Update
    bool viewerJoined = false;
    bool viewerLeft = false;
    struct ViewerEvent { uint32_t id; int event; };
    std::vector<ViewerEvent> events;   // for the log, drained in Update

    Texture ring[kRing];
    int slot = 0;
    uint64_t copied = 0;
    TextureDesc ringDesc;

    // virtual pointer, in video pixels (the browser sends absolute 0..65535)
    float pointerX = 0.0f, pointerY = 0.0f;
    bool pointerKnown = false;

    bool padActive = false;
    int primaryTouch = -1;             // the finger that also drives the mouse (no touch controls)
    std::vector<int> heldKeys;         // HID codes down, to release them all if the viewer leaves

    static void PushKey (int hid, bool down, int mods) {
        SDL_Event ev = {};
        ev.type = down ? SDL_KEYDOWN : SDL_KEYUP;
        ev.key.timestamp = SDL_GetTicks();
        ev.key.state = down ? SDL_PRESSED : SDL_RELEASED;
        ev.key.keysym.scancode = SDL_Scancode(hid);
        ev.key.keysym.sym = UsKeycode(hid);
        ev.key.keysym.mod = SdlMods(mods);
        SDL_PushEvent(&ev);
    }
    static void PushText (uint32_t cp) {
        if (cp < 32 || cp == 127 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return;
        SDL_Event ev = {};
        ev.type = SDL_TEXTINPUT;
        ev.text.timestamp = SDL_GetTicks();
        char* t = ev.text.text;
        if (cp < 0x80) {
            t[0] = char(cp);
        } else if (cp < 0x800) {
            t[0] = char(0xC0 | (cp >> 6)); t[1] = char(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            t[0] = char(0xE0 | (cp >> 12)); t[1] = char(0x80 | ((cp >> 6) & 0x3F)); t[2] = char(0x80 | (cp & 0x3F));
        } else {
            t[0] = char(0xF0 | (cp >> 18)); t[1] = char(0x80 | ((cp >> 12) & 0x3F));
            t[2] = char(0x80 | ((cp >> 6) & 0x3F)); t[3] = char(0x80 | (cp & 0x3F));
        }
        SDL_PushEvent(&ev);
    }
    void Key (int hid, bool down, int mods) {
        if (hid <= 0 || hid > 255) return;
        auto it = std::find(heldKeys.begin(), heldKeys.end(), hid);
        if (down && it == heldKeys.end()) heldKeys.push_back(hid);
        if (!down && it != heldKeys.end()) heldKeys.erase(it);
        // SDL event: ImGui, RmlUi text fields, the project's OnEvent hook and SDL's keyboard state.
        PushKey(hid, down, mods);
        // wi::input on Windows reads keys from Raw Input, not SDL: hold the button there too.
        const int b = wi::input::sdlinput::ButtonFromScancode(hid, int(UsKeycode(hid)));
        if (b > int(wi::input::BUTTON_NONE) && b < int(wi::input::BUTTON_ENUM_SIZE)) wi::input::InjectButton(wi::input::BUTTON(b), down);
    }
    void MouseButton (int button, bool down) {
        using namespace wi::input;
        if (button == 0) InjectButton(MOUSE_BUTTON_LEFT, down);
        else if (button == 1) InjectButton(MOUSE_BUTTON_MIDDLE, down);
        else if (button == 2) InjectButton(MOUSE_BUTTON_RIGHT, down);
        static const int imgui[5] = { ImGuiMouseButton_Left, ImGuiMouseButton_Middle, ImGuiMouseButton_Right, 3, 4 };
        if (button >= 0 && button < 5) ImGui::GetIO().AddMouseButtonEvent(imgui[button], down);
    }
    void Pad (const bhs_input_event& e) {
        if (e.a != 0) return;   // one pad per viewer for now: player 0
        wi::input::ControllerState st;
        for (int bit = 0; bit < 16; ++bit) {
            const wi::input::BUTTON b = kPadButtons[bit];
            if ((e.b & (1 << bit)) && b != wi::input::BUTTON_NONE)
                st.buttons |= 1u << (int(b) - int(wi::input::GAMEPAD_RANGE_START) - 1);
        }
        auto axis = [&](int k) { return std::clamp(float(e.axes[k]) / 32767.0f, -1.0f, 1.0f); };
        // Engine convention: left stick y UP-positive, right stick y DOWN-positive (wiInput.h).
        st.thumbstick_L_raw = XMFLOAT2(axis(0), -axis(1));
        st.thumbstick_R_raw = XMFLOAT2(axis(2), axis(3));
        st.trigger_L_raw = std::max(0.0f, axis(4));
        st.trigger_R_raw = std::max(0.0f, axis(5));
        st.thumbstick_L = wi::input::ApplyStickDeadzone(st.thumbstick_L_raw);
        st.thumbstick_R = wi::input::ApplyStickDeadzone(st.thumbstick_R_raw);
        st.trigger_L = wi::input::ApplyTriggerDeadzone(st.trigger_L_raw);
        st.trigger_R = wi::input::ApplyTriggerDeadzone(st.trigger_R_raw);
        const bool any = st.buttons != 0 || st.thumbstick_L_raw.x != 0 || st.thumbstick_L_raw.y != 0 ||
                         st.thumbstick_R_raw.x != 0 || st.thumbstick_R_raw.y != 0 || st.trigger_L_raw > 0 || st.trigger_R_raw > 0;
        // An all-zero snapshot is how a disconnect arrives; a resting pad reads the same to the game.
        wi::input::SetRemoteController(any ? &st : nullptr);
        padActive = any;
    }
    void Touch (const bhs_input_event& e) {
        const float w = float(options.width), h = float(options.height);
        const float nx = float((uint32_t(e.c) >> 16) & 0xFFFF) / 65535.0f;
        const float ny = float(uint32_t(e.c) & 0xFFFF) / 65535.0f;
        SDL_Event ev = {};
        ev.type = e.b == BHS_TOUCH_START ? SDL_FINGERDOWN : e.b == BHS_TOUCH_MOVE ? SDL_FINGERMOTION : SDL_FINGERUP;
        ev.tfinger.timestamp = SDL_GetTicks();
        ev.tfinger.touchId = kStreamTouchId;
        ev.tfinger.fingerId = SDL_FingerID(e.a);
        ev.tfinger.x = nx;
        ev.tfinger.y = ny;
        ev.tfinger.pressure = ev.type == SDL_FINGERUP ? 0.0f : 1.0f;
        SDL_PushEvent(&ev);
        // Touch controls read the fingers themselves. Otherwise the first finger is also the
        // mouse, as SDL does for a real touch screen, so menus and the editor answer a tap.
        if (st::input::TouchControls::Get().Enabled()) return;
        if (e.b == BHS_TOUCH_START && primaryTouch < 0) primaryTouch = e.a;
        if (e.a != primaryTouch) return;
        pointerX = nx * w; pointerY = ny * h; pointerKnown = true;
        ImGui::GetIO().AddMousePosEvent(pointerX, pointerY);
        if (e.b == BHS_TOUCH_START) MouseButton(0, true);
        if (e.b == BHS_TOUCH_END || e.b == BHS_TOUCH_CANCEL) { MouseButton(0, false); primaryTouch = -1; }
    }
    // Everything the viewer was holding, let go: it must not leave the vehicle driving itself.
    void ReleaseAll () {
        while (!heldKeys.empty()) Key(heldKeys.back(), false, 0);
        for (int b = int(wi::input::BUTTON_NONE) + 1; b < int(wi::input::BUTTON_ENUM_SIZE); ++b) {
            wi::input::InjectButton(wi::input::BUTTON(b), false);
        }
        for (int b = 0; b < 5; ++b) ImGui::GetIO().AddMouseButtonEvent(b, false);
        wi::input::SetRemoteController(nullptr);
        padActive = false;
        primaryTouch = -1;
    }

    static void OnInput (void* user, const bhs_input_event* e) {
        auto* self = static_cast<Impl*>(user);
        std::scoped_lock l(self->lock);
        if (self->pending.size() < 4096) self->pending.push_back(*e);
    }
    std::atomic<uint64_t> audioBlocks{0}, audioPackets{0};
    std::unique_ptr<ToneSource> tone;
    std::unique_ptr<wi::audio::DSPStream> toneStream;

    // The engine's loopback thread, every ~10 ms: the whole mix, 48 kHz stereo float.
    static void OnAudio (void* user, const float* pcm, int frames) {
        auto* self = static_cast<Impl*>(user);
        ++self->audioBlocks;
        if (self->node != nullptr && bhs_node_submit_audio(self->node, pcm, uint32_t(frames)) > 0) ++self->audioPackets;
    }

    void RegisterBridge () {
        if (!st::dev::IsDevBuild()) return;
        using st::json::Value;
        st::dev::EditorBridge::Get().Register("stream.status", "{} -> BHS stream: viewer, size, audio path",
            [this](const Value&, std::string&) {
                Value o = Value::Object();
                o.Set("viewer", node != nullptr && bhs_node_has_viewer(node) != 0);
                o.Set("width", int(options.width));
                o.Set("height", int(options.height));
                o.Set("fps", int(options.fps));
                o.Set("audio", options.audio);
                o.Set("loopback", st::audio::AudioEngine::Get().IsLoopback());
                o.Set("audioDevice", std::string(st::audio::AudioEngine::Get().GetDeviceName()));
                o.Set("audioBlocks", uint64_t(audioBlocks.load()));
                o.Set("audioPackets", uint64_t(audioPackets.load()));
                return o;
            });
        st::dev::EditorBridge::Get().Register("stream.tone", "{seconds=5, hz=440} -> beeps through the engine mix (audio test)",
            [this](const Value& a, std::string& err) -> Value {
                if (!tone) {
                    tone = std::make_unique<ToneSource>();
                    toneStream = std::make_unique<wi::audio::DSPStream>();
                    if (!toneStream->Start(tone.get())) {
                        toneStream.reset();
                        tone.reset();
                        err = "audio engine not running";
                        return Value();
                    }
                }
                // Read on the stream's worker; a torn write here only shifts one beep.
                tone->hz = std::clamp(a["hz"].AsNumber(440.0), 20.0, 20000.0);
                tone->end = tone->t + uint64_t(std::clamp(a["seconds"].AsNumber(5.0), 0.0, 600.0) * tone->rate);
                Value o = Value::Object();
                o.Set("playing", true);
                return o;
            });
    }
    static void OnViewer (void* user, uint32_t id, int event) {
        auto* self = static_cast<Impl*>(user);
        std::scoped_lock l(self->lock);
        // Suspended, left and resumed all release what the viewer held: a key down when the
        // connection dropped never gets its key-up.
        if (event == BHS_VIEWER_JOINED) self->viewerJoined = true;
        else self->viewerLeft = true;
        self->events.push_back({ id, event });
    }

    bool EnsureRing (const TextureDesc& backbuffer) {
        if (ring[0].IsValid() && ringDesc.width == backbuffer.width && ringDesc.height == backbuffer.height &&
            ringDesc.format == backbuffer.format) {
            return true;
        }
        GraphicsDevice* device = GetDevice();
        TextureDesc desc;
        desc.width = backbuffer.width;
        desc.height = backbuffer.height;
        desc.format = backbuffer.format;
        desc.mip_levels = 1;
        desc.array_size = 1;
        desc.usage = Usage::DEFAULT;
        // RENDER_TARGET is not used, but D3D11 refuses to open a shared D3D12 texture without it
        // (bhs/tools/share_test prints the matrix).
        desc.bind_flags = BindFlag::SHADER_RESOURCE | BindFlag::RENDER_TARGET;
        desc.misc_flags = ResourceMiscFlag::SHARED;
        // Rests in the swapchain state (= COMMON on D3D12), which is what another API expects.
        desc.layout = ResourceState::SWAPCHAIN;
        for (int i = 0; i < kRing; ++i) {
            ring[i] = Texture();
            if (!device->CreateTexture(&desc, nullptr, &ring[i]) || ring[i].shared_handle == nullptr) {
                wi::backlog::post("Stream: cannot create a shared frame texture (" + std::to_string(desc.width) + "x" +
                                  std::to_string(desc.height) + ")", wi::backlog::LogLevel::Error);
                ring[0] = Texture();
                return false;
            }
            device->SetName(&ring[i], "StreamHost::frame");
        }
        ringDesc = desc;
        slot = 0;
        copied = 0;
        wi::backlog::post("Stream: shared frame ring " + std::to_string(desc.width) + "x" + std::to_string(desc.height) +
                          ", format " + std::to_string(int(desc.format)));
        return true;
    }

    void OnComposed (CommandList cmd, const Texture& backbuffer) {
        if (node == nullptr) return;
        if (!bhs_node_has_viewer(node)) {
            copied = 0;
            return;
        }
        if (!EnsureRing(backbuffer.desc)) return;
        GraphicsDevice* device = GetDevice();

        Texture& dst = ring[slot];
        wi::renderer::PushBarrier(GPUBarrier::Image(&backbuffer, backbuffer.desc.layout, ResourceState::COPY_SRC));
        wi::renderer::PushBarrier(GPUBarrier::Image(&dst, dst.desc.layout, ResourceState::COPY_DST));
        wi::renderer::FlushBarriers(cmd);
        device->CopyResource(&dst, &backbuffer, cmd);
        wi::renderer::PushBarrier(GPUBarrier::Image(&dst, ResourceState::COPY_DST, dst.desc.layout));
        wi::renderer::PushBarrier(GPUBarrier::Image(&backbuffer, ResourceState::COPY_SRC, backbuffer.desc.layout));
        wi::renderer::FlushBarriers(cmd);

        slot = (slot + 1) % kRing;
        ++copied;
        // ring[slot] is the oldest copy now: written kRing - 1 frames ago, so the GPU is done with it.
        if (copied >= uint64_t(kRing)) {
            bhs_node_submit_shared(node, ring[slot].shared_handle, ringDesc.width, ringDesc.height);
        }
    }

    void Apply (const bhs_input_event& e) {
        ImGuiIO& io = ImGui::GetIO();
        const float w = float(options.width), h = float(options.height);
        switch (e.kind) {
            case 1: case 2: Key(e.a, e.kind == 1, e.b); break;
            case 4: {   // absolute pointer, 0..65535 of the video
                const float x = float(e.a) / 65535.0f * w, y = float(e.b) / 65535.0f * h;
                pointerX = x; pointerY = y; pointerKnown = true;
                io.AddMousePosEvent(x, y);
                break;
            }
            case 3: {   // relative pointer: the viewer holds a pointer lock, i.e. is looking around
                wi::input::AddMouseMoveDeltaEvent(XMFLOAT2(float(e.a), float(e.b)));
                st::InputSystem::Get().AddRemoteMouseDelta(float(e.a), float(e.b));
                break;
            }
            case 5: MouseButton(e.a, e.b != 0); break;
            case 6: {   // browser deltaY is positive when scrolling down; ImGui / the engine want up positive
                const float steps = -float(e.b) / 100.0f;
                io.AddMouseWheelEvent(-float(e.a) / 100.0f, steps);
                wi::input::AddMouseScrollEvent(steps);
                break;
            }
            case 7: Pad(e); break;
            case 8: Touch(e); break;
            case 9: PushText(uint32_t(e.a)); break;
            default: break;
        }
    }

};

StreamHost& StreamHost::Get () {
    static StreamHost host;
    return host;
}

void StreamHost::ParseCommandLine () {
    options_ = Options();
    std::string value;
    const bool flag = wi::arguments::HasArgument("--stream");
    const bool valued = wi::arguments::GetArgumentValue("--stream=", value);
    if (!flag && !valued) return;
    options_.enabled = true;
    if (valued) {
        const int p = atoi(value.c_str());
        if (p > 0 && p < 65536) options_.port = uint16_t(p);
    }
    if (wi::arguments::GetArgumentValue("--stream-size=", value)) {
        unsigned w = 0, h = 0;
        if (sscanf(value.c_str(), "%ux%u", &w, &h) == 2 && w >= 64 && h >= 64) {
            options_.width = w & ~1u;
            options_.height = h & ~1u;
        }
    }
    if (wi::arguments::GetArgumentValue("--stream-fps=", value)) options_.fps = uint32_t(std::clamp(atoi(value.c_str()), 5, 240));
    if (wi::arguments::GetArgumentValue("--stream-kbps=", value)) options_.kbps = uint32_t(std::clamp(atoi(value.c_str()), 300, 100000));
    if (wi::arguments::GetArgumentValue("--stream-bind=", value) && !value.empty()) options_.bind = value;
    options_.showWindow = wi::arguments::HasArgument("--stream-window");
    options_.audio = !wi::arguments::HasArgument("--stream-no-audio");
    // The mix goes to the viewer instead of a sound card (and works with none): the audio
    // engine starts after this, from wi::initializer.
    if (options_.audio) st::audio::RequestLoopbackOutput(true);
}

void StreamHost::Initialize (wi::Application& app) {
    if (!options_.enabled || running_) return;
    impl_ = new Impl();
    impl_->app = &app;
    impl_->options = options_;

    bhs_config cfg = {};
    cfg.struct_size = sizeof(cfg);
    cfg.port = options_.port;
    cfg.bind_address = options_.bind.c_str();
    cfg.width = options_.width;
    cfg.height = options_.height;
    cfg.fps = options_.fps;
    cfg.kbps = options_.kbps;
    cfg.user = impl_;
    cfg.on_input = &Impl::OnInput;
    cfg.on_viewer = &Impl::OnViewer;
    char error[256] = {};
    impl_->node = bhs_node_start(&cfg, error, sizeof(error));
    if (impl_->node == nullptr) {
        wi::backlog::post(std::string("Stream: cannot start - ") + error, wi::backlog::LogLevel::Error);
        delete impl_;
        impl_ = nullptr;
        return;
    }
    // Pace the loop to the stream: no point rendering faster than the encoder takes frames.
    wi::eventhandler::SetVSync(false);
    app.setFrameRateLock(true);
    app.setTargetFrameRate(float(options_.fps));
    app.onFrameComposed = [this](CommandList cmd, const Texture& backbuffer) { impl_->OnComposed(cmd, backbuffer); };
    if (options_.audio) st::audio::AudioEngine::Get().SetOutputTap(&Impl::OnAudio, impl_);
    impl_->RegisterBridge();
    if (!options_.showWindow) {
        // Hidden window: the viewer is the only player. This machine's own keyboard, mouse and pads
        // belong to whoever is sitting at it (--stream-window keeps both).
        wi::input::SetLocalDevicesEnabled(false);
        st::InputSystem::Get().SetRemoteOnly(true);
    }
    running_ = true;
    wi::backlog::post("Stream: " + std::to_string(options_.width) + "x" + std::to_string(options_.height) + " @ " +
                      std::to_string(options_.fps) + " fps on ws://" + options_.bind + ":" + std::to_string(options_.port) +
                      " - open bhs/web/index.html through a local web server and press connect");
}

void StreamHost::Update () {
    if (!running_) return;
    std::vector<bhs_input_event> events;
    bool joined = false, left = false;
    {
        std::scoped_lock l(impl_->lock);
        events.swap(impl_->pending);
        joined = impl_->viewerJoined;
        left = impl_->viewerLeft;
        impl_->viewerJoined = impl_->viewerLeft = false;
    }
    std::vector<Impl::ViewerEvent> viewerEvents;
    {
        std::scoped_lock l(impl_->lock);
        viewerEvents.swap(impl_->events);
    }
    for (const auto& ve : viewerEvents) {
        static const char* names[] = { "left", "joined", "lost connection (seat kept for a resume)", "resumed" };
        wi::backlog::post("Stream: viewer " + std::to_string(ve.id) + " " + names[std::clamp(ve.event, 0, 3)]);
    }
    if (left) impl_->ReleaseAll();
    (void)joined;
    for (const bhs_input_event& e : events) impl_->Apply(e);
}

bool StreamHost::HasViewer () const {
    return running_ && impl_ != nullptr && bhs_node_has_viewer(impl_->node) != 0;
}

void StreamHost::Shutdown () {
    if (!running_) return;
    impl_->app->onFrameComposed = nullptr;
    st::audio::AudioEngine::Get().SetOutputTap(nullptr, nullptr);   // waits out a call in flight
    if (impl_->toneStream) impl_->toneStream->Stop();
    bhs_node_stop(impl_->node);
    delete impl_;
    impl_ = nullptr;
    running_ = false;
}

} // namespace st::stream

#else // no bhs build: --stream says why it does nothing

namespace st::stream {

struct StreamHost::Impl {};

StreamHost& StreamHost::Get () {
    static StreamHost host;
    return host;
}
void StreamHost::ParseCommandLine () {
    options_ = Options();
    if (wi::arguments::HasArgument("--stream") || wi::arguments::HasArgument("--stream=")) {
        wi::backlog::post("Stream: this build has no BHS (run Simtary/bhs/tools/build_bhs.ps1, then reconfigure)",
                          wi::backlog::LogLevel::Warning);
    }
}
void StreamHost::Initialize (wi::Application&) {}
void StreamHost::Update () {}
void StreamHost::Shutdown () {}
bool StreamHost::HasViewer () const { return false; }

} // namespace st::stream

#endif

#include "stream/SharedTextureCache.h"

#include "wiArguments.h"
#include "wiBacklog.h"

#if defined(SIMTARY_HAS_BHS) && defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "bhs_texcache.h"

#include "wiGraphicsDevice.h"
#include "wiResourceManager.h"
#include "dev/DevBuild.h"
#include "dev/EditorBridge.h"
#include "dev/Json.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <thread>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

using namespace wi::graphics;
using wi::resourcemanager::SharedTextureKey;

namespace st::stream {

namespace {

bool operator== (const SharedTextureKey& x, const SharedTextureKey& y) { return x.a == y.a && x.b == y.b; }

} // namespace

struct SharedTextureCache::Impl final : wi::resourcemanager::SharedTextureProvider {
    std::mutex pipeMu;                 // one request in flight on the pipe
    HANDLE pipe = INVALID_HANDLE_VALUE;
    std::atomic<bool> alive{false};
    uint64_t luid = 0;

    struct Pending {
        SharedTextureKey key;
        Texture texture;               // keeps it alive until offered
        uint64_t frame = 0;
    };
    std::mutex pendingMu;
    std::vector<Pending> pending;

    std::atomic<uint64_t> opened{0}, published{0}, raced{0}, sharedBytes{0};

    // PUT and RELEASE go through this queue: the main thread (publishing) and resource destructors
    // (releasing hundreds of tiles when a region unloads) must never wait for a pipe round trip.
    // One FIFO, so a release can never overtake the put it undoes. Only Open() is synchronous - it
    // runs on loading jobs and needs the answer.
    struct Job {
        bhs_tc_msg msg = {};
        HANDLE closeAfter = nullptr;   // our handle the broker duplicates during a PUT
    };
    std::mutex qMu;
    std::condition_variable qCv;
    std::deque<Job> queue;
    bool stopping = false;
    std::thread worker;

    void Enqueue (Job job) {
        {
            std::scoped_lock lock(qMu);
            if (stopping) {
                if (job.closeAfter) CloseHandle(job.closeAfter);
                return;
            }
            queue.push_back(job);
        }
        qCv.notify_one();
    }
    void Work () {
        for (;;) {
            Job job;
            {
                std::unique_lock lock(qMu);
                qCv.wait(lock, [&] { return stopping || !queue.empty(); });
                if (queue.empty()) return;   // stopping, and drained
                job = queue.front();
                queue.pop_front();
            }
            bhs_tc_msg out = {};
            if (Transact(job.msg, out) && job.msg.type == BHS_TC_PUT) {
                if (out.status == 1) ++published;
                else if (out.status == 2) ++raced;
            }
            // The broker has its own duplicate now (or did not want it); the texture keeps its
            // memory through its own resource reference.
            if (job.closeAfter) CloseHandle(job.closeAfter);
        }
    }

    // The key as the broker sees it: this process's content key, plus the GPU (a handle opens only
    // on the adapter that made it).
    SharedTextureKey Wire (const SharedTextureKey& k) const {
        SharedTextureKey w = k;
        w.b ^= luid * 0x9E3779B97F4A7C15ull;
        return w;
    }

    bool Transact (const bhs_tc_msg& in, bhs_tc_msg& out) {
        std::scoped_lock lock(pipeMu);
        if (!alive) return false;
        DWORD got = 0;
        if (!TransactNamedPipe(pipe, const_cast<bhs_tc_msg*>(&in), sizeof(in), &out, sizeof(out), &got, nullptr) || got != sizeof(out)) {
            alive = false;
            CloseHandle(pipe);
            pipe = INVALID_HANDLE_VALUE;
            wi::backlog::post("TextureCache: lost the broker - textures load privately from now on", wi::backlog::LogLevel::Warning);
            return false;
        }
        return true;
    }

    bool Open (const SharedTextureKey& key, Texture* texture) override {
        if (!alive) return false;
        bhs_tc_msg in = {}, out = {};
        const SharedTextureKey w = Wire(key);
        in.type = BHS_TC_GET;
        in.key0 = w.a;
        in.key1 = w.b;
        if (!Transact(in, out) || out.status != 1) return false;
        HANDLE h = HANDLE(uintptr_t(out.handle));
        TextureDesc desc;
        bool ok = out.desc_size == sizeof(TextureDesc);
        if (ok) {
            std::memcpy(&desc, out.desc, sizeof(TextureDesc));
            ok = GetDevice()->OpenSharedTexture(h, &desc, texture);
        }
        CloseHandle(h);   // the opened resource holds the memory now
        if (!ok) {
            *texture = Texture();
            Unref(key);
            return false;
        }
        ++opened;
        sharedBytes += out.bytes;
        return true;
    }

    void Publish (const SharedTextureKey& key, const Texture& texture) override {
        std::scoped_lock lock(pendingMu);
        pending.push_back({ key, texture, GetDevice()->GetFrameCount() });
    }

    void Unref (const SharedTextureKey& key) {
        Job job;
        const SharedTextureKey w = Wire(key);
        job.msg.type = BHS_TC_RELEASE;
        job.msg.key0 = w.a;
        job.msg.key1 = w.b;
        Enqueue(job);
    }

    void Release (const SharedTextureKey& key) override {
        {
            // Destroyed before it was offered: drop it here, the broker never heard of it.
            std::scoped_lock lock(pendingMu);
            for (size_t i = 0; i < pending.size(); ++i) {
                if (pending[i].key == key) {
                    if (pending[i].texture.shared_handle) CloseHandle(HANDLE(pending[i].texture.shared_handle));
                    pending.erase(pending.begin() + std::ptrdiff_t(i));
                    return;
                }
            }
        }
        if (alive) Unref(key);
    }

    // Offers what the GPU has certainly finished: the block compression runs in the frame after
    // the import, and a frame is done once BUFFERCOUNT newer frames have started.
    void Update () {
        std::vector<Pending> ready;
        {
            const uint64_t now = GetDevice()->GetFrameCount();
            std::scoped_lock lock(pendingMu);
            for (size_t i = 0; i < pending.size();) {
                if (now >= pending[i].frame + GraphicsDevice::GetBufferCount() + 2) {
                    ready.push_back(std::move(pending[i]));
                    pending.erase(pending.begin() + std::ptrdiff_t(i));
                } else {
                    ++i;
                }
            }
        }
        for (Pending& p : ready) {
            HANDLE h = HANDLE(p.texture.shared_handle);
            if (h == nullptr) continue;
            Job job;
            const SharedTextureKey w = Wire(p.key);
            job.msg.type = BHS_TC_PUT;
            job.msg.key0 = w.a;
            job.msg.key1 = w.b;
            job.msg.handle = uint64_t(uintptr_t(h));
            job.msg.bytes = ComputeTextureMemorySizeInBytes(p.texture.desc);
            job.msg.desc_size = sizeof(TextureDesc);
            std::memcpy(job.msg.desc, &p.texture.desc, sizeof(TextureDesc));
            job.closeAfter = h;
            Enqueue(job);
        }
    }
};

SharedTextureCache& SharedTextureCache::Get () {
    static SharedTextureCache cache;
    return cache;
}

void SharedTextureCache::Initialize () {
    if (impl_ != nullptr || wi::arguments::HasArgument("--no-texcache")) return;
    GraphicsDevice* device = GetDevice();
    if (device == nullptr || device->GetAdapterLuid() == 0) return;   // DX12 only (Vulkan cannot open them yet)

    HANDLE pipe = CreateFileW(BHS_TEXCACHE_PIPE, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) return;   // no broker on this machine: load as always
    DWORD mode = PIPE_READMODE_MESSAGE;
    if (!SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr)) {
        CloseHandle(pipe);
        return;
    }
    impl_ = new Impl();
    impl_->pipe = pipe;
    impl_->alive = true;
    impl_->luid = device->GetAdapterLuid();

    bhs_tc_msg in = {}, out = {};
    in.type = BHS_TC_HELLO;
    in.status = BHS_TEXCACHE_VERSION;
    in.pid = GetCurrentProcessId();
    if (!impl_->Transact(in, out) || out.status != 1) {
        wi::backlog::post("TextureCache: the broker refused this process (protocol or permissions)", wi::backlog::LogLevel::Warning);
        Shutdown();
        return;
    }
    impl_->worker = std::thread([impl = impl_] { impl->Work(); });
    wi::resourcemanager::SetSharedTextureProvider(impl_);
    wi::backlog::post("TextureCache: connected to bhs_texcache - block-compressed textures are shared with other processes on this GPU");

    if (st::dev::IsDevBuild()) {
        st::dev::EditorBridge::Get().Register("texcache.status", "{} -> shared texture cache: connected, opened, published, broker totals",
            [this](const st::json::Value&, std::string&) {
                st::json::Value o = st::json::Value::Object();
                o.Set("connected", Connected());
                const Stats s = GetStats();
                o.Set("opened", s.opened);
                o.Set("published", s.published);
                o.Set("raced", s.raced);
                o.Set("sharedMB", double(s.sharedBytes) / 1048576.0);
                if (impl_ != nullptr) {
                    bhs_tc_msg q = {}, r = {};
                    q.type = BHS_TC_STATS;
                    if (impl_->Transact(q, r) && r.status == 1) {
                        o.Set("brokerTextures", r.key0);
                        o.Set("brokerInUse", r.key1);
                        o.Set("brokerMB", double(r.bytes) / 1048576.0);
                        o.Set("brokerClients", uint64_t(r.pid));
                    }
                }
                return o;
            });
    }
}

void SharedTextureCache::Update () {
    if (impl_ != nullptr) impl_->Update();
}

void SharedTextureCache::Shutdown () {
    if (impl_ == nullptr) return;
    wi::resourcemanager::SetSharedTextureProvider(nullptr);
    {
        std::scoped_lock lock(impl_->qMu);
        impl_->stopping = true;
    }
    impl_->qCv.notify_all();
    if (impl_->worker.joinable()) impl_->worker.join();   // drains what was queued (pipe still open)
    {
        std::scoped_lock lock(impl_->pendingMu);
        for (auto& p : impl_->pending) {
            if (p.texture.shared_handle) CloseHandle(HANDLE(p.texture.shared_handle));
        }
        impl_->pending.clear();
    }
    {
        std::scoped_lock lock(impl_->pipeMu);
        if (impl_->pipe != INVALID_HANDLE_VALUE) CloseHandle(impl_->pipe);
        impl_->pipe = INVALID_HANDLE_VALUE;
        impl_->alive = false;
    }
    // Not deleted: a loading job may still be inside Open() and resources destroyed later still
    // call Release - both see alive == false and do nothing. One small object per process.
}

bool SharedTextureCache::Connected () const { return impl_ != nullptr && impl_->alive; }

SharedTextureCache::Stats SharedTextureCache::GetStats () const {
    Stats s;
    if (impl_ != nullptr) {
        s.opened = impl_->opened;
        s.published = impl_->published;
        s.raced = impl_->raced;
        s.sharedBytes = impl_->sharedBytes;
    }
    return s;
}

} // namespace st::stream

#else // no BHS / not Windows

namespace st::stream {
SharedTextureCache& SharedTextureCache::Get () { static SharedTextureCache c; return c; }
void SharedTextureCache::Initialize () {}
void SharedTextureCache::Update () {}
void SharedTextureCache::Shutdown () {}
bool SharedTextureCache::Connected () const { return false; }
SharedTextureCache::Stats SharedTextureCache::GetStats () const { return {}; }
} // namespace st::stream

#endif

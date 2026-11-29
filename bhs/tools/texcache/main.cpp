// bhs_texcache - the texture cache broker (include/bhs_texcache.h). Holds the NT handles of GPU
// textures that engine processes on this machine share, hands duplicates to whoever asks for the
// same key, and counts who is using what. No GPU, no D3D: an NT handle keeps the shared memory alive
// by itself.
//
//   bhs_texcache.exe [--keep-mb=1024] [--verbose]
//
// --keep-mb: how much memory nobody uses any more stays cached (a session that starts later over
// the same map gets it for free). Above that the least recently used entries are dropped.
#define NOMINMAX
#include <windows.h>

#include "bhs_texcache.h"

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

struct Key {
    uint64_t a, b;
    bool operator< (const Key& o) const { return a != o.a ? a < o.a : b < o.b; }
};

struct Entry {
    HANDLE handle = nullptr;           // ours (duplicated from the creator)
    uint64_t bytes = 0;
    uint32_t descSize = 0;
    uint8_t desc[BHS_TC_DESC_MAX] = {};
    int refs = 0;                      // across all clients
    uint64_t lastUse = 0;
};

struct Client {
    uint32_t id = 0;
    uint32_t pid = 0;
    HANDLE process = nullptr;
    std::map<Key, int> refs;
};

std::mutex g_mu;
std::map<Key, Entry> g_entries;
uint64_t g_keepBytes = 1024ull << 20;
uint64_t g_tick = 0;
bool g_verbose = false;
std::atomic<uint32_t> g_clients{0};
std::atomic<uint64_t> g_hits{0}, g_misses{0}, g_puts{0};

void Log (const char* fmt, ...) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    printf("%02d:%02d:%02d ", t.wHour, t.wMinute, t.wSecond);
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    fflush(stdout);
}

// Drops unused entries, oldest first, until what nobody uses fits in --keep-mb. Caller holds g_mu.
void Trim () {
    uint64_t idle = 0;
    for (auto& [k, e] : g_entries) if (e.refs == 0) idle += e.bytes;
    while (idle > g_keepBytes) {
        auto oldest = g_entries.end();
        for (auto it = g_entries.begin(); it != g_entries.end(); ++it) {
            if (it->second.refs == 0 && (oldest == g_entries.end() || it->second.lastUse < oldest->second.lastUse)) oldest = it;
        }
        if (oldest == g_entries.end()) break;
        idle -= oldest->second.bytes;
        CloseHandle(oldest->second.handle);
        g_entries.erase(oldest);
    }
}

void Unref (Client& c, const Key& k) {
    auto cr = c.refs.find(k);
    if (cr == c.refs.end()) return;
    if (--cr->second == 0) c.refs.erase(cr);
    auto it = g_entries.find(k);
    if (it != g_entries.end() && it->second.refs > 0) {
        --it->second.refs;
        it->second.lastUse = ++g_tick;
    }
}

void Handle (Client& c, const bhs_tc_msg& in, bhs_tc_msg& out) {
    out = {};
    out.type = in.type;
    const Key k{ in.key0, in.key1 };
    std::scoped_lock lock(g_mu);
    switch (in.type) {
        case BHS_TC_HELLO: {
            if (in.status != BHS_TEXCACHE_VERSION) { Log("client %u: protocol %u, this broker speaks %u", c.id, in.status, BHS_TEXCACHE_VERSION); break; }
            c.pid = in.pid;
            c.process = OpenProcess(PROCESS_DUP_HANDLE, FALSE, in.pid);
            if (c.process == nullptr) { Log("client %u: cannot open pid %u (%lu)", c.id, in.pid, GetLastError()); break; }
            out.status = 1;
            Log("client %u: pid %u connected", c.id, in.pid);
            break;
        }
        case BHS_TC_GET: {
            if (c.process == nullptr) break;
            auto it = g_entries.find(k);
            if (it == g_entries.end()) { ++g_misses; break; }
            HANDLE theirs = nullptr;
            if (!DuplicateHandle(GetCurrentProcess(), it->second.handle, c.process, &theirs, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
                Log("client %u: DuplicateHandle to pid %u failed (%lu)", c.id, c.pid, GetLastError());
                break;
            }
            ++it->second.refs;
            it->second.lastUse = ++g_tick;
            ++c.refs[k];
            ++g_hits;
            out.status = 1;
            out.handle = uint64_t(uintptr_t(theirs));
            out.bytes = it->second.bytes;
            out.desc_size = it->second.descSize;
            memcpy(out.desc, it->second.desc, it->second.descSize);
            break;
        }
        case BHS_TC_PUT: {
            if (c.process == nullptr || in.desc_size > BHS_TC_DESC_MAX) break;
            if (g_entries.count(k) != 0) { out.status = 2; break; }   // someone was faster; the caller keeps its own
            HANDLE mine = nullptr;
            if (!DuplicateHandle(c.process, HANDLE(uintptr_t(in.handle)), GetCurrentProcess(), &mine, 0, FALSE, DUPLICATE_SAME_ACCESS)) {
                Log("client %u: DuplicateHandle from pid %u failed (%lu)", c.id, c.pid, GetLastError());
                break;
            }
            Entry& e = g_entries[k];
            e.handle = mine;
            e.bytes = in.bytes;
            e.descSize = in.desc_size;
            memcpy(e.desc, in.desc, in.desc_size);
            e.refs = 1;
            e.lastUse = ++g_tick;
            ++c.refs[k];
            ++g_puts;
            out.status = 1;
            break;
        }
        case BHS_TC_RELEASE:
            Unref(c, k);
            Trim();
            out.status = 1;
            break;
        case BHS_TC_STATS: {
            uint64_t used = 0, bytes = 0;
            for (auto& [kk, e] : g_entries) { bytes += e.bytes; if (e.refs > 0) ++used; }
            out.status = 1;
            out.key0 = g_entries.size();
            out.key1 = used;
            out.bytes = bytes;
            out.pid = g_clients.load();
            break;
        }
        default: break;
    }
}

void Serve (HANDLE pipe, uint32_t id) {
    Client c;
    c.id = id;
    ++g_clients;
    bhs_tc_msg in, out;
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(pipe, &in, sizeof(in), &got, nullptr) || got != sizeof(in)) break;
        Handle(c, in, out);
        DWORD put = 0;
        if (!WriteFile(pipe, &out, sizeof(out), &put, nullptr)) break;
    }
    {
        // Gone (exit or crash): everything it held is let go. Textures it created stay cached:
        // the broker's handle keeps their memory alive.
        std::scoped_lock lock(g_mu);
        size_t n = 0;
        for (auto& [k, count] : c.refs) {
            auto it = g_entries.find(k);
            if (it != g_entries.end()) {
                it->second.refs = std::max(0, it->second.refs - count);
                it->second.lastUse = ++g_tick;
            }
            n += size_t(count);
        }
        Trim();
        Log("client %u: pid %u left (%zu references released)", c.id, c.pid, n);
    }
    if (c.process) CloseHandle(c.process);
    --g_clients;
    DisconnectNamedPipe(pipe);
    CloseHandle(pipe);
}

} // namespace

int main (int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (strncmp(argv[i], "--keep-mb=", 10) == 0) g_keepBytes = uint64_t(std::max(0, atoi(argv[i] + 10))) << 20;
        else if (strcmp(argv[i], "--verbose") == 0) g_verbose = true;
        else { printf("usage: bhs_texcache [--keep-mb=1024] [--verbose]\n"); return 1; }
    }
    Log("bhs_texcache: pipe %ls, keeping up to %llu MB nobody uses", BHS_TEXCACHE_PIPE, (unsigned long long)(g_keepBytes >> 20));

    std::thread([] {
        uint64_t lastHits = ~0ull, lastPuts = ~0ull;
        size_t lastEntries = ~size_t(0);
        for (;;) {
            Sleep(10000);
            uint64_t bytes = 0, used = 0;
            size_t entries;
            {
                std::scoped_lock lock(g_mu);
                entries = g_entries.size();
                for (auto& [k, e] : g_entries) { bytes += e.bytes; if (e.refs > 0) ++used; }
            }
            if (g_hits != lastHits || g_puts != lastPuts || entries != lastEntries) {
                Log("%zu textures (%llu in use), %.1f MB, %u clients, hits %llu, misses %llu, stored %llu",
                    entries, (unsigned long long)used, double(bytes) / 1048576.0, g_clients.load(),
                    (unsigned long long)g_hits.load(), (unsigned long long)g_misses.load(), (unsigned long long)g_puts.load());
                lastHits = g_hits; lastPuts = g_puts; lastEntries = entries;
            }
        }
    }).detach();

    uint32_t nextId = 1;
    for (;;) {
        HANDLE pipe = CreateNamedPipeW(BHS_TEXCACHE_PIPE, PIPE_ACCESS_DUPLEX,
                                       PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                       PIPE_UNLIMITED_INSTANCES, sizeof(bhs_tc_msg) * 4, sizeof(bhs_tc_msg) * 4, 0, nullptr);
        if (pipe == INVALID_HANDLE_VALUE) {
            Log("CreateNamedPipe failed (%lu)", GetLastError());
            return 1;
        }
        const BOOL ok = ConnectNamedPipe(pipe, nullptr) ? TRUE : (GetLastError() == ERROR_PIPE_CONNECTED);
        if (!ok) {
            CloseHandle(pipe);
            continue;
        }
        std::thread(Serve, pipe, nextId++).detach();
    }
}

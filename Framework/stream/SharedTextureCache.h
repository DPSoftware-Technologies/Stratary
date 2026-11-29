#pragma once
// SharedTextureCache - the engine's end of the BHS texture cache (Simtary/bhs/include/bhs_texcache.h).
//
// When bhs_texcache.exe runs on this machine, every Stratary process on DirectX 12 connects to it
// at start-up and installs itself as the resource manager's SharedTextureProvider: a block-
// compressed image import (material textures, map tiles) first asks the broker whether another
// process already built the same bytes, and opens that GPU memory instead of decoding and uploading
// its own copy. What this process builds itself is offered to the broker once the GPU has finished
// compressing it. With no broker running nothing changes. `--no-texcache` skips it.
//
// Same machine and same GPU only (the key carries the adapter). Read-only textures only: render
// targets and anything a game writes into stay private to each process.
//
// Windows / DirectX 12, built with the BHS install (SIMTARY_HAS_BHS); a stub otherwise.

#include <cstdint>

namespace st::stream {

class SharedTextureCache {
public:
    static SharedTextureCache& Get ();

    // After the graphics device exists, before scenes load.
    void Initialize ();
    // Main thread, once a frame: offers this process's finished textures to the broker.
    void Update ();
    void Shutdown ();

    bool Connected () const;
    struct Stats {
        uint64_t opened = 0;      // textures this process got from the cache
        uint64_t published = 0;   // textures this process gave to it
        uint64_t raced = 0;       // built here while another process stored the same bytes first
        uint64_t sharedBytes = 0; // memory of the opened ones (not paid by this process)
    };
    Stats GetStats () const;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

} // namespace st::stream

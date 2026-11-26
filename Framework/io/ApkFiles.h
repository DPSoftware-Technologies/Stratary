#pragma once

// Read-only access to the game data packed INSIDE the Android APK.
//
// On Android the game folder (assets/, shaders/spirv_mobile/) used to be pushed into the
// app's external files folder with adb, which a phone without Developer options cannot do.
// The APK now carries it under its own assets/ directory, laid out exactly like the
// desktop output folder, so the engine's relative path ("assets/resources/content.strd",
// "<cwd>/shaders/spirv_mobile/foo.cso") is also the AAssetManager name once the working
// directory prefix is stripped.
//
// Files on disk always win: a folder pushed with adb (the tablet's dev loop) still
// shadows what the APK carries, so iterating on content needs no reinstall.
//
// Large files must be stored UNCOMPRESSED in the APK (Gradle noCompress): AAsset_getBuffer
// then hands back memory mapped straight from the APK, which is what lets a 50 MB pack
// part be "mapped" without copying it. A compressed entry still works, it is just
// inflated into memory first.
//
// Every function is a no-op returning false off Android, so callers need no #ifdef.

#include <cstdint>
#include <functional>
#include <string>

namespace st::apk {

// Grabs the activity's AssetManager. Call once on the main thread, after SDL has started
// the activity (st::Run does). Thread-safe to use from any thread afterwards.
bool Init ();
bool Available ();

// An open APK file. data/size stay valid until Close().
struct View {
    const void* data   = nullptr;
    uint64_t    size   = 0;
    void*       handle = nullptr;   // AAsset*
};

bool Open   (const std::string& path, View& out);
void Close  (View& view);
bool Exists (const std::string& path);
bool Size   (const std::string& path, uint64_t* outSize);

// Calls back with "<dir>/<name>" for every FILE directly inside dir (AAssetDir lists no
// subfolders).
void ListFiles (const std::string& dir, const std::function<void(const std::string&)>& fn);

// True when the path names a real file on disk; APK lookups are skipped for those.
bool OnDisk (const std::string& path);

} // namespace st::apk

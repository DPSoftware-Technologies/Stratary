#include "ApkFiles.h"

#if defined(__ANDROID__)

#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>
#include <jni.h>
#include <sys/stat.h>
#include <unistd.h>

#include <SDL_system.h>

#include <cstdio>

#include <packlib/Pack.h>

namespace st::apk {

namespace {

AAssetManager* g_manager = nullptr;
jobject        g_managerRef = nullptr;   // keeps the Java AssetManager alive for g_manager
std::string    g_cwd;                    // "/storage/.../files/" - stripped from absolute paths

// Engine path -> AAssetManager name: forward slashes, no "./", no working-directory
// prefix, no leading slash, no doubled slashes.
std::string ToApkName (const std::string& path) {
    std::string p = path;
    for (char& c : p) if (c == '\\') c = '/';
    if (!g_cwd.empty() && p.compare(0, g_cwd.size(), g_cwd) == 0)
        p.erase(0, g_cwd.size());
    std::string out;
    out.reserve(p.size());
    for (size_t i = 0; i < p.size(); ++i) {
        if (p[i] == '/' && (out.empty() || out.back() == '/')) continue;
        if (p[i] == '.' && (out.empty() || out.back() == '/') && i + 1 < p.size() && p[i + 1] == '/') {
            ++i;
            continue;
        }
        out.push_back(p[i]);
    }
    return out;
}

// packlib's map fallback: a pack that is not a file on disk is mapped straight out of
// the APK (stored uncompressed, so this is a view of the APK, not a copy).
bool MapFromApk (const std::string& path, const void*& data, uint64_t& size, void*& token);
void UnmapFromApk (const void* data, uint64_t size, void* token);

} // namespace

bool Init () {
    if (g_manager != nullptr) return true;

    char buffer[1024];
    if (getcwd(buffer, sizeof(buffer)) != nullptr) {
        g_cwd = buffer;
        if (!g_cwd.empty() && g_cwd.back() != '/') g_cwd.push_back('/');
    }

    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jobject activity = static_cast<jobject>(SDL_AndroidGetActivity());
    if (env == nullptr || activity == nullptr) {
        printf("ApkFiles: no JNI environment or activity\n");
        return false;
    }
    jclass activityClass = env->GetObjectClass(activity);
    jmethodID getAssets = env->GetMethodID(activityClass, "getAssets", "()Landroid/content/res/AssetManager;");
    jobject manager = getAssets ? env->CallObjectMethod(activity, getAssets) : nullptr;
    if (manager != nullptr) {
        g_managerRef = env->NewGlobalRef(manager);
        g_manager = AAssetManager_fromJava(env, g_managerRef);
        env->DeleteLocalRef(manager);
    }
    env->DeleteLocalRef(activityClass);
    env->DeleteLocalRef(activity);   // SDL_AndroidGetActivity returns a local reference

    printf("ApkFiles: %s (cwd %s)\n", g_manager ? "APK assets available" : "no AssetManager", g_cwd.c_str());
    if (g_manager != nullptr) pk::SetMapFallback(&MapFromApk, &UnmapFromApk);
    return g_manager != nullptr;
}

namespace {

bool MapFromApk (const std::string& path, const void*& data, uint64_t& size, void*& token) {
    View view;
    if (!Open(path, view) || view.size == 0) {
        Close(view);
        return false;
    }
    data  = view.data;
    size  = view.size;
    token = view.handle;
    return true;
}

void UnmapFromApk (const void* data, uint64_t size, void* token) {
    View view;
    view.data   = data;
    view.size   = size;
    view.handle = token;
    Close(view);
}

} // namespace

bool Available () { return g_manager != nullptr; }

bool Open (const std::string& path, View& out) {
    out = View{};
    if (g_manager == nullptr) return false;
    const std::string name = ToApkName(path);
    if (name.empty()) return false;
    AAsset* asset = AAssetManager_open(g_manager, name.c_str(), AASSET_MODE_BUFFER);
    if (asset == nullptr) return false;
    const void* data = AAsset_getBuffer(asset);
    if (data == nullptr) {
        AAsset_close(asset);
        return false;
    }
    out.data   = data;
    out.size   = static_cast<uint64_t>(AAsset_getLength64(asset));
    out.handle = asset;
    return true;
}

void Close (View& view) {
    if (view.handle != nullptr) AAsset_close(static_cast<AAsset*>(view.handle));
    view = View{};
}

bool Exists (const std::string& path) {
    return Size(path, nullptr);
}

bool Size (const std::string& path, uint64_t* outSize) {
    if (g_manager == nullptr) return false;
    const std::string name = ToApkName(path);
    if (name.empty()) return false;
    AAsset* asset = AAssetManager_open(g_manager, name.c_str(), AASSET_MODE_UNKNOWN);
    if (asset == nullptr) return false;
    if (outSize) *outSize = static_cast<uint64_t>(AAsset_getLength64(asset));
    AAsset_close(asset);
    return true;
}

void ListFiles (const std::string& dir, const std::function<void(const std::string&)>& fn) {
    if (g_manager == nullptr) return;
    std::string name = ToApkName(dir);
    while (!name.empty() && name.back() == '/') name.pop_back();
    AAssetDir* d = AAssetManager_openDir(g_manager, name.c_str());
    if (d == nullptr) return;
    while (const char* file = AAssetDir_getNextFileName(d))
        fn(name.empty() ? std::string(file) : name + "/" + file);
    AAssetDir_close(d);
}

bool OnDisk (const std::string& path) {
    struct stat st {};
    return ::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

} // namespace st::apk

#else // not Android

namespace st::apk {
bool Init () { return false; }
bool Available () { return false; }
bool Open (const std::string&, View& out) { out = View{}; return false; }
void Close (View& view) { view = View{}; }
bool Exists (const std::string&) { return false; }
bool Size (const std::string&, uint64_t*) { return false; }
void ListFiles (const std::string&, const std::function<void(const std::string&)>&) {}
bool OnDisk (const std::string&) { return false; }
} // namespace st::apk

#endif

#include "scenario/Gr3dsScene.h"

#include "io/Gr3ds.h"
#include "SceneManager.h"
#include "scenario/ScenarioPlayer.h"
#include "stNativeComponent.h"
#include "wiArchive.h"
#include "wiBacklog.h"
#include "wiHelper.h"
#include "wiResourceManager.h"

#include <chrono>
#include <filesystem>
#include <system_error>

using wi::ecs::Entity;
using namespace wi::scene;

namespace st::scenario {

namespace {
std::string g_currentPath;
bool g_freshLoad = false;
}

bool ConsumeFreshLoad () {
    const bool f = g_freshLoad;
    g_freshLoad = false;
    return f;
}

bool OpenGr3dsScene (SceneManager& sm, const std::string& path, std::string* error) {
    nbt::Tag header;
    std::string err;
    if (!gr3ds::Read(path, header, nullptr, &err)) {
        if (error) *error = err;
        return false;
    }
    const std::string name = wi::helper::RemoveExtension(wi::helper::GetFileNameFromPath(path));
    if (sm.Has(name) && sm.CurrentName() == name && CurrentGr3dsPath() == path) {
        sm.Reload();
        return true;
    }
    if (sm.Has(name) && sm.CurrentName() != name) {
        sm.Unregister(name);
    }
    if (!sm.Has(name)) {
        sm.RegisterFileScene(name, path, std::string(), SceneManager::Origin::Folder);
    }
    sm.Load(name);
    return true;
}

const std::string& CurrentGr3dsPath () {
    return g_currentPath;
}

void SetCurrentGr3dsPath (const std::string& path) {
    g_currentPath = path;
}

bool SaveGr3ds (wi::scene::Scene& scene, const std::string& path, std::string* error) {
    ScenarioPlayer& player = ScenarioPlayer::Get();
    player.StopPreview(scene);   // re-applied by the next frame (dirty)

    nbt::Tag header = nbt::Tag::Compound();
    header.putString("name", wi::helper::RemoveExtension(wi::helper::GetFileNameFromPath(path)));
    header.putString("engine", "Stratary");
    header.putLong("saved", (int64_t)std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
    header.put("scenarios", player.Set().Save());

    // every camera, with a GUID so GR (and Camera Cuts) can name it
    nbt::Tag cams = nbt::Tag::List(nbt::Type::Compound);
    for (size_t i = 0; i < scene.cameras.GetCount(); ++i) {
        const Entity e = scene.cameras.GetEntity(i);
        if (!scene.transforms.Contains(e)) continue;
        nbt::Tag c = nbt::Tag::Compound();
        c.putString("guid", wi::scene::EnsureEntityGUID(scene, e));
        const NameComponent* n = scene.names.GetComponent(e);
        c.putString("name", n != nullptr && !n->name.empty() ? n->name : "Camera " + std::to_string(e));
        cams.add(std::move(c));
    }
    header.put("cameras", std::move(cams));

    // the scene with its resources' bytes inside (the engine's own .wiscene serialization)
    const wi::resourcemanager::Mode previous = wi::resourcemanager::GetMode();
    wi::resourcemanager::SetMode(wi::resourcemanager::Mode::EMBED_FILE_DATA);
    wi::Archive archive;
    scene.Serialize(archive);
    wi::resourcemanager::SetMode(previous);
    wi::vector<uint8_t> bytes;
    archive.WriteData(bytes);
    std::vector<uint8_t> blob(bytes.begin(), bytes.end());

    std::string err;
    if (!gr3ds::Write(path, header, blob, &err)) {
        if (error) *error = err;
        wi::backlog::post("gr3ds: save failed: " + err, wi::backlog::LogLevel::Error);
        return false;
    }
    g_currentPath = path;
    return true;
}

bool LoadGr3ds (wi::scene::Scene& target, const std::string& path, std::string* error) {
    nbt::Tag header;
    std::vector<uint8_t> blob;
    std::string err;
    if (!gr3ds::Read(path, header, &blob, &err)) {
        if (error) *error = err;
        return false;
    }
    // The engine reads scenes from a file: hand it the blob as a temporary .wiscene.
    std::error_code ec;
    const std::filesystem::path tmp = std::filesystem::temp_directory_path(ec) /
        ("stratary_gr3ds_" + std::to_string(std::hash<std::string>{}(path)) + ".wiscene");
    if (!wi::helper::FileWrite(tmp.u8string(), blob.data(), blob.size())) {
        if (error) *error = "cannot write a temporary scene file";
        return false;
    }
    const wi::resourcemanager::Mode previous = wi::resourcemanager::GetMode();
    // keep the bytes of embedded resources, so the next save can embed them again
    wi::resourcemanager::SetMode(wi::resourcemanager::Mode::ALLOW_RETAIN_FILEDATA);
    wi::scene::LoadModel(target, tmp.u8string(), XMMatrixIdentity(), false);
    wi::resourcemanager::SetMode(previous);
    std::filesystem::remove(tmp, ec);

    ScenarioSet set;
    if (const nbt::Tag* s = header.get("scenarios")) set.Load(*s);
    ScenarioPlayer::Get().Reset(target, std::move(set));
    g_currentPath = path;
    g_freshLoad = true;
    return true;
}

} // namespace st::scenario

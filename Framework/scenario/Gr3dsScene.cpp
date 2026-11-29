#include "scenario/Gr3dsScene.h"

#include "io/Gr3ds.h"
#include "SceneManager.h"
#include "scenario/ScenarioPlayer.h"
#include "scene/DayNight.h"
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
    // the day / night state (time of day, clock, weather): part of the scene, so its light is the same every time
    {
        nbt::Tag dn = nbt::Tag::Compound();
        st::DayNight::Get().SaveTo(dn);
        header.put("daynight", std::move(dn));
    }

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
    if (const nbt::Tag* dn = header.get("daynight")) st::DayNight::Get().LoadFrom(*dn);   // the scene's own light
    g_currentPath = path;
    g_freshLoad = true;
    return true;
}

Entity CreateLookAtCamera (wi::scene::Scene& scene, const std::string& name, const XMFLOAT3& p, const XMFLOAT3& target,
                           float fovDeg, float zNear, float zFar) {
    const Entity e = scene.Entity_CreateCamera(name, 1920.0f, 1080.0f, zNear, zFar, XMConvertToRadians(fovDeg));
    TransformComponent* t = scene.transforms.GetComponent(e);
    if (t == nullptr) return wi::ecs::INVALID_ENTITY;
    t->ClearTransform();
    t->Translate(p);
    const XMVECTOR eye = XMLoadFloat3(&p);
    const XMVECTOR f = XMVector3Normalize(XMVectorSubtract(XMLoadFloat3(&target), eye));
    XMVECTOR r = XMVector3Cross(XMVectorSet(0, 1, 0, 0), f);
    if (XMVectorGetX(XMVector3LengthSq(r)) < 1e-8f) r = XMVectorSet(1, 0, 0, 0);
    r = XMVector3Normalize(r);
    const XMVECTOR u = XMVector3Cross(f, r);
    XMMATRIX basis = XMMatrixIdentity();
    basis.r[0] = r;
    basis.r[1] = u;
    basis.r[2] = f;
    XMStoreFloat4(&t->rotation_local, XMQuaternionNormalize(XMQuaternionRotationMatrix(basis)));
    t->SetDirty();
    wi::scene::EnsureEntityGUID(scene, e);
    return e;
}

namespace {
struct Creating {
    std::string path;     // the .gr3ds being made ("" none)
    std::string name;     // the scene NewScene gave it
    int phase = 0;        // 1 loading the empty scene, 2 done
} g_creating;
}

bool CreateGr3dsStep (SceneManager& sm, const std::string& path, std::string* status) {
    if (g_creating.path != path) {
        g_creating = Creating{};
        g_creating.path = path;
        const std::string stem = wi::helper::RemoveExtension(wi::helper::GetFileNameFromPath(path));
        g_creating.name = sm.NewScene(stem.empty() ? std::string("Scene") : stem, true);
        g_creating.phase = 1;
        if (status) *status = "making a new scene";
        return true;
    }
    if (g_creating.phase != 1) return false;
    if (sm.HasPendingLoad() || sm.CurrentName() != g_creating.name) {
        if (status) *status = "making a new scene";
        return true;
    }
    // the empty scene is up: steady afternoon light (the clock stopped: animation needs the same light every frame),
    //	a camera, a scenario cut to it, saved
    wi::scene::Scene& scene = wi::scene::GetScene();
    st::DayNight::Get().settings.timeOfDay = 14.0f;
    st::DayNight::Get().settings.running = false;
    const Entity cam = CreateLookAtCamera(scene, "Camera 1", XMFLOAT3(0, 2, -8), XMFLOAT3(0, 1, 0));
    ScenarioSet set;
    Scenario sc;
    sc.name = "Scenario";
    sc.duration = 10.0;
    sc.fps = 30.0;
    if (cam != wi::ecs::INVALID_ENTITY) {
        Track& cuts = sc.FindOrAdd(TrackType::CameraCuts, "", "Camera Cuts");
        cuts.cuts.push_back({ 0.0, wi::scene::EnsureEntityGUID(scene, cam) });
    }
    set.items.push_back(sc);
    ScenarioPlayer::Get().Reset(scene, std::move(set));
    ScenarioPlayer::Get().SetActive(scene, "Scenario");
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(path).parent_path(), ec);
    std::string err;
    const bool ok = SaveGr3ds(scene, path, &err);
    g_creating.phase = 2;
    if (status) *status = ok ? "new scene saved" : "new scene not saved: " + err;
    wi::backlog::post(ok ? "gr3ds: new scene " + path : "gr3ds: new scene NOT saved: " + err);
    return false;
}

} // namespace st::scenario

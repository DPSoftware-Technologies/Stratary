#include "scene/CameraManager.h"

#include <algorithm>
#include <vector>

using wi::ecs::Entity;
using wi::ecs::INVALID_ENTITY;
using namespace wi::scene;

namespace st {

namespace {

struct HeldLens {
    bool held = false;
    float fov = 0.0f, zNear = 0.0f, zFar = 0.0f, focus = 0.0f, aperture = 0.0f;
} heldLens;

Entity cameraOverride = INVALID_ENTITY;

struct Candidate {
    Entity entity = INVALID_ENTITY;
    GameCameraComponent* camera = nullptr;
    int priority = 0;
};

// Every enabled, usable camera component. Metadata is read rather than the fields: a component
//	that has never started (Edit mode) has not bound them yet.
std::vector<Candidate> Cameras (Scene& scene) {
    std::vector<Candidate> out;
    for (auto& kv : scene.nativeComponents.instances) {
        for (auto& inst : kv.second) {
            if (!inst.component || !CameraManager::IsGameCameraName(inst.name)) continue;
            auto* camera = static_cast<GameCameraComponent*>(inst.component.get());
            if (!camera->IsEnabled() || !camera->Usable()) continue;
            out.push_back({ kv.first, camera, camera->GetInt("priority", camera->priority) });
        }
    }
    std::sort(out.begin(), out.end(), [](const Candidate& a, const Candidate& b) {
        return a.entity != b.entity ? a.entity < b.entity : a.camera->localID < b.camera->localID;
    });
    return out;
}

// The LocalID of the first camera component named in an entity's metadata, or -1.
int CameraLocalID (const MetadataComponent& meta) {
    for (int id = 0; id < 64; ++id) {
        const std::string key = "NCI_" + std::to_string(id);
        if (meta.string_values.has(key) && CameraManager::IsGameCameraName(meta.string_values.get(key)))
            return id;
    }
    return -1;
}

// The highest priority any OTHER camera component in the scene asks for.
bool HighestOtherPriority (const Scene& scene, Entity self, int selfID, int& out) {
    bool any = false;
    for (size_t i = 0; i < scene.metadatas.GetCount(); ++i) {
        const Entity e = scene.metadatas.GetEntity(i);
        const MetadataComponent& meta = scene.metadatas[i];
        for (int id = 0; id < 64; ++id) {
            if (e == self && id == selfID) continue;
            const std::string key = "NCI_" + std::to_string(id);
            if (!meta.string_values.has(key) || !CameraManager::IsGameCameraName(meta.string_values.get(key)))
                continue;
            const std::string pkey = "NCA_" + std::to_string(id) + "_priority";
            const int priority = meta.int_values.has(pkey) ? meta.int_values.get(pkey) : 0;
            out = any ? std::max(out, priority) : priority;
            any = true;
        }
    }
    return any;
}

} // namespace

void CameraManager::HoldLens () {
    if (heldLens.held) return;
    const CameraComponent& c = GetCamera();
    heldLens = { true, c.fov, c.zNearP, c.zFarP, c.focal_length, c.aperture_size };
}

void CameraManager::RestoreLens () {
    if (!heldLens.held) return;
    CameraComponent& c = GetCamera();
    c.fov = heldLens.fov;
    c.zNearP = heldLens.zNear;
    c.zFarP = heldLens.zFar;
    c.focal_length = heldLens.focus;
    c.aperture_size = heldLens.aperture;
    c.UpdateCamera();
    heldLens.held = false;
}

bool CameraManager::IsGameCameraName (const std::string& componentName) {
    return componentName == "stMainCamera" || componentName == "stChaseCamera";
}

void CameraManager::SetOverride (Entity entity) {
    if (entity == cameraOverride) return;
    if (entity == INVALID_ENTITY) RestoreLens();
    cameraOverride = entity;
}

Entity CameraManager::Override () {
    return cameraOverride;
}

namespace {
// the world transform of `entity` as a camera transform (+Z forward, +Y up, unscaled)
bool EntityCameraTransform (Scene& scene, Entity entity, TransformComponent& cam) {
    const TransformComponent* t = scene.transforms.GetComponent(entity);
    if (t == nullptr) return false;

    const XMMATRIX W = XMLoadFloat4x4(&t->world);
    XMVECTOR fwd = XMVector3TransformNormal(XMVectorSet(0, 0, 1, 0), W);
    XMVECTOR up = XMVector3TransformNormal(XMVectorSet(0, 1, 0, 0), W);
    if (XMVectorGetX(XMVector3LengthSq(fwd)) < 1e-12f) return false;
    fwd = XMVector3Normalize(fwd);
    up = XMVectorSubtract(up, XMVectorScale(fwd, XMVectorGetX(XMVector3Dot(up, fwd))));
    if (XMVectorGetX(XMVector3LengthSq(up)) < 1e-12f) {
        up = XMVector3Cross(fwd, XMVectorSet(1, 0, 0, 0));
        if (XMVectorGetX(XMVector3LengthSq(up)) < 1e-12f) up = XMVector3Cross(fwd, XMVectorSet(0, 0, 1, 0));
    }
    up = XMVector3Normalize(up);
    const XMVECTOR right = XMVector3Cross(up, fwd);   // left-handed: up x forward = right

    XMMATRIX basis = XMMatrixIdentity();
    basis.r[0] = right;
    basis.r[1] = up;
    basis.r[2] = fwd;
    XMStoreFloat4(&cam.rotation_local, XMQuaternionNormalize(XMQuaternionRotationMatrix(basis)));
    const XMFLOAT3 p = t->GetPosition();
    cam.SetWorldPosition(p.x, p.y, p.z);
    cam.SetDirty();
    cam.UpdateTransform();

    return true;
}
} // namespace

bool CameraManager::CameraFromEntity (Scene& scene, Entity entity, CameraComponent& camera) {
    TransformComponent cam;
    if (!EntityCameraTransform(scene, entity, cam)) return false;
    if (const CameraComponent* lens = scene.cameras.GetComponent(entity)) {
        camera.fov = lens->fov;
        camera.zNearP = lens->zNearP;
        camera.zFarP = lens->zFarP;
        camera.focal_length = lens->focal_length;
        camera.aperture_size = lens->aperture_size;
    }
    camera.SetCustomProjectionEnabled(false);
    camera.SetOrtho(false);
    camera.TransformCamera(cam);
    camera.UpdateCamera();
    return true;
}

bool CameraManager::DriveFromEntity (Scene& scene, Entity entity) {
    if (!scene.transforms.Contains(entity)) return false;
    HoldLens();
    return CameraFromEntity(scene, entity, wi::scene::GetCamera());
}

GameCameraComponent* CameraManager::Main (Scene& scene) {
    if (cameraOverride != INVALID_ENTITY) return nullptr;
    GameCameraComponent* best = nullptr;
    int bestPriority = 0;
    // Sorted by entity, so "strictly greater" keeps the lower id on a tie.
    for (const Candidate& c : Cameras(scene)) {
        if (best == nullptr || c.priority > bestPriority) {
            best = c.camera;
            bestPriority = c.priority;
        }
    }
    return best;
}

Entity CameraManager::MainEntity (Scene& scene) {
    const GameCameraComponent* main = Main(scene);
    return main != nullptr ? main->entity : INVALID_ENTITY;
}

bool CameraManager::SetMain (Scene& scene, Entity entity) {
    if (entity == INVALID_ENTITY) return false;
    const MetadataComponent* existing = scene.metadatas.GetComponent(entity);
    int id = existing != nullptr ? CameraLocalID(*existing) : -1;
    if (id < 0) id = AttachNativeComponent(scene, entity, "stMainCamera");
    if (id < 0) return false;
    MetadataComponent* meta = scene.metadatas.GetComponent(entity);
    if (meta == nullptr) return false;

    const std::string arg = "NCA_" + std::to_string(id) + "_";
    const int current = meta->int_values.has(arg + "priority") ? meta->int_values.get(arg + "priority") : 0;
    int other = 0;
    const int priority = HighestOtherPriority(scene, entity, id, other) ? std::max(current, other + 1) : current;
    meta->int_values.set(arg + "priority", priority);
    meta->bool_values.set("NCE_" + std::to_string(id), true);

    // A live instance bound its fields at Start and does not read the metadata again.
    auto it = scene.nativeComponents.instances.find(entity);
    if (it != scene.nativeComponents.instances.end()) {
        for (auto& inst : it->second) {
            if (!inst.component || inst.localID != id || !IsGameCameraName(inst.name)) continue;
            auto* camera = static_cast<GameCameraComponent*>(inst.component.get());
            camera->priority = priority;
            camera->MakeUsable();
        }
    }
    return true;
}

Entity CameraManager::Next (Scene& scene) {
    const std::vector<Candidate> cameras = Cameras(scene);
    if (cameras.empty()) return INVALID_ENTITY;
    const GameCameraComponent* main = Main(scene);
    size_t at = 0;
    for (size_t i = 0; i < cameras.size(); ++i)
        if (cameras[i].camera == main) at = i;
    const Entity next = cameras[(at + 1) % cameras.size()].entity;
    SetMain(scene, next);
    return next;
}

bool CameraManager::XRHeadRotation (Scene& scene) {
    const GameCameraComponent* main = Main(scene);
    return main == nullptr || main->GetBool("xrHeadRotation", main->xrHeadRotation);
}

bool CameraManager::XRHeadPosition (Scene& scene) {
    const GameCameraComponent* main = Main(scene);
    return main == nullptr || main->GetBool("xrHeadPosition", main->xrHeadPosition);
}

bool CameraManager::XRUseFov (Scene& scene) {
    const GameCameraComponent* main = Main(scene);
    return main != nullptr && main->GetBool("xrUseFov", main->xrUseFov);
}

bool CameraManager::XRDepthOfField (Scene& scene) {
    const GameCameraComponent* main = Main(scene);
    return main != nullptr && main->GetBool("xrDepthOfField", main->xrDepthOfField);
}

} // namespace st

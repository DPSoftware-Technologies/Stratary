// VR native components on top of st::xr::XRSystem (OpenXR). Both do nothing without a
// running session, so a scene that carries them still plays on a flat screen.
//
//   "oxrHead"        the headset: position and rotation (seat space). With NCA_applyToObject
//                    its entity takes them, on top of the pose it had at Start, and
//                    everything under it follows - a head bone, a turret, a camera rig.
//                    Off, nothing moves: C++ reads Pose() (XRComponents.h), Taipan
//                    XR.HeadPosition(obj) etc, and does what it likes with it.
//                    NCA_posX / posY / posZ and NCA_yaw / pitch / roll pick the axes.
//
//   "oxrController"  puts its entity where a hand controller is, every frame (LateUpdate, after
//                    the cameras have moved). Children follow: attach a hand model, a tool, a
//                    weapon. NCA_hand 0 left / 1 right, NCA_pose 0 aim / 1 grip,
//                    NCA_space 0 Seat (local to the parent - put the entity under the seat /
//                    cockpit the player sits in) / 1 Camera (in the world where the VR view is:
//                    the game camera + XRSystem::SeatToWorld), NCA_showModel = a small stand-in
//                    box until the game gives it a real model. Hidden while the controller is
//                    not tracked.
//
// Input values (trigger, buttons, stick) are XRSystem::Controller(hand) or the action-map
// source Source::XRController; these components only place things.

#include "xr/XRSystem.h"
#include "xr/XRComponents.h"

#include "stNativeComponent.h"
#include "wiScene.h"

#include <algorithm>

using namespace wi::scene;

namespace st::xr {

namespace {

// Writes a WORLD matrix into an entity's local TRS, through its parent if it has one.
void SetWorld (Scene& scene, wi::ecs::Entity e, const XMMATRIX& world) {
    TransformComponent* t = scene.transforms.GetComponent(e);
    if (t == nullptr) return;
    XMMATRIX local = world;
    if (const HierarchyComponent* h = scene.hierarchy.GetComponent(e))
        if (const TransformComponent* pt = scene.transforms.GetComponent(h->parentID))
            local = world * XMMatrixInverse(nullptr, XMLoadFloat4x4(&pt->world));
    XMVECTOR S, R, T;
    if (!XMMatrixDecompose(&S, &R, &T, local)) return;
    XMStoreFloat3(&t->translation_local, T);
    XMStoreFloat4(&t->rotation_local, R);
    t->SetDirty();
    t->UpdateTransform();
}

// A head rotation as the engine builds one (roll, then pitch, then yaw:
//	XMQuaternionRotationRollPitchYaw), so putting all three back gives q. Radians:
//	x pitch, y yaw, z roll.
XMFLOAT3 SplitAngles (FXMVECTOR q) {
    XMFLOAT3 f;
    XMStoreFloat3(&f, XMVector3Rotate(XMVectorSet(0, 0, 1, 0), q));
    const float yaw = std::atan2(f.x, f.z);
    const float pitch = -std::asin(std::clamp(f.y, -1.0f, 1.0f));
    // What is left once yaw and pitch are undone is the roll about the look direction.
    const XMVECTOR rest = XMQuaternionMultiply(q, XMQuaternionConjugate(XMQuaternionRotationRollPitchYaw(pitch, yaw, 0.0f)));
    float roll = 2.0f * std::atan2(XMVectorGetZ(rest), XMVectorGetW(rest));
    if (roll > XM_PI) roll -= XM_2PI;      // q and -q are the same rotation
    if (roll < -XM_PI) roll += XM_2PI;
    return XMFLOAT3(pitch, yaw, roll);
}

XMFLOAT3 Degrees (const XMFLOAT3& r) {
    return XMFLOAT3(XMConvertToDegrees(r.x), XMConvertToDegrees(r.y), XMConvertToDegrees(r.z));
}

} // namespace

// ---------------------------------------------------------------------------- oxrHead ---

XRHeadPose ReadHead () {
    XRHeadPose pose;
    const XRHead& head = XRSystem::Get().Head();
    if (!XRSystem::Get().IsRunning() || !head.valid) return pose;
    pose.valid = true;
    pose.position = head.position;
    pose.rotation = head.orientation;
    pose.angles = Degrees(SplitAngles(XMLoadFloat4(&head.orientation)));
    return pose;
}

void XRHeadComponent::Start () {
    Bind(applyToObject, "applyToObject");
    Bind(posX, "posX");
    Bind(posY, "posY");
    Bind(posZ, "posZ");
    Bind(yaw, "yaw");
    Bind(pitch, "pitch");
    Bind(roll, "roll");
    Bind(active, "active");
    if (const TransformComponent* t = GetComponent<TransformComponent>()) {
        restPosition_ = t->translation_local;
        restRotation_ = t->rotation_local;
        restWorld_[0] = t->GetWorldPositionX();
        restWorld_[1] = t->GetWorldPositionY();
        restWorld_[2] = t->GetWorldPositionZ();
    }
}

// A large-world root keeps an absolute position and rebuilds translation_local from it, so
//	writing translation_local there would be undone by the next transform update.
void XRHeadComponent::Place (TransformComponent& t, const XMFLOAT3& offset) const {
    if (t.IsLargeWorld() && scene != nullptr && !scene->hierarchy.Contains(entity)) {
        t.SetWorldPosition(restWorld_[0] + offset.x, restWorld_[1] + offset.y, restWorld_[2] + offset.z);
    } else {
        t.translation_local = XMFLOAT3(restPosition_.x + offset.x, restPosition_.y + offset.y, restPosition_.z + offset.z);
        t.SetDirty();
    }
}

// Compute, not Update: whoever reads Pose() in their Update gets this frame's head.
void XRHeadComponent::Compute (float /*dt*/) {
    // Metadata, not just the Start values: scripts write it while the game runs.
    applyToObject = GetBool("applyToObject", applyToObject);
    posX = GetBool("posX", posX);
    posY = GetBool("posY", posY);
    posZ = GetBool("posZ", posZ);
    yaw = GetBool("yaw", yaw);
    pitch = GetBool("pitch", pitch);
    roll = GetBool("roll", roll);
    active = GetBool("active", active);

    pose_ = XRHeadPose();
    const XRHeadPose head = ReadHead();
    if (!active || !head.valid) return;
    pose_.valid = true;
    pose_.position = XMFLOAT3(posX ? head.position.x : 0.0f, posY ? head.position.y : 0.0f, posZ ? head.position.z : 0.0f);
    XMFLOAT3 a = SplitAngles(XMLoadFloat4(&head.rotation));
    if (!pitch) a.x = 0.0f;
    if (!yaw) a.y = 0.0f;
    if (!roll) a.z = 0.0f;
    pose_.angles = Degrees(a);
    if (yaw && pitch && roll) pose_.rotation = head.rotation;   // untouched: no gimbal trouble
    else XMStoreFloat4(&pose_.rotation, XMQuaternionRotationRollPitchYaw(a.x, a.y, a.z));
}

// Update, not LateUpdate: the hierarchy pass that follows moves the children this frame.
void XRHeadComponent::Update (float /*dt*/) {
    TransformComponent* t = GetComponent<TransformComponent>();
    if (t == nullptr) return;
    // A part we are not driving is left alone, so a script can own it; one we stop driving
    //	goes back to rest once.
    const bool drivePosition = applyToObject && (posX || posY || posZ);
    const bool driveRotation = applyToObject && (yaw || pitch || roll);
    if (drivePosition) Place(*t, pose_.position);
    else if (movedPosition_) Place(*t, XMFLOAT3(0, 0, 0));
    if (driveRotation) {
        XMStoreFloat4(&t->rotation_local, XMQuaternionMultiply(XMLoadFloat4(&restRotation_), XMLoadFloat4(&pose_.rotation)));
        t->SetDirty();
    } else if (movedRotation_) {
        t->rotation_local = restRotation_;
        t->SetDirty();
    }
    movedPosition_ = drivePosition;
    movedRotation_ = driveRotation;
}

void XRHeadComponent::Destroy () {
    TransformComponent* t = GetComponent<TransformComponent>();
    if (t == nullptr) return;
    if (movedPosition_) Place(*t, XMFLOAT3(0, 0, 0));
    if (movedRotation_) {
        t->rotation_local = restRotation_;
        t->SetDirty();
    }
    movedPosition_ = movedRotation_ = false;
}

void XRHeadComponent::DescribeParams (wi::vector<NativeParam>& out) {
    out.push_back(NativeParam::Bool("applyToObject", &applyToObject,
        "Apply to current object. Off: nothing moves, code and scripts read the head"));
    out.push_back(NativeParam::Bool("posX", &posX, "head left / right", "Position"));
    out.push_back(NativeParam::Bool("posY", &posY, "head up / down", "Position"));
    out.push_back(NativeParam::Bool("posZ", &posZ, "head forward / back", "Position"));
    out.push_back(NativeParam::Bool("yaw", &yaw, "turn left / right", "Rotation"));
    out.push_back(NativeParam::Bool("pitch", &pitch, "look up / down", "Rotation"));
    out.push_back(NativeParam::Bool("roll", &roll, "tilt the head sideways", "Rotation"));
    out.push_back(NativeParam::Bool("active", &active));
}

void MigrateXRComponents (Scene& scene) {
    for (size_t i = 0; i < scene.metadatas.GetCount(); ++i) {
        MetadataComponent& meta = scene.metadatas[i];
        for (int id = 0; id < 64; ++id) {
            const std::string key = "NCI_" + std::to_string(id);
            if (!meta.string_values.has(key) || meta.string_values.get(key) != "oxrRotator") continue;
            meta.string_values.set(key, "oxrHead");
            const std::string arg = "NCA_" + std::to_string(id) + "_";
            for (const char* name : { "posX", "posY", "posZ" })
                if (!meta.bool_values.has(arg + name)) meta.bool_values.set(arg + name, false);
            // The oldest form: axes 0 Full, 1 Yaw only, 2 Yaw + pitch.
            if (meta.int_values.has(arg + "axes")) {
                const int axes = meta.int_values.get(arg + "axes");
                if (!meta.bool_values.has(arg + "pitch")) meta.bool_values.set(arg + "pitch", axes != 1);
                if (!meta.bool_values.has(arg + "roll")) meta.bool_values.set(arg + "roll", axes == 0);
                meta.int_values.erase(arg + "axes");
            }
        }
    }
}

// --------------------------------------------------------------------- oxrController ---

struct XRControllerComponent : NativeComponent {
    ST_NATIVE_COMPONENT_MAIN_THREAD()

    int   hand = 1;           // 0 left, 1 right
    int   pose = 0;           // 0 aim, 1 grip
    int   space = 0;          // 0 Seat (local to the parent), 1 Camera (world, at the VR view)
    bool  showModel = true;
    float modelSize = 1.0f;

    void Start () override {
        Bind(hand, "hand");
        Bind(pose, "pose");
        Bind(space, "space");
        Bind(showModel, "showModel");
        Bind(modelSize, "modelSize");
    }

    void LateUpdate (float /*dt*/) override {
        if (scene == nullptr) return;
        const XRController& c = XRSystem::Get().Controller(std::clamp(hand, 0, 1));
        const bool tracked = c.active && (pose == 1 ? c.gripValid : c.poseValid);
        UpdateModel(tracked);
        if (!tracked) return;

        const XMFLOAT3& p = pose == 1 ? c.gripPosition : c.position;
        const XMFLOAT4& r = pose == 1 ? c.gripOrientation : c.orientation;
        const XMMATRIX seatPose = XMMatrixRotationQuaternion(XMLoadFloat4(&r)) * XMMatrixTranslation(p.x, p.y, p.z);
        if (space == 1) {
            SetWorld(*scene, entity, seatPose * XRSystem::Get().SeatToWorld(GetCamera()));
        } else if (TransformComponent* t = GetComponent<TransformComponent>()) {
            t->translation_local = p;
            t->rotation_local = r;
            t->SetDirty();
            t->UpdateTransform();
        }
    }

    void Destroy () override {
        if (model_ != wi::ecs::INVALID_ENTITY && scene != nullptr) scene->Entity_Remove(model_);
        model_ = wi::ecs::INVALID_ENTITY;
    }

    void DescribeParams (wi::vector<NativeParam>& out) override {
        out.push_back(NativeParam::Enum("hand", &hand, "Left\0Right\0\0"));
        out.push_back(NativeParam::Enum("pose", &pose, "Aim\0Grip\0\0"));
        out.push_back(NativeParam::Enum("space", &space, "Seat (parent)\0Camera (world)\0\0"));
        out.push_back(NativeParam::Bool("showModel", &showModel, "a stand-in box until the game attaches a hand model"));
        out.push_back(NativeParam::Float("modelSize", &modelSize, 0.2f, 5.0f));
    }

private:
    // A small box along the pointing direction: 4 x 4 x 14 cm, the size of a wand.
    void UpdateModel (bool tracked) {
        if (showModel && model_ == wi::ecs::INVALID_ENTITY && scene != nullptr) {
            model_ = scene->Entity_CreateCube("oxrControllerModel");
            if (TransformComponent* t = scene->transforms.GetComponent(model_)) {
                t->scale_local = XMFLOAT3(0.02f * modelSize, 0.02f * modelSize, 0.07f * modelSize);
                t->translation_local = XMFLOAT3(0, 0, 0.03f * modelSize);
                t->SetDirty();
            }
            scene->Component_Attach(model_, entity, false);
        }
        if (model_ != wi::ecs::INVALID_ENTITY && scene != nullptr)
            if (ObjectComponent* o = scene->objects.GetComponent(model_)) o->SetRenderable(showModel && tracked);
    }

    wi::ecs::Entity model_ = wi::ecs::INVALID_ENTITY;
};

} // namespace st::xr

using StXRHeadComponent = st::xr::XRHeadComponent;
using StXRControllerComponent = st::xr::XRControllerComponent;
ST_REGISTER_FRAMEWORK_COMPONENT_AS(StXRHeadComponent, "oxrHead", "XR")
ST_REGISTER_FRAMEWORK_COMPONENT_AS(StXRControllerComponent, "oxrController", "XR")

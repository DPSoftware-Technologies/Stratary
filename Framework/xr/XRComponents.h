#pragma once
// The VR native component other code talks to: "oxrHead" (see XRComponents.cpp).
//
// From C++ (another native component on the same entity, or any entity):
//     if (auto* head = GetComponent<st::xr::XRHeadComponent>()) {
//         const st::xr::XRHeadPose& pose = head->Pose();   // read in Update / LateUpdate
//     }
// st::xr::ReadHead() is the same without a component: the raw headset, every axis.
// Taipan: XR.HeadPosition() / HeadRotation() / HeadAngles(), each taking an optional
// GameObject with an oxrHead to get that component's filtered values.
//
// Everything is in SEAT space: relative to where the head was when last recentred (F9).

#include "stNativeComponent.h"
#include "wiScene.h"

namespace st::xr {

struct XRHeadPose {
    bool valid = false;                                    // a headset is tracking
    XMFLOAT3 position = XMFLOAT3(0, 0, 0);                 // metres: +x right, +y up, +z forward
    XMFLOAT4 rotation = XMFLOAT4(0, 0, 0, 1);
    // Degrees, signed, the same axes as Transform.eulerAngles: x pitch (+ looks DOWN),
    //	y yaw (+ turns right), z roll (+ tilts LEFT).
    XMFLOAT3 angles = XMFLOAT3(0, 0, 0);
};

// The headset now. Zero and not valid without a running session.
XRHeadPose ReadHead ();

struct XRHeadComponent : wi::scene::NativeComponent {
    ST_NATIVE_COMPONENT_MAIN_THREAD()

    // All read every frame from the metadata, so a script can switch them with SetBool.
    bool applyToObject = true;   // move / turn this entity; off = only publish Pose()
    bool posX = true, posY = true, posZ = true;
    bool yaw = true, pitch = true, roll = true;
    bool active = true;

    // This frame's head with the unticked axes zeroed. Computed in Compute, so every
    //	component's Update / LateUpdate sees this frame's value.
    const XRHeadPose& Pose () const { return pose_; }

    void Start () override;
    void Compute (float dt) override;
    void Update (float dt) override;
    void Destroy () override;
    void DescribeParams (wi::vector<NativeParam>& out) override;

private:
    // Rest position plus `offset`, in whichever field is this entity's truth.
    void Place (wi::scene::TransformComponent& t, const XMFLOAT3& offset) const;

    XRHeadPose pose_;
    XMFLOAT3 restPosition_ = XMFLOAT3(0, 0, 0);       // local, for a child
    double restWorld_[3] = { 0.0, 0.0, 0.0 };         // absolute, for a large-world root
    XMFLOAT4 restRotation_ = XMFLOAT4(0, 0, 0, 1);
    bool movedPosition_ = false;   // the entity is away from rest because of us
    bool movedRotation_ = false;
};

// Maps saved with the earlier "oxrRotator" (rotation only): rename it to oxrHead with the
// position axes off. Called after a scene loads.
void MigrateXRComponents (wi::scene::Scene& scene);

} // namespace st::xr

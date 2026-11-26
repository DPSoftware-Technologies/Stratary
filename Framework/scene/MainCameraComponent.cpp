// The "stMainCamera" native component - Unity's "MainCamera": the game view looks through
// the entity it is on.
//
//     NCI_0 = "stMainCamera"   NCA_0_priority = 0
//
// Put it on a camera the map already carries (a drone's onboard camera, a cockpit view, a
// fixed security camera) and that camera IS the game camera while the scene runs - saved
// with the map, no code, no second camera rig to keep in step with the model. The lens
// (fov, near/far, focal length, aperture) comes from the entity's CameraComponent when it
// has one; an entity without one still works, with the defaults below.
//
// The view follows the entity's WORLD MATRIX, re-orthonormalised: +Z is where it looks and
// +Y is up. Imported rigs often hang the camera under a non-uniformly scaled or mirrored
// node, which leaves a skewed matrix whose axes are neither unit length nor square to each
// other - Gram-Schmidt on forward then up turns that back into a camera, where a plain
// decompose would tilt or roll the view.
//
// Which one drives the camera is st::CameraManager's call (scene/CameraManager.h): the enabled
// camera component with the highest `priority`, stMainCamera and stChaseCamera alike. Switch
// with CameraManager::SetMain (inspector button, Taipan Camera.SetMain).
// It runs in LateUpdate, after physics and the hierarchy, so a camera riding a simulated
// body sees this frame's pose rather than the previous step's.
//
// Like stChaseCamera it also carries the audio LISTENER: spatial sound is rendered for a
// collector, and without one nothing 3D is heard from anywhere.

#include "stNativeComponent.h"
#include "scene/CameraManager.h"

#include "stAudioEngine.h"

#include "wiScene.h"
#include "imgui.h"

#include <cmath>

using namespace wi::scene;

namespace st {

struct MainCameraComponent : st::GameCameraComponent {
    ST_NATIVE_COMPONENT_MAIN_THREAD()

    bool  useLens  = true;       // take fov / near / far from the entity's CameraComponent
    float fovDeg   = 60.0f;      // used when there is no CameraComponent (or useLens is off)
    float zNear    = 0.05f;
    float zFar     = 5000.0f;

    void Start () override {
        BindGameCamera();
        Bind(useLens, "useLens");
        Bind(fovDeg, "fov");
        Bind(zNear, "near");
        Bind(zFar, "far");
    }

    void LateUpdate (float /*sceneDt*/) override {
        GameCameraComponent* main = scene != nullptr ? CameraManager::Main(*scene) : nullptr;
        if (scene == nullptr || main != this) {
            // Handing over to something that does not set a lens of its own.
            if (driving_ && (main == nullptr || main->componentName != "stMainCamera")) CameraManager::RestoreLens();
            driving_ = false;
            ReleaseListener();   // one pair of ears: only the main camera has them
            return;
        }
        const TransformComponent* t = scene->transforms.GetComponent(entity);
        if (t == nullptr) return;

        const XMMATRIX W = XMLoadFloat4x4(&t->world);
        XMVECTOR fwd = XMVector3TransformNormal(XMVectorSet(0, 0, 1, 0), W);
        XMVECTOR up = XMVector3TransformNormal(XMVectorSet(0, 1, 0, 0), W);
        if (XMVectorGetX(XMVector3LengthSq(fwd)) < 1e-12f) return;   // scaled to nothing
        fwd = XMVector3Normalize(fwd);
        up = XMVectorSubtract(up, XMVectorScale(fwd, XMVectorGetX(XMVector3Dot(up, fwd))));
        if (XMVectorGetX(XMVector3LengthSq(up)) < 1e-12f) {
            // Up collapsed onto forward: pick any perpendicular rather than drop the frame.
            up = XMVector3Cross(fwd, XMVectorSet(1, 0, 0, 0));
            if (XMVectorGetX(XMVector3LengthSq(up)) < 1e-12f) up = XMVector3Cross(fwd, XMVectorSet(0, 0, 1, 0));
        }
        up = XMVector3Normalize(up);
        const XMVECTOR right = XMVector3Cross(up, fwd);   // left-handed: up x forward = right

        XMMATRIX basis = XMMatrixIdentity();
        basis.r[0] = right;
        basis.r[1] = up;
        basis.r[2] = fwd;
        TransformComponent cam;
        XMStoreFloat4(&cam.rotation_local, XMQuaternionNormalize(XMQuaternionRotationMatrix(basis)));
        const XMFLOAT3 p = t->GetPosition();
        cam.SetWorldPosition(p.x, p.y, p.z);
        cam.SetDirty();
        cam.UpdateTransform();

        CameraManager::HoldLens();
        CameraComponent& camera = wi::scene::GetCamera();
        const CameraComponent* lens = useLens ? scene->cameras.GetComponent(entity) : nullptr;
        if (lens != nullptr) {
            camera.fov = lens->fov;
            camera.zNearP = lens->zNearP;
            camera.zFarP = lens->zFarP;
            camera.focal_length = lens->focal_length;
            camera.aperture_size = lens->aperture_size;
        } else {
            fovDeg = GetFloat("fov", fovDeg);   // live: a script may zoom (Camera.SetFov)
            camera.fov = XMConvertToRadians(fovDeg);
            camera.zNearP = zNear;
            camera.zFarP = zFar;
        }
        camera.TransformCamera(cam);
        camera.UpdateCamera();
        driving_ = true;

        UpdateListener(camera);
    }

    void DescribeParams (wi::vector<NativeParam>& out) override {
        out.push_back(NativeParam::Int("priority", &priority, 0, 0, "Highest enabled camera is the main one"));
        out.push_back(NativeParam::Action("Set as main camera",
            [](NativeComponent& c) { CameraManager::SetMain(*c.scene, c.entity); }));
        out.push_back(NativeParam::Bool("xrHeadRotation", &xrHeadRotation,
            "VR: turning your head turns the view. Off = locked to this camera (short use only)"));
        out.push_back(NativeParam::Bool("xrHeadPosition", &xrHeadPosition,
            "VR: moving your head moves the view. Off = head stays at this camera (stereo kept)"));
        out.push_back(NativeParam::Bool("xrUseFov", &xrUseFov,
            "VR: use this camera's field of view (narrow = zoom). Off = the headset's own"));
        out.push_back(NativeParam::Bool("xrDepthOfField", &xrDepthOfField,
            "VR: depth-of-field blur in the headset too (sensor views). Needs Depth of Field on"));
        out.push_back(NativeParam::Bool("useLens", &useLens, "fov / near / far from this entity's Camera component"));
        // The sliders drive the lens IN USE. With useLens and a Camera component that is the
        //	component's: sliders of our own would be moved and silently ignored.
        if (GetBool("useLens", useLens) && scene != nullptr && scene->cameras.Contains(entity)) {
            out.push_back(NativeParam::Live("fov",
                [](NativeComponent& c) { const CameraComponent* l = Lens(c); return l ? XMConvertToDegrees(l->fov) : 0.0f; },
                [](NativeComponent& c, float v) { if (CameraComponent* l = Lens(c)) l->fov = XMConvertToRadians(v); },
                1.0f, 150.0f, nullptr, "Field of view, degrees (the Camera component's)", "Lens"));
            out.push_back(NativeParam::Live("near",
                [](NativeComponent& c) { const CameraComponent* l = Lens(c); return l ? l->zNearP : 0.0f; },
                [](NativeComponent& c, float v) { if (CameraComponent* l = Lens(c)) l->zNearP = v; },
                0.01f, 10.0f, nullptr, nullptr, "Lens"));
            out.push_back(NativeParam::Live("far",
                [](NativeComponent& c) { const CameraComponent* l = Lens(c); return l ? l->zFarP : 0.0f; },
                [](NativeComponent& c, float v) { if (CameraComponent* l = Lens(c)) l->zFarP = v; },
                10.0f, 50000.0f, nullptr, nullptr, "Lens"));
            out.push_back(NativeParam::Live("focus distance",
                [](NativeComponent& c) { const CameraComponent* l = Lens(c); return l ? l->focal_length : 0.0f; },
                [](NativeComponent& c, float v) { if (CameraComponent* l = Lens(c)) l->focal_length = v; },
                0.1f, 200.0f, nullptr, "Metres to what is sharp (needs aperture > 0 and Depth of Field on)", "Lens"));
            out.push_back(NativeParam::Live("aperture",
                [](NativeComponent& c) { const CameraComponent* l = Lens(c); return l ? l->aperture_size : 0.0f; },
                [](NativeComponent& c, float v) { if (CameraComponent* l = Lens(c)) l->aperture_size = v; },
                0.0f, 5.0f, nullptr, "Bigger = more blur away from the focus; 0 = everything sharp", "Lens"));
        } else {
            out.push_back(NativeParam::Float("fov", &fovDeg, 1.0f, 150.0f, "Field of view, degrees", "Lens"));
            out.push_back(NativeParam::Float("near", &zNear, 0.01f, 10.0f, nullptr, "Lens"));
            out.push_back(NativeParam::Float("far", &zFar, 10.0f, 50000.0f, nullptr, "Lens"));
        }
    }

    void DrawDebug () override {
        ImGui::Text("%s", driving_ ? "driving the game camera" : "idle - another camera is main");
        if (useLens && scene != nullptr && !scene->cameras.Contains(entity)) {
            ImGui::TextDisabled("no Camera component here - using the fov below");
        }
    }

    void Destroy () override {
        if (driving_) CameraManager::RestoreLens();
        ReleaseListener();
    }

private:
    static CameraComponent* Lens (NativeComponent& c) {
        return c.scene != nullptr ? c.scene->cameras.GetComponent(c.entity) : nullptr;
    }

    void ReleaseListener () {
        if (listener_ != nullptr) st::audio::AudioEngine::Get().Destroy(listener_);
        listener_ = nullptr;
    }

    void UpdateListener (const CameraComponent& camera) {
        st::audio::AudioEngine& audio = st::audio::AudioEngine::Get();
        if (!audio.IsInitialized()) return;
        if (listener_ == nullptr) listener_ = audio.CreateCollector("main camera listener");
        if (listener_ != nullptr) {
            st::audio::SpatialTransform ears;
            ears.position = camera.Eye;
            ears.forward = camera.At;
            ears.up = camera.Up;
            listener_->SetTransform(ears);
        }
    }

    st::audio::CollectorRef listener_;
    bool driving_ = false;
};

} // namespace st

using StMainCameraComponent = st::MainCameraComponent;
ST_REGISTER_FRAMEWORK_COMPONENT_AS(StMainCameraComponent, "stMainCamera", "Scene")

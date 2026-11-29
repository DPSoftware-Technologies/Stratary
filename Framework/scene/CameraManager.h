#pragma once
// st::CameraManager - which camera is the MAIN one.
//
// Every component that drives the game camera ("stMainCamera", "stChaseCamera") derives from
// st::GameCameraComponent and writes the camera only while the manager says it is main: the
// enabled, usable one with the highest `priority` (ties: lower entity id, then LocalID). So
// two of them in a scene no longer overwrite each other.
//
// SetMain() raises one camera above the others in the scene's METADATA, so the choice is saved
// with the map, undone by Stop like any other Play-mode change, and works in Edit mode, where
// components exist but have never started.
//
// Per camera, two VR switches (both default on):
//   xrHeadRotation  turning your head turns the view. Off: exactly the camera's orientation.
//   xrHeadPosition  leaning / moving your head moves the view. Off: the head stays at the
//                   camera's position.
//   xrUseFov        (default OFF) the headset shows the camera's field of view: a narrow one
//                   zooms. Off: the headset's own, whatever the camera says.
// Eye spacing (stereo) stays either way. A view that does not follow the head is
// comfortable only for short use.
//
// No exceptions, no RTTI.

#include "stNativeComponent.h"
#include "wiScene.h"

#include <string>

namespace st {

struct GameCameraComponent : wi::scene::NativeComponent {
    int  priority = 0;
    bool xrHeadRotation = true;
    bool xrHeadPosition = true;
    bool xrUseFov = false;
    bool xrDepthOfField = false;

    // A camera with its own off switch (stChaseCamera `active`).
    virtual bool Usable () const { return true; }
    // SetMain: switch that off switch back on, field and metadata.
    virtual void MakeUsable () {}

protected:
    void BindGameCamera () {
        Bind(priority, "priority");
        Bind(xrHeadRotation, "xrHeadRotation");
        Bind(xrHeadPosition, "xrHeadPosition");
        Bind(xrUseFov, "xrUseFov");
        Bind(xrDepthOfField, "xrDepthOfField");
    }
};

class CameraManager {
public:
    // An stMainCamera writes its own lens into the game camera. HoldLens() remembers what
    // was there (once); RestoreLens() puts it back when something else takes over, or the
    // next camera (a chase camera sets no fov) would keep a sensor's zoom.
    static void HoldLens ();
    static void RestoreLens ();

    static bool IsGameCameraName (const std::string& componentName);

    // The camera component that drives the game camera, nullptr when the scene has none
    // or while an override (a scenario's Camera Cuts) drives it.
    static GameCameraComponent* Main (wi::scene::Scene& scene);

    // Transient override, never saved: while set, Main() returns nullptr so stMainCamera /
    // stChaseCamera stand down, and whoever set it drives the game camera itself
    // (DriveFromEntity after the scene update). INVALID_ENTITY clears it.
    static void SetOverride (wi::ecs::Entity entity);
    static wi::ecs::Entity Override ();
    // Point the game camera (wi::scene::GetCamera()) through `entity`'s world transform
    // (+Z forward, +Y up, like stMainCamera), with its CameraComponent lens when it has one.
    // False when the entity has no transform.
    static bool DriveFromEntity (wi::scene::Scene& scene, wi::ecs::Entity entity);
    // The same view written into any camera (a live link's own view). Keeps out.width / height.
    static bool CameraFromEntity (wi::scene::Scene& scene, wi::ecs::Entity entity, wi::scene::CameraComponent& out);
    static wi::ecs::Entity MainEntity (wi::scene::Scene& scene);

    // Make the camera on `entity` the main one. An entity without a camera component gets an
    // stMainCamera (it is built on the next frame). False for an invalid entity.
    static bool SetMain (wi::scene::Scene& scene, wi::ecs::Entity entity);

    // Make the camera after the current main one (entity order) main. INVALID_ENTITY if none.
    static wi::ecs::Entity Next (wi::scene::Scene& scene);

    // The main camera's `xrHeadRotation`; true when no camera component is in charge.
    static bool XRHeadRotation (wi::scene::Scene& scene);
    // The same for `xrHeadPosition`.
    static bool XRHeadPosition (wi::scene::Scene& scene);
    // The main camera's `xrUseFov`; false when no camera component is in charge.
    static bool XRUseFov (wi::scene::Scene& scene);
    // The main camera's `xrDepthOfField` (default off): blur in the headset too.
    static bool XRDepthOfField (wi::scene::Scene& scene);
};

} // namespace st

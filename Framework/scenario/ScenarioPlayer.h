#pragma once
// ScenarioPlayer - applies a Scenario (Scenario.h) to the live scene.
//
// One per app (Get()). It holds the open scene's scenarios (loaded from / saved into a .gr3ds
// by io/Gr3ds), which one is active, and its time. Each frame (an st::AppSystem, "scenario"):
//
//   PreUpdate  (before the scene update) - when active and the time moved or a track changed:
//              Evaluate(t) writes transforms, lenses, lights and Activation layer masks, so
//              the scene update builds world matrices from them this frame.
//   Update     (after the scene update) - Camera Cuts: drive the game camera through the cut
//              camera (CameraManager override, so stMainCamera / stChaseCamera stand down).
//
// Time sources: the editor's scrub / transport, Play-mode playback (scene delta), or Garuda
// Redact's LiveLink (scenario time mode: SetTime per requested frame - no physics stepping,
// exact backwards seek).
//
// Preview: the first Evaluate snapshots every bound entity's original transform / lens /
// light / layer mask. StopPreview() puts them back (the editor calls it before saving the
// scene, so animated values never leak into the saved scene, and re-applies after).
//
// Main thread only.

#include "scenario/Scenario.h"

#include "wiECS.h"

#include <string>
#include <unordered_map>
#include <vector>

namespace wi::scene { struct Scene; }

namespace st::scenario {

class ScenarioPlayer {
public:
    static ScenarioPlayer& Get ();

    // the open scene's scenarios (edit freely, then MarkDirty)
    ScenarioSet& Set () { return set_; }
    const ScenarioSet& Set () const { return set_; }
    // replace all (scene opened): stops any preview first
    void Reset (wi::scene::Scene& scene, ScenarioSet set);

    // active scenario (nullptr = none applied)
    Scenario* Active ();
    const std::string& ActiveName () const { return active_; }
    // switches; "" = none (stops preview, restores the scene)
    void SetActive (wi::scene::Scene& scene, const std::string& name);

    double Time () const { return time_; }
    // jump (no events fire)
    void SetTime (double t);
    // play / pause the active scenario at `speed` (events fire while playing forward)
    void Play (bool on) { playing_ = on; }
    bool Playing () const { return playing_; }
    bool loop = false;

    // a track or key changed: evaluate again this frame
    void MarkDirty () { dirty_ = true; }

    // Apply the active scenario at Time() now (also done by the frame hooks).
    void Evaluate (wi::scene::Scene& scene);
    // Put every touched entity back as it was before the first Evaluate; clears the camera
    // override. Evaluate later snapshots again.
    void StopPreview (wi::scene::Scene& scene);
    bool Previewing () const { return previewing_; }

    // the camera the Camera Cuts track gives at Time() (INVALID_ENTITY = none)
    wi::ecs::Entity CutCamera () const { return cutCamera_; }
    // false = cuts are evaluated (CutCamera) but do not drive the game camera
    bool driveCamera = true;

    // frame hooks (ScenarioSystem calls these)
    void PreUpdate (wi::scene::Scene& scene, float realDt);
    void PostUpdate (wi::scene::Scene& scene);

    // GUID -> entity, cached (rebuilt when an entry no longer resolves)
    wi::ecs::Entity Resolve (wi::scene::Scene& scene, const std::string& guid);

    // fill a key from the entity's current values (Record mode). False when the entity lacks
    //	what the track type animates.
    static bool CaptureKey (wi::scene::Scene& scene, wi::ecs::Entity e, TrackType type, Key& out);

    // ---- Simulate & Record: physics -> keys (SCENARIO.md "Recorder")
    // Steps Play mode frame by frame (1 / fps, physics on) for `seconds` while the scenario's other tracks play,
    //	keeps every dynamic rigid body's transform per frame, then stops Play mode (the scene is put back) and writes
    //	one recorded Transform track per body into the active scenario (replacing earlier recordings). From then on
    //	the motion plays like animation: exact, scrubbable, the same in Garuda Redact's export.
    //	Bodies that already have a hand-keyed Transform track are left to it. False (error set) when it cannot start.
    bool StartPhysicsRecording (wi::scene::Scene& scene, double seconds, double fps, std::string* error = nullptr);
    void CancelPhysicsRecording ();
    bool Recording () const { return rec_.on; }
    float RecordingProgress () const { return rec_.total > 0 ? float(rec_.frame) / float(rec_.total) : 0.0f; }
    const std::string& LastRecordingMessage () const { return recMessage_; }

private:
    struct Original {
        bool hasTransform = false;
        float s[3], r[4], t[3];
        double world[3];
        uint32_t flags = 0;
        bool hasLens = false;
        float fov = 0, focal = 0, aperture = 0;
        bool hasLight = false;
        float color[3], intensity = 0;
        bool hasLayer = false;      // had a LayerComponent before (else one was added)
        uint32_t layerMask = ~0u;
        bool touchedLayer = false;
    };
    void Remember (wi::scene::Scene& scene, wi::ecs::Entity e, const std::string& guid, TrackType type);

    struct Rec {
        bool on = false;
        double fps = 30.0;
        int frame = 0;            // frames captured after the start picture
        int total = 0;            // frames to capture
        int64_t lastSceneFrame = -1;
        bool stepAsked = false;
        std::string scenario;
        std::vector<std::string> guids;
        std::vector<std::string> labels;
        std::vector<std::vector<Key>> keys;   // per body
    } rec_;
    std::string recMessage_;
    bool waitEdit_ = false;   // a recording ended: nothing is applied until Play mode has put the scene back
    void RecordCapture (wi::scene::Scene& scene);
    void RecordFinish (wi::scene::Scene& scene, bool keep);

    ScenarioSet set_;
    std::string active_;
    double time_ = 0.0;
    double lastEvaluated_ = -1e300;
    bool playing_ = false;
    bool dirty_ = true;
    bool previewing_ = false;
    wi::ecs::Entity cutCamera_ = wi::ecs::INVALID_ENTITY;
    std::unordered_map<std::string, wi::ecs::Entity> guidCache_;
    // by GUID: Play-mode restore renumbers entities
    std::unordered_map<std::string, Original> originals_;
};

} // namespace st::scenario

#pragma once
// Scenario: a timeline that animates a scene (SCENARIO.md). This file is the PURE model -
// tracks, keys, eases, sampling at a time, NBT save / load - with no engine dependency, so
// tests/scenario_test.cpp links it alone. Applying a scenario to a wi::scene::Scene lives in
// ScenarioPlayer.*.
//
// Time is in seconds (double). Keys snap to the scenario's fps in the editor, but the model
// stores seconds so a scenario keeps its timing when fps changes.
//
// Bindings are EntityGUID strings (MetadataComponent "EntityGUID", see stNativeComponent.h
// EnsureEntityGUID), never entity ids: ids are renumbered on load and by Play-mode restore.
//
// Sampling is a pure function of time: Sample(t) gives the same answer whether the playhead
// came from before or after t. That is what lets Garuda Redact seek backwards exactly.
// Event markers are the one exception: they fire when playback crosses them (EventsBetween).

#include "io/Nbt.h"

#include <cstdint>
#include <string>
#include <vector>

namespace st::scenario {

// a cubic-bezier easing curve (0,0) (x1,y1) (x2,y2) (1,1) at x (0..1), like CSS / After
//	Effects / Garuda Redact's Keyframe::ease. y may leave 0..1 to overshoot.
double EaseAt (const float ease[4], double x);

enum class TrackType : uint8_t {
    Transform  = 0,   // position / rotation / scale keys on an entity
    CameraCuts = 1,   // which camera is the shot when (the scenario has at most one)
    Activation = 2,   // the entity is shown during its bars, hidden elsewhere
    Event      = 3,   // markers that call a Taipan function on an entity's script
    Lens       = 4,   // camera fov / focal length / aperture keys
    Light      = 5,   // light colour / intensity keys
};
const char* TrackTypeName (TrackType t);
// number of float channels in one key of a keyed track (0 for bar / marker tracks)
int  ChannelCount (TrackType t);
bool IsKeyed (TrackType t);

// Transform key channels: position xyz, rotation quaternion xyzw (slerped), scale xyz.
enum TransformChannel { TX = 0, TY, TZ, RX, RY, RZ, RW, SX, SY, SZ, TRANSFORM_CHANNELS };
// Lens key channels.
enum LensChannel { LENS_FOV = 0, LENS_FOCAL, LENS_APERTURE, LENS_CHANNELS };
// Light key channels.
enum LightChannel { LIGHT_R = 0, LIGHT_G, LIGHT_B, LIGHT_INTENSITY, LIGHT_CHANNELS };

struct Key {
    double time = 0.0;
    std::vector<float> v;                         // ChannelCount(track type) values
    float ease[4] = { 0.0f, 0.0f, 1.0f, 1.0f };   // the curve from this key to the next
    bool  hold = false;                           // keep this value until the next key
    bool Linear () const;
};

// Camera Cuts: from `time` until the next cut, `camera` is the shot.
struct Cut {
    double time = 0.0;
    std::string camera;   // EntityGUID of a camera entity
};

// Activation: the entity is on during [start, end).
struct Bar {
    double start = 0.0;
    double end = 1.0;
};

// Event: at `time`, call `function` on the bound entity's script (Track::target).
struct Marker {
    double time = 0.0;
    std::string function;
};

struct Track {
    TrackType type = TrackType::Transform;
    std::string target;     // EntityGUID (empty for Camera Cuts)
    std::string label;      // shown in the editor (the entity name when bound)
    bool muted = false;     // a muted track is not applied
    bool recorded = false;  // Transform keys made by Simulate & Record (one per frame; drawn as a bar)

    std::vector<Key> keys;        // keyed tracks, sorted by time
    std::vector<Cut> cuts;        // Camera Cuts, sorted by time
    std::vector<Bar> bars;        // Activation, sorted by start
    std::vector<Marker> markers;  // Event, sorted by time

    // keyed tracks: the values at t into out[ChannelCount] (flat before the first / after the
    //	last key). Returns false when the track has no keys.
    bool Sample (double t, float* out) const;
    // Activation: on at t?
    bool ActiveAt (double t) const;
    // Camera Cuts: the camera GUID at t (empty before the first cut)
    const std::string* CutAt (double t) const;

    // insert or replace the key at `time` (within 1e-6 s); keeps the list sorted. Returns its index.
    size_t SetKey (const Key& k);
    void   Sort ();
    // the end of the last key / cut / bar / marker
    double End () const;
};

struct Scenario {
    std::string name = "Scenario";
    double duration = 10.0;   // seconds
    double fps = 30.0;        // key snapping and the editor's frame display
    std::vector<Track> tracks;

    Track*       CameraCuts ();
    const Track* CameraCuts () const;
    // the track of `type` bound to `target`, or nullptr
    Track* Find (TrackType type, const std::string& target);
    // ... created (appended) when absent
    Track& FindOrAdd (TrackType type, const std::string& target, const std::string& label);

    // markers crossed going forward from (t0, t1]. One call per played step.
    struct Fired { const Track* track; const Marker* marker; };
    void EventsBetween (double t0, double t1, std::vector<Fired>& out) const;

    // NBT
    nbt::Tag Save () const;
    bool     Load (const nbt::Tag& tag);
};

// A scene's scenarios. Saved as one compound ("scenarios") in a .gr3ds header.
struct ScenarioSet {
    std::vector<Scenario> items;

    Scenario*       Find (const std::string& name);
    const Scenario* Find (const std::string& name) const;
    // a name not used yet: base, base 2, base 3 ...
    std::string UniqueName (const std::string& base) const;

    nbt::Tag Save () const;
    bool     Load (const nbt::Tag& tag);
};

} // namespace st::scenario

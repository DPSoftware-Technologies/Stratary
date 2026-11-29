#pragma once
// Scenario panel - the editor's timeline (SCENARIO.md): one row per track, keys as diamonds,
// Camera Cuts as named bars, Activation bars, Event markers, a playhead you scrub, and Record.
//
// The data is st::scenario::ScenarioPlayer's ScenarioSet (saved in the .gr3ds). Every edit is
// one undo step in the editor's history (EditorHistory::PushCustom with the set before /
// after). Scrubbing evaluates the scenario in Edit mode (preview); the editor stops the
// preview before saving so animated values never land in the scene.
//
// Record: while on, a finished gizmo drag (OnTransformEdited) keys the dragged entity's
// transform at the playhead; "Key" keys every keyed track of the selection.

#include "scenario/Scenario.h"
#include "wiECS.h"

#include <string>
#include <vector>

namespace wi::scene { struct Scene; }

namespace st {

class EditorHistory;

class ScenarioPanel {
public:
    static constexpr const char* kWindowName = "Scenario";

    void Draw (wi::scene::Scene& scene, wi::ecs::Entity& selected, EditorHistory& history, bool* open);

    // the editor calls this when a gizmo drag on `entity` ended (after its own undo step)
    void OnTransformEdited (wi::scene::Scene& scene, wi::ecs::Entity entity, EditorHistory& history);

    bool Recording () const { return record_; }

private:
    struct KeyRef {
        int track = -1;
        int index = -1;   // key / cut / bar / marker index
        bool operator== (const KeyRef& o) const { return track == o.track && index == o.index; }
    };

    void DrawToolbar (wi::scene::Scene& scene, wi::ecs::Entity selected, EditorHistory& history);
    void DrawTracks (wi::scene::Scene& scene, wi::ecs::Entity& selected, EditorHistory& history);
    void AddTrackMenu (wi::scene::Scene& scene, wi::ecs::Entity selected, EditorHistory& history);
    void KeySelection (wi::scene::Scene& scene, wi::ecs::Entity selected, EditorHistory& history);

    // undo bracket around a change of the scenario set
    void BeginEdit ();
    void CommitEdit (EditorHistory& history, const char* label);
    bool editOpen_ = false;
    scenario::ScenarioSet before_;

    double Snap (double t) const;
    double TimeAtX (float x) const;
    float  XAtTime (double t) const;

    bool record_ = false;
    bool snap_ = true;
    float pxPerSecond_ = 80.0f;
    double scroll_ = 0.0;           // seconds at the left edge
    float canvasX_ = 0.0f;          // screen x of time = scroll_
    std::vector<KeyRef> selection_;
    bool draggingKeys_ = false;
    double dragAnchor_ = 0.0;       // time under the mouse when the drag started
    std::vector<double> dragStart_; // selected items' times at drag start
    bool scrubbing_ = false;
    bool remotePlaying_ = false;
    bool recordOpen_ = false;       // a physics recording runs inside an open undo step
    float recSeconds_ = 10.0f;   // what we last told Garuda Redact (linked in Scenario time)
    char renameBuf_[128] = {};
    char markerBuf_[128] = {};
    KeyRef markerEdit_;
};

} // namespace st

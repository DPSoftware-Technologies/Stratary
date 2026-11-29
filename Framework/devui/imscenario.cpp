#include "imscenario.h"

#include "imcomponentinspectors.h"   // st::devui::EntityLabel
#include "imeditorhistory.h"
#include "imhierarchy.h"             // SIMTARY_ENTITY_PAYLOAD
#include "scenario/ScenarioPlayer.h"
#include "dev/LiveLink.h"
#include "dev/LiveShared.h"
#include "scene/PlayControl.h"
#include "stNativeComponent.h"
#include "wiScene.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

using wi::ecs::Entity;
using wi::ecs::INVALID_ENTITY;
using namespace st::scenario;

namespace st {

namespace {

constexpr float kRowH = 22.0f;
constexpr float kHeaderW = 230.0f;
constexpr float kRulerH = 22.0f;

ImU32 TrackColour (TrackType t) {
    switch (t) {
        case TrackType::CameraCuts: return IM_COL32(90, 140, 230, 255);
        case TrackType::Transform:  return IM_COL32(230, 190, 80, 255);
        case TrackType::Activation: return IM_COL32(110, 200, 120, 255);
        case TrackType::Event:      return IM_COL32(230, 100, 100, 255);
        case TrackType::Lens:       return IM_COL32(170, 120, 230, 255);
        case TrackType::Light:      return IM_COL32(240, 230, 140, 255);
    }
    return IM_COL32(200, 200, 200, 255);
}

std::string Timecode (double t, double fps) {
    if (t < 0) t = 0;
    const int frames = (int)std::floor(t * fps + 1e-6);
    const int f = fps > 0 ? frames % std::max(1, (int)std::lround(fps)) : 0;
    const int s = (int)std::floor(t + 1e-9);
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60, f);
    return buf;
}

// the time of one item of a track (key / cut / bar start / marker)
double ItemTime (const Track& tr, int i) {
    if (!tr.keys.empty() || IsKeyed(tr.type)) return i < (int)tr.keys.size() ? tr.keys[i].time : 0.0;
    switch (tr.type) {
        case TrackType::CameraCuts: return i < (int)tr.cuts.size() ? tr.cuts[i].time : 0.0;
        case TrackType::Activation: return i < (int)tr.bars.size() ? tr.bars[i].start : 0.0;
        case TrackType::Event:      return i < (int)tr.markers.size() ? tr.markers[i].time : 0.0;
        default:                    return 0.0;
    }
}

void SetItemTime (Track& tr, int i, double t) {
    if (IsKeyed(tr.type)) {
        if (i < (int)tr.keys.size()) tr.keys[i].time = t;
        return;
    }
    switch (tr.type) {
        case TrackType::CameraCuts:
            if (i < (int)tr.cuts.size()) tr.cuts[i].time = t;
            break;
        case TrackType::Activation:
            if (i < (int)tr.bars.size()) {
                const double len = tr.bars[i].end - tr.bars[i].start;
                tr.bars[i].start = t;
                tr.bars[i].end = t + len;
            }
            break;
        case TrackType::Event:
            if (i < (int)tr.markers.size()) tr.markers[i].time = t;
            break;
        default:
            break;
    }
}

int ItemCount (const Track& tr) {
    if (IsKeyed(tr.type)) return (int)tr.keys.size();
    switch (tr.type) {
        case TrackType::CameraCuts: return (int)tr.cuts.size();
        case TrackType::Activation: return (int)tr.bars.size();
        case TrackType::Event:      return (int)tr.markers.size();
        default:                    return 0;
    }
}

void RemoveItem (Track& tr, int i) {
    if (IsKeyed(tr.type)) {
        if (i < (int)tr.keys.size()) tr.keys.erase(tr.keys.begin() + i);
        return;
    }
    switch (tr.type) {
        case TrackType::CameraCuts: if (i < (int)tr.cuts.size()) tr.cuts.erase(tr.cuts.begin() + i); break;
        case TrackType::Activation: if (i < (int)tr.bars.size()) tr.bars.erase(tr.bars.begin() + i); break;
        case TrackType::Event:      if (i < (int)tr.markers.size()) tr.markers.erase(tr.markers.begin() + i); break;
        default: break;
    }
}

void SetEase (Key& k, float x1, float y1, float x2, float y2, bool hold) {
    k.ease[0] = x1; k.ease[1] = y1; k.ease[2] = x2; k.ease[3] = y2;
    k.hold = hold;
}

std::string CameraName (wi::scene::Scene& scene, const std::string& guid) {
    const Entity e = ScenarioPlayer::Get().Resolve(scene, guid);
    return e != INVALID_ENTITY ? devui::EntityLabel(scene, e) : std::string("(missing)");
}

} // namespace

// ---- undo ------------------------------------------------------------------------------

void ScenarioPanel::BeginEdit () {
    if (editOpen_) return;
    before_ = ScenarioPlayer::Get().Set();
    editOpen_ = true;
}

void ScenarioPanel::CommitEdit (EditorHistory& history, const char* label) {
    if (!editOpen_) return;
    editOpen_ = false;
    ScenarioPlayer& p = ScenarioPlayer::Get();
    p.MarkDirty();
    ScenarioSet after = p.Set();
    ScenarioSet before = std::move(before_);
    before_ = ScenarioSet();
    history.PushCustom(label, INVALID_ENTITY, [before, after] (bool redo) {
        ScenarioPlayer& pl = ScenarioPlayer::Get();
        pl.Set() = redo ? after : before;
        pl.MarkDirty();
    });
}

// ---- helpers ---------------------------------------------------------------------------

double ScenarioPanel::Snap (double t) const {
    const Scenario* sc = ScenarioPlayer::Get().Active();
    if (t < 0) t = 0;
    if (!snap_ || sc == nullptr || sc->fps <= 0) return t;
    return std::round(t * sc->fps) / sc->fps;
}

double ScenarioPanel::TimeAtX (float x) const {
    return scroll_ + (double)(x - canvasX_) / pxPerSecond_;
}

float ScenarioPanel::XAtTime (double t) const {
    return canvasX_ + (float)((t - scroll_) * pxPerSecond_);
}

// ---- Record ----------------------------------------------------------------------------

void ScenarioPanel::OnTransformEdited (wi::scene::Scene& scene, Entity entity, EditorHistory& history) {
    ScenarioPlayer& p = ScenarioPlayer::Get();
    Scenario* sc = p.Active();
    if (!record_ || sc == nullptr || entity == INVALID_ENTITY) return;
    Key k;
    if (!ScenarioPlayer::CaptureKey(scene, entity, TrackType::Transform, k)) return;
    BeginEdit();
    const std::string guid = wi::scene::EnsureEntityGUID(scene, entity);
    Track& tr = sc->FindOrAdd(TrackType::Transform, guid, devui::EntityLabel(scene, entity));
    k.time = Snap(p.Time());
    tr.SetKey(k);
    CommitEdit(history, "Record Key");
}

void ScenarioPanel::KeySelection (wi::scene::Scene& scene, Entity selected, EditorHistory& history) {
    ScenarioPlayer& p = ScenarioPlayer::Get();
    Scenario* sc = p.Active();
    if (sc == nullptr || selected == INVALID_ENTITY) return;
    const std::string guid = wi::scene::EnsureEntityGUID(scene, selected);
    BeginEdit();
    bool any = false;
    for (Track& tr : sc->tracks) {
        if (tr.target != guid || !IsKeyed(tr.type)) continue;
        Key k;
        if (!ScenarioPlayer::CaptureKey(scene, selected, tr.type, k)) continue;
        k.time = Snap(p.Time());
        tr.SetKey(k);
        any = true;
    }
    if (!any) {
        // no keyed track yet: start a Transform track
        Key k;
        if (ScenarioPlayer::CaptureKey(scene, selected, TrackType::Transform, k)) {
            Track& tr = sc->FindOrAdd(TrackType::Transform, guid, devui::EntityLabel(scene, selected));
            k.time = Snap(p.Time());
            tr.SetKey(k);
            any = true;
        }
    }
    if (any) {
        CommitEdit(history, "Add Key");
    } else {
        editOpen_ = false;
    }
}

// ---- toolbar ---------------------------------------------------------------------------

void ScenarioPanel::AddTrackMenu (wi::scene::Scene& scene, Entity selected, EditorHistory& history) {
    ScenarioPlayer& p = ScenarioPlayer::Get();
    Scenario* sc = p.Active();
    if (sc == nullptr) return;
    auto add = [&] (TrackType type) {
        BeginEdit();
        if (type == TrackType::CameraCuts) {
            sc->FindOrAdd(type, "", "Camera Cuts");
        } else {
            const std::string guid = wi::scene::EnsureEntityGUID(scene, selected);
            Track& tr = sc->FindOrAdd(type, guid, devui::EntityLabel(scene, selected));
            Key k;
            if (IsKeyed(type) && tr.keys.empty() && ScenarioPlayer::CaptureKey(scene, selected, type, k)) {
                k.time = Snap(p.Time());
                tr.SetKey(k);
            }
            if (type == TrackType::Activation && tr.bars.empty()) {
                tr.bars.push_back({ Snap(p.Time()), Snap(p.Time()) + 2.0 });
            }
        }
        CommitEdit(history, "Add Track");
    };
    if (ImGui::MenuItem("Camera Cuts", nullptr, false, sc->CameraCuts() == nullptr)) add(TrackType::CameraCuts);
    ImGui::Separator();
    const bool has = selected != INVALID_ENTITY;
    if (!has) ImGui::TextDisabled("Select an entity for these:");
    if (ImGui::MenuItem("Transform", nullptr, false, has && scene.transforms.Contains(selected))) add(TrackType::Transform);
    if (ImGui::MenuItem("Activation", nullptr, false, has)) add(TrackType::Activation);
    if (ImGui::MenuItem("Event", nullptr, false, has)) add(TrackType::Event);
    if (ImGui::MenuItem("Lens", nullptr, false, has && scene.cameras.Contains(selected))) add(TrackType::Lens);
    if (ImGui::MenuItem("Light", nullptr, false, has && scene.lights.Contains(selected))) add(TrackType::Light);
}

void ScenarioPanel::DrawToolbar (wi::scene::Scene& scene, Entity selected, EditorHistory& history) {
    ScenarioPlayer& p = ScenarioPlayer::Get();
    ScenarioSet& set = p.Set();

    // scenario picker
    ImGui::SetNextItemWidth(160);
    const std::string current = p.ActiveName().empty() ? std::string("(none)") : p.ActiveName();
    if (ImGui::BeginCombo("##scenario", current.c_str())) {
        if (ImGui::Selectable("(none)", p.ActiveName().empty())) p.SetActive(scene, "");
        for (const Scenario& s : set.items) {
            if (ImGui::Selectable(s.name.c_str(), s.name == p.ActiveName())) p.SetActive(scene, s.name);
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("New")) {
        BeginEdit();
        Scenario s;
        s.name = set.UniqueName("Scenario");
        set.items.push_back(s);
        CommitEdit(history, "New Scenario");
        p.SetActive(scene, s.name);
        p.SetTime(0.0);
    }
    Scenario* sc = p.Active();
    ImGui::BeginDisabled(sc == nullptr);
    ImGui::SameLine();
    if (ImGui::Button("Rename") && sc) {
        std::snprintf(renameBuf_, sizeof(renameBuf_), "%s", sc->name.c_str());
        ImGui::OpenPopup("RenameScenario");
    }
    if (ImGui::BeginPopup("RenameScenario")) {
        ImGui::SetNextItemWidth(200);
        const bool enter = ImGui::InputText("##name", renameBuf_, sizeof(renameBuf_), ImGuiInputTextFlags_EnterReturnsTrue);
        if ((enter || ImGui::Button("OK")) && sc && renameBuf_[0] && !set.Find(renameBuf_)) {
            BeginEdit();
            const std::string nn = renameBuf_;
            sc->name = nn;
            CommitEdit(history, "Rename Scenario");
            // keep it active under its new name
            p.SetActive(scene, "");
            p.SetActive(scene, nn);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Delete") && sc) {
        BeginEdit();
        const std::string name = sc->name;
        p.SetActive(scene, "");
        set.items.erase(std::remove_if(set.items.begin(), set.items.end(),
            [&] (const Scenario& s) { return s.name == name; }), set.items.end());
        CommitEdit(history, "Delete Scenario");
        sc = nullptr;
    }
    ImGui::EndDisabled();
    if (sc == nullptr) {
        ImGui::SameLine();
        ImGui::TextDisabled("No scenario. New makes one.");
        return;
    }

    ImGui::SameLine(0, 18);
    // Linked to Garuda Redact in Scenario time: GR's playhead drives the time, so the transport
    //	here drives GR (which then asks for the frames).
    dev::LiveLink& link = dev::LiveLink::Get();
    const bool remote = link.ScenarioClient();
    if (!remote) remotePlaying_ = false;
    if (ImGui::Button("|<")) {
        p.SetTime(0.0);
        if (remote) link.SendTransport((int)dev::live::TransportCmd::Seek, sc->name, 0.0);
    }
    ImGui::SameLine();
    const bool playing = remote ? remotePlaying_ : p.Playing();
    if (ImGui::Button(playing ? "Pause" : "Play")) {
        if (remote) {
            remotePlaying_ = !remotePlaying_;
            link.SendTransport((int)(remotePlaying_ ? dev::live::TransportCmd::Play : dev::live::TransportCmd::Pause), sc->name, p.Time());
        } else {
            if (!p.Playing() && p.Time() >= sc->duration) p.SetTime(0.0);
            p.Play(!p.Playing());
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Stop")) {
        p.Play(false);
        p.SetTime(0.0);
        if (remote) {
            remotePlaying_ = false;
            link.SendTransport((int)dev::live::TransportCmd::Pause, sc->name, 0.0);
        }
    }
    if (remote) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "GR");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Garuda Redact drives this scenario's time: play / scrub here moves GR's playhead.");
    }
    ImGui::SameLine();
    ImGui::Checkbox("Loop", &p.loop);
    ImGui::SameLine(0, 18);
    // Record: red while on
    if (record_) {
        ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(200, 40, 40, 255));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(230, 60, 60, 255));
    }
    if (ImGui::Button("Record")) record_ = !record_;
    if (record_) ImGui::PopStyleColor(2);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("While on, moving an object with the gizmo keys it at the playhead.");
    ImGui::SameLine();
    ImGui::BeginDisabled(selected == INVALID_ENTITY);
    if (ImGui::Button("Key")) KeySelection(scene, selected, history);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Key the selected entity's tracks at the playhead (K).");
    ImGui::SameLine();
    if (ImGui::Button("+ Track")) ImGui::OpenPopup("AddTrack");
    if (ImGui::BeginPopup("AddTrack")) {
        AddTrackMenu(scene, selected, history);
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    // Simulate & Record: physics -> recorded keys (exact playback in GR, scrubbable)
    if (p.Recording()) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "Recording %.0f %%", p.RecordingProgress() * 100.0f);
        ImGui::ProgressBar(p.RecordingProgress(), ImVec2(130, 0), buf);
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) p.CancelPhysicsRecording();
    } else {
        if (recordOpen_) {
            // the recording just ended: one undo step for the tracks it wrote
            recordOpen_ = false;
            CommitEdit(history, "Record Physics");
        }
        if (ImGui::Button("Simulate & Record")) {
            recSeconds_ = (float)sc->duration;
            ImGui::OpenPopup("RecordPhysics");
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Runs the physics once, frame by frame, while this scenario plays,\n"
                              "and keeps every dynamic rigid body's motion as recorded keys.\n"
                              "Then it plays and scrubs exactly like animation (Garuda Redact too).\n"
                              "Change the setup and record again to replace it.");
        }
    }
    if (ImGui::BeginPopup("RecordPhysics")) {
        ImGui::Text("Simulate & Record physics");
        ImGui::SetNextItemWidth(120);
        ImGui::DragFloat("Seconds", &recSeconds_, 0.1f, 0.1f, 3600.0f, "%.1f s");
        ImGui::TextDisabled("%d frames at %.2f fps (the scenario's rate)", (int)std::lround(recSeconds_ * sc->fps), sc->fps);
        if (!PlayControl::Get().IsEditing()) ImGui::TextColored(ImVec4(1, 0.5f, 0.4f, 1), "Stop Play mode first.");
        if (ImGui::Button("Start")) {
            BeginEdit();
            std::string err;
            if (p.StartPhysicsRecording(scene, recSeconds_, sc->fps, &err)) {
                recordOpen_ = true;
            } else {
                editOpen_ = false;
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (!p.LastRecordingMessage().empty() && !p.Recording()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", p.LastRecordingMessage().c_str());
    }

    ImGui::SameLine(0, 18);
    ImGui::Checkbox("Snap", &snap_);
    ImGui::SameLine();
    ImGui::Checkbox("Pilot cut", &p.driveCamera);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The Game Viewport looks through the Camera Cuts camera.");

    ImGui::SameLine(0, 18);
    ImGui::SetNextItemWidth(70);
    float dur = (float)sc->duration;
    if (ImGui::DragFloat("##dur", &dur, 0.1f, 0.1f, 36000.0f, "%.1f s")) {
        BeginEdit();
        sc->duration = std::max(0.1, (double)dur);
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) CommitEdit(history, "Scenario Length");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Length");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(60);
    float fps = (float)sc->fps;
    if (ImGui::DragFloat("##fps", &fps, 0.1f, 1.0f, 240.0f, "%.2f fps")) {
        BeginEdit();
        sc->fps = std::max(1.0, (double)fps);
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) CommitEdit(history, "Scenario Frame Rate");
    ImGui::SameLine(0, 18);
    ImGui::Text("%s / %s", Timecode(p.Time(), sc->fps).c_str(), Timecode(sc->duration, sc->fps).c_str());
}

// ---- tracks ----------------------------------------------------------------------------

void ScenarioPanel::DrawTracks (wi::scene::Scene& scene, Entity& selected, EditorHistory& history) {
    ScenarioPlayer& p = ScenarioPlayer::Get();
    Scenario* sc = p.Active();
    if (sc == nullptr) return;

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float width = std::max(200.0f, avail.x);
    const float rowsH = kRulerH + kRowH * (float)(sc->tracks.size() + 1);
    const float height = std::max(avail.y, rowsH);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    canvasX_ = origin.x + kHeaderW;
    const float right = origin.x + width;
    const ImGuiIO& io = ImGui::GetIO();

    // the whole area is one button; widgets on the headers sit on top of it
    ImGui::InvisibleButton("##scenario_canvas", ImVec2(width, height),
        ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool canvasHovered = ImGui::IsItemHovered();
    const bool canvasActive = ImGui::IsItemActive();

    // drop an entity from the Hierarchy = a Transform track
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(SIMTARY_ENTITY_PAYLOAD)) {
            const Entity e = *(const Entity*)pl->Data;
            if (scene.transforms.Contains(e)) {
                BeginEdit();
                const std::string guid = wi::scene::EnsureEntityGUID(scene, e);
                Track& tr = sc->FindOrAdd(TrackType::Transform, guid, devui::EntityLabel(scene, e));
                Key k;
                if (tr.keys.empty() && ScenarioPlayer::CaptureKey(scene, e, TrackType::Transform, k)) {
                    k.time = Snap(p.Time());
                    tr.SetKey(k);
                }
                CommitEdit(history, "Add Track");
            }
        }
        ImGui::EndDragDropTarget();
    }

    // zoom (Ctrl+wheel) and pan (wheel / middle drag) over the timeline
    if (canvasHovered && io.MousePos.x > canvasX_) {
        if (io.KeyCtrl && io.MouseWheel != 0.0f) {
            const double tm = TimeAtX(io.MousePos.x);
            pxPerSecond_ = std::clamp(pxPerSecond_ * (io.MouseWheel > 0 ? 1.2f : 1.0f / 1.2f), 4.0f, 2000.0f);
            scroll_ = std::max(0.0, tm - (double)(io.MousePos.x - canvasX_) / pxPerSecond_);
        } else if (io.MouseWheel != 0.0f && io.KeyShift) {
            scroll_ = std::max(0.0, scroll_ - io.MouseWheel * 40.0 / pxPerSecond_);
        }
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
            scroll_ = std::max(0.0, scroll_ - io.MouseDelta.x / pxPerSecond_);
        }
    }

    dl->PushClipRect(origin, ImVec2(right, origin.y + height), true);
    // background + ruler
    dl->AddRectFilled(origin, ImVec2(right, origin.y + height), IM_COL32(28, 28, 32, 255));
    dl->AddRectFilled(ImVec2(canvasX_, origin.y), ImVec2(right, origin.y + kRulerH), IM_COL32(40, 40, 46, 255));
    // end of scenario shade
    const float endX = XAtTime(sc->duration);
    if (endX < right) dl->AddRectFilled(ImVec2(std::max(endX, canvasX_), origin.y), ImVec2(right, origin.y + height), IM_COL32(0, 0, 0, 90));
    // ruler ticks: pick a step that keeps labels ~70 px apart
    const double steps[] = { 1.0 / 30, 0.1, 0.25, 0.5, 1, 2, 5, 10, 30, 60, 120, 300 };
    double step = 300;
    for (double s : steps) {
        if (s * pxPerSecond_ >= 70.0) { step = s; break; }
    }
    for (double t = std::floor(scroll_ / step) * step; ; t += step) {
        const float x = XAtTime(t);
        if (x > right) break;
        if (x < canvasX_) continue;
        dl->AddLine(ImVec2(x, origin.y + kRulerH - 6), ImVec2(x, origin.y + height), IM_COL32(255, 255, 255, 18));
        char buf[32];
        std::snprintf(buf, sizeof(buf), step < 1.0 ? "%.2f" : "%.0fs", t);
        dl->AddText(ImVec2(x + 3, origin.y + 3), IM_COL32(200, 200, 200, 255), buf);
    }

    // rows
    int removeTrack = -1;
    const double mouseT = TimeAtX(io.MousePos.x);
    KeyRef hoveredItem;
    int hoveredRow = -1;
    for (int ti = 0; ti < (int)sc->tracks.size(); ++ti) {
        Track& tr = sc->tracks[ti];
        const float y = origin.y + kRulerH + kRowH * (float)ti;
        const ImU32 col = TrackColour(tr.type);
        const Entity bound = tr.type == TrackType::CameraCuts ? INVALID_ENTITY : p.Resolve(scene, tr.target);
        const bool isSel = bound != INVALID_ENTITY && bound == selected;
        dl->AddRectFilled(ImVec2(origin.x, y), ImVec2(right, y + kRowH - 1),
            isSel ? IM_COL32(55, 55, 70, 255) : ((ti & 1) ? IM_COL32(34, 34, 39, 255) : IM_COL32(31, 31, 36, 255)));
        dl->AddRectFilled(ImVec2(origin.x, y), ImVec2(origin.x + 4, y + kRowH - 1), col);

        // header: label + mute + delete
        ImGui::SetCursorScreenPos(ImVec2(origin.x + 8, y + 2));
        ImGui::PushID(ti);
        std::string label = tr.type == TrackType::CameraCuts ? std::string("Camera Cuts")
            : (bound != INVALID_ENTITY ? devui::EntityLabel(scene, bound) : tr.label + " (missing)");
        if (tr.type != TrackType::CameraCuts) label += std::string("  ") + TrackTypeName(tr.type);
        if (ImGui::Selectable(label.c_str(), isSel, 0, ImVec2(kHeaderW - 64, kRowH - 4)) && bound != INVALID_ENTITY) {
            selected = bound;
        }
        ImGui::SetCursorScreenPos(ImVec2(origin.x + kHeaderW - 54, y + 1));
        if (ImGui::SmallButton(tr.muted ? "M##m" : "m##m")) {
            BeginEdit();
            tr.muted = !tr.muted;
            CommitEdit(history, "Mute Track");
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(tr.muted ? "Muted (click to unmute)" : "Mute");
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) removeTrack = ti;
        ImGui::PopID();

        // body
        dl->PushClipRect(ImVec2(canvasX_, y), ImVec2(right, y + kRowH), true);
        const float cy = y + kRowH * 0.5f;
        const bool rowHovered = canvasHovered && io.MousePos.y >= y && io.MousePos.y < y + kRowH && io.MousePos.x >= canvasX_;
        if (rowHovered) hoveredRow = ti;
        const int n = ItemCount(tr);
        for (int i = 0; i < n; ++i) {
            const bool itemSel = std::find(selection_.begin(), selection_.end(), KeyRef{ ti, i }) != selection_.end();
            const double t0 = ItemTime(tr, i);
            const float x = XAtTime(t0);
            if (tr.type == TrackType::CameraCuts) {
                const double t1 = i + 1 < n ? tr.cuts[i + 1].time : sc->duration;
                const float x1 = XAtTime(t1);
                dl->AddRectFilled(ImVec2(x, y + 2), ImVec2(x1, y + kRowH - 3), itemSel ? IM_COL32(120, 170, 255, 255) : col, 3.0f);
                dl->AddText(ImVec2(x + 5, y + 4), IM_COL32(10, 10, 20, 255), CameraName(scene, tr.cuts[i].camera).c_str());
                if (rowHovered && std::fabs(io.MousePos.x - x) < 6) hoveredItem = { ti, i };
            } else if (tr.type == TrackType::Activation) {
                const float x1 = XAtTime(tr.bars[i].end);
                dl->AddRectFilled(ImVec2(x, y + 5), ImVec2(x1, y + kRowH - 6), itemSel ? IM_COL32(160, 240, 170, 255) : col, 3.0f);
                if (rowHovered && io.MousePos.x >= x - 4 && io.MousePos.x <= x1) hoveredItem = { ti, i };
            } else if (tr.type == TrackType::Event) {
                dl->AddTriangleFilled(ImVec2(x - 6, y + 3), ImVec2(x + 6, y + 3), ImVec2(x, y + kRowH - 4),
                    itemSel ? IM_COL32(255, 255, 255, 255) : col);
                dl->AddText(ImVec2(x + 8, y + 4), IM_COL32(220, 220, 220, 255), tr.markers[i].function.c_str());
                if (rowHovered && std::fabs(io.MousePos.x - x) < 7) hoveredItem = { ti, i };
            } else if (tr.recorded) {
                // recorded physics: one bar from the first key to the last (no diamonds: one key per frame)
                if (i == 0 && n > 1) {
                    const float x1 = XAtTime(tr.keys[n - 1].time);
                    dl->AddRectFilled(ImVec2(x, y + 4), ImVec2(x1, y + kRowH - 5), IM_COL32(200, 150, 60, 200), 3.0f);
                    char rb[64];
                    std::snprintf(rb, sizeof(rb), "recorded physics (%d frames)", n);
                    dl->AddText(ImVec2(x + 5, y + 4), IM_COL32(20, 15, 5, 255), rb);
                }
                continue;
            } else {
                // keyed: segment line to the next key, then the diamond
                if (i + 1 < n) {
                    const float xn = XAtTime(tr.keys[i + 1].time);
                    dl->AddLine(ImVec2(x, cy), ImVec2(xn, cy), tr.keys[i].hold ? IM_COL32(255, 255, 255, 40) : IM_COL32(255, 255, 255, 90),
                        tr.keys[i].Linear() ? 1.0f : 2.0f);
                }
                const float r = 6.0f;
                const ImVec2 pts[4] = { ImVec2(x, cy - r), ImVec2(x + r, cy), ImVec2(x, cy + r), ImVec2(x - r, cy) };
                dl->AddConvexPolyFilled(pts, 4, itemSel ? IM_COL32(255, 255, 255, 255) : col);
                if (tr.keys[i].hold) dl->AddRect(ImVec2(x - r, cy - r), ImVec2(x + r, cy + r), IM_COL32(0, 0, 0, 255));
                if (rowHovered && std::fabs(io.MousePos.x - x) < 7) hoveredItem = { ti, i };
            }
        }
        if (tr.muted) dl->AddRectFilled(ImVec2(canvasX_, y), ImVec2(right, y + kRowH), IM_COL32(0, 0, 0, 110));
        dl->PopClipRect();
    }

    // playhead
    const float px = XAtTime(p.Time());
    if (px >= canvasX_ && px <= right) {
        dl->AddLine(ImVec2(px, origin.y), ImVec2(px, origin.y + height), IM_COL32(255, 70, 70, 255), 2.0f);
        dl->AddTriangleFilled(ImVec2(px - 6, origin.y), ImVec2(px + 6, origin.y), ImVec2(px, origin.y + 10), IM_COL32(255, 70, 70, 255));
    }
    if (record_) dl->AddRect(origin, ImVec2(right, origin.y + height), IM_COL32(220, 40, 40, 255), 0, 0, 2.0f);
    dl->PopClipRect();

    // ---- mouse ----
    const bool inRuler = io.MousePos.y < origin.y + kRulerH && io.MousePos.x >= canvasX_;
    if (canvasHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (inRuler) {
            scrubbing_ = true;
        } else if (hoveredItem.track >= 0) {
            const bool already = std::find(selection_.begin(), selection_.end(), hoveredItem) != selection_.end();
            if (io.KeyCtrl) {
                if (already) selection_.erase(std::find(selection_.begin(), selection_.end(), hoveredItem));
                else selection_.push_back(hoveredItem);
            } else if (!already) {
                selection_.assign(1, hoveredItem);
            }
            // start dragging the selection
            draggingKeys_ = true;
            dragAnchor_ = mouseT;
            dragStart_.clear();
            for (const KeyRef& r : selection_) dragStart_.push_back(ItemTime(sc->tracks[r.track], r.index));
        } else if (io.MousePos.x >= canvasX_) {
            selection_.clear();
            scrubbing_ = true;   // a click on an empty row moves the playhead too
        }
    }
    if (scrubbing_) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            p.Play(false);
            const double t = std::clamp(Snap(mouseT), 0.0, sc->duration);
            if (t != p.Time() || ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                p.SetTime(t);
                dev::LiveLink& link = dev::LiveLink::Get();
                if (link.ScenarioClient()) link.SendTransport((int)dev::live::TransportCmd::Seek, sc->name, t);
            }
        } else {
            scrubbing_ = false;
        }
    }
    if (draggingKeys_) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const double dt = Snap(mouseT) - Snap(dragAnchor_);
            if (dt != 0.0 && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
                BeginEdit();
                for (size_t i = 0; i < selection_.size(); ++i) {
                    const KeyRef& r = selection_[i];
                    if (r.track < (int)sc->tracks.size()) SetItemTime(sc->tracks[r.track], r.index, std::max(0.0, dragStart_[i] + dt));
                }
                p.MarkDirty();
            }
        } else {
            draggingKeys_ = false;
            if (editOpen_) {
                // re-sort moved tracks; selection indices may change, so drop it
                for (const KeyRef& r : selection_) {
                    if (r.track < (int)sc->tracks.size()) sc->tracks[r.track].Sort();
                }
                selection_.clear();
                CommitEdit(history, "Move Keys");
            }
        }
    }
    (void)canvasActive;

    // keyboard: Delete removes the selection, K keys the selected entity
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !io.WantTextInput) {
        if (!selection_.empty() && (ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_Backspace))) {
            BeginEdit();
            std::vector<KeyRef> sorted = selection_;
            std::sort(sorted.begin(), sorted.end(), [] (const KeyRef& a, const KeyRef& b) {
                return a.track != b.track ? a.track < b.track : a.index > b.index;
            });
            for (const KeyRef& r : sorted) {
                if (r.track < (int)sc->tracks.size()) RemoveItem(sc->tracks[r.track], r.index);
            }
            selection_.clear();
            CommitEdit(history, "Delete Keys");
        }
        if (ImGui::IsKeyPressed(ImGuiKey_K, false)) KeySelection(scene, selected, history);
        if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
            dev::LiveLink& link = dev::LiveLink::Get();
            if (link.ScenarioClient()) {
                remotePlaying_ = !remotePlaying_;
                link.SendTransport((int)(remotePlaying_ ? dev::live::TransportCmd::Play : dev::live::TransportCmd::Pause), sc->name, p.Time());
            } else {
                p.Play(!p.Playing());
            }
        }
    }

    // right-click: item menu or row menu
    static KeyRef menuItem;
    static int menuRow = -1;
    static double menuTime = 0.0;
    bool openMarkerName = false;
    if (canvasHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && io.MousePos.x >= canvasX_ && !inRuler) {
        menuItem = hoveredItem;
        menuRow = hoveredRow;
        menuTime = Snap(mouseT);
        if (menuItem.track >= 0 && std::find(selection_.begin(), selection_.end(), menuItem) == selection_.end()) {
            selection_.assign(1, menuItem);
        }
        ImGui::OpenPopup(menuItem.track >= 0 ? "ScenarioItemMenu" : "ScenarioRowMenu");
    }
    if (ImGui::BeginPopup("ScenarioItemMenu")) {
        if (menuItem.track >= 0 && menuItem.track < (int)sc->tracks.size()) {
            Track& tr = sc->tracks[menuItem.track];
            if (IsKeyed(tr.type)) {
                auto ease = [&] (const char* name, float a, float b, float c, float d, bool hold) {
                    if (ImGui::MenuItem(name)) {
                        BeginEdit();
                        for (const KeyRef& r : selection_) {
                            if (r.track < (int)sc->tracks.size() && r.index < (int)sc->tracks[r.track].keys.size()) {
                                SetEase(sc->tracks[r.track].keys[r.index], a, b, c, d, hold);
                            }
                        }
                        CommitEdit(history, "Key Ease");
                    }
                };
                ease("Linear", 0, 0, 1, 1, false);
                ease("Ease In", 0.42f, 0, 1, 1, false);
                ease("Ease Out", 0, 0, 0.58f, 1, false);
                ease("Ease In-Out", 0.42f, 0, 0.58f, 1, false);
                ease("Hold", 0, 0, 1, 1, true);
                ImGui::Separator();
                if (ImGui::MenuItem("Update from scene")) {
                    const Entity e = p.Resolve(scene, tr.target);
                    Key k;
                    if (e != INVALID_ENTITY && menuItem.index < (int)tr.keys.size() && ScenarioPlayer::CaptureKey(scene, e, tr.type, k)) {
                        BeginEdit();
                        tr.keys[menuItem.index].v = k.v;
                        CommitEdit(history, "Update Key");
                    }
                }
            }
            if (tr.type == TrackType::CameraCuts && menuItem.index < (int)tr.cuts.size()) {
                if (ImGui::MenuItem("Use selected camera", nullptr, false, selected != INVALID_ENTITY)) {
                    BeginEdit();
                    tr.cuts[menuItem.index].camera = wi::scene::EnsureEntityGUID(scene, selected);
                    CommitEdit(history, "Cut Camera");
                }
            }
            if (tr.type == TrackType::Activation && menuItem.index < (int)tr.bars.size()) {
                if (ImGui::MenuItem("End at playhead", nullptr, false, p.Time() > tr.bars[menuItem.index].start)) {
                    BeginEdit();
                    tr.bars[menuItem.index].end = Snap(p.Time());
                    CommitEdit(history, "Bar End");
                }
            }
            if (tr.type == TrackType::Event && menuItem.index < (int)tr.markers.size()) {
                if (ImGui::MenuItem("Rename function...")) {
                    markerEdit_ = menuItem;
                    std::snprintf(markerBuf_, sizeof(markerBuf_), "%s", tr.markers[menuItem.index].function.c_str());
                    openMarkerName = true;
                }
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Delete", "Del")) {
                BeginEdit();
                std::vector<KeyRef> sorted = selection_;
                std::sort(sorted.begin(), sorted.end(), [] (const KeyRef& a, const KeyRef& b) {
                    return a.track != b.track ? a.track < b.track : a.index > b.index;
                });
                for (const KeyRef& r : sorted) {
                    if (r.track < (int)sc->tracks.size()) RemoveItem(sc->tracks[r.track], r.index);
                }
                selection_.clear();
                CommitEdit(history, "Delete Keys");
            }
        }
        ImGui::EndPopup();
    }
    if (openMarkerName) ImGui::OpenPopup("ScenarioMarkerName");
    if (ImGui::BeginPopup("ScenarioRowMenu")) {
        if (menuRow >= 0 && menuRow < (int)sc->tracks.size()) {
            Track& tr = sc->tracks[menuRow];
            if (IsKeyed(tr.type) && ImGui::MenuItem("Add key here (current values)")) {
                const Entity e = p.Resolve(scene, tr.target);
                Key k;
                if (e != INVALID_ENTITY && ScenarioPlayer::CaptureKey(scene, e, tr.type, k)) {
                    BeginEdit();
                    k.time = menuTime;
                    tr.SetKey(k);
                    CommitEdit(history, "Add Key");
                }
            }
            if (tr.type == TrackType::CameraCuts) {
                const bool cam = selected != INVALID_ENTITY && scene.transforms.Contains(selected);
                if (ImGui::MenuItem("Add cut here (selected camera)", nullptr, false, cam)) {
                    BeginEdit();
                    tr.cuts.push_back({ menuTime, wi::scene::EnsureEntityGUID(scene, selected) });
                    tr.Sort();
                    CommitEdit(history, "Add Cut");
                }
                if (!cam) ImGui::TextDisabled("Select a camera entity first.");
            }
            if (tr.type == TrackType::Activation && ImGui::MenuItem("Add bar here (2 s)")) {
                BeginEdit();
                tr.bars.push_back({ menuTime, menuTime + 2.0 });
                tr.Sort();
                CommitEdit(history, "Add Bar");
            }
            if (tr.type == TrackType::Event && ImGui::MenuItem("Add marker here")) {
                BeginEdit();
                tr.markers.push_back({ menuTime, "OnScenario" });
                tr.Sort();
                CommitEdit(history, "Add Marker");
            }
        } else {
            if (ImGui::BeginMenu("Add track")) {
                AddTrackMenu(scene, selected, history);
                ImGui::EndMenu();
            }
        }
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("ScenarioMarkerName")) {
        ImGui::Text("Script function to call");
        ImGui::SetNextItemWidth(220);
        const bool enter = ImGui::InputText("##fn", markerBuf_, sizeof(markerBuf_), ImGuiInputTextFlags_EnterReturnsTrue);
        if (enter || ImGui::Button("OK")) {
            if (markerEdit_.track >= 0 && markerEdit_.track < (int)sc->tracks.size()) {
                Track& tr = sc->tracks[markerEdit_.track];
                if (markerEdit_.index < (int)tr.markers.size()) {
                    BeginEdit();
                    tr.markers[markerEdit_.index].function = markerBuf_;
                    CommitEdit(history, "Marker Function");
                }
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (removeTrack >= 0) {
        BeginEdit();
        sc->tracks.erase(sc->tracks.begin() + removeTrack);
        selection_.clear();
        CommitEdit(history, "Delete Track");
    }

    // keep the cursor below the canvas
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + height));
}

void ScenarioPanel::Draw (wi::scene::Scene& scene, Entity& selected, EditorHistory& history, bool* open) {
    if (!ImGui::Begin(kWindowName, open)) {
        ImGui::End();
        return;
    }
    DrawToolbar(scene, selected, history);
    ImGui::Separator();
    ImGui::BeginChild("##scenario_tracks", ImVec2(0, 0), false, ImGuiWindowFlags_NoScrollWithMouse);
    DrawTracks(scene, selected, history);
    ImGui::EndChild();
    ImGui::End();
}

} // namespace st

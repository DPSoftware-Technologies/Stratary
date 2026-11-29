#include "scenario/ScenarioPlayer.h"

#include "scene/CameraManager.h"
#include "scene/PlayControl.h"
#include "script/ScriptComponent.h"
#include "stAppSystem.h"
#include "stNativeComponent.h"
#include "wiScene.h"

#include <algorithm>
#include <cmath>
#include <vector>

using wi::ecs::Entity;
using wi::ecs::INVALID_ENTITY;
using namespace wi::scene;

namespace st::scenario {

ScenarioPlayer& ScenarioPlayer::Get () {
    static ScenarioPlayer p;
    return p;
}

void ScenarioPlayer::Reset (Scene& scene, ScenarioSet set) {
    StopPreview(scene);
    set_ = std::move(set);
    active_.clear();
    time_ = 0.0;
    playing_ = false;
    guidCache_.clear();
    dirty_ = true;
}

Scenario* ScenarioPlayer::Active () {
    return active_.empty() ? nullptr : set_.Find(active_);
}

void ScenarioPlayer::SetActive (Scene& scene, const std::string& name) {
    if (name == active_) return;
    StopPreview(scene);
    active_ = set_.Find(name) ? name : std::string();
    playing_ = false;
    dirty_ = true;
}

void ScenarioPlayer::SetTime (double t) {
    if (t != time_) {
        time_ = t;
        dirty_ = true;
    }
}

Entity ScenarioPlayer::Resolve (Scene& scene, const std::string& guid) {
    if (guid.empty()) return INVALID_ENTITY;
    auto it = guidCache_.find(guid);
    if (it != guidCache_.end() && scene.transforms.Contains(it->second)) {
        // still the same entity? (ids are renumbered by Play-mode restore and loads)
        const MetadataComponent* m = scene.metadatas.GetComponent(it->second);
        if (m != nullptr && m->string_values.has("EntityGUID") && m->string_values.get("EntityGUID") == guid) {
            return it->second;
        }
    }
    const Entity e = wi::scene::FindEntityByGUID(scene, guid);
    guidCache_[guid] = e;
    return e;
}

void ScenarioPlayer::Remember (Scene& scene, Entity e, const std::string& guid, TrackType type) {
    Original& o = originals_[guid];
    if (type == TrackType::Transform && !o.hasTransform) {
        if (const TransformComponent* t = scene.transforms.GetComponent(e)) {
            o.hasTransform = true;
            o.s[0] = t->scale_local.x; o.s[1] = t->scale_local.y; o.s[2] = t->scale_local.z;
            o.r[0] = t->rotation_local.x; o.r[1] = t->rotation_local.y; o.r[2] = t->rotation_local.z; o.r[3] = t->rotation_local.w;
            o.t[0] = t->translation_local.x; o.t[1] = t->translation_local.y; o.t[2] = t->translation_local.z;
            o.world[0] = t->GetWorldPositionX(); o.world[1] = t->GetWorldPositionY(); o.world[2] = t->GetWorldPositionZ();
            o.flags = t->_flags;
        }
    }
    if (type == TrackType::Lens && !o.hasLens) {
        if (const CameraComponent* c = scene.cameras.GetComponent(e)) {
            o.hasLens = true;
            o.fov = c->fov; o.focal = c->focal_length; o.aperture = c->aperture_size;
        }
    }
    if (type == TrackType::Light && !o.hasLight) {
        if (const LightComponent* l = scene.lights.GetComponent(e)) {
            o.hasLight = true;
            o.color[0] = l->color.x; o.color[1] = l->color.y; o.color[2] = l->color.z;
            o.intensity = l->intensity;
        }
    }
    if (type == TrackType::Activation && !o.touchedLayer) {
        o.touchedLayer = true;
        const LayerComponent* l = scene.layers.GetComponent(e);
        o.hasLayer = l != nullptr;
        o.layerMask = l != nullptr ? l->layerMask : ~0u;
    }
}

void ScenarioPlayer::Evaluate (Scene& scene) {
    Scenario* sc = Active();
    cutCamera_ = INVALID_ENTITY;
    if (sc == nullptr) {
        return;
    }
    previewing_ = true;
    const double t = time_;
    float v[TRANSFORM_CHANNELS];
    for (const Track& tr : sc->tracks) {
        if (tr.muted) continue;
        if (tr.type == TrackType::CameraCuts) {
            if (const std::string* g = tr.CutAt(t)) cutCamera_ = Resolve(scene, *g);
            continue;
        }
        if (tr.type == TrackType::Event) continue;
        if (rec_.on && tr.recorded) continue;   // (being simulated again right now)
        const Entity e = Resolve(scene, tr.target);
        if (e == INVALID_ENTITY) continue;
        Remember(scene, e, tr.target, tr.type);
        switch (tr.type) {
            case TrackType::Transform: {
                TransformComponent* c = scene.transforms.GetComponent(e);
                if (c == nullptr || !tr.Sample(t, v)) break;
                c->scale_local = XMFLOAT3(v[SX], v[SY], v[SZ]);
                c->rotation_local = XMFLOAT4(v[RX], v[RY], v[RZ], v[RW]);
                if (c->IsLargeWorld()) {
                    c->SetWorldPosition(v[TX], v[TY], v[TZ]);
                } else {
                    c->translation_local = XMFLOAT3(v[TX], v[TY], v[TZ]);
                }
                c->SetDirty();
                break;
            }
            case TrackType::Lens: {
                CameraComponent* c = scene.cameras.GetComponent(e);
                if (c == nullptr || !tr.Sample(t, v)) break;
                c->fov = v[LENS_FOV];
                c->focal_length = v[LENS_FOCAL];
                c->aperture_size = v[LENS_APERTURE];
                c->SetDirty();
                break;
            }
            case TrackType::Light: {
                LightComponent* l = scene.lights.GetComponent(e);
                if (l == nullptr || !tr.Sample(t, v)) break;
                l->color = XMFLOAT3(v[LIGHT_R], v[LIGHT_G], v[LIGHT_B]);
                l->intensity = v[LIGHT_INTENSITY];
                break;
            }
            case TrackType::Activation: {
                LayerComponent* l = scene.layers.GetComponent(e);
                if (l == nullptr) l = &scene.layers.Create(e);
                const uint32_t on = originals_[tr.target].layerMask;
                l->layerMask = tr.ActiveAt(t) ? on : 0u;
                break;
            }
            default:
                break;
        }
    }
    lastEvaluated_ = t;
    dirty_ = false;
}

void ScenarioPlayer::StopPreview (Scene& scene) {
    for (auto& kv : originals_) {
        const Entity e = Resolve(scene, kv.first);
        if (e == INVALID_ENTITY) continue;
        const Original& o = kv.second;
        if (o.hasTransform) {
            if (TransformComponent* t = scene.transforms.GetComponent(e)) {
                t->scale_local = XMFLOAT3(o.s[0], o.s[1], o.s[2]);
                t->rotation_local = XMFLOAT4(o.r[0], o.r[1], o.r[2], o.r[3]);
                t->translation_local = XMFLOAT3(o.t[0], o.t[1], o.t[2]);
                t->world_translation_x = (world_float)o.world[0];
                t->world_translation_y = (world_float)o.world[1];
                t->world_translation_z = (world_float)o.world[2];
                t->_flags = o.flags;
                t->SetDirty();
            }
        }
        if (o.hasLens) {
            if (CameraComponent* c = scene.cameras.GetComponent(e)) {
                c->fov = o.fov; c->focal_length = o.focal; c->aperture_size = o.aperture;
                c->SetDirty();
            }
        }
        if (o.hasLight) {
            if (LightComponent* l = scene.lights.GetComponent(e)) {
                l->color = XMFLOAT3(o.color[0], o.color[1], o.color[2]);
                l->intensity = o.intensity;
            }
        }
        if (o.touchedLayer) {
            if (o.hasLayer) {
                if (LayerComponent* l = scene.layers.GetComponent(e)) l->layerMask = o.layerMask;
            } else if (scene.layers.Contains(e)) {
                scene.layers.Remove(e);
            }
        }
    }
    originals_.clear();
    previewing_ = false;
    cutCamera_ = INVALID_ENTITY;
    CameraManager::SetOverride(INVALID_ENTITY);
    dirty_ = true;
}

void ScenarioPlayer::PreUpdate (Scene& scene, float realDt) {
    Scenario* sc = Active();
    if (sc == nullptr) {
        if (rec_.on) RecordFinish(scene, false);
        return;
    }
    if (waitEdit_) {
        // Stop() puts the Play-mode snapshot back on a later frame: remembering "originals" before that would keep
        //	the simulated end state as the scene's own
        if (!PlayControl::Get().IsEditing()) return;
        waitEdit_ = false;
        originals_.clear();
        guidCache_.clear();
        dirty_ = true;
    }
    if (rec_.on) {
        // the scenario's other tracks at the frame about to be simulated, then one physics step
        PlayControl& pc = PlayControl::Get();
        if (!pc.Stepping() && !rec_.stepAsked && !pc.IsEditing()) {
            playing_ = false;
            const double t = double(rec_.frame + 1) / rec_.fps;
            if (t != time_) {
                time_ = t;
                dirty_ = true;
            }
            pc.stepDelta = float(1.0 / rec_.fps);
            pc.Step(1);
            rec_.stepAsked = true;
        }
        if (dirty_ || time_ != lastEvaluated_) Evaluate(scene);
        return;
    }
    if (playing_) {
        const PlayControl& pc = PlayControl::Get();
        const double dt = pc.IsEditing() ? (double)realDt : (double)pc.SceneDelta();
        const double t0 = time_;
        double t1 = t0 + dt;
        if (t1 >= sc->duration) {
            if (loop && sc->duration > 0.0) {
                t1 = std::fmod(t1, sc->duration);
            } else {
                t1 = sc->duration;
                playing_ = false;
            }
        }
        // events fire only in Play mode (scripts run there), going forward
        if (!pc.IsEditing()) {
            std::vector<Scenario::Fired> fired;
            if (t1 >= t0) {
                sc->EventsBetween(t0, t1, fired);
            } else {   // looped: the tail, then the head
                sc->EventsBetween(t0, sc->duration, fired);
                sc->EventsBetween(-1e-9, t1, fired);
            }
            for (const Scenario::Fired& f : fired) {
                const Entity e = Resolve(scene, f.track->target);
                auto it = scene.nativeComponents.instances.find(e);
                if (it == scene.nativeComponents.instances.end()) continue;
                for (auto& inst : it->second) {
                    if (inst.component && inst.name == "stScript") {
                        static_cast<st::ScriptComponent*>(inst.component.get())->CallEvent(f.marker->function.c_str(), nullptr, 0);
                    }
                }
            }
        }
        time_ = t1;
        dirty_ = true;
    }
    if (dirty_ || time_ != lastEvaluated_) {
        Evaluate(scene);
    }
}

void ScenarioPlayer::PostUpdate (Scene& scene) {
    if (rec_.on) {
        RecordCapture(scene);
        return;
    }
    if (Active() == nullptr || !driveCamera || cutCamera_ == INVALID_ENTITY) {
        if (CameraManager::Override() != INVALID_ENTITY && Active() == nullptr) {
            CameraManager::SetOverride(INVALID_ENTITY);
        }
        if (!driveCamera || cutCamera_ == INVALID_ENTITY) CameraManager::SetOverride(INVALID_ENTITY);
        return;
    }
    CameraManager::SetOverride(cutCamera_);
    CameraManager::DriveFromEntity(scene, cutCamera_);
}

bool ScenarioPlayer::StartPhysicsRecording (Scene& scene, double seconds, double fps, std::string* error) {
    auto fail = [&] (const std::string& e) {
        if (error) *error = e;
        recMessage_ = e;
        return false;
    };
    if (rec_.on) return fail("already recording");
    Scenario* sc = Active();
    if (sc == nullptr) return fail("no active scenario");
    PlayControl& pc = PlayControl::Get();
    if (!pc.IsEditing()) return fail("stop Play mode first (recording starts from Edit mode and puts the scene back after)");
    if (!(fps > 0.0)) fps = sc->fps;
    if (!(seconds > 0.0)) seconds = sc->duration;
    // hand-keyed bodies are left to their keys; earlier recordings are replaced
    std::vector<std::string> keyed;
    for (const Track& t : sc->tracks) {
        if (t.type == TrackType::Transform && !t.recorded) keyed.push_back(t.target);
    }
    Rec r;
    for (size_t i = 0; i < scene.rigidbodies.GetCount(); ++i) {
        const Entity e = scene.rigidbodies.GetEntity(i);
        const RigidBodyPhysicsComponent& rb = scene.rigidbodies[i];
        if (rb.mass <= 0.0f || rb.IsKinematic() || !scene.transforms.Contains(e)) continue;
        const std::string guid = wi::scene::EnsureEntityGUID(scene, e);   // (before Play: the snapshot keeps it)
        if (std::find(keyed.begin(), keyed.end(), guid) != keyed.end()) continue;
        const NameComponent* n = scene.names.GetComponent(e);
        r.guids.push_back(guid);
        r.labels.push_back(n != nullptr && !n->name.empty() ? n->name : "Entity " + std::to_string(e));
    }
    if (r.guids.empty()) return fail("no dynamic rigid body to record (give objects a Rigid Body with mass > 0)");
    StopPreview(scene);
    r.on = true;
    r.fps = fps;
    r.total = std::max(1, int(std::llround(seconds * fps)));
    r.scenario = sc->name;
    r.keys.resize(r.guids.size());
    // the start picture (time 0)
    time_ = 0.0;
    playing_ = false;
    Evaluate(scene);
    for (size_t i = 0; i < r.guids.size(); ++i) {
        Key k;
        const Entity e = Resolve(scene, r.guids[i]);
        if (e != wi::ecs::INVALID_ENTITY && CaptureKey(scene, e, TrackType::Transform, k)) {
            k.time = 0.0;
            r.keys[i].push_back(k);
        }
    }
    originals_.clear();   // (Play mode's snapshot is what puts the scene back)
    previewing_ = false;
    rec_ = std::move(r);
    recMessage_ = "recording";
    // into Play mode (snapshot taken), paused; one step at a time from here. Play() first: a step simulates physics
    //	only when the last play state was Playing (not PlayingNoPhysics, which a Scenario-time link uses)
    pc.stepDelta = float(1.0 / fps);
    pc.Play();
    pc.Step(1);
    rec_.stepAsked = true;
    rec_.lastSceneFrame = 0;
    return true;
}

void ScenarioPlayer::CancelPhysicsRecording () {
    if (rec_.on) RecordFinish(wi::scene::GetScene(), false);
}

void ScenarioPlayer::RecordCapture (Scene& scene) {
    PlayControl& pc = PlayControl::Get();
    if (pc.IsEditing()) {
        return;   // (the first step from Edit mode enters Play on the next frame)
    }
    const int64_t sf = int64_t(pc.SceneFrames());
    if (sf == rec_.lastSceneFrame || pc.Stepping()) {
        return;   // no new simulated frame yet
    }
    rec_.lastSceneFrame = sf;
    rec_.stepAsked = false;
    ++rec_.frame;
    const double t = double(rec_.frame) / rec_.fps;
    for (size_t i = 0; i < rec_.guids.size(); ++i) {
        Key k;
        const Entity e = Resolve(scene, rec_.guids[i]);
        if (e != wi::ecs::INVALID_ENTITY && CaptureKey(scene, e, TrackType::Transform, k)) {
            k.time = t;
            rec_.keys[i].push_back(std::move(k));
        }
    }
    if (rec_.frame >= rec_.total) {
        RecordFinish(scene, true);
    }
}

void ScenarioPlayer::RecordFinish (Scene& scene, bool keep) {
    Rec r = std::move(rec_);
    rec_ = Rec{};
    originals_.clear();
    previewing_ = false;
    guidCache_.clear();   // (Play mode's restore renumbers entities)
    PlayControl::Get().Stop();   // back to Edit mode: the scene as it was before the recording
    waitEdit_ = true;
    dirty_ = true;
    if (!keep) {
        recMessage_ = "recording cancelled";
        return;
    }
    Scenario* sc = set_.Find(r.scenario);
    if (sc == nullptr) {
        recMessage_ = "the scenario went away while recording";
        return;
    }
    sc->tracks.erase(std::remove_if(sc->tracks.begin(), sc->tracks.end(), [&] (const Track& t) {
        return t.recorded && std::find(r.guids.begin(), r.guids.end(), t.target) != r.guids.end();
    }), sc->tracks.end());
    size_t made = 0;
    for (size_t i = 0; i < r.guids.size(); ++i) {
        if (r.keys[i].size() < 2) continue;
        Track t;
        t.type = TrackType::Transform;
        t.target = r.guids[i];
        t.label = r.labels[i];
        t.recorded = true;
        t.keys = std::move(r.keys[i]);
        sc->tracks.push_back(std::move(t));
        ++made;
    }
    sc->duration = std::max(sc->duration, double(r.total) / r.fps);
    recMessage_ = "recorded " + std::to_string(made) + (made == 1 ? " body, " : " bodies, ") + std::to_string(r.total) + " frames";
    time_ = 0.0;
}

bool ScenarioPlayer::CaptureKey (Scene& scene, Entity e, TrackType type, Key& out) {
    out.v.assign((size_t)ChannelCount(type), 0.0f);
    switch (type) {
        case TrackType::Transform: {
            const TransformComponent* t = scene.transforms.GetComponent(e);
            if (t == nullptr) return false;
            if (t->IsLargeWorld()) {
                out.v[TX] = (float)t->GetWorldPositionX();
                out.v[TY] = (float)t->GetWorldPositionY();
                out.v[TZ] = (float)t->GetWorldPositionZ();
            } else {
                out.v[TX] = t->translation_local.x;
                out.v[TY] = t->translation_local.y;
                out.v[TZ] = t->translation_local.z;
            }
            out.v[RX] = t->rotation_local.x; out.v[RY] = t->rotation_local.y;
            out.v[RZ] = t->rotation_local.z; out.v[RW] = t->rotation_local.w;
            out.v[SX] = t->scale_local.x; out.v[SY] = t->scale_local.y; out.v[SZ] = t->scale_local.z;
            return true;
        }
        case TrackType::Lens: {
            const CameraComponent* c = scene.cameras.GetComponent(e);
            if (c == nullptr) return false;
            out.v[LENS_FOV] = c->fov;
            out.v[LENS_FOCAL] = c->focal_length;
            out.v[LENS_APERTURE] = c->aperture_size;
            return true;
        }
        case TrackType::Light: {
            const LightComponent* l = scene.lights.GetComponent(e);
            if (l == nullptr) return false;
            out.v[LIGHT_R] = l->color.x; out.v[LIGHT_G] = l->color.y; out.v[LIGHT_B] = l->color.z;
            out.v[LIGHT_INTENSITY] = l->intensity;
            return true;
        }
        default:
            return false;
    }
}

namespace {

// The frame hooks. Order -100: before other systems read transforms / the camera.
struct ScenarioSystem : st::AppSystem {
    const char* Name () const override { return "scenario"; }
    int Order () const override { return -100; }
    void PreUpdate (float dt) override {
        ScenarioPlayer::Get().PreUpdate(wi::scene::GetScene(), dt);
    }
    void Update (Scene& scene, float /*dt*/) override {
        ScenarioPlayer::Get().PostUpdate(scene);
    }
};

} // namespace

ST_REGISTER_APP_SYSTEM(ScenarioSystem)

} // namespace st::scenario

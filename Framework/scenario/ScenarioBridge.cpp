#include "scenario/ScenarioBridge.h"

#include "dev/EditorBridge.h"
#include "io/Gr3ds.h"
#include "scenario/Gr3dsScene.h"
#include "scenario/ScenarioPlayer.h"
#include "stApp.h"
#include "stNativeComponent.h"
#include "wiScene.h"

#include <cmath>

using st::json::Value;
using wi::ecs::Entity;
using wi::ecs::INVALID_ENTITY;
using WScene = wi::scene::Scene;

namespace st::scenario {

namespace {

Entity FindEntity (WScene& scene, const Value& a, const char* key, std::string& err) {
    const Value& v = a[key];
    if (v.IsNumber()) {
        const Entity e = (Entity)v.AsInt();
        if (!scene.transforms.Contains(e) && !scene.names.Contains(e)) {
            err = "no entity " + std::to_string(e);
            return INVALID_ENTITY;
        }
        return e;
    }
    const std::string name = v.IsString() ? v.AsString() : a["name"].AsString();
    if (name.empty()) {
        err = std::string("give '") + key + "' (id or name)";
        return INVALID_ENTITY;
    }
    const Entity e = scene.Entity_FindByName(name);
    if (e == INVALID_ENTITY) err = "no entity named '" + name + "'";
    return e;
}

bool TypeFromString (const std::string& s, TrackType& out) {
    if (s.empty() || s == "transform") { out = TrackType::Transform; return true; }
    if (s == "lens") { out = TrackType::Lens; return true; }
    if (s == "light") { out = TrackType::Light; return true; }
    return false;
}

std::string Label (WScene& scene, Entity e) {
    const wi::scene::NameComponent* n = scene.names.GetComponent(e);
    return n != nullptr && !n->name.empty() ? n->name : "Entity " + std::to_string(e);
}

Value ScenarioJson (const Scenario& s) {
    Value o = Value::Object();
    o.Set("name", s.name);
    o.Set("duration", s.duration);
    o.Set("fps", s.fps);
    Value tracks = Value::Array();
    for (const Track& t : s.tracks) {
        Value tj = Value::Object();
        tj.Set("type", TrackTypeName(t.type));
        tj.Set("target", t.target);
        tj.Set("label", t.label);
        tj.Set("muted", t.muted);
        tj.Set("keys", (int64_t)t.keys.size());
        tj.Set("cuts", (int64_t)t.cuts.size());
        tj.Set("bars", (int64_t)t.bars.size());
        tj.Set("markers", (int64_t)t.markers.size());
        tracks.push_back(std::move(tj));
    }
    o.Set("tracks", std::move(tracks));
    return o;
}

Value ScenarioSetJson (const ScenarioSet& set) {
    Value a = Value::Array();
    for (const Scenario& s : set.items) a.push_back(ScenarioJson(s));
    return a;
}

Value CamerasJson (WScene& scene) {
    Value a = Value::Array();
    for (size_t i = 0; i < scene.cameras.GetCount(); ++i) {
        const Entity e = scene.cameras.GetEntity(i);
        if (!scene.transforms.Contains(e)) continue;
        Value c = Value::Object();
        c.Set("id", (int64_t)e);
        c.Set("guid", wi::scene::EnsureEntityGUID(scene, e));
        c.Set("name", Label(scene, e));
        a.push_back(std::move(c));
    }
    return a;
}

Scenario* ActiveOrError (std::string& err) {
    Scenario* sc = ScenarioPlayer::Get().Active();
    if (sc == nullptr) err = "no active scenario (scenario.new or scenario.activate)";
    return sc;
}

} // namespace

void RegisterBridgeCommands (st::dev::EditorBridge& bridge, st::App& app) {
    auto S = [] () -> WScene& { return wi::scene::GetScene(); };

    bridge.Register("gr3ds.open", "{path} -> opens a .gr3ds (scene + resources + scenarios) as the scene; poll ping until loading is false",
        [&app] (const Value& a, std::string& err) {
        const std::string path = a["path"].AsString();
        if (path.empty()) { err = "path required"; return Value(); }
        if (!OpenGr3dsScene(app.sceneManager, path, &err)) return Value();
        return Value("loading " + path);
    });
    bridge.Register("gr3ds.save", "{path?} -> saves the scene as .gr3ds (default: the file it came from)",
        [S] (const Value& a, std::string& err) {
        std::string path = a["path"].AsString();
        if (path.empty()) path = CurrentGr3dsPath();
        if (path.empty()) { err = "path required (this scene did not come from a .gr3ds)"; return Value(); }
        if (!gr3ds::IsGr3dsPath(path)) { err = "path must end in .gr3ds"; return Value(); }
        if (!SaveGr3ds(S(), path, &err)) return Value();
        return Value(path);
    });
    bridge.Register("gr3ds.info", "{path} -> {name, scenarios, cameras} from the header (no scene load)",
        [] (const Value& a, std::string& err) {
        nbt::Tag header;
        if (!gr3ds::Read(a["path"].AsString(), header, nullptr, &err)) return Value();
        Value o = Value::Object();
        o.Set("name", header.getString("name"));
        ScenarioSet set;
        if (const nbt::Tag* s = header.get("scenarios")) set.Load(*s);
        o.Set("scenarios", ScenarioSetJson(set));
        Value cams = Value::Array();
        if (const nbt::Tag* c = header.get("cameras"); c && c->isList()) {
            for (const nbt::Tag& ct : c->items) {
                Value cj = Value::Object();
                cj.Set("guid", ct.getString("guid"));
                cj.Set("name", ct.getString("name"));
                cams.push_back(std::move(cj));
            }
        }
        o.Set("cameras", std::move(cams));
        return o;
    });
    bridge.Register("scenario.list", "{} -> {active, time, playing, gr3ds, items, cameras}",
        [S] (const Value&, std::string&) {
        ScenarioPlayer& p = ScenarioPlayer::Get();
        Value o = Value::Object();
        o.Set("active", p.ActiveName());
        o.Set("time", p.Time());
        o.Set("playing", p.Playing());
        o.Set("gr3ds", CurrentGr3dsPath());
        o.Set("items", ScenarioSetJson(p.Set()));
        o.Set("cameras", CamerasJson(S()));
        const Entity cut = p.CutCamera();
        o.Set("cut_camera", cut == INVALID_ENTITY ? Value() : Value(Label(S(), cut)));
        return o;
    });
    bridge.Register("scenario.new", "{name='Scenario', duration=10, fps=30} -> the name it got (made active)",
        [S] (const Value& a, std::string&) {
        ScenarioPlayer& p = ScenarioPlayer::Get();
        Scenario s;
        s.name = p.Set().UniqueName(a["name"].AsString().empty() ? std::string("Scenario") : a["name"].AsString());
        s.duration = std::max(0.1, a["duration"].AsNumber(10.0));
        s.fps = std::max(1.0, a["fps"].AsNumber(30.0));
        p.Set().items.push_back(s);
        p.SetActive(S(), s.name);
        p.SetTime(0.0);
        return Value(s.name);
    });
    bridge.Register("scenario.activate", "{name} -> active scenario ('' = none: the scene is put back)",
        [S] (const Value& a, std::string& err) {
        ScenarioPlayer& p = ScenarioPlayer::Get();
        const std::string name = a["name"].AsString();
        if (!name.empty() && !p.Set().Find(name)) { err = "no scenario '" + name + "'"; return Value(); }
        p.SetActive(S(), name);
        return Value(p.ActiveName());
    });
    bridge.Register("scenario.delete", "{name}", [S] (const Value& a, std::string& err) {
        ScenarioPlayer& p = ScenarioPlayer::Get();
        const std::string name = a["name"].AsString();
        if (!p.Set().Find(name)) { err = "no scenario '" + name + "'"; return Value(); }
        if (p.ActiveName() == name) p.SetActive(S(), "");
        auto& items = p.Set().items;
        items.erase(std::remove_if(items.begin(), items.end(), [&] (const Scenario& s) { return s.name == name; }), items.end());
        return Value(true);
    });
    bridge.Register("scenario.set_time", "{t, name?} -> jumps the active scenario (name: activate it first); applied this frame",
        [S] (const Value& a, std::string& err) {
        ScenarioPlayer& p = ScenarioPlayer::Get();
        const std::string name = a["name"].AsString();
        if (!name.empty() && name != p.ActiveName()) {
            if (!p.Set().Find(name)) { err = "no scenario '" + name + "'"; return Value(); }
            p.SetActive(S(), name);
        }
        if (ActiveOrError(err) == nullptr) return Value();
        p.Play(false);
        p.SetTime(std::max(0.0, a["t"].AsNumber(0.0)));
        return Value(p.Time());
    });
    bridge.Register("scenario.play", "{on=true, loop?}", [] (const Value& a, std::string& err) {
        ScenarioPlayer& p = ScenarioPlayer::Get();
        if (ActiveOrError(err) == nullptr) return Value();
        if (a["loop"].IsBool()) p.loop = a["loop"].AsBool();
        p.Play(a["on"].AsBool(true));
        return Value(p.Playing());
    });
    bridge.Register("scenario.key",
        "{id|name, type='transform'|'lens'|'light', t=playhead, position?[3], rotation?[4 xyzw], scale?[3], fov?(deg), intensity?, color?[3]} -> keys the entity's values",
        [S] (const Value& a, std::string& err) {
        WScene& scene = S();
        ScenarioPlayer& p = ScenarioPlayer::Get();
        Scenario* sc = ActiveOrError(err);
        if (sc == nullptr) return Value();
        const Entity e = FindEntity(scene, a, "id", err);
        if (e == INVALID_ENTITY) return Value();
        TrackType type;
        if (!TypeFromString(a["type"].AsString(), type)) { err = "type: transform, lens or light"; return Value(); }
        // apply what was given, then capture
        if (wi::scene::TransformComponent* t = scene.transforms.GetComponent(e)) {
            const Value& pos = a["position"];
            if (pos.IsArray() && pos.size() == 3) {
                if (t->IsLargeWorld()) t->SetWorldPosition(pos.At(0).AsNumber(), pos.At(1).AsNumber(), pos.At(2).AsNumber());
                else t->translation_local = XMFLOAT3(pos.At(0).AsFloat(), pos.At(1).AsFloat(), pos.At(2).AsFloat());
            }
            const Value& rot = a["rotation"];
            if (rot.IsArray() && rot.size() == 4) t->rotation_local = XMFLOAT4(rot.At(0).AsFloat(), rot.At(1).AsFloat(), rot.At(2).AsFloat(), rot.At(3).AsFloat());
            const Value& scl = a["scale"];
            if (scl.IsArray() && scl.size() == 3) t->scale_local = XMFLOAT3(scl.At(0).AsFloat(), scl.At(1).AsFloat(), scl.At(2).AsFloat());
            t->SetDirty();
        }
        if (wi::scene::CameraComponent* c = scene.cameras.GetComponent(e); c && a["fov"].IsNumber()) {
            c->fov = XMConvertToRadians(a["fov"].AsFloat());
            c->SetDirty();
        }
        if (wi::scene::LightComponent* l = scene.lights.GetComponent(e)) {
            if (a["intensity"].IsNumber()) l->intensity = a["intensity"].AsFloat();
            const Value& col = a["color"];
            if (col.IsArray() && col.size() == 3) l->color = XMFLOAT3(col.At(0).AsFloat(), col.At(1).AsFloat(), col.At(2).AsFloat());
        }
        Key k;
        if (!ScenarioPlayer::CaptureKey(scene, e, type, k)) { err = std::string("entity has nothing a ") + TrackTypeName(type) + " track animates"; return Value(); }
        k.time = a["t"].IsNumber() ? std::max(0.0, a["t"].AsNumber()) : p.Time();
        Track& tr = sc->FindOrAdd(type, wi::scene::EnsureEntityGUID(scene, e), Label(scene, e));
        tr.SetKey(k);
        p.MarkDirty();
        Value o = Value::Object();
        o.Set("track", TrackTypeName(type));
        o.Set("t", k.time);
        o.Set("keys", (int64_t)tr.keys.size());
        return o;
    });
    bridge.Register("scenario.cut", "{t, camera: id|name} -> Camera Cuts: this camera from t", [S] (const Value& a, std::string& err) {
        WScene& scene = S();
        Scenario* sc = ActiveOrError(err);
        if (sc == nullptr) return Value();
        const Entity cam = FindEntity(scene, a, "camera", err);
        if (cam == INVALID_ENTITY) return Value();
        Track& tr = sc->FindOrAdd(TrackType::CameraCuts, "", "Camera Cuts");
        const double t = std::max(0.0, a["t"].AsNumber(0.0));
        const std::string guid = wi::scene::EnsureEntityGUID(scene, cam);
        bool replaced = false;
        for (Cut& c : tr.cuts) {
            if (std::fabs(c.time - t) < 1e-6) { c.camera = guid; replaced = true; }
        }
        if (!replaced) tr.cuts.push_back({ t, guid });
        tr.Sort();
        ScenarioPlayer::Get().MarkDirty();
        return Value((int64_t)tr.cuts.size());
    });
    bridge.Register("scenario.bar", "{id|name, start, end} -> Activation: the entity is shown in [start, end)", [S] (const Value& a, std::string& err) {
        WScene& scene = S();
        Scenario* sc = ActiveOrError(err);
        if (sc == nullptr) return Value();
        const Entity e = FindEntity(scene, a, "id", err);
        if (e == INVALID_ENTITY) return Value();
        Track& tr = sc->FindOrAdd(TrackType::Activation, wi::scene::EnsureEntityGUID(scene, e), Label(scene, e));
        const double s0 = std::max(0.0, a["start"].AsNumber(0.0));
        tr.bars.push_back({ s0, std::max(s0, a["end"].AsNumber(s0 + 1.0)) });
        tr.Sort();
        ScenarioPlayer::Get().MarkDirty();
        return Value((int64_t)tr.bars.size());
    });
    bridge.Register("scenario.marker", "{id|name, t, function} -> Event: calls the entity's script function when played past t (Play mode)",
        [S] (const Value& a, std::string& err) {
        WScene& scene = S();
        Scenario* sc = ActiveOrError(err);
        if (sc == nullptr) return Value();
        const Entity e = FindEntity(scene, a, "id", err);
        if (e == INVALID_ENTITY) return Value();
        const std::string fn = a["function"].AsString();
        if (fn.empty()) { err = "function required"; return Value(); }
        Track& tr = sc->FindOrAdd(TrackType::Event, wi::scene::EnsureEntityGUID(scene, e), Label(scene, e));
        tr.markers.push_back({ std::max(0.0, a["t"].AsNumber(0.0)), fn });
        tr.Sort();
        return Value((int64_t)tr.markers.size());
    });
}

} // namespace st::scenario

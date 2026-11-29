#include "scenario/Scenario.h"

#include <algorithm>
#include <cmath>

namespace st::scenario {

double EaseAt (const float e[4], double x) {
    x = std::clamp(x, 0.0, 1.0);
    const double x1 = std::clamp((double)e[0], 0.0, 1.0);
    const double y1 = e[1];
    const double x2 = std::clamp((double)e[2], 0.0, 1.0);
    const double y2 = e[3];
    auto bez = [] (double a, double b, double t) {   // 1-D cubic from 0 to 1 with inner points a, b
        const double u = 1.0 - t;
        return 3.0 * u * u * t * a + 3.0 * u * t * t * b + t * t * t;
    };
    // solve x(t) = x: Newton, then bisection if it wanders
    double t = x;
    for (int i = 0; i < 8; ++i) {
        const double fx = bez(x1, x2, t) - x;
        const double u = 1.0 - t;
        const double d = 3.0 * u * u * x1 + 6.0 * u * t * (x2 - x1) + 3.0 * t * t * (1.0 - x2);
        if (std::fabs(fx) < 1e-7 || std::fabs(d) < 1e-6) {
            break;
        }
        t = std::clamp(t - fx / d, 0.0, 1.0);
    }
    if (std::fabs(bez(x1, x2, t) - x) > 1e-5) {
        double lo = 0.0;
        double hi = 1.0;
        for (int i = 0; i < 40; ++i) {
            t = (lo + hi) * 0.5;
            if (bez(x1, x2, t) < x) {
                lo = t;
            } else {
                hi = t;
            }
        }
    }
    return bez(y1, y2, t);
}

const char* TrackTypeName (TrackType t) {
    switch (t) {
        case TrackType::Transform:  return "Transform";
        case TrackType::CameraCuts: return "Camera Cuts";
        case TrackType::Activation: return "Activation";
        case TrackType::Event:      return "Event";
        case TrackType::Lens:       return "Lens";
        case TrackType::Light:      return "Light";
    }
    return "?";
}

int ChannelCount (TrackType t) {
    switch (t) {
        case TrackType::Transform: return TRANSFORM_CHANNELS;
        case TrackType::Lens:      return LENS_CHANNELS;
        case TrackType::Light:     return LIGHT_CHANNELS;
        default:                   return 0;
    }
}

bool IsKeyed (TrackType t) {
    return ChannelCount(t) > 0;
}

bool Key::Linear () const {
    return !hold && ease[0] == 0.0f && ease[1] == 0.0f && ease[2] == 1.0f && ease[3] == 1.0f;
}

// shortest-arc slerp of quaternions a -> b (xyzw), normalised
static void Slerp (const float* a, const float* b, double t, float* out) {
    double bx = b[0], by = b[1], bz = b[2], bw = b[3];
    double d = a[0] * bx + a[1] * by + a[2] * bz + a[3] * bw;
    if (d < 0.0) {
        d = -d;
        bx = -bx; by = -by; bz = -bz; bw = -bw;
    }
    double wa, wb;
    if (d > 0.9995) {
        wa = 1.0 - t;
        wb = t;
    } else {
        const double th = std::acos(std::clamp(d, -1.0, 1.0));
        const double s = std::sin(th);
        wa = std::sin((1.0 - t) * th) / s;
        wb = std::sin(t * th) / s;
    }
    double x = wa * a[0] + wb * bx;
    double y = wa * a[1] + wb * by;
    double z = wa * a[2] + wb * bz;
    double w = wa * a[3] + wb * bw;
    const double n = std::sqrt(x * x + y * y + z * z + w * w);
    if (n > 0.0) {
        x /= n; y /= n; z /= n; w /= n;
    } else {
        x = 0; y = 0; z = 0; w = 1;
    }
    out[0] = (float)x; out[1] = (float)y; out[2] = (float)z; out[3] = (float)w;
}

bool Track::Sample (double t, float* out) const {
    const int n = ChannelCount(type);
    if (n == 0 || keys.empty()) {
        return false;
    }
    auto copy = [&] (const Key& k) {
        for (int c = 0; c < n; ++c) {
            out[c] = c < (int)k.v.size() ? k.v[c] : 0.0f;
        }
    };
    if (t <= keys.front().time) {
        copy(keys.front());
        return true;
    }
    if (t >= keys.back().time) {
        copy(keys.back());
        return true;
    }
    // first key after t
    auto it = std::upper_bound(keys.begin(), keys.end(), t,
        [] (double v, const Key& k) { return v < k.time; });
    const Key& b = *it;
    const Key& a = *(it - 1);
    if (a.hold) {
        copy(a);
        return true;
    }
    const double span = b.time - a.time;
    double u = span > 0.0 ? (t - a.time) / span : 1.0;
    if (!a.Linear()) {
        u = EaseAt(a.ease, u);
    }
    auto at = [] (const Key& k, int c) { return c < (int)k.v.size() ? k.v[c] : 0.0f; };
    for (int c = 0; c < n; ++c) {
        out[c] = (float)(at(a, c) + (at(b, c) - at(a, c)) * u);
    }
    if (type == TrackType::Transform && a.v.size() >= RW + 1 && b.v.size() >= RW + 1) {
        Slerp(&a.v[RX], &b.v[RX], u, &out[RX]);
    }
    return true;
}

bool Track::ActiveAt (double t) const {
    for (const Bar& b : bars) {
        if (t >= b.start && t < b.end) {
            return true;
        }
    }
    return false;
}

const std::string* Track::CutAt (double t) const {
    const std::string* cam = nullptr;
    for (const Cut& c : cuts) {
        if (c.time <= t + 1e-9) {
            cam = &c.camera;
        } else {
            break;
        }
    }
    return cam;
}

void Track::Sort () {
    std::stable_sort(keys.begin(), keys.end(), [] (const Key& a, const Key& b) { return a.time < b.time; });
    std::stable_sort(cuts.begin(), cuts.end(), [] (const Cut& a, const Cut& b) { return a.time < b.time; });
    std::stable_sort(bars.begin(), bars.end(), [] (const Bar& a, const Bar& b) { return a.start < b.start; });
    std::stable_sort(markers.begin(), markers.end(), [] (const Marker& a, const Marker& b) { return a.time < b.time; });
}

size_t Track::SetKey (const Key& k) {
    for (size_t i = 0; i < keys.size(); ++i) {
        if (std::fabs(keys[i].time - k.time) < 1e-6) {
            keys[i].v = k.v;   // keep the existing ease / hold
            return i;
        }
    }
    keys.push_back(k);
    Sort();
    for (size_t i = 0; i < keys.size(); ++i) {
        if (std::fabs(keys[i].time - k.time) < 1e-6) {
            return i;
        }
    }
    return keys.size() - 1;
}

double Track::End () const {
    double e = 0.0;
    if (!keys.empty()) e = std::max(e, keys.back().time);
    if (!cuts.empty()) e = std::max(e, cuts.back().time);
    for (const Bar& b : bars) e = std::max(e, b.end);
    if (!markers.empty()) e = std::max(e, markers.back().time);
    return e;
}

Track* Scenario::CameraCuts () {
    for (Track& t : tracks) {
        if (t.type == TrackType::CameraCuts) return &t;
    }
    return nullptr;
}

const Track* Scenario::CameraCuts () const {
    for (const Track& t : tracks) {
        if (t.type == TrackType::CameraCuts) return &t;
    }
    return nullptr;
}

Track* Scenario::Find (TrackType type, const std::string& target) {
    for (Track& t : tracks) {
        if (t.type == type && (type == TrackType::CameraCuts || t.target == target)) return &t;
    }
    return nullptr;
}

Track& Scenario::FindOrAdd (TrackType type, const std::string& target, const std::string& label) {
    if (Track* t = Find(type, target)) {
        return *t;
    }
    Track t;
    t.type = type;
    t.target = type == TrackType::CameraCuts ? std::string() : target;
    t.label = label;
    if (type == TrackType::CameraCuts) {
        tracks.insert(tracks.begin(), std::move(t));   // the shot list sits on top
        return tracks.front();
    }
    tracks.push_back(std::move(t));
    return tracks.back();
}

void Scenario::EventsBetween (double t0, double t1, std::vector<Fired>& out) const {
    if (t1 <= t0) {
        return;
    }
    for (const Track& tr : tracks) {
        if (tr.type != TrackType::Event || tr.muted) continue;
        for (const Marker& m : tr.markers) {
            if (m.time > t0 && m.time <= t1) {
                out.push_back({ &tr, &m });
            }
        }
    }
}

// ---- NBT -------------------------------------------------------------------------------

static nbt::Tag Floats (const float* v, size_t n) {
    nbt::Tag l = nbt::Tag::List(nbt::Type::Float);
    for (size_t i = 0; i < n; ++i) l.add(nbt::Tag::Float(v[i]));
    return l;
}

static void ReadFloats (const nbt::Tag* l, float* out, size_t n) {
    if (!l || !l->isList()) return;
    for (size_t i = 0; i < n && i < l->items.size(); ++i) out[i] = (float)l->items[i].asDouble();
}

nbt::Tag Scenario::Save () const {
    nbt::Tag s = nbt::Tag::Compound();
    s.putString("name", name);
    s.putDouble("duration", duration);
    s.putDouble("fps", fps);
    nbt::Tag tl = nbt::Tag::List(nbt::Type::Compound);
    for (const Track& t : tracks) {
        nbt::Tag tt = nbt::Tag::Compound();
        tt.putInt("type", (int)t.type);
        tt.putString("target", t.target);
        tt.putString("label", t.label);
        tt.putBool("muted", t.muted);
        if (t.recorded) tt.putBool("recorded", true);
        if (!t.keys.empty()) {
            nbt::Tag kl = nbt::Tag::List(nbt::Type::Compound);
            for (const Key& k : t.keys) {
                nbt::Tag kt = nbt::Tag::Compound();
                kt.putDouble("t", k.time);
                kt.put("v", Floats(k.v.data(), k.v.size()));
                if (!k.Linear() || k.hold) {
                    kt.put("ease", Floats(k.ease, 4));
                    kt.putBool("hold", k.hold);
                }
                kl.add(std::move(kt));
            }
            tt.put("keys", std::move(kl));
        }
        if (!t.cuts.empty()) {
            nbt::Tag cl = nbt::Tag::List(nbt::Type::Compound);
            for (const Cut& c : t.cuts) {
                nbt::Tag ct = nbt::Tag::Compound();
                ct.putDouble("t", c.time);
                ct.putString("camera", c.camera);
                cl.add(std::move(ct));
            }
            tt.put("cuts", std::move(cl));
        }
        if (!t.bars.empty()) {
            nbt::Tag bl = nbt::Tag::List(nbt::Type::Compound);
            for (const Bar& b : t.bars) {
                nbt::Tag bt = nbt::Tag::Compound();
                bt.putDouble("start", b.start);
                bt.putDouble("end", b.end);
                bl.add(std::move(bt));
            }
            tt.put("bars", std::move(bl));
        }
        if (!t.markers.empty()) {
            nbt::Tag ml = nbt::Tag::List(nbt::Type::Compound);
            for (const Marker& m : t.markers) {
                nbt::Tag mt = nbt::Tag::Compound();
                mt.putDouble("t", m.time);
                mt.putString("function", m.function);
                ml.add(std::move(mt));
            }
            tt.put("markers", std::move(ml));
        }
        tl.add(std::move(tt));
    }
    s.put("tracks", std::move(tl));
    return s;
}

bool Scenario::Load (const nbt::Tag& s) {
    if (!s.isCompound()) {
        return false;
    }
    name = s.getString("name", "Scenario");
    duration = s.getDouble("duration", 10.0);
    fps = s.getDouble("fps", 30.0);
    if (!(fps > 0.0)) fps = 30.0;
    if (!(duration > 0.0)) duration = 10.0;
    tracks.clear();
    const nbt::Tag* tl = s.get("tracks");
    if (tl && tl->isList()) {
        for (const nbt::Tag& tt : tl->items) {
            Track t;
            const int type = tt.getInt("type", 0);
            if (type < 0 || type > (int)TrackType::Light) continue;   // a newer track type: skipped
            t.type = (TrackType)type;
            t.target = tt.getString("target");
            t.label = tt.getString("label");
            t.muted = tt.getBool("muted");
            t.recorded = tt.getBool("recorded");
            const int n = ChannelCount(t.type);
            if (const nbt::Tag* kl = tt.get("keys"); kl && kl->isList()) {
                for (const nbt::Tag& kt : kl->items) {
                    Key k;
                    k.time = kt.getDouble("t");
                    k.v.assign((size_t)n, 0.0f);
                    ReadFloats(kt.get("v"), k.v.data(), (size_t)n);
                    ReadFloats(kt.get("ease"), k.ease, 4);
                    k.hold = kt.getBool("hold");
                    t.keys.push_back(std::move(k));
                }
            }
            if (const nbt::Tag* cl = tt.get("cuts"); cl && cl->isList()) {
                for (const nbt::Tag& ct : cl->items) {
                    t.cuts.push_back({ ct.getDouble("t"), ct.getString("camera") });
                }
            }
            if (const nbt::Tag* bl = tt.get("bars"); bl && bl->isList()) {
                for (const nbt::Tag& bt : bl->items) {
                    t.bars.push_back({ bt.getDouble("start"), bt.getDouble("end", 1.0) });
                }
            }
            if (const nbt::Tag* ml = tt.get("markers"); ml && ml->isList()) {
                for (const nbt::Tag& mt : ml->items) {
                    t.markers.push_back({ mt.getDouble("t"), mt.getString("function") });
                }
            }
            t.Sort();
            tracks.push_back(std::move(t));
        }
    }
    return true;
}

Scenario* ScenarioSet::Find (const std::string& name) {
    for (Scenario& s : items) {
        if (s.name == name) return &s;
    }
    return nullptr;
}

const Scenario* ScenarioSet::Find (const std::string& name) const {
    for (const Scenario& s : items) {
        if (s.name == name) return &s;
    }
    return nullptr;
}

std::string ScenarioSet::UniqueName (const std::string& base) const {
    if (!Find(base)) {
        return base;
    }
    for (int i = 2;; ++i) {
        std::string n = base + " " + std::to_string(i);
        if (!Find(n)) return n;
    }
}

nbt::Tag ScenarioSet::Save () const {
    nbt::Tag root = nbt::Tag::Compound();
    root.putInt("version", 1);
    nbt::Tag l = nbt::Tag::List(nbt::Type::Compound);
    for (const Scenario& s : items) l.add(s.Save());
    root.put("items", std::move(l));
    return root;
}

bool ScenarioSet::Load (const nbt::Tag& root) {
    items.clear();
    if (!root.isCompound()) {
        return false;
    }
    const nbt::Tag* l = root.get("items");
    if (l && l->isList()) {
        for (const nbt::Tag& t : l->items) {
            Scenario s;
            if (s.Load(t)) items.push_back(std::move(s));
        }
    }
    return true;
}

} // namespace st::scenario

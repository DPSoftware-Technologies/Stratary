// Standalone test for the pure Scenario model (Framework/scenario/Scenario). Built as the
// console executable `scenario_test`; returns the number of failed checks (0 = success).
#include "scenario/Scenario.h"

#include <cmath>
#include <cstdio>
#include <vector>

using namespace st::scenario;

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::printf("FAIL: %s\n", msg); ++failures; } } while (0)

static bool Near (double a, double b, double eps = 1e-4) {
    return std::fabs(a - b) < eps;
}

static Key TKey (double t, float x, float yawDeg) {
    Key k;
    k.time = t;
    k.v.assign(TRANSFORM_CHANNELS, 0.0f);
    k.v[TX] = x;
    const double h = yawDeg * 3.14159265358979 / 360.0;   // half angle about Y
    k.v[RY] = (float)std::sin(h);
    k.v[RW] = (float)std::cos(h);
    k.v[SX] = k.v[SY] = k.v[SZ] = 1.0f;
    return k;
}

int main() {
    // ease: linear identity, ease-in-out symmetric, ends fixed
    const float lin[4] = { 0, 0, 1, 1 };
    const float io[4] = { 0.42f, 0, 0.58f, 1 };
    CHECK(Near(EaseAt(lin, 0.3), 0.3), "linear ease");
    CHECK(Near(EaseAt(io, 0.5), 0.5, 1e-3), "ease-in-out middle");
    CHECK(EaseAt(io, 0.25) < 0.25, "ease-in starts slow");
    CHECK(Near(EaseAt(io, 0.0), 0.0) && Near(EaseAt(io, 1.0), 1.0), "ease ends");

    // transform track: lerp position, slerp rotation, flat outside
    Track tr;
    tr.type = TrackType::Transform;
    tr.target = "guid-a";
    tr.SetKey(TKey(2.0, 10.0f, 90.0f));
    tr.SetKey(TKey(0.0, 0.0f, 0.0f));
    CHECK(tr.keys.size() == 2 && tr.keys[0].time == 0.0, "keys sorted");
    float v[TRANSFORM_CHANNELS];
    CHECK(tr.Sample(1.0, v), "sample");
    CHECK(Near(v[TX], 5.0f), "position midpoint");
    CHECK(Near(v[RY], std::sin(22.5 * 3.14159265358979 / 180.0)), "rotation slerp midpoint (45 deg)");
    tr.Sample(-5.0, v);
    CHECK(Near(v[TX], 0.0f), "flat before first key");
    tr.Sample(50.0, v);
    CHECK(Near(v[TX], 10.0f), "flat after last key");

    // the same time sampled after going forward or backward is identical (pure)
    float a[TRANSFORM_CHANNELS], b[TRANSFORM_CHANNELS];
    tr.Sample(1.7, a);
    tr.Sample(0.2, b);
    tr.Sample(1.7, b);
    bool same = true;
    for (int i = 0; i < TRANSFORM_CHANNELS; ++i) same = same && a[i] == b[i];
    CHECK(same, "sampling is pure");

    // replace a key at the same time keeps the count
    tr.SetKey(TKey(2.0, 20.0f, 90.0f));
    CHECK(tr.keys.size() == 2, "SetKey replaces");
    tr.Sample(1.0, v);
    CHECK(Near(v[TX], 10.0f), "replaced key used");

    // hold
    tr.keys[0].hold = true;
    tr.Sample(1.9, v);
    CHECK(Near(v[TX], 0.0f), "hold keeps the value");
    tr.keys[0].hold = false;

    // eased segment differs from linear
    tr.keys[0].ease[0] = 0.42f; tr.keys[0].ease[2] = 0.58f;
    tr.Sample(0.5, v);
    CHECK(v[TX] < 5.0f, "eased segment is slower at the start");

    // camera cuts
    Scenario sc;
    sc.name = "intro";
    Track& cuts = sc.FindOrAdd(TrackType::CameraCuts, "", "Camera Cuts");
    cuts.cuts.push_back({ 0.0, "camA" });
    cuts.cuts.push_back({ 3.0, "camB" });
    CHECK(cuts.CutAt(-1.0) == nullptr, "no cut before the first");
    CHECK(cuts.CutAt(1.0) && *cuts.CutAt(1.0) == "camA", "cut A");
    CHECK(cuts.CutAt(3.0) && *cuts.CutAt(3.0) == "camB", "cut B at its start");

    // activation
    Track& act = sc.FindOrAdd(TrackType::Activation, "guid-b", "Box");
    act.bars.push_back({ 1.0, 2.0 });
    CHECK(!act.ActiveAt(0.5) && act.ActiveAt(1.0) && !act.ActiveAt(2.0), "activation bars");

    // events crossed forward only
    Track& ev = sc.FindOrAdd(TrackType::Event, "guid-c", "Door");
    ev.markers.push_back({ 1.5, "Open" });
    std::vector<Scenario::Fired> fired;
    sc.EventsBetween(1.0, 1.5, fired);
    CHECK(fired.size() == 1, "marker fires when crossed");
    fired.clear();
    sc.EventsBetween(1.5, 1.0, fired);
    CHECK(fired.empty(), "no events going backwards");
    fired.clear();
    sc.EventsBetween(1.5, 2.0, fired);
    CHECK(fired.empty(), "marker at t0 does not fire twice");

    sc.tracks.push_back(tr);
    CHECK(sc.CameraCuts() == &sc.tracks.front(), "cuts track on top");

    // NBT round trip through bytes
    ScenarioSet set;
    set.items.push_back(sc);
    CHECK(set.UniqueName("intro") == "intro 2", "unique name");
    std::vector<uint8_t> bytes;
    CHECK(st::nbt::write(set.Save(), "scenarios", bytes), "nbt write");
    st::nbt::Tag back;
    CHECK(st::nbt::read(bytes.data(), bytes.size(), back), "nbt read");
    ScenarioSet set2;
    CHECK(set2.Load(back) && set2.items.size() == 1, "set load");
    const Scenario* s2 = set2.Find("intro");
    CHECK(s2 && s2->tracks.size() == sc.tracks.size(), "tracks kept");
    if (s2) {
        const Track& t2 = s2->tracks.back();
        CHECK(t2.type == TrackType::Transform && t2.target == "guid-a", "track type / target kept");
        CHECK(t2.keys.size() == 2 && Near(t2.keys[0].ease[0], 0.42f), "ease kept");
        float c[TRANSFORM_CHANNELS], d[TRANSFORM_CHANNELS];
        tr.Sample(1.3, c);
        t2.Sample(1.3, d);
        bool eq = true;
        for (int i = 0; i < TRANSFORM_CHANNELS; ++i) eq = eq && Near(c[i], d[i], 1e-6);
        CHECK(eq, "same samples after round trip");
        CHECK(s2->CameraCuts() && s2->CameraCuts()->cuts.size() == 2, "cuts kept");
        CHECK(s2->tracks[2].markers.size() == 1 && s2->tracks[2].markers[0].function == "Open", "markers kept");
    }

    if (failures == 0) {
        std::printf("scenario_test: all passed\n");
    }
    return failures;
}

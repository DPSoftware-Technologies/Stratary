#pragma once
// LiveLink - the game as a live picture source for an outside tool (Garuda Redact's "Stratary
// Live" clip), dev builds only (it is driven through dev/EditorBridge).
//
// A tool opens a link with the bridge command `live.open {width, height}` and gets the name of
// a shared-memory block (dev/LiveShared.h). From then on nothing goes over the socket: the tool
// writes the camera and the time it wants into the block, the game renders a view of its own
// (a RenderPath3D beside the game path, like the editor's Camera Views - the game camera is never
// touched) and copies it back through a GPU readback ring, so neither side waits on the other.
//
// Time:
//   Free     the scene runs as it does; every frame while a tool is looking is rendered.
//   Stepped  the scene is paused and stepped (PlayControl::Step, 1 / fps each) to the frame the
//            tool asks for; an earlier frame restarts Play mode and steps again from the start.
//            Pictures on the way are published too, flagged stepping (settled 0): a tool playing
//            shows the newest; an export waits for slot.sceneFrame = the target and settled.
//   Scenario the tool names a scenario and its time; ScenarioPlayer is set to it before the scene
//            update (no stepping: exact in both directions); the game is held paused.
// Views (layout v2): up to 4 cameras rendered each frame from the same scene state - the game
// camera, a custom camera, a camera entity (EntityGUID), or the scenario's Camera Cuts camera.
// The request may name a .gr3ds to open. The Scenario panel's transport goes to a tool linked in
// Scenario time (SendTransport) so the tool's playhead and the scene stay one.
// A tool that stops looking (no heartbeat for 3 s) stops the renders; a pause the link made is
// released.
//
// st::App calls Update() right after EditorBridge::Pump() (before the scene update: the steps it
// asks for are taken this frame) and Render() after the editor's views.

#include "dev/Json.h"

#include <cstdint>
#include <memory>
#include <string>

namespace st { class App; }

namespace st::dev {

class EditorBridge;

class LiveLink {
public:
    static LiveLink& Get ();

    // the live.* bridge commands
    void RegisterCommands (EditorBridge& bridge, App& app);

    void Update ();
    void Render (float dt);
    // GPU resources and the shared block, before the device goes (st::App::Exit)
    void Shutdown ();

    bool Open () const;

    // A tool is linked in Scenario time: it drives the scenario's time (the Scenario panel sends
    //	its transport to the tool instead of playing by itself).
    bool ScenarioClient () const;
    // Tell the tool: 1 play, 2 pause, 3 seek (live::TransportCmd), at `time` of `scenario`.
    void SendTransport (int cmd, const std::string& scenario, double time);

private:
    LiveLink ();
    ~LiveLink ();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace st::dev

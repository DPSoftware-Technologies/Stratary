#pragma once
// Scene <-> .gr3ds (io/Gr3ds.h for the file layout).
//
//   SaveGr3ds   the live scene (resources embedded) + ScenarioPlayer's scenarios + a camera
//               list into one file. Stops the scenario preview for the length of the save, so
//               animated values never land in the file.
//   LoadGr3ds   the scene into `target` (a temporary scene - SceneFile merges it) and the
//               scenarios into ScenarioPlayer (owner = path).

#include "wiScene.h"

#include <string>

class SceneManager;

namespace st::scenario {

bool SaveGr3ds (wi::scene::Scene& scene, const std::string& path, std::string* error = nullptr);
bool LoadGr3ds (wi::scene::Scene& target, const std::string& path, std::string* error = nullptr);

// the .gr3ds the open scene came from / was last saved to ("" = not a .gr3ds scene)
const std::string& CurrentGr3dsPath ();
void SetCurrentGr3dsPath (const std::string& path);

// true once after LoadGr3ds: the editor's scene-switch reset keeps the scenarios that load
//	just set (any other scene switch clears them and the current path)
bool ConsumeFreshLoad ();

// Register `path` as a scene (named after the file) and queue its load; a second open of the
// scene already shown reloads it. False (error set) when the file is not a readable .gr3ds.
bool OpenGr3dsScene (SceneManager& scenes, const std::string& path, std::string* error = nullptr);

} // namespace st::scenario

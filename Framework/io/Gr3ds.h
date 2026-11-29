#pragma once
// .gr3ds - a Garuda Redact 3D scene: ONE self-contained file holding a scene, every resource
// it uses, and its scenarios (timelines). Garuda Redact's "Stratary" clip points at one; the
// Stratary editor (GarudaEnv) opens and saves it.
//
// Layout (little-endian):
//   char[4]  "GR3D"
//   u32      format version (1)
//   u32      header size, then the header: uncompressed NBT, root compound "gr3ds":
//              name (string), engine (string), scenarios (ScenarioSet compound),
//              cameras (list of {guid, name}), saved (long, unix seconds)
//   u64      raw size of the scene blob
//   u64      stored size, then the blob: zstd(.wiscene archive with resources embedded)
//
// The header comes first and is small, so ReadGr3ds(..., nullptr) (what GR does to list
// scenarios and cameras without the engine) never touches the scene bytes.
//
// This file is engine-free (NBT + zstd); scene save / load is scenario/Gr3dsScene.*.

#include "io/Nbt.h"

#include <cstdint>
#include <string>
#include <vector>

namespace st::gr3ds {

constexpr uint32_t kVersion = 1;

bool IsGr3dsPath (const std::string& path);

// write atomically (<path>.tmp then rename). sceneBlob = the raw .wiscene archive bytes.
bool Write (const std::string& path, const nbt::Tag& header, const std::vector<uint8_t>& sceneBlob,
            std::string* error = nullptr);
// read the header; when sceneBlob is non-null also the (decompressed) scene bytes.
bool Read (const std::string& path, nbt::Tag& header, std::vector<uint8_t>* sceneBlob,
           std::string* error = nullptr);

} // namespace st::gr3ds

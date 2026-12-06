#pragma once
// XXH64 and the logical-path rules are packlib's (libs/packlib/include/packlib/Hash.h).
// This header keeps the engine-side spelling st::asset::Hash64 / NormalizePath /
// AssetIdFromPath working.

#include <packlib/Hash.h>

namespace st::asset {
using namespace pk;
} // namespace st::asset

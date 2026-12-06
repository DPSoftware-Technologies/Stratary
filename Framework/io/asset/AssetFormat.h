#pragma once
// Stratary's asset formats: the pack container (.strd + .stafp<N>) comes from packlib
// (libs/packlib, a standalone library); this header adds what is Stratary's own - the
// .stsd scene descriptor and the wi::Archive facts the .wiscene converter relies on -
// and brings packlib's names into st::asset so engine code keeps spelling them
// st::asset::AssetPack, st::asset::Codec, ...
//
//   .strd / .stafp<N>   packlib/Format.h (index, payload parts, encryption)
//   .stsd               below: one map. NBT metadata for everything a human or a tool
//                       wants to read, plus the engine's entity payload as an
//                       out-of-band blob.

#include <cstdint>
#include <cstddef>

#include <packlib/Format.h>

namespace pk {
class AssetPack;          // packlib/Pack.h
class AssetPackWriter;    // packlib/PackWriter.h
} // namespace pk

namespace st::asset {

using namespace pk;

// Per-asset flag (packlib leaves AssetFlag_App0 to the application): the asset was
// lifted out of a .wiscene's embedded resource block.
inline constexpr uint32_t AssetFlag_FromScene = AssetFlag_App0;

inline constexpr char     kStsdMagic[8] = { 'S','T','S','D','\0','\0','\0','\0' };
inline constexpr uint32_t kStsdVersion  = 1;

// .stsd
//
// Layout:
//   [StsdHeader  ] 96 B at offset 0
//   [NBT block   ] one uncompressed big-endian NBT compound, root name "stsd"
//   [blob table  ] StsdBlob[blobCount]
//   [blob bytes  ] each kPartAlignment-aligned
//
// The NBT block carries what a person or a tool reads: scene name, source file,
// the referenced asset ID list, and an entity index (names, parents, transforms,
// native-component metadata) that makes a map greppable without loading the engine.
//
// The blob region carries what the ENGINE reads. Blob 0 is a complete, valid
// wi::Archive `.wiscene` - the original one, with its embedded resource block
// emptied. Keeping it as a whole archive rather than transcribing the ECS into NBT
// is deliberate:
//
//   - Wicked serializes ~40 component managers with their own versioned formats.
//     Transcribing them means re-implementing all of it, and re-implementing it
//     again every time the engine core moves. The engine already has a correct,
//     maintained serializer; this format's job is to move BYTES, not to duplicate it.
//   - It makes conversion exactly reversible. Splitting is a header patch plus a
//     copy, so the .wiscene that comes back out is byte-identical modulo resource
//     ordering - which is the property that lets a project adopt this and still
//     open the map in the editor.
//
// So the NBT is authoritative for metadata, the blob is authoritative for entities,
// and the two are never asked the same question.

enum class StsdBlobKind : uint32_t {
    Unknown       = 0,
    EcsArchive    = 1,  // blob 0: the resource-free .wiscene
    Thumbnail     = 2,  // jpg/png preview of the map
    Navmesh       = 3,  // reserved for a baked navigation mesh
    Lightmap      = 4,  // reserved
    ProjectCustom = 1000
};

struct StsdBlob {                    // 48 bytes
    uint64_t offset;                 // from the start of the .stsd file
    uint64_t storedSize;
    uint64_t originalSize;
    uint64_t contentHash;            // XXH64 of the original bytes
    uint32_t kind;                   // StsdBlobKind
    uint16_t codec;                  // Codec
    uint16_t reserved0;
    uint32_t chunkSize;              // ZstdChunked only
    uint32_t reserved1;
};
static_assert(sizeof(StsdBlob) == 48, "StsdBlob is an on-disk layout");

struct StsdHeader {                  // 96 bytes
    char     magic[8];               // kStsdMagic
    uint32_t version;                // kStsdVersion
    uint32_t flags;

    uint64_t packUuidLo;             // the pack this map's resources were packed into
    uint64_t packUuidHi;

    uint64_t nbtOffset;
    uint64_t nbtSize;

    uint64_t blobTableOffset;
    uint32_t blobCount;
    uint32_t reserved0;

    uint64_t assetRefCount;          // how many asset IDs the NBT's "assets" list holds
    uint64_t fileHash;               // XXH64 of [sizeof(StsdHeader), end of file)
    uint64_t reserved1[2];
};
static_assert(sizeof(StsdHeader) == 96, "StsdHeader is an on-disk layout");

// wi::Archive facts the converter relies on
//
// Splitting a .wiscene needs three things about the container, and all three are
// stable and checked at runtime rather than assumed:
//
//   1. The file opens with `uint64_t version` then `uint64_t properties`
//      (wi::Archive::Header, 16 B). properties.bits.thumbnail_data_size is the low 32
//      bits and properties.bits.compressed is bit 32.
//   2. From archive version 90 onward, wi::scene::Scene::Serialize writes, right
//      after a `uint32_t reserved` that the archive stores as 4 bytes:
//          uint64_t jumpBefore   // absolute offset of the embedded resource block
//          uint64_t jumpAfter    // absolute offset just past it
//      Both are offsets into the DECOMPRESSED stream, measured from byte 0 of the
//      file. That pair is what makes the split a patch instead of a re-encode: the
//      entity bytes are [afterJumps, jumpBefore) and the resources are
//      [jumpBefore, jumpAfter), and neither has to be understood to be moved.
//   3. The resource block is
//          uint64_t count
//          repeated: uint64_t nameLen, nameLen bytes, uint64_t flags, uint64_t dataLen,
//                    dataLen bytes
//      because wi::Archive widens every integer to 64 bits on the wire and writes a
//      std::string as length-then-chars.
//
// Archive versions below 90 have no jump pair and therefore no way to find the
// resource block without deserializing; the converter refuses them and says so.
inline constexpr uint64_t kMinSupportedArchiveVersion = 90;
inline constexpr uint32_t kArchiveHeaderSize          = 16;

} // namespace st::asset

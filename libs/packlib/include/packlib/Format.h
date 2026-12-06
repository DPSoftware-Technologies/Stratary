#pragma once
// packlib on-disk layout: a .strd index plus .stafp<N> payload parts.
//
// This header is the SINGLE definition of the container. The writer (PackWriter) and
// the reader (Pack) both include it and nothing else of each other, so a layout change
// is one edit and both sides move together.
//
// Why two kinds of file
//
//   .strd        "resource descriptor" - the INDEX. Which asset lives in which
//                 part, at what offset, how big, how compressed, what it hashes to.
//                 Small (about 80 bytes per asset), read once, kept mapped.
//   .stafp<N>     "asset fragment part N" - the PAYLOAD. Raw asset bytes back to
//                 back. N is a literal decimal counter: foo.stafp1, foo.stafp2, ...
//                 A part is capped (default 50 MB, hard max 100 MB) so a patch ships
//                 one part instead of one monolith, and so 32-bit mmap windows and
//                 FAT32/ExFAT sticks stay viable.
//
// (The extensions are historical - the format grew up inside the Stratary engine and
// shipped packs must keep opening. Renaming them is a format break, not a search and
// replace.)
//
// Why the index is a flat table
//
// A self-describing tree (NBT, JSON) has to be walked to find one entry. That is wrong
// for a 100,000-entry index that answers "where is asset X" during a load screen. So
// .strd is a flat, fixed-stride, memory-mappable table with a power-of-two
// open-addressed hash bucket array in front of it:
//
//      id -> bucket = id & (bucketCount-1) -> linear probe -> assetTable[i]
//
// Lookup is O(1), touches two cache lines, allocates nothing, and parses nothing:
// the mapped bytes ARE the data structure.
//
// Endianness and packing
//
// Little-endian, explicitly-sized fields, hand-padded so every struct has the same
// layout on every compiler without #pragma pack.
//
// Compatibility
//
// Every header carries a version. A reader refuses a version it does not know rather
// than guessing. Fields are append-only into reserved space; nothing is ever
// renumbered, because a shipped .strd on a player's disk outlives the source tree.
//
//   version 1   the original layout. Still what an UNENCRYPTED pack is written as, so
//               an older reader keeps opening every pack that does not need anything
//               new. The app identity (appId / familyId) lives in what version 1 called
//               reserved space and is simply ignored by such a reader.
//   version 2   an ENCRYPTED pack: a StrdCrypto block after the name heap and
//               encrypted asset payloads. A version 1 reader refuses it outright -
//               which is the point: it must not hand ciphertext to a decoder.

#include <cstdint>
#include <cstddef>

namespace pk {

// magic values
// 8 bytes so the struct stays 8-aligned and so `file` / a hex editor shows it plainly.
inline constexpr char kStrdMagic [8] = { 'S','T','R','D','\0','\0','\0','\0' };
inline constexpr char kStafpMagic[8] = { 'S','T','A','F','P','\0','\0','\0' };
inline constexpr char kCryptMagic[8] = { 'P','K','C','R','Y','P','T','\0' };

inline constexpr uint32_t kStrdVersionPlain     = 1;   // written for unencrypted packs
inline constexpr uint32_t kStrdVersionEncrypted = 2;   // written for encrypted packs
inline constexpr uint32_t kStrdVersionMax       = 2;   // newest this build reads
inline constexpr uint32_t kStafpVersion         = 1;

// Payload alignment inside a part. 4096 = one page and one NVMe sector, so a ranged
// read of an asset never straddles a page it does not need, and a mapped view starts
// where the OS wants it to. Costs at most 4 KB of slack per asset.
inline constexpr uint64_t kPartAlignment = 4096;

// Part size policy. `Default` is what the packer targets; `Max` is the ceiling the
// caller may raise it to. A single asset larger than the cap gets a part to itself
// and that part exceeds the cap - splitting one asset across two files would cost a
// second seek on every read of it, which is the one thing this format exists to
// avoid.
inline constexpr uint64_t kDefaultPartSize = 50ull  * 1024 * 1024;
inline constexpr uint64_t kMaxPartSize     = 100ull * 1024 * 1024;

// Frame size for Codec::ZstdChunked, and the segment size of an encrypted stored
// asset. Big enough that zstd's ratio is close to one-shot, small enough that a ranged
// read wastes at most one frame at each end.
inline constexpr uint32_t kDefaultChunkSize = 256 * 1024;

// enums

// What an asset IS. Drives tool grouping and the packer's default codec choice, and
// nothing in the read path - the bytes are the bytes. Values are on-disk state.
// The extension -> type table is ClassifyByExtension(); an application adds its own
// extensions with RegisterExtension().
enum class AssetType : uint16_t {
    Unknown   = 0,
    Texture   = 1,   // dds / ktx / basis - GPU-ready, often streamed by mip
    Image     = 2,   // png / jpg / tga / bmp - decoded at load
    Model     = 3,   // a model or scene container the application defines
    Mesh      = 4,   // raw mesh blob
    Material  = 5,
    Sound     = 6,   // wav / flac - short, fully loaded
    Music     = 7,   // ogg / mp3 - long, streamed
    Video     = 8,   // mp4 / webm
    Script    = 9,
    Font      = 10,
    Shader    = 11,  // cso / spv
    Scene     = 12,  // a map / level the application defines
    Animation = 13,
    Text      = 14,
    Json      = 15,
    Binary    = 16,  // known blob, no further meaning
    Template  = 17,  // a placeable object / prefab the application defines
    Custom    = 1000 // application-defined; per-asset app flags carry the discriminator
};

// How the payload is stored. The choice is per asset, not per pack, because the
// right answer differs by content: a .dds is already block-compressed and zstd buys
// ~2% for a decompress on every read, while a script or a mesh blob halves.
enum class Codec : uint16_t {
    None        = 0,  // stored verbatim. The only codec that supports a zero-copy
                      // mapped read, which is what makes texture mip streaming work.
    Zstd        = 1,  // one zstd frame over the whole asset. Smallest, but ANY read
                      // decompresses the whole thing - not streamable.
    ZstdChunked = 2   // fixed-size frames + an offset table. A ranged read touches
                      // only the frames it overlaps, so it is both compressed AND
                      // seekable. Default for anything large and compressible.
};

// Per-asset flags. Bit values are on-disk state - append only.
enum AssetFlags : uint32_t {
    AssetFlag_None       = 0,
    AssetFlag_Streamable = 1u << 0, // reader may serve sub-ranges cheaply (mips, audio)
    AssetFlag_Preload    = 1u << 1, // pull into memory when the pack is mounted
    AssetFlag_Generated  = 1u << 2, // produced by the packer, not authored
    AssetFlag_App0       = 1u << 3, // application-defined (Stratary: lifted out of a .wiscene)
    AssetFlag_Encrypted  = 1u << 4, // payload is segmented and sealed (see below)
    // bits 16..31 are free for applications
};

// Per-part flags.
enum PartFlags : uint32_t {
    PartFlag_None      = 0,
    PartFlag_Oversized = 1u << 0, // holds one asset larger than the size cap
};

// Per-pack flags (in the .strd header).
enum PackFlags : uint32_t {
    PackFlag_None        = 0,
    PackFlag_Verified    = 1u << 0, // hashes were computed at build time and are trustworthy
    PackFlag_AppSpecific = 1u << 1, // only the app (or family) named in the header may open it
    PackFlag_Encrypted   = 1u << 2, // version 2: StrdCrypto block present, payloads sealed
};

// .strd
//
// Layout:
//   [StrdHeader        ] 128 B at offset 0
//   [bucket table       ] uint32_t[bucketCount], kEmptyBucket = 0xFFFFFFFF
//   [asset table        ] StrdAsset[assetCount], sorted ascending by id
//   [part table         ] StrdPart[partCount]
//   [name heap          ] UTF-8 logical paths, NUL-terminated, referenced by offset
//   [StrdCrypto         ] version 2 only, at header.cryptoOffset
//
// Everything after the header is covered by `indexHash`, so one XXH64 over the tail
// says whether the index itself is intact before a single field of it is believed.
// That hash is an integrity check, not a seal: on an encrypted pack the header is
// additionally bound to the key by StrdCrypto::keyCheck.

inline constexpr uint32_t kEmptyBucket = 0xFFFFFFFFu;

struct StrdHeader {                 // 128 bytes
    char     magic[8];               // kStrdMagic
    uint32_t version;                // kStrdVersionPlain / kStrdVersionEncrypted
    uint32_t flags;                  // PackFlags

    // Identifies this pack SET. Every .stafp<N> written alongside carries the same
    // pair, which is how a mismatched or stale part is caught before it is read
    // rather than after it has produced garbage geometry.
    uint64_t packUuidLo;
    uint64_t packUuidHi;

    uint32_t partCount;
    uint32_t assetCount;
    uint32_t bucketCount;            // power of two, >= assetCount * 2 (load factor <= 0.5)
    uint32_t nameHeapSize;

    uint64_t bucketTableOffset;
    uint64_t assetTableOffset;
    uint64_t partTableOffset;
    uint64_t nameHeapOffset;

    uint64_t totalPayloadSize;       // sum of every part's payload, for progress bars
    uint64_t buildTimestamp;         // seconds since epoch, informational
    uint64_t indexHash;              // XXH64 of [sizeof(StrdHeader), end of file)

    // App identity (was reserved[0..1] in version 1, so old packs read as zero =
    // generic). AppIdFromString() makes these from a reverse-DNS style name.
    uint64_t appId;                  // the one app this pack is for; 0 = none
    uint64_t familyId;               // a group of apps that may share it; 0 = none
    uint64_t cryptoOffset;           // version 2: offset of StrdCrypto; 0 otherwise
};
static_assert(sizeof(StrdHeader) == 128, "StrdHeader is an on-disk layout");

struct StrdPart {                   // 64 bytes
    uint32_t index;                  // the N in .stafp<N>; 1-based
    uint32_t flags;                  // PartFlags
    uint64_t fileSize;               // exact byte size of the part file
    // XXH64 of the WHOLE part file, header included, with StafpHeader::headerHash
    // zeroed while hashing (that field is computed after the rest of the header, so
    // including it would be self-referential). Verifying a part is one sequential
    // read - the point is catching a truncated download or a bad sector before the
    // player walks into a level with half a wall in it.
    uint64_t fileHash;
    uint64_t nameOffset;             // file name in the name heap, e.g. "content.stafp1"
    uint32_t nameLength;
    uint32_t assetCount;             // how many assets live in this part
    uint64_t reserved[3];
};
static_assert(sizeof(StrdPart) == 64, "StrdPart is an on-disk layout");

struct StrdAsset {                  // 80 bytes
    uint64_t id;                     // XXH64 of the canonical logical path
    uint64_t offset;                 // byte offset of the payload within its part file
    uint64_t storedSize;             // bytes on disk (post-compression, post-encryption)
    uint64_t originalSize;           // bytes after decompression
    uint64_t contentHash;            // XXH64 of the ORIGINAL (decompressed) bytes
    uint64_t nameOffset;             // logical path in the name heap
    uint32_t nameLength;
    uint32_t partIndex;              // index INTO the part table, not the N of the file
    uint16_t type;                   // AssetType
    uint16_t codec;                  // Codec
    uint32_t flags;                  // AssetFlags
    uint32_t chunkSize;              // ZstdChunked frame / encrypted segment size; 0 otherwise
    uint32_t reserved[3];
};
static_assert(sizeof(StrdAsset) == 80, "StrdAsset is an on-disk layout");

// .stafp<N>
//
// Layout:
//   [StafpHeader ] 64 B at offset 0
//   [padding     ] to kPartAlignment
//   [asset bytes ] each starting at a kPartAlignment boundary
//
// Deliberately no per-asset header in the part. Everything needed to read an asset is
// already in the mapped .strd, so a cold read is exactly one seek and one read of
// exactly the right length.

struct StafpHeader {                 // 64 bytes
    char     magic[8];               // kStafpMagic
    uint32_t version;                // kStafpVersion
    uint32_t partIndex;              // the N in the file name; 1-based
    uint64_t packUuidLo;             // must match the .strd
    uint64_t packUuidHi;
    uint64_t payloadOffset;          // first asset byte; == kPartAlignment
    uint64_t payloadSize;
    uint64_t assetCount;
    uint64_t headerHash;             // XXH64 of this header with this field zeroed
};
static_assert(sizeof(StafpHeader) == 64, "StafpHeader is an on-disk layout");

// Codec::ZstdChunked payload prologue, at the asset's `offset`:
//   [ChunkTableHeader][uint64_t frameOffset[frameCount + 1]][frame 0][frame 1]...
// frameOffset values are relative to the START of the asset payload, and the extra
// trailing entry is the end of the last frame, so frame i is
// [frameOffset[i], frameOffset[i+1]) with no special case for the last one.
struct ChunkTableHeader {            // 16 bytes
    uint32_t chunkSize;              // uncompressed bytes per frame (last may be short)
    uint32_t frameCount;
    uint64_t uncompressedSize;
};
static_assert(sizeof(ChunkTableHeader) == 16, "ChunkTableHeader is an on-disk layout");

// Encryption (version 2)
//
// Cipher: XChaCha20-Poly1305 (Monocypher's crypto_aead_lock). Chosen over AES-GCM
// because it is fast in plain software on every CPU this format targets - a Haswell
// Pentium with no AES-NI and a low-end ARM phone included - so there is one code path
// and no hardware dependency.
//
// Keys. The library never holds or chooses a key: the APPLICATION supplies a 32-byte
// master key (or a password) through a KeyProvider. Every pack has its own random
// 32-byte salt, and the key that actually seals payloads is
//     subkey = BLAKE2b-256(key = master, message = "packlib/subkey/v1" || salt)
// so two packs sealed with the same master key never share a (key, nonce) pair, even
// when they were built in the same second under the same name.
//
// Password packs (kdf = Argon2id) derive the master key first:
//     master = Argon2id(password, salt, kdfMemoryKiB, kdfPasses, 1 lane)
//
// Payload. An encrypted asset is a list of SEGMENTS, each sealed on its own so a
// ranged read still decrypts only what it touches:
//   [ChunkTableHeader {chunkSize = segment size in ORIGINAL bytes (0 = one segment),
//                      frameCount = segment count, uncompressedSize}]
//   [uint64_t segmentOffset[segmentCount + 1]]     relative to the asset start
//   [segment 0: ciphertext || 16-byte tag][segment 1]...
// What a segment's plaintext is depends on the codec:
//   None          raw bytes of [i * chunkSize, ...) of the asset
//   ZstdChunked   zstd frame i, covering the same original range
//   Zstd          the whole zstd stream, as the single segment
//   nonce = assetId (8, LE) || segmentIndex (8, LE) || 8 zero bytes
//   ad    = packUuidLo || packUuidHi || assetId || segmentIndex || segmentCount ||
//           originalSize                                  (6 x uint64_t LE)
// Binding the asset ID, the index and the count into every tag means a segment cannot
// be moved to another asset, reordered, or dropped off the end without failing.
//
// Key check. keyCheck is the Poly1305 tag of an EMPTY message sealed with the subkey,
// nonce = 24 x 0xFF (never a payload nonce: those end in eight zero bytes), and
// ad = the StrdHeader as written with indexHash zeroed. A wrong key is therefore
// reported as a wrong key at Open, not as a corrupt asset later, and the header fields
// (app identity included) cannot be edited without the key.
//
// The asset table and the names stay readable: anyone can list what a pack holds and
// how big it is, only the contents are sealed.

enum class CryptCipher : uint32_t { None = 0, XChaCha20Poly1305 = 1 };
enum class CryptKdf    : uint32_t { RawKey = 0, Argon2id = 1 };

inline constexpr size_t kKeySize  = 32;
inline constexpr size_t kSaltSize = 32;
inline constexpr size_t kTagSize  = 16;

struct StrdCrypto {                  // 128 bytes
    char     magic[8];               // kCryptMagic
    uint32_t cipher;                 // CryptCipher
    uint32_t kdf;                    // CryptKdf
    uint32_t keyId;                  // which of the application's keys sealed it
    uint32_t kdfMemoryKiB;           // Argon2id only
    uint32_t kdfPasses;              // Argon2id only
    uint32_t reserved0;
    uint8_t  salt[kSaltSize];        // per-pack random
    uint8_t  keyCheck[kTagSize];
    uint8_t  reserved[48];
};
static_assert(sizeof(StrdCrypto) == 128, "StrdCrypto is an on-disk layout");

} // namespace pk

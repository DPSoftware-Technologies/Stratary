#pragma once
// Internal: the exact byte recipes of the version 2 encryption (Format.h explains the
// design). Shared by the reader and the writer so the two cannot drift.

#include <cstdint>
#include <cstddef>
#include <string>

#include "packlib/Format.h"

namespace pk::seal {

// subkey = BLAKE2b-256(key = master, "packlib/subkey/v1" || salt)
void DeriveSubkey (const uint8_t master[kKeySize], const uint8_t salt[kSaltSize],
                   uint8_t subkey[kKeySize]);

// master = Argon2id(password, salt). False if the work area could not be allocated.
bool PasswordToKey (const std::string& password, const uint8_t salt[kSaltSize],
                    uint32_t memoryKiB, uint32_t passes, uint8_t master[kKeySize]);

// Tag of an empty message over the header (indexHash zeroed), nonce 24 x 0xFF.
void KeyCheck (const uint8_t subkey[kKeySize], const StrdHeader& header, uint8_t tag[kTagSize]);
bool KeyCheckMatches (const uint8_t subkey[kKeySize], const StrdHeader& header,
                      const uint8_t tag[kTagSize]);

struct SegmentContext {
    uint64_t packUuidLo   = 0;
    uint64_t packUuidHi   = 0;
    uint64_t assetId      = 0;
    uint64_t originalSize = 0;
    uint32_t segmentCount = 0;
};

// Seal `size` bytes: writes `size` bytes of ciphertext then the 16-byte tag at `out`.
void SealSegment (const uint8_t subkey[kKeySize], const SegmentContext& ctx, uint32_t segment,
                  const uint8_t* plain, size_t size, uint8_t* out);

// Open one sealed segment of `sealedSize` bytes (ciphertext + tag) into `plain`, which
// must hold sealedSize - kTagSize bytes. False when the tag does not verify.
bool OpenSegment (const uint8_t subkey[kKeySize], const SegmentContext& ctx, uint32_t segment,
                  const uint8_t* sealed, size_t sealedSize, uint8_t* plain);

} // namespace pk::seal

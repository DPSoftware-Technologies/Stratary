#pragma once
// packlib key handling - the seam between the library and the application's keys.
//
// The library encrypts and decrypts; it never decides where a key comes from. That is
// the application's job, the same way 7-Zip encrypts an archive without an opinion on
// where you keep the password. A KeyProvider is asked once per encrypted pack, at
// Open(), and may answer with a raw 32-byte key or with a password:
//
//   bool MyKeys (const pk::KeyRequest& req, pk::KeyReply& reply, void*) {
//       if (req.keyId != 1) return false;
//       std::memcpy(reply.key, kMyGameKey, pk::kKeySize);   // or ask a server, a TPM,
//       return true;                                         // a dialog, ...
//   }
//
// Be honest with yourself about what that buys. A key compiled into the application
// that opens the pack can be found by anyone who reverse-engineers the application;
// that stops generic extraction tools and casual copying, not a determined attacker.
// Real secrecy needs a key the player's machine does not have until you give it.

#include <cstdint>
#include <cstddef>
#include <string>

#include "Format.h"

namespace pk {

// What the library knows about the pack it needs a key for.
struct KeyRequest {
    std::string packPath;            // the .strd being opened
    uint64_t    packUuidLo = 0;
    uint64_t    packUuidHi = 0;
    uint64_t    appId      = 0;      // the pack's own identity (0 = generic)
    uint64_t    familyId   = 0;
    uint32_t    keyId      = 0;      // which of the application's keys sealed it
    CryptKdf    kdf        = CryptKdf::RawKey;   // RawKey: fill `key`; Argon2id: fill `password`
};

// The application's answer. The library wipes both fields once it has derived the
// pack subkey, so nothing here outlives Open().
struct KeyReply {
    uint8_t     key[kKeySize] = {};
    std::string password;
};

using KeyProvider = bool (*)(const KeyRequest& request, KeyReply& reply, void* userdata);

// Overwrite secret memory in a way the optimiser may not remove.
void Wipe (void* data, size_t size);

// 32 bytes from the operating system's CSPRNG (BCryptGenRandom / getrandom /
// /dev/urandom). False only if the OS refused, which should never happen.
bool RandomBytes (void* out, size_t size);

// A fresh random key, for `packlib keygen` and for applications that make their own.
inline bool GenerateKey (uint8_t out[kKeySize]) { return RandomBytes(out, kKeySize); }

// 64 hex digits <-> 32 bytes. Whitespace around the text is ignored.
bool        KeyFromHex (const std::string& hex, uint8_t out[kKeySize]);
std::string KeyToHex   (const uint8_t key[kKeySize]);

} // namespace pk

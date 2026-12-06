#include "packlib/Crypto.h"
#include "Seal.h"

#include <cstdlib>
#include <cstring>
#include <new>

#include "monocypher.h"

#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
    #define NOMINMAX
    #endif
    #include <windows.h>
    #include <bcrypt.h>
#else
    #include <fcntl.h>
    #include <unistd.h>
    #include <errno.h>
#endif

namespace pk {

void Wipe (void* data, size_t size) {
    if (data && size) crypto_wipe(data, size);
}

bool RandomBytes (void* out, size_t size) {
    if (size == 0) return true;
#if defined(_WIN32)
    return BCRYPT_SUCCESS(BCryptGenRandom(nullptr, static_cast<PUCHAR>(out), static_cast<ULONG>(size),
                                          BCRYPT_USE_SYSTEM_PREFERRED_RNG));
#else
    // /dev/urandom rather than getrandom(): it exists on every Linux and Android level
    // this targets, and after boot it is the same CSPRNG.
    const int fd = ::open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    uint8_t* p = static_cast<uint8_t*>(out);
    size_t left = size;
    while (left > 0) {
        const ssize_t got = ::read(fd, p, left);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) { ::close(fd); return false; }
        p += got;
        left -= static_cast<size_t>(got);
    }
    ::close(fd);
    return true;
#endif
}

bool KeyFromHex (const std::string& text, uint8_t out[kKeySize]) {
    size_t b = 0, e = text.size();
    while (b < e && (text[b] == ' ' || text[b] == '\t' || text[b] == '\r' || text[b] == '\n')) ++b;
    while (e > b && (text[e-1] == ' ' || text[e-1] == '\t' || text[e-1] == '\r' || text[e-1] == '\n')) --e;
    if (e - b != kKeySize * 2) return false;
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    uint8_t tmp[kKeySize];
    for (size_t i = 0; i < kKeySize; ++i) {
        const int hi = nibble(text[b + 2 * i]);
        const int lo = nibble(text[b + 2 * i + 1]);
        if (hi < 0 || lo < 0) { Wipe(tmp, sizeof(tmp)); return false; }
        tmp[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    std::memcpy(out, tmp, kKeySize);
    Wipe(tmp, sizeof(tmp));
    return true;
}

std::string KeyToHex (const uint8_t key[kKeySize]) {
    static const char* digits = "0123456789abcdef";
    std::string s;
    s.reserve(kKeySize * 2);
    for (size_t i = 0; i < kKeySize; ++i) {
        s.push_back(digits[key[i] >> 4]);
        s.push_back(digits[key[i] & 15]);
    }
    return s;
}

namespace seal {

namespace {

void PutU64 (uint8_t* at, uint64_t v) {
    for (int i = 0; i < 8; ++i) at[i] = static_cast<uint8_t>(v >> (8 * i));
}

void SegmentNonce (uint64_t assetId, uint32_t segment, uint8_t nonce[24]) {
    std::memset(nonce, 0, 24);
    PutU64(nonce,     assetId);
    PutU64(nonce + 8, segment);
}

void SegmentAd (const SegmentContext& ctx, uint32_t segment, uint8_t ad[48]) {
    PutU64(ad,      ctx.packUuidLo);
    PutU64(ad + 8,  ctx.packUuidHi);
    PutU64(ad + 16, ctx.assetId);
    PutU64(ad + 24, segment);
    PutU64(ad + 32, ctx.segmentCount);
    PutU64(ad + 40, ctx.originalSize);
}

} // namespace

void DeriveSubkey (const uint8_t master[kKeySize], const uint8_t salt[kSaltSize],
                   uint8_t subkey[kKeySize]) {
    static const char label[] = "packlib/subkey/v1";
    uint8_t message[sizeof(label) - 1 + kSaltSize];
    std::memcpy(message, label, sizeof(label) - 1);
    std::memcpy(message + sizeof(label) - 1, salt, kSaltSize);
    crypto_blake2b_keyed(subkey, kKeySize, master, kKeySize, message, sizeof(message));
}

bool PasswordToKey (const std::string& password, const uint8_t salt[kSaltSize],
                    uint32_t memoryKiB, uint32_t passes, uint8_t master[kKeySize]) {
    if (memoryKiB < 8) memoryKiB = 8;
    if (passes < 1) passes = 1;
    void* work = std::malloc(size_t(memoryKiB) * 1024);
    if (work == nullptr) return false;

    crypto_argon2_config config;
    config.algorithm = CRYPTO_ARGON2_ID;
    config.nb_blocks = memoryKiB;
    config.nb_passes = passes;
    config.nb_lanes  = 1;

    crypto_argon2_inputs inputs;
    inputs.pass      = reinterpret_cast<const uint8_t*>(password.data());
    inputs.pass_size = static_cast<uint32_t>(password.size());
    inputs.salt      = salt;
    inputs.salt_size = static_cast<uint32_t>(kSaltSize);

    crypto_argon2(master, kKeySize, work, config, inputs, crypto_argon2_no_extras);
    crypto_wipe(work, size_t(memoryKiB) * 1024);
    std::free(work);
    return true;
}

void KeyCheck (const uint8_t subkey[kKeySize], const StrdHeader& header, uint8_t tag[kTagSize]) {
    StrdHeader ad = header;
    ad.indexHash = 0;
    uint8_t nonce[24];
    std::memset(nonce, 0xFF, sizeof(nonce));
    uint8_t empty = 0;
    crypto_aead_lock(&empty, tag, subkey, nonce,
                     reinterpret_cast<const uint8_t*>(&ad), sizeof(ad), &empty, 0);
}

bool KeyCheckMatches (const uint8_t subkey[kKeySize], const StrdHeader& header,
                      const uint8_t tag[kTagSize]) {
    StrdHeader ad = header;
    ad.indexHash = 0;
    uint8_t nonce[24];
    std::memset(nonce, 0xFF, sizeof(nonce));
    uint8_t empty = 0;
    return crypto_aead_unlock(&empty, tag, subkey, nonce,
                              reinterpret_cast<const uint8_t*>(&ad), sizeof(ad), &empty, 0) == 0;
}

void SealSegment (const uint8_t subkey[kKeySize], const SegmentContext& ctx, uint32_t segment,
                  const uint8_t* plain, size_t size, uint8_t* out) {
    uint8_t nonce[24], ad[48];
    SegmentNonce(ctx.assetId, segment, nonce);
    SegmentAd(ctx, segment, ad);
    crypto_aead_lock(out, out + size, subkey, nonce, ad, sizeof(ad), plain, size);
}

bool OpenSegment (const uint8_t subkey[kKeySize], const SegmentContext& ctx, uint32_t segment,
                  const uint8_t* sealed, size_t sealedSize, uint8_t* plain) {
    if (sealedSize < kTagSize) return false;
    const size_t size = sealedSize - kTagSize;
    uint8_t nonce[24], ad[48];
    SegmentNonce(ctx.assetId, segment, nonce);
    SegmentAd(ctx, segment, ad);
    return crypto_aead_unlock(plain, sealed + size, subkey, nonce, ad, sizeof(ad), sealed, size) == 0;
}

} // namespace seal
} // namespace pk

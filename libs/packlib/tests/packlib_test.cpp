// packlib tests: app identity, encryption (raw key and password), ranged reads of
// sealed assets, tamper detection, and the extension registry.
//
// Returns the number of failed checks (0 = success), so it works as a CTest test.
// Runs in a temp directory removed on the way out.

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "packlib/Hash.h"
#include "packlib/Pack.h"
#include "packlib/PackWriter.h"

namespace fs = std::filesystem;
using namespace pk;

// UTF-8 std::string <-> std::filesystem::path, the same in C++17 and C++20 (where
// u8path is deprecated and u8string() returns std::u8string).
inline std::filesystem::path PathFromU8 (const std::string& s) {
#if defined(__cpp_char8_t)
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
#else
    return std::filesystem::u8path(s);
#endif
}
inline std::string PathToU8 (const std::filesystem::path& p) {
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
}

static int failures = 0;

#define CHECK(cond, what)                                                            \
    do {                                                                             \
        if (!(cond)) {                                                               \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, (what));             \
            ++failures;                                                              \
        }                                                                            \
    } while (0)

namespace {

std::vector<uint8_t> Filler (size_t size, uint64_t seed, bool compressible) {
    std::vector<uint8_t> out(size);
    uint64_t x = seed * 6364136223846793005ull + 1442695040888963407ull;
    for (size_t i = 0; i < size; ++i) {
        x = x * 6364136223846793005ull + 1442695040888963407ull;
        out[i] = compressible ? static_cast<uint8_t>('a' + ((x >> 33) % 4))
                              : static_cast<uint8_t>(x >> 33);
    }
    return out;
}

struct Item { std::string name; std::vector<uint8_t> bytes; };

std::vector<Item> Content () {
    return {
        { "textures/big.dds",   Filler(700 * 1024 + 123, 1, false) },  // stored, 3+ segments
        { "meshes/level.bin",   Filler(900 * 1024 + 7,   2, true)  },  // zstd-chunked
        { "scripts/small.lua",  Filler(20 * 1024,        3, true)  },  // whole-frame zstd
        { "config/tiny.txt",    Filler(100,              4, true)  },  // < 512: stored
        { "empty.dat",          {}                                 },  // zero bytes
    };
}

bool Build (const fs::path& dir, const std::string& name, PackOptions o) {
    AssetPackWriter w;
    std::string error;
    if (!w.Begin(PathToU8(dir), name, o, &error)) { std::printf("  Begin: %s\n", error.c_str()); return false; }
    for (const Item& it : Content())
        if (!w.AddAuto(it.name, it.bytes.data(), it.bytes.size(), AssetFlag_None, &error)) {
            std::printf("  Add %s: %s\n", it.name.c_str(), error.c_str());
            return false;
        }
    if (!w.Finish(&error)) { std::printf("  Finish: %s\n", error.c_str()); return false; }
    return true;
}

const uint8_t kKey[kKeySize] = {
    1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32 };

struct Keys { const uint8_t* key = nullptr; const char* password = nullptr; int asked = 0; uint32_t keyId = 0; };

bool Provide (const KeyRequest& req, KeyReply& reply, void* ud) {
    Keys* k = static_cast<Keys*>(ud);
    ++k->asked;
    k->keyId = req.keyId;
    if (req.kdf == CryptKdf::Argon2id) {
        if (!k->password) return false;
        reply.password = k->password;
        return true;
    }
    if (!k->key) return false;
    std::memcpy(reply.key, k->key, kKeySize);
    return true;
}

bool ReadsBack (AssetPack& pack) {
    bool ok = true;
    for (const Item& it : Content()) {
        const StrdAsset* a = pack.Find(it.name);
        if (!a) { std::printf("  missing %s\n", it.name.c_str()); ok = false; continue; }
        std::vector<uint8_t> got;
        std::string error;
        if (!pack.Read(*a, got, &error)) { std::printf("  read %s: %s\n", it.name.c_str(), error.c_str()); ok = false; continue; }
        if (got != it.bytes) { std::printf("  bytes differ: %s\n", it.name.c_str()); ok = false; }
        if (!pack.VerifyAsset(*a, &error)) { std::printf("  verify %s: %s\n", it.name.c_str(), error.c_str()); ok = false; }
    }
    return ok;
}

// Ranged reads across segment boundaries, compared against the source bytes.
bool RangesMatch (AssetPack& pack) {
    const struct { uint64_t off, len; } windows[] = {
        { 0, 1 }, { 0, 4096 }, { 262143, 2 }, { 262144, 262144 }, { 100000, 400000 },
        { 524287, 300000 }, { 700000, 9999999 }, { 5000000, 10 },
    };
    bool ok = true;
    for (const Item& it : Content()) {
        const StrdAsset* a = pack.Find(it.name);
        if (!a) return false;
        for (const auto& w : windows) {
            std::vector<uint8_t> got;
            std::string error;
            if (!pack.ReadRange(*a, w.off, w.len, got, &error)) {
                std::printf("  range %s @%llu: %s\n", it.name.c_str(), (unsigned long long)w.off, error.c_str());
                ok = false;
                continue;
            }
            std::vector<uint8_t> want;
            if (w.off < it.bytes.size()) {
                const uint64_t end = std::min<uint64_t>(it.bytes.size(), w.off + w.len);
                want.assign(it.bytes.begin() + w.off, it.bytes.begin() + end);
            }
            if (got != want) {
                std::printf("  range differs %s @%llu+%llu\n", it.name.c_str(),
                            (unsigned long long)w.off, (unsigned long long)w.len);
                ok = false;
            }
        }
    }
    return ok;
}

void Rewrite (const fs::path& p, uint64_t at, uint8_t xorWith) {
    std::fstream f(p, std::ios::in | std::ios::out | std::ios::binary);
    f.seekg(static_cast<std::streamoff>(at));
    char c = 0;
    f.read(&c, 1);
    c = static_cast<char>(c ^ xorWith);
    f.seekp(static_cast<std::streamoff>(at));
    f.write(&c, 1);
}

// Edit a header field and re-stamp indexHash, so only the key check can notice.
void EditHeader (const fs::path& strd, size_t fieldOffset, uint64_t value) {
    std::vector<uint8_t> bytes;
    {
        std::ifstream in(strd, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), {});
    }
    std::memcpy(bytes.data() + fieldOffset, &value, sizeof(value));
    const uint64_t h = Hash64(bytes.data() + sizeof(StrdHeader), bytes.size() - sizeof(StrdHeader));
    std::memcpy(bytes.data() + offsetof(StrdHeader, indexHash), &h, sizeof(h));
    std::ofstream out(strd, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void TestPlainAndIdentity (const fs::path& dir) {
    const uint64_t game   = AppIdFromString("dpsoftware.milistry");
    const uint64_t server = AppIdFromString("dpsoftware.milistry-server");
    const uint64_t family = AppIdFromString("dpsoftware.milistry.family");
    const uint64_t other  = AppIdFromString("someone.else");
    CHECK(game != 0 && game != other, "app ids distinct and non-zero");
    CHECK(AppIdFromString("DPSoftware.Milistry") == game, "app id is case-insensitive");
    CHECK(AppIdFromString("") == 0, "empty name = no identity");

    // Generic, unencrypted: version 1, opens for everyone.
    {
        PackOptions o;
        o.appId = game;   // informational only
        CHECK(Build(dir, "generic", o), "build generic");
        AssetPack p;
        OpenOptions oo;
        oo.appId = other;
        std::string error;
        CHECK(p.Open(PathToU8(dir / "generic.strd"), oo, &error), "generic opens for another app");
        CHECK(p.FormatVersion() == kStrdVersionPlain, "plain pack stays format version 1");
        CHECK(!p.IsAppSpecific() && !p.IsEncrypted(), "generic flags");
        CHECK(ReadsBack(p), "generic reads back");
        CHECK(RangesMatch(p), "generic ranges");
        const StrdAsset* dds = p.Find("textures/big.dds");
        CHECK(dds && p.MappedData(*dds) != nullptr, "plain stored asset is zero-copy");
    }

    // App-specific.
    PackOptions o;
    o.appId = game;
    o.familyId = family;
    o.appSpecific = true;
    CHECK(Build(dir, "specific", o), "build specific");
    const std::string path = PathToU8(dir / "specific.strd");
    auto tryOpen = [&](uint64_t app, uint64_t fam, bool ignore) {
        AssetPack p;
        OpenOptions oo;
        oo.appId = app; oo.familyId = fam; oo.ignoreAppId = ignore;
        const bool ok = p.Open(path, oo, nullptr);
        return ok ? OpenError::None : p.LastOpenError();
    };
    CHECK(tryOpen(game, 0, false)       == OpenError::None,        "own app opens");
    CHECK(tryOpen(server, family, false) == OpenError::None,       "same family opens");
    CHECK(tryOpen(other, 0, false)      == OpenError::AppMismatch, "other app refused");
    CHECK(tryOpen(0, 0, false)          == OpenError::AppMismatch, "no identity refused");
    CHECK(tryOpen(server, other, false) == OpenError::AppMismatch, "other family refused");
    CHECK(tryOpen(other, 0, true)       == OpenError::None,        "inspection ignores identity");
}

void TestEncryption (const fs::path& dir) {
    PackOptions o;
    o.encrypt.enabled = true;
    o.encrypt.keyId   = 7;
    std::memcpy(o.encrypt.key, kKey, kKeySize);
    CHECK(Build(dir, "sealed", o), "build sealed");
    const fs::path strd = dir / "sealed.strd";
    const std::string path = PathToU8(strd);

    {
        Keys k; k.key = kKey;
        OpenOptions oo; oo.keyProvider = &Provide; oo.keyUserdata = &k;
        AssetPack p;
        std::string error;
        CHECK(p.Open(path, oo, &error), "sealed opens with key");
        if (!error.empty()) std::printf("  %s\n", error.c_str());
        CHECK(k.asked == 1 && k.keyId == 7, "provider asked once with the key id");
        CHECK(p.FormatVersion() == kStrdVersionEncrypted && p.IsEncrypted() && p.IsUnlocked(), "sealed flags");
        CHECK(ReadsBack(p), "sealed reads back");
        CHECK(RangesMatch(p), "sealed ranges");
        const StrdAsset* dds = p.Find("textures/big.dds");
        CHECK(dds && p.MappedData(*dds) == nullptr, "sealed asset is never handed out mapped");
        CHECK(dds && (dds->flags & AssetFlag_Encrypted) && (dds->flags & AssetFlag_Streamable),
              "sealed stored asset stays streamable");
        const StrdAsset* lua = p.Find("scripts/small.lua");
        CHECK(lua && !(lua->flags & AssetFlag_Streamable), "sealed whole-frame zstd is not streamable");
        std::string verr;
        for (uint32_t i = 0; i < p.PartCount(); ++i) CHECK(p.VerifyPart(i, &verr), "sealed part hash");
    }
    {
        uint8_t wrong[kKeySize];
        std::memcpy(wrong, kKey, kKeySize);
        wrong[31] ^= 1;
        Keys k; k.key = wrong;
        OpenOptions oo; oo.keyProvider = &Provide; oo.keyUserdata = &k;
        AssetPack p;
        CHECK(!p.Open(path, oo, nullptr) && p.LastOpenError() == OpenError::KeyWrong, "wrong key refused at Open");
    }
    {
        AssetPack p;
        OpenOptions oo;
        CHECK(!p.Open(path, oo, nullptr) && p.LastOpenError() == OpenError::KeyMissing, "no key refused");
    }
    {
        AssetPack p;
        std::string error;
        CHECK(p.Open(path, &error), "inspection open of a sealed pack");
        CHECK(!p.IsUnlocked() && p.AssetCount() == Content().size(), "locked pack still lists");
        std::vector<uint8_t> bytes;
        const StrdAsset* a = p.Find("config/tiny.txt");
        CHECK(a && !p.Read(*a, bytes, nullptr), "locked pack does not read");
    }

    // A flipped ciphertext byte fails authentication on read.
    {
        uint64_t at = 0;
        std::string partName;
        {
            AssetPack p;
            p.Open(path, nullptr);
            const StrdAsset* a = p.Find("meshes/level.bin");
            at = a->offset + a->storedSize / 2;
            partName = p.PartAt(a->partIndex).fileName;
        }
        Rewrite(dir / partName, at, 0x40);
        Keys k; k.key = kKey;
        OpenOptions oo; oo.keyProvider = &Provide; oo.keyUserdata = &k;
        AssetPack p;
        CHECK(p.Open(path, oo, nullptr), "tampered part still opens (no full verify)");
        std::vector<uint8_t> bytes;
        std::string error;
        const StrdAsset* a = p.Find("meshes/level.bin");
        CHECK(a && !p.Read(*a, bytes, &error), "tampered segment refused");
        CHECK(error.find("authentication") != std::string::npos, "tamper reported as authentication failure");
        Rewrite(dir / partName, at, 0x40);   // put it back
    }

    // Header identity cannot be edited without the key, even with the index hash fixed.
    EditHeader(strd, offsetof(StrdHeader, appId), 0x1234);
    {
        Keys k; k.key = kKey;
        OpenOptions oo; oo.keyProvider = &Provide; oo.keyUserdata = &k;
        AssetPack p;
        CHECK(!p.Open(path, oo, nullptr) && p.LastOpenError() == OpenError::KeyWrong,
              "edited header refused by the key check");
    }
}

void TestPassword (const fs::path& dir) {
    PackOptions o;
    o.encrypt.enabled      = true;
    o.encrypt.password     = "correct horse battery staple";
    o.encrypt.kdfMemoryKiB = 1024;   // keep the test fast
    o.encrypt.kdfPasses    = 1;
    CHECK(Build(dir, "password", o), "build password pack");
    const std::string path = PathToU8(dir / "password.strd");
    {
        Keys k; k.password = "correct horse battery staple";
        OpenOptions oo; oo.keyProvider = &Provide; oo.keyUserdata = &k;
        AssetPack p;
        CHECK(p.Open(path, oo, nullptr), "password opens");
        CHECK(p.Kdf() == CryptKdf::Argon2id, "password pack reports Argon2id");
        CHECK(ReadsBack(p), "password pack reads back");
    }
    {
        Keys k; k.password = "Tr0ub4dor&3";
        OpenOptions oo; oo.keyProvider = &Provide; oo.keyUserdata = &k;
        AssetPack p;
        CHECK(!p.Open(path, oo, nullptr) && p.LastOpenError() == OpenError::KeyWrong, "wrong password refused");
    }
}

void TestSaltsDiffer (const fs::path& dir) {
    // Same name, same timestamp, same key: the salts (and so the subkeys) must differ.
    PackOptions o;
    o.buildTimestamp = 1000;
    o.encrypt.enabled = true;
    std::memcpy(o.encrypt.key, kKey, kKeySize);
    CHECK(Build(dir / "a", "same", o), "build a");
    CHECK(Build(dir / "b", "same", o), "build b");
    auto saltOf = [](const fs::path& strd) {
        std::ifstream in(strd, std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
        StrdHeader h; std::memcpy(&h, bytes.data(), sizeof(h));
        StrdCrypto c; std::memcpy(&c, bytes.data() + h.cryptoOffset, sizeof(c));
        return std::vector<uint8_t>(c.salt, c.salt + kSaltSize);
    };
    CHECK(saltOf(dir / "a" / "same.strd") != saltOf(dir / "b" / "same.strd"), "per-pack salts differ");
}

void TestExtensions () {
    CHECK(ClassifyByExtension("a/b.dds") == AssetType::Texture, "builtin dds");
    CHECK(ClassifyByExtension("map.wiscene") == AssetType::Binary, "unknown before registration");
    RegisterExtension(".WiScene", AssetType::Model);
    CHECK(ClassifyByExtension("map.wiscene") == AssetType::Model, "registered extension");
    RegisterExtension("json", AssetType::Scene);
    CHECK(ClassifyByExtension("x.json") == AssetType::Scene, "registration overrides builtin");
}

void TestKeyHex () {
    uint8_t k[kKeySize];
    const std::string hex = KeyToHex(kKey);
    CHECK(hex.size() == 64, "hex length");
    CHECK(KeyFromHex("  " + hex + "\n", k) && std::memcmp(k, kKey, kKeySize) == 0, "hex round trip");
    CHECK(!KeyFromHex(hex.substr(1), k), "short hex refused");
    uint8_t a[kKeySize], b[kKeySize];
    CHECK(GenerateKey(a) && GenerateKey(b) && std::memcmp(a, b, kKeySize) != 0, "random keys differ");
}

} // namespace

int main () {
    std::error_code ec;
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir = fs::temp_directory_path() /
        ("packlib_test_" + std::to_string(static_cast<unsigned long long>(now) & 0xFFFFFF));
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    TestKeyHex();
    TestPlainAndIdentity(dir);
    TestEncryption(dir);
    TestPassword(dir);
    TestSaltsDiffer(dir);
    TestExtensions();

    fs::remove_all(dir, ec);
    if (failures == 0) std::printf("packlib_test: all checks passed\n");
    else               std::printf("packlib_test: %d check(s) FAILED\n", failures);
    return failures;
}

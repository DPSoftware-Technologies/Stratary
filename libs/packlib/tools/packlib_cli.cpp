// packlib - build, inspect and unpack packlib asset packs from the command line.
//
//   packlib pack    <dir> --out <dir> [--name content] [--part-size 50] [--chunk 256]
//                   [--level 9] [--stored] [--aggressive]
//                   [--app <name>] [--family <name>] [--specific]
//                   [--key-file <file> | --key <hex> | --password <text>] [--key-id 1]
//   packlib info    <index.strd> [--assets]
//   packlib verify  <index.strd> [key options]
//   packlib extract <index.strd> --out <dir> [--filter <substring>] [key options]
//   packlib keygen  [--out <file>]
//
// Key options: --key-file holds 64 hex digits (what `keygen` writes); --key takes them
// on the command line; --password derives the key with Argon2id. --password-env NAME
// reads the password from an environment variable instead, which keeps it out of the
// shell history and the process list.
//
// The tool ignores app identity when READING (it is an inspector, not a game). Exit
// code 0 on success, 1 on any failure.

#include <cstdio>
#include <cstdlib>
#include <cstring>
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

namespace {

int Fail (const std::string& text) {
    std::fprintf(stderr, "packlib: %s\n", text.c_str());
    return 1;
}

struct Args {
    std::string command;
    std::vector<std::string> positional;
    std::vector<std::pair<std::string, std::string>> options;
    bool Has (const std::string& k) const {
        for (const auto& o : options) if (o.first == k) return true;
        return false;
    }
    std::string Get (const std::string& k, const std::string& def = {}) const {
        for (const auto& o : options) if (o.first == k) return o.second;
        return def;
    }
    uint64_t GetUint (const std::string& k, uint64_t def) const {
        const std::string v = Get(k);
        return v.empty() ? def : std::strtoull(v.c_str(), nullptr, 10);
    }
};

bool IsFlag (const std::string& k) {
    return k == "stored" || k == "aggressive" || k == "specific" || k == "assets";
}

Args Parse (int argc, char** argv) {
    Args a;
    if (argc > 1) a.command = argv[1];
    for (int i = 2; i < argc; ++i) {
        std::string s = argv[i];
        if (s.rfind("--", 0) == 0) {
            std::string k = s.substr(2);
            const size_t eq = k.find('=');
            if (eq != std::string::npos)      a.options.emplace_back(k.substr(0, eq), k.substr(eq + 1));
            else if (IsFlag(k) || i + 1 >= argc) a.options.emplace_back(k, "1");
            else                              a.options.emplace_back(k, argv[++i]);
        } else {
            a.positional.push_back(s);
        }
    }
    return a;
}

void Usage () {
    std::printf(
        "packlib - asset packs\n\n"
        "  packlib pack    <dir> --out <dir> [--name content] [--part-size 50] [--chunk 256]\n"
        "                  [--level 9] [--stored] [--aggressive]\n"
        "                  [--app <name>] [--family <name>] [--specific]\n"
        "                  [--key-file <file> | --key <hex> | --password <text> | --password-env VAR]\n"
        "                  [--key-id 1]\n"
        "  packlib info    <index.strd> [--assets]\n"
        "  packlib verify  <index.strd> [key options]\n"
        "  packlib extract <index.strd> --out <dir> [--filter <text>] [key options]\n"
        "  packlib keygen  [--out <file>]\n");
}

// The secret the user gave, as a raw key or a password. False = none given.
struct Secret {
    bool        any = false;
    bool        isPassword = false;
    uint8_t     key[kKeySize] = {};
    std::string password;
    ~Secret () { Wipe(key, sizeof(key)); if (!password.empty()) Wipe(&password[0], password.size()); }
};

bool ReadSecret (const Args& a, Secret& s, std::string& error) {
    if (a.Has("password") || a.Has("password-env")) {
        if (a.Has("password")) {
            s.password = a.Get("password");
        } else {
            const char* v = std::getenv(a.Get("password-env").c_str());
            if (!v) { error = "environment variable " + a.Get("password-env") + " is not set"; return false; }
            s.password = v;
        }
        if (s.password.empty()) { error = "empty password"; return false; }
        s.any = s.isPassword = true;
        return true;
    }
    std::string hex;
    if (a.Has("key")) {
        hex = a.Get("key");
    } else if (a.Has("key-file")) {
        std::ifstream in(PathFromU8(a.Get("key-file")));
        if (!in) { error = "cannot read " + a.Get("key-file"); return false; }
        std::getline(in, hex);
    } else {
        return true;   // nothing given
    }
    if (!KeyFromHex(hex, s.key)) { error = "a key is 64 hex digits"; return false; }
    s.any = true;
    return true;
}

bool ProvideKey (const KeyRequest& req, KeyReply& reply, void* ud) {
    const Secret* s = static_cast<const Secret*>(ud);
    if (!s || !s->any) return false;
    if (req.kdf == CryptKdf::Argon2id) {
        if (!s->isPassword) return false;
        reply.password = s->password;
    } else {
        if (s->isPassword) return false;
        std::memcpy(reply.key, s->key, kKeySize);
    }
    return true;
}

bool OpenForReading (AssetPack& pack, const std::string& path, const Secret& secret,
                     bool allowLocked, std::string& error) {
    OpenOptions o;
    o.ignoreAppId = true;
    o.keyProvider = &ProvideKey;
    o.keyUserdata = const_cast<Secret*>(&secret);
    o.allowLocked = allowLocked;
    return pack.Open(path, o, &error);
}

int CommandPack (const Args& a) {
    if (a.positional.empty()) return Fail("pack needs a directory");
    const std::string out = a.Get("out");
    if (out.empty()) return Fail("pack needs --out <dir>");

    PackOptions o;
    o.partSizeTarget   = a.GetUint("part-size", kDefaultPartSize / (1024 * 1024)) * 1024 * 1024;
    o.chunkSize        = static_cast<uint32_t>(a.GetUint("chunk", kDefaultChunkSize / 1024) * 1024);
    o.compressionLevel = static_cast<int>(a.GetUint("level", 9));
    o.forceStored      = a.Has("stored");
    o.aggressive       = a.Has("aggressive");
    o.appId            = AppIdFromString(a.Get("app"));
    o.familyId         = AppIdFromString(a.Get("family"));
    o.appSpecific      = a.Has("specific");
    if (o.appSpecific && o.appId == 0 && o.familyId == 0)
        return Fail("--specific needs --app and/or --family");

    Secret secret;
    std::string error;
    if (!ReadSecret(a, secret, error)) return Fail(error);
    if (secret.any) {
        o.encrypt.enabled = true;
        o.encrypt.keyId   = static_cast<uint32_t>(a.GetUint("key-id", 1));
        if (secret.isPassword) o.encrypt.password = secret.password;
        else                   std::memcpy(o.encrypt.key, secret.key, kKeySize);
    }

    PackStats stats;
    if (!PackDirectory(a.positional[0], out, a.Get("name", "content"), o, {}, &stats, &error))
        return Fail(error);
    std::printf("packlib: %u assets, %u parts, %s -> %s%s\n", stats.assetCount, stats.partCount,
                FormatBytes(stats.originalBytes).c_str(), FormatBytes(stats.storedBytes).c_str(),
                secret.any ? " (encrypted)" : "");
    return 0;
}

int CommandInfo (const Args& a) {
    if (a.positional.empty()) return Fail("info needs an index");
    AssetPack pack;
    std::string error;
    if (!pack.Open(a.positional[0], &error)) return Fail(error);

    std::printf("%s\n", a.positional[0].c_str());
    std::printf("  format version  %u\n", pack.FormatVersion());
    std::printf("  pack uuid       %016llx%016llx\n",
                (unsigned long long)pack.UuidHi(), (unsigned long long)pack.UuidLo());
    std::printf("  identity        %s  app %016llx  family %016llx\n",
                pack.IsAppSpecific() ? "app-specific" : "generic",
                (unsigned long long)pack.AppId(), (unsigned long long)pack.FamilyId());
    if (pack.IsEncrypted())
        std::printf("  encryption      XChaCha20-Poly1305, key id %u, %s\n", pack.KeyId(),
                    pack.Kdf() == CryptKdf::Argon2id ? "password (Argon2id)" : "raw key");
    else
        std::printf("  encryption      none\n");
    std::printf("  assets          %u\n", pack.AssetCount());
    std::printf("  parts           %u\n", pack.PartCount());
    std::printf("  payload         %s\n", FormatBytes(pack.TotalPayloadSize()).c_str());
    if (a.Has("assets")) {
        for (uint32_t i = 0; i < pack.AssetCount(); ++i) {
            const StrdAsset* s = pack.AssetAt(i);
            std::printf("  %016llx %10s %-13s %-9s %s\n", (unsigned long long)s->id,
                        FormatBytes(s->originalSize).c_str(), ToString(static_cast<Codec>(s->codec)),
                        (s->flags & AssetFlag_Encrypted) ? "sealed" : "",
                        pack.NameString(*s).c_str());
        }
    }
    return 0;
}

int CommandVerify (const Args& a) {
    if (a.positional.empty()) return Fail("verify needs an index");
    Secret secret;
    std::string error;
    if (!ReadSecret(a, secret, error)) return Fail(error);
    AssetPack pack;
    if (!OpenForReading(pack, a.positional[0], secret, false, error)) return Fail(error);
    for (uint32_t i = 0; i < pack.PartCount(); ++i)
        if (!pack.VerifyPart(i, &error)) return Fail(error);
    uint32_t bad = 0;
    for (uint32_t i = 0; i < pack.AssetCount(); ++i)
        if (!pack.VerifyAsset(*pack.AssetAt(i), &error)) { std::fprintf(stderr, "packlib: %s\n", error.c_str()); ++bad; }
    if (bad) return Fail(std::to_string(bad) + " assets failed verification");
    std::printf("packlib: verified %u parts, %u assets\n", pack.PartCount(), pack.AssetCount());
    return 0;
}

int CommandExtract (const Args& a) {
    if (a.positional.empty()) return Fail("extract needs an index");
    const std::string out = a.Get("out");
    if (out.empty()) return Fail("extract needs --out <dir>");
    Secret secret;
    std::string error;
    if (!ReadSecret(a, secret, error)) return Fail(error);
    AssetPack pack;
    if (!OpenForReading(pack, a.positional[0], secret, false, error)) return Fail(error);

    const std::string filter = a.Get("filter");
    uint32_t written = 0;
    for (uint32_t i = 0; i < pack.AssetCount(); ++i) {
        const StrdAsset* s = pack.AssetAt(i);
        const std::string name = pack.NameString(*s);
        if (!filter.empty() && name.find(filter) == std::string::npos) continue;
        // Names come out of a file: never let one climb out of --out.
        if (name.find("..") != std::string::npos || (!name.empty() && (name[0] == '/' || name[0] == '\\')) ||
            name.find(':') != std::string::npos) {
            std::fprintf(stderr, "packlib: skipping unsafe name %s\n", name.c_str());
            continue;
        }
        std::vector<uint8_t> bytes;
        if (!pack.Read(*s, bytes, &error)) return Fail(name + ": " + error);
        const fs::path dst = PathFromU8(out) / PathFromU8(name);
        std::error_code ec;
        fs::create_directories(dst.parent_path(), ec);
        std::ofstream f(dst, std::ios::binary | std::ios::trunc);
        if (!f) return Fail("cannot write " + PathToU8(dst));
        f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        ++written;
    }
    std::printf("packlib: extracted %u assets to %s\n", written, out.c_str());
    return 0;
}

int CommandKeygen (const Args& a) {
    uint8_t key[kKeySize];
    if (!GenerateKey(key)) return Fail("the operating system refused random bytes");
    const std::string hex = KeyToHex(key);
    Wipe(key, sizeof(key));
    if (a.Has("out")) {
        std::ofstream f(PathFromU8(a.Get("out")), std::ios::trunc);
        if (!f) return Fail("cannot write " + a.Get("out"));
        f << hex << "\n";
        std::printf("packlib: wrote a new key to %s - keep it out of version control\n", a.Get("out").c_str());
    } else {
        std::printf("%s\n", hex.c_str());
    }
    return 0;
}

} // namespace

int main (int argc, char** argv) {
    if (argc < 2) { Usage(); return 1; }
    const Args a = Parse(argc, argv);
    if (a.command == "pack")    return CommandPack(a);
    if (a.command == "info")    return CommandInfo(a);
    if (a.command == "verify")  return CommandVerify(a);
    if (a.command == "extract") return CommandExtract(a);
    if (a.command == "keygen")  return CommandKeygen(a);
    if (a.command == "help" || a.command == "--help" || a.command == "-h") { Usage(); return 0; }
    Usage();
    return Fail("unknown command \"" + a.command + "\"");
}

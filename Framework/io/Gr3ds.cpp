#include "io/Gr3ds.h"

#include "Utility/zstd/zstd.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <system_error>

namespace st::gr3ds {

namespace {

void PutU32 (std::vector<uint8_t>& out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back((uint8_t)(v >> (8 * i)));
}

void PutU64 (std::vector<uint8_t>& out, uint64_t v) {
    for (int i = 0; i < 8; ++i) out.push_back((uint8_t)(v >> (8 * i)));
}

bool ReadExact (FILE* f, void* dst, size_t n) {
    return n == 0 || std::fread(dst, 1, n, f) == n;
}

bool ReadU32 (FILE* f, uint32_t& v) {
    uint8_t b[4];
    if (!ReadExact(f, b, 4)) return false;
    v = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
    return true;
}

bool ReadU64 (FILE* f, uint64_t& v) {
    uint8_t b[8];
    if (!ReadExact(f, b, 8)) return false;
    v = 0;
    for (int i = 0; i < 8; ++i) v |= (uint64_t)b[i] << (8 * i);
    return true;
}

void SetError (std::string* error, const std::string& msg) {
    if (error) *error = msg;
}

FILE* OpenFile (const std::string& path, const char* mode) {
#ifdef _WIN32
    std::error_code ec;
    const std::wstring w = std::filesystem::u8path(path).wstring();
    std::wstring wm(mode, mode + std::strlen(mode));
    return _wfopen(w.c_str(), wm.c_str());
#else
    return std::fopen(path.c_str(), mode);
#endif
}

} // namespace

bool IsGr3dsPath (const std::string& path) {
    if (path.size() < 6) return false;
    std::string ext = path.substr(path.size() - 6);
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    return ext == ".gr3ds";
}

bool Write (const std::string& path, const nbt::Tag& header, const std::vector<uint8_t>& sceneBlob,
            std::string* error) {
    std::vector<uint8_t> head;
    if (!nbt::write(header, "gr3ds", head)) {
        SetError(error, "header could not be written");
        return false;
    }
    std::vector<uint8_t> packed(ZSTD_compressBound(sceneBlob.size()));
    const size_t stored = ZSTD_compress(packed.data(), packed.size(), sceneBlob.data(), sceneBlob.size(), 3);
    if (ZSTD_isError(stored)) {
        SetError(error, std::string("compression failed: ") + ZSTD_getErrorName(stored));
        return false;
    }
    std::vector<uint8_t> out;
    out.reserve(32 + head.size() + stored);
    out.insert(out.end(), { 'G', 'R', '3', 'D' });
    PutU32(out, kVersion);
    PutU32(out, (uint32_t)head.size());
    out.insert(out.end(), head.begin(), head.end());
    PutU64(out, (uint64_t)sceneBlob.size());
    PutU64(out, (uint64_t)stored);
    out.insert(out.end(), packed.begin(), packed.begin() + (ptrdiff_t)stored);

    const std::string tmp = path + ".tmp";
    FILE* f = OpenFile(tmp, "wb");
    if (!f) {
        SetError(error, "cannot write " + tmp);
        return false;
    }
    const bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    if (!ok) {
        SetError(error, "write failed (disk full?)");
        return false;
    }
    std::error_code ec;
    std::filesystem::rename(std::filesystem::u8path(tmp), std::filesystem::u8path(path), ec);
    if (ec) {
        std::filesystem::remove(std::filesystem::u8path(path), ec);
        ec.clear();
        std::filesystem::rename(std::filesystem::u8path(tmp), std::filesystem::u8path(path), ec);
    }
    if (ec) {
        SetError(error, "cannot replace " + path + ": " + ec.message());
        return false;
    }
    return true;
}

bool Read (const std::string& path, nbt::Tag& header, std::vector<uint8_t>* sceneBlob, std::string* error) {
    FILE* f = OpenFile(path, "rb");
    if (!f) {
        SetError(error, "cannot open " + path);
        return false;
    }
    struct Closer { FILE* f; ~Closer () { std::fclose(f); } } closer{ f };
    char magic[4];
    uint32_t version = 0, headSize = 0;
    if (!ReadExact(f, magic, 4) || std::memcmp(magic, "GR3D", 4) != 0) {
        SetError(error, "not a .gr3ds file");
        return false;
    }
    if (!ReadU32(f, version) || version == 0 || version > kVersion) {
        SetError(error, "unsupported .gr3ds version " + std::to_string(version));
        return false;
    }
    if (!ReadU32(f, headSize) || headSize > (64u << 20)) {
        SetError(error, "bad header size");
        return false;
    }
    std::vector<uint8_t> head(headSize);
    if (!ReadExact(f, head.data(), headSize) || !nbt::read(head.data(), head.size(), header, nullptr, error)) {
        if (error && error->empty()) *error = "header unreadable";
        return false;
    }
    if (sceneBlob == nullptr) {
        return true;
    }
    uint64_t raw = 0, stored = 0;
    if (!ReadU64(f, raw) || !ReadU64(f, stored) || raw > (16ull << 30) || stored > (16ull << 30)) {
        SetError(error, "bad scene size");
        return false;
    }
    std::vector<uint8_t> packed((size_t)stored);
    if (!ReadExact(f, packed.data(), packed.size())) {
        SetError(error, "file is cut short");
        return false;
    }
    sceneBlob->resize((size_t)raw);
    const size_t got = ZSTD_decompress(sceneBlob->data(), sceneBlob->size(), packed.data(), packed.size());
    if (ZSTD_isError(got) || got != raw) {
        SetError(error, "scene data is damaged");
        return false;
    }
    return true;
}

} // namespace st::gr3ds

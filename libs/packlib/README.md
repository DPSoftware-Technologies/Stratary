# packlib

Memory-mapped, page-aligned, chunk-compressed asset packs, with optional app identity
and optional encryption. No engine, no exceptions, no RTTI: plain C++17 plus zstd and
Monocypher (vendored). Grew up as the asset package of the Stratary engine; works for
any program that has to serve many files fast.

*Placeholder name; the library will be renamed before its standalone release.*

## What it does

- **One index, N parts.** `name.strd` is a flat hash table you memory-map and query in
  place (one probe per lookup, no parse, no allocation). `name.stafp1..N` hold the
  payload, each capped at 50-100 MB.
- **On demand.** Opening maps address space, not memory. Reading one asset touches only
  that asset's pages; `ReadRange` touches only the bytes (or 256 KB frames) you ask for.
- **Per-asset codec.** Stored (zero-copy pointer into the mapping), whole zstd, or
  chunked zstd (compressed AND seekable). Already-compressed formats stay stored.
- **Lock-free reads** from any number of threads.
- **App identity.** A pack can be *generic* (opens anywhere) or *app-specific* (opens
  only in the app - or app family - named in its header). Another app sees
  `OpenError::AppMismatch` and can skip it.
- **Encryption (optional).** XChaCha20-Poly1305 per segment, so ranged reads still
  decrypt only what they touch, and every segment is authenticated (a flipped bit, a
  moved or dropped segment fails). Raw 32-byte keys or Argon2id passwords.

## Build

```sh
cmake -S . -B build && cmake --build build      # standalone: lib + `packlib` CLI + test
ctest --test-dir build
```

zstd comes from `find_package(zstd)` or is fetched. A host that already compiles zstd
(Stratary) sets `PACKLIB_ZSTD_INCLUDE_DIR` and links the symbols itself, so a binary
never carries two copies.

## Use

```cpp
pk::OpenOptions o;
o.appId       = pk::AppIdFromString("dpsoftware.milistry");
o.keyProvider = &MyKeys;               // only needed for encrypted packs
pk::AssetPack pack;
if (pack.Open("assets/content.strd", o, &error))
    if (const pk::StrdAsset* a = pack.Find("textures/wall.dds"))
        pack.Read(*a, bytes);
```

Writing: `pk::AssetPackWriter` (`Begin` / `Add` / `Finish`) or `pk::PackDirectory`.
Set `PackOptions::appId / familyId / appSpecific` and `PackOptions::encrypt`.

## CLI

```
packlib keygen  --out game.key
packlib pack    content/ --out out/ --app dpsoftware.demo --specific --key-file game.key
packlib info    out/content.strd --assets
packlib verify  out/content.strd --key-file game.key
packlib extract out/content.strd --out x/ --key-file game.key
```

## Keys: who does what

The library encrypts and decrypts. **It never decides where a key comes from** - the
application answers a `KeyProvider` call (raw key or password), the same way 7-Zip
encrypts without an opinion on where you keep the password.

Be honest about what that buys: a key compiled into the program that opens the pack can
be recovered by reverse-engineering that program. That stops generic extraction tools
and casual copying. It does not stop a determined attacker, and nothing running on the
player's machine can - the GPU has to receive the decoded asset in the end. Protect
your work with a licence, watermarks and takedowns; use encryption as a speed bump and
as tamper detection.

## Format

See `include/packlib/Format.h` - it is the specification. Version 1 = unencrypted (an
older reader still opens it); version 2 = encrypted (an older reader refuses it).

## Licence

MIT (see `LICENSE`). Monocypher is vendored under CC0 / 2-clause BSD
(`third_party/monocypher/LICENCE.md`).

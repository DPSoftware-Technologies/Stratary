/* BHS texture cache - the wire format between bhs_texcache.exe (the broker) and engine processes.
 *
 * Several engine processes on one machine (streaming sessions) decode the same images: map tiles,
 * material textures. The first to build one creates it as a D3D12 SHARED resource and hands the
 * broker its NT handle; the others get a duplicate of that handle and open the same GPU memory
 * instead of decoding and uploading their own copy. The broker never touches the GPU: holding the
 * NT handle is what keeps the memory alive after the process that made it has exited.
 *
 * Transport: the named pipe BHS_TEXCACHE_PIPE, message mode, one bhs_tc_msg per request and one per
 * reply (TransactNamedPipe). Handles cross processes with DuplicateHandle, done by the broker in
 * both directions (it opens each client with PROCESS_DUP_HANDLE at HELLO).
 *
 * The broker does not interpret `desc` (the engine's TextureDesc) or the key; the client puts the
 * adapter LUID and its TextureDesc layout into the key, so different GPUs or engine builds never match.
 */
#ifndef BHS_TEXCACHE_H
#define BHS_TEXCACHE_H

#include <stdint.h>

#define BHS_TEXCACHE_PIPE L"\\\\.\\pipe\\bhs-texcache"
#define BHS_TEXCACHE_VERSION 1

enum {
    BHS_TC_HELLO = 1,     /* pid, status = BHS_TEXCACHE_VERSION -> status 1 accepted */
    BHS_TC_GET = 2,       /* key -> status 1 + handle (valid in the caller) + desc, or status 0 */
    BHS_TC_PUT = 3,       /* key + handle (valid in the caller) + bytes + desc -> 1 stored, 2 already there, 0 failed */
    BHS_TC_RELEASE = 4,   /* key -> status 1 (the caller stopped using what it got / put) */
    BHS_TC_STATS = 5      /* -> key0 entries, key1 entries in use, bytes total, pid clients */
};

#define BHS_TC_DESC_MAX 192

typedef struct bhs_tc_msg {
    uint32_t type;
    uint32_t status;
    uint64_t key0, key1;
    uint64_t handle;
    uint64_t bytes;
    uint32_t pid;
    uint32_t desc_size;
    uint8_t desc[BHS_TC_DESC_MAX];
} bhs_tc_msg;

#endif

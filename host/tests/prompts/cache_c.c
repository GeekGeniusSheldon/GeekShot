/* The game's side of cache_errors.cpp: host/prompts_cache.c hos_prompts_write_patched over host/posix's windows.h, the
   RomFS file streamed from a file, game_prompts_patch the C oracle (tests/support/oracles/prompts_base.c), a file size limit. */
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#include <windows.h>
#include "host/prompts_parts.h"
#include "prompts_base.h"
DWORD GetFileAttributesA(LPCSTR p) { struct stat st; return stat(p, &st) ? INVALID_FILE_ATTRIBUTES : 0; }
BOOL DeleteFileA(LPCSTR p) { return unlink(p) == 0; }
BOOL MoveFileExA(LPCSTR a, LPCSTR b, DWORD flags) { (void)flags; return rename(a, b) == 0; }
void hos_log(const char *fmt, ...) { (void)fmt; }
static const char *game_path;
static int hos_zs_romfs_stream(const char *rel, int (*fn)(void *, const uint8_t *, size_t), void *arg) {   /* (in odd pieces) */
    (void)rel;
    FILE *f = fopen(game_path, "rb");
    static uint8_t piece[77777];
    size_t n;
    int ok = f != NULL;
    while (ok && (n = fread(piece, 1, sizeof piece, f)) > 0) ok = fn(arg, piece, n);
    if (f) fclose(f);
    return ok;
}
int game_prompts_patch(const char *rel, const void *base, const GamePromptsRun *runs, size_t n, const char *out) {
    FILE *o = fopen(out, "wb");
    HosPatch *patch = o ? hos_patch_begin(o, (const HosPromptsBase *)base, (const HosPatchRun *)runs, n) : NULL;
    int ok = patch && hos_zs_romfs_stream(rel, hos_patch_feed, patch);
    if (patch) ok &= hos_patch_end(patch);
    if (o) ok &= fclose(o) == 0;
    return ok;
}
/* game file, out, key file, key (hex), the run's byte, the file size limit (0 none), the .base: prints 1 when written */
int cache_main(char **argv) {
    game_path = argv[0];
    FILE *bf = fopen(argv[6], "rb");
    static uint8_t bb[1 << 20];
    const size_t bn = bf ? fread(bb, 1, sizeof bb, bf) : 0;
    if (bf) fclose(bf);
    uint8_t *bytes = (uint8_t *)malloc(bn);
    memcpy(bytes, bb, bn);
    HosPromptsBase base;
    if (!hos_prompts_base_parse(&base, bytes, bn)) return 4;
    static uint8_t data[64];
    memset(data, argv[4][0], sizeof data);
    Run run = {140000, 64, 0, data};
    const long limit = atol(argv[5]);
    if (limit > 0) {
        signal(SIGXFSZ, SIG_IGN);
        struct rlimit r = {(rlim_t)limit, (rlim_t)limit};
        if (setrlimit(RLIMIT_FSIZE, &r)) return 3;
    }
    printf("%d\n", hos_prompts_write_patched("rel", &base, argv[1], argv[2], strtoull(argv[3], NULL, 16), &run, 1));
    return 0;
}

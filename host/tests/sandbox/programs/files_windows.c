/* tests/py/test_builder_integration.py: the game's side of the builder's file service on Windows (under Wine):
   host/hos_file_windows.c over the game's client, every native open refused as a container's. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <direct.h>
#include <errno.h>
#include "../game/game.h"
#include "hos_file_windows.h"

/* (files_client_wine's: a request sent as it is) */
int files_test_raw(const uint8_t *payload, size_t n, uint8_t *out, size_t cap, size_t *out_n);

static int failed, checks;
#define CHECK(name, cond) do { checks++; if (cond) printf("ok %s\n", name); else { printf("FAIL %s (error %lu)\n", name, (unsigned long)GetLastError()); failed = 1; } } while (0)

static char root[1024];
static const char *at(const char *rel) {
    static char bufs[8][1200];
    static int k;
    char *b = bufs[k++ & 7];
    snprintf(b, 1200, "%s\\%s", root, rel);
    return b;
}
static long file_size(const char *p) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    return GetFileAttributesExA(p, GetFileExInfoStandard, &d) ? (long)d.nFileSizeLow : -1;
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    snprintf(root, sizeof root, "%s", argv[1]);
    /* (the game's client takes the files slot of LONGSHOT_BUILDER_PIPES itself, at its first request) */
    if (!getenv("LONGSHOT_BUILDER_PIPES")) return printf("no builder's pipes\n"), 3;
    CHECK("the layer installed", hos_file_hooks_install());
    CHECK("the exe's imports patched", hos_file_patch_module(GetModuleHandleW(NULL)) == 0);   /* (once: install did them) */
    hos_file_test_force(1);

    FILE *f = fopen(at("game\\image.bin"), "rb");
    char got[32] = {0};
    CHECK("the game folder's file read through the builder", f && fread(got, 1, sizeof got - 1, f) == 11 && !strcmp(got, "image bytes"));
    if (f) fclose(f);
    CHECK("a write in the game folder refused", !fopen(at("game\\image.bin"), "r+b") && errno == EACCES);
    CHECK("a new file in the game folder refused", !fopen(at("game\\new.txt"), "wb"));
    f = fopen(at("game\\cache\\a.tmp"), "wb");
    CHECK("a file made in the cache", f && fwrite("hello cache", 1, 11, f) == 11);
    if (f) fclose(f);
    CHECK("its size", file_size(at("game\\cache\\a.tmp")) == 11);
    f = fopen(at("game\\cache\\b.bin"), "wb");
    if (f) fputs("old", f), fclose(f);
    CHECK("renamed over another (MoveFileExW)", MoveFileExA(at("game\\cache\\a.tmp"), at("game\\cache\\b.bin"), MOVEFILE_REPLACE_EXISTING) &&
                                               file_size(at("game\\cache\\b.bin")) == 11 && file_size(at("game\\cache\\a.tmp")) < 0);
    f = fopen(at("game\\cache\\c.tmp"), "wb");
    if (f) fclose(f);
    CHECK("rename() of the CRT", rename(at("game\\cache\\c.tmp"), at("game\\cache\\d.bin")) == 0 && file_size(at("game\\cache\\d.bin")) == 0);
    CHECK("a folder made", _mkdir(at("game\\cache\\sub")) == 0 && (GetFileAttributesA(at("game\\cache\\sub")) & FILE_ATTRIBUTE_DIRECTORY));
    CHECK("a folder there already", !CreateDirectoryA(at("game\\cache\\sub"), NULL) && GetLastError() == ERROR_ALREADY_EXISTS);
    CHECK("a folder removed", _rmdir(at("game\\cache\\sub")) == 0 && GetFileAttributesA(at("game\\cache\\sub")) == INVALID_FILE_ATTRIBUTES);
    CHECK("a missing file is not found", GetFileAttributesA(at("game\\cache\\none")) == INVALID_FILE_ATTRIBUTES &&
                                         GetLastError() == ERROR_FILE_NOT_FOUND);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(at("game\\*"), &fd);
    int image = 0, cache = 0, n = 0;
    while (h != INVALID_HANDLE_VALUE) {
        n++;
        image |= !strcmp(fd.cFileName, "image.bin") && fd.nFileSizeLow == 11;
        cache |= !strcmp(fd.cFileName, "cache") && (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
        if (!FindNextFileA(h, &fd)) break;
    }
    CHECK("the game folder listed", h != INVALID_HANDLE_VALUE && image && cache && GetLastError() == ERROR_NO_MORE_FILES);
    if (h != INVALID_HANDLE_VALUE) FindClose(h);
    h = FindFirstFileA(at("game\\cache\\*.bin"), &fd);
    n = 0;
    while (h != INVALID_HANDLE_VALUE) {
        n += strstr(fd.cFileName, ".bin") != NULL ? 1 : 100;
        if (!FindNextFileA(h, &fd)) break;
    }
    CHECK("a pattern", n == 2);
    if (h != INVALID_HANDLE_VALUE) FindClose(h);
    CHECK("no match", FindFirstFileA(at("game\\cache\\*.none"), &fd) == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_NOT_FOUND);
    CHECK("removed (remove())", remove(at("game\\cache\\b.bin")) == 0 && file_size(at("game\\cache\\b.bin")) < 0);
    f = fopen(at("game\\language.txt"), "r+b");
    CHECK("language.txt written in place", f && fputs("fr", f) >= 0);
    if (f) fclose(f);
    CHECK("language.txt never deleted", !DeleteFileA(at("game\\language.txt")) && GetLastError() == ERROR_ACCESS_DENIED);
    CHECK("outside the roots", !fopen(at("outside\\secret.txt"), "rb") && GetFileAttributesA(at("outside\\secret.txt")) == INVALID_FILE_ATTRIBUTES);
    CHECK("a .. out of the cache", !fopen(at("game\\cache\\..\\..\\outside\\secret.txt"), "rb"));
    CHECK("an alternate stream", !fopen(at("game\\cache\\x.bin:hidden"), "wb"));
    CHECK("a device's name", !fopen(at("game\\cache\\nul.txt"), "wb") || GetLastError() == ERROR_ACCESS_DENIED);
    f = fopen(at("game\\cache\\e.bin"), "wb");
    if (f) fclose(f);
    CHECK("a rename out of the cache", !MoveFileExA(at("game\\cache\\e.bin"), at("game\\e.bin"), 0) &&
                                       !MoveFileExA(at("game\\cache\\e.bin"), at("outside\\e.bin"), 0));
    if (GetFileAttributesA(at("game\\cache\\esc")) != INVALID_FILE_ATTRIBUTES) {
        CHECK("a junction out of the cache", !fopen(at("game\\cache\\esc\\secret.txt"), "rb") && !fopen(at("game\\cache\\esc\\new.txt"), "wb"));
    } else {
        printf("ok (no junction: Wine made none)\n");
    }
    CHECK("the builder's answers counted", hos_file_served() > 10 && hos_file_denied() > 3);

    /* a malformed request (a reserved byte set: the game's client never puts one): the builder answers
       GAME_BUILDER_E_FRAME and drops the connection, and with no channel to a builder none is made again */
    uint8_t bad[24 + 4];
    memset(bad, 0, sizeof bad);
    bad[0] = GAME_FILE_OPEN, bad[1] = 1, bad[20] = 4;
    memcpy(bad + 24, "C:\\x", 4);
    uint8_t back[64];
    size_t bn = 0;
    CHECK("a malformed request refused", files_test_raw(bad, sizeof bad, back, sizeof back, &bn) == GAME_BUILDER_E_FRAME);
    CHECK("and the connection dropped", game_builder_file(GAME_FILE_STAT, 0, 0, 0, 0, at("game\\image.bin"), NULL, back, sizeof back, &bn) == -1);
    printf("checks %d\n", checks);
    return failed;
}

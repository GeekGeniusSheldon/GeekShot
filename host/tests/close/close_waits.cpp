// Closing the game waits for a file it is writing (host/nn_fs.c hos_fs_wait_writes, host/hos_close.c): over a made-up
// clock, no wait with nothing written in the last second, a wait to a second after the last write, at most 3 s; and the
// file calls that count and mark the writes.
#include "check.h"
#include "src_rules.h"
#include <cstdarg>
#include <cstdint>
#include <cstdio>
static int64_t now_ns = 5000000000LL, write_every_ns, next_write_ns;
static int sleeps, logs;
static void wrote_now(void);
int64_t hos_now_ns(void) { return now_ns; }
void hos_sleep_ns(int64_t ns) {   // (the game's threads go on meanwhile: one may write again)
    sleeps++, now_ns += ns;
    if (write_every_ns && now_ns >= next_write_ns) next_write_ns = now_ns + write_every_ns, wrote_now();
}
void hos_log(const char*, ...) { logs++; }
#include "cut/close_fs_writes.inc"

TEST_CASE("closing waits up to 3 s for a file the game is writing") {
    hos_fs_wait_writes();
    CHECK((!sleeps && !logs));   // (nothing open for writing)
    writes_open = 1;
    wrote_now();
    now_ns += 2000000000LL;
    hos_fs_wait_writes();
    CHECK((!sleeps && !logs));   // (written 2 s ago)
    wrote_now();
    now_ns += 100000000LL;
    int64_t t0 = now_ns;
    hos_fs_wait_writes();
    CHECK(logs == 1);
    CHECK((now_ns - t0 >= 890000000LL && now_ns - t0 <= 920000000LL));
    write_every_ns = 50000000LL, next_write_ns = 0, logs = 0;   // (a write that goes on)
    wrote_now();
    t0 = now_ns;
    hos_fs_wait_writes();
    CHECK(logs == 1);
    CHECK((now_ns - t0 >= 3000000000LL && now_ns - t0 <= 3020000000LL));
    writes_open = 0, write_every_ns = 0, sleeps = logs = 0;
    wrote_now();
    hos_fs_wait_writes();
    CHECK((!sleeps && !logs));   // (written just now, but closed)
}

TEST_CASE("every close waits; OpenFile and CloseFile count, WriteFile and SetFileSize mark") {
    src_in_order(repo_block("host/hos_close.c", "void hos_close_finish(void) {"), {"hos_fs_wait_writes();", "hos_log_flush();"});
    const std::string fs = read_repo_file("host/nn_fs.c");
    CHECK(src_has(src_block(fs, "HLE(_ZN2nn2fs8OpenFileEPNS0_10FileHandleEPKci) {"),
                  "if (want_write) __atomic_add_fetch(&writes_open, 1, __ATOMIC_RELAXED);"));
    CHECK(src_has(src_block(fs, "HLE(_ZN2nn2fs9CloseFileENS0_10FileHandleE) {"), "save_handle_call(c, fs_close_file, "));
    CHECK(src_has(src_block(fs, "HLE(_ZN2nn2fs9WriteFileENS0_10FileHandleElPKvmRKNS0_11WriteOptionE) {"), "save_handle_call(c, fs_write_file, "));
    CHECK(src_has(src_block(fs, "HLE(_ZN2nn2fs11SetFileSizeENS0_10FileHandleEl) {"), "save_handle_call(c, fs_set_file_size, "));
    CHECK(src_has(src_block(fs, "static void fs_close_file(Ctx *c, Handle *fh) {"),
                  "if (fh->writable) __atomic_sub_fetch(&writes_open, 1, __ATOMIC_RELAXED);"));
    src_in_order(src_block(fs, "static void fs_write_file(Ctx *c, Handle *fh) {"), {"wrote_now();", "WriteFile(fh->h,", "wrote_now();"});
    src_in_order(src_block(fs, "static void fs_set_file_size(Ctx *c, Handle *fh) {"), {"wrote_now();", "SetEndOfFile("});
}

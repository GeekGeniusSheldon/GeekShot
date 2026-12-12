/* tests/py/test_builder_integration.py: the game's side of the builder's file service on Linux, under Landlock
   (host/hos_file_linux.c over the game's client, linked with the game's --wrap flags). */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

int hos_file_whole(int dirfd, const char *path, char *out, size_t cap);
int __open_2(const char *path, int flags);   /* (a fortified open's: libstdc++'s std::filesystem has __openat_2) */
int __openat_2(int dirfd, const char *path, int flags);
long long files_test_rust_read(const char *path);
/* (another library's: libaddon.so, its file calls through the plain names the program exports) */
long addon_read(const char *path);

/* (the program's log: host/hos_file_linux.c says a refusal of another library's here) */
static char last_said[1024];
static int said_n;
void hos_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_said, sizeof last_said, fmt, ap);
    va_end(ap);
    said_n++;
}
int files_test_rust_ops(const char *dir);

static int failed, checks;
#define CHECK(name, cond) do { checks++; if (cond) printf("ok %s\n", name); else { printf("FAIL %s (errno %d)\n", name, errno); failed = 1; } } while (0)

static char root[1024];
static const char *at(const char *rel) {
    static char bufs[8][1200];
    static int k;
    char *b = bufs[k++ & 7];
    snprintf(b, 1200, "%s/%s", root, rel);
    return b;
}
static long size_of(const char *p) { struct stat st; return stat(p, &st) == 0 ? (long)st.st_size : -1; }
static int has(const char *dir, const char *name) {
    DIR *d = opendir(dir);
    int found = 0;
    for (struct dirent *e; d && (e = readdir(d));) found |= !strcmp(e->d_name, name);
    if (d) closedir(d);
    return found;
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    snprintf(root, sizeof root, "%s", argv[1]);
    setvbuf(stdout, NULL, _IONBF, 0);
    CHECK("the kernel refuses the folder itself", syscall(SYS_openat, AT_FDCWD, at("game/image.bin"), O_RDONLY) < 0 && errno == EACCES);
    struct stat st;
    CHECK("stat is not refused", stat(at("game/image.bin"), &st) == 0 && st.st_size == 11);
    CHECK("access is not refused", access(at("game/image.bin"), R_OK) == 0);

    char got[64] = {0};
    int fd = open(at("game/image.bin"), O_RDONLY);
    CHECK("open through the builder", fd >= 0 && read(fd, got, sizeof got) == 11 && !memcmp(got, "image bytes", 11));
    CHECK("its descriptor close-on-exec as asked", fd >= 0 && !(fcntl(fd, F_GETFD) & FD_CLOEXEC));
    void *m = fd >= 0 ? mmap(NULL, 11, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    CHECK("mapped", m != MAP_FAILED && !memcmp(m, "image bytes", 11));
    if (m != MAP_FAILED) munmap(m, 11);
    if (fd >= 0) close(fd);
    FILE *f = fopen(at("game/image.bin"), "rb");
    memset(got, 0, sizeof got);
    CHECK("fopen through the builder", f && fread(got, 1, sizeof got - 1, f) == 11 && !strcmp(got, "image bytes"));
    if (f) fclose(f);
    CHECK("a write in the game folder refused", !fopen(at("game/image.bin"), "r+b") && errno == EACCES);
    CHECK("a new file in the game folder refused", open(at("game/new"), O_WRONLY | O_CREAT, 0644) < 0 && errno == EACCES);

    f = fopen(at("game/cache/a.tmp"), "wb");
    CHECK("a file made in the cache", f && fwrite("hello cache", 1, 11, f) == 11);
    if (f) fclose(f);
    CHECK("renamed", rename(at("game/cache/a.tmp"), at("game/cache/b.bin")) == 0 && size_of(at("game/cache/b.bin")) == 11);
    fd = creat(at("game/cache/c.bin"), 0644);
    CHECK("creat", fd >= 0 && write(fd, "c", 1) == 1);
    if (fd >= 0) close(fd);
    fd = creat(at("game/cache/n.bin"), 0644);
    if (fd >= 0) close(fd);
    CHECK("renameat2's RENAME_NOREPLACE kept (POSIX: 1 refuses a target there)",
          renameat2(AT_FDCWD, at("game/cache/n.bin"), AT_FDCWD, at("game/cache/b.bin"), RENAME_NOREPLACE) < 0 && errno == EEXIST &&
          size_of(at("game/cache/b.bin")) == 11);
    CHECK("renameat2 with no flag replaces", renameat2(AT_FDCWD, at("game/cache/n.bin"), AT_FDCWD, at("game/cache/b.bin"), 0) == 0 &&
          size_of(at("game/cache/b.bin")) == 0);
    CHECK("renamed over another", rename(at("game/cache/c.bin"), at("game/cache/b.bin")) == 0 && size_of(at("game/cache/b.bin")) == 1);
    CHECK("truncate", truncate(at("game/cache/b.bin"), 5) == 0 && size_of(at("game/cache/b.bin")) == 5);
    CHECK("a folder made", mkdir(at("game/cache/sub"), 0755) == 0 && size_of(at("game/cache/sub")) >= 0);
    CHECK("a folder there already", mkdir(at("game/cache/sub"), 0755) < 0 && errno == EEXIST);
    CHECK("listed", has(at("game/cache"), "b.bin") && has(at("game/cache"), "sub") && has(at("game"), "image.bin"));
    int dir = open(at("game/cache/sub"), O_RDONLY | O_DIRECTORY);
    int in = dir >= 0 ? openat(dir, "x.bin", O_WRONLY | O_CREAT | O_EXCL, 0600) : -1;
    CHECK("openat beside a served folder's descriptor", in >= 0 && size_of(at("game/cache/sub/x.bin")) == 0);
    if (in >= 0) close(in);
    CHECK("unlinkat beside it", dir >= 0 && unlinkat(dir, "x.bin", 0) == 0 && size_of(at("game/cache/sub/x.bin")) < 0);
    if (dir >= 0) close(dir);
    char tmpl[1200];
    snprintf(tmpl, sizeof tmpl, "%s", at("game/cache/t.XXXXXX"));
    fd = mkstemp(tmpl);
    CHECK("mkstemp", fd >= 0 && strstr(tmpl, "XXXXXX") == NULL && size_of(tmpl) == 0);
    if (fd >= 0) close(fd), unlink(tmpl);
    CHECK("a folder removed", rmdir(at("game/cache/sub")) == 0 && size_of(at("game/cache/sub")) < 0);
    CHECK("removed (remove())", remove(at("game/cache/b.bin")) == 0 && size_of(at("game/cache/b.bin")) < 0);
    CHECK("a missing file is not found", open(at("game/cache/none"), O_RDONLY) < 0 && errno == ENOENT);
    fd = __open_2(at("game/image.bin"), O_RDONLY);
    CHECK("a fortified open (__open_2) through the builder", fd >= 0);
    if (fd >= 0) close(fd);
    int gd = open(at("game"), O_RDONLY | O_DIRECTORY);
    fd = gd >= 0 ? __openat_2(gd, "image.bin", O_RDONLY) : -1;
    CHECK("a fortified openat (__openat_2) beside a served folder's descriptor", fd >= 0);
    if (fd >= 0) close(fd);
    if (gd >= 0) close(gd);
    CHECK("a file never made of a folder's form", open(at("game/cache/f/"), O_WRONLY | O_CREAT, 0644) < 0 && errno == EISDIR &&
                                                  size_of(at("game/cache/f")) < 0);
    f = fopen(at("game/cache/g"), "w");
    if (f) fclose(f);
    CHECK("a file not removed by a folder's form", unlink(at("game/cache/g/")) < 0 && errno == ENOTDIR && size_of(at("game/cache/g")) == 0);
    unlink(at("game/cache/g"));

    char whole[4096];
    CHECK("doubled and trailing / made whole", hos_file_whole(AT_FDCWD, "/a//b/./c/", whole, sizeof whole) && !strcmp(whole, "/a/b/c"));
    CHECK("a .. resolved", hos_file_whole(AT_FDCWD, at("game/cache/../image.bin"), whole, sizeof whole) && !strcmp(whole, at("game/image.bin")));
    CHECK("into the working folder", chdir(at("game/cache")) == 0);
    f = fopen("rel.txt", "w");
    CHECK("a relative path", f && fputs("r", f) >= 0);
    if (f) fclose(f);
    CHECK("there", size_of(at("game/cache/rel.txt")) == 1 && unlink("./rel.txt") == 0);
    CHECK("a trailing / on a folder", mkdir(at("game/cache/d2/"), 0755) == 0 && rmdir(at("game/cache//d2")) == 0);

    /* a lock: held here on one served descriptor, refused to a second process on its own */
    int lk = open(at("game/cache/lock"), O_RDWR | O_CREAT, 0644);
    CHECK("the lock taken", lk >= 0 && flock(lk, LOCK_EX | LOCK_NB) == 0);
    pid_t pid = fork();
    if (pid == 0) {
        int other = open(at("game/cache/lock"), O_RDWR);
        _exit(other >= 0 && flock(other, LOCK_EX | LOCK_NB) < 0 && errno == EWOULDBLOCK ? 0 : 1);
    }
    int status = -1;
    CHECK("refused to the second process", pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    if (lk >= 0) close(lk), unlink(at("game/cache/lock"));

    f = fopen(at("game/language.txt"), "r+");
    CHECK("language.txt written in place", f && fputs("fr", f) >= 0);
    if (f) fclose(f);
    CHECK("language.txt never removed", unlink(at("game/language.txt")) < 0 && errno == EACCES);
    CHECK("outside the roots", !fopen(at("outside/secret.txt"), "rb") && errno == EACCES);
    CHECK("a .. out of the cache", open(at("game/cache/../../outside/secret.txt"), O_RDONLY) < 0 && errno == EACCES);
    f = fopen(at("game/cache/e.bin"), "w");
    if (f) fclose(f);
    CHECK("a rename out of the cache", rename(at("game/cache/e.bin"), at("game/e.bin")) < 0 &&
                                       rename(at("game/cache/e.bin"), at("outside/e.bin")) < 0);
    unlink(at("game/cache/e.bin"));

    CHECK("the program's own refusal is not said", said_n == 0);
    CHECK("another library's fopen of the game folder served", addon_read(at("game/image.bin")) == 11);
    CHECK("another library's refusal: refused", addon_read(at("outside/secret.txt")) < 0);
    CHECK("and said, with the library and the path", said_n == 1 && strstr(last_said, "libaddon.so") &&
                                                     strstr(last_said, "outside/secret.txt"));
    CHECK("said once a path", addon_read(at("outside/secret.txt")) < 0 && said_n == 1);
    CHECK("Rust's std::fs::read through the wraps", files_test_rust_read(at("game/image.bin")) == 11);
    CHECK("Rust's std::fs outside the roots refused", files_test_rust_read(at("outside/secret.txt")) == -EACCES);
    int step = files_test_rust_ops(at("game/cache"));
    if (step) printf("(Rust's step %d failed)\n", step);
    CHECK("Rust's std::fs made, wrote, renamed, listed and removed through the wraps", step == 0);
    printf("checks %d\n", checks);
    return failed;
}

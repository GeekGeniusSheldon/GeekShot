/* host/sandbox_linux.c's caller for linux_apply.cpp, built with HOS_SANDBOX_TEST over a stand-in kernel (T_ABI, the
   builder's hello's T_SAID_*, T_BUILDER_CONFINED, T_KERNEL_CONFINED, T_MOUNTINFO): what it adds, says and decides, printed. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <windows.h>   /* (host/posix's) */
#include "sandbox_plan.h"   /* (SbxPrivate, for the private folders' stand-in) */

int hos_sandbox_start(int argc, char **argv);
const char *hos_sandbox_held_why(void);
const char *hos_sandbox_note(void);
const char *hos_sandbox_said(void);
const char *hos_user_dir;   /* (host/nn_fs.c's: the user folder main() chose before the sandbox, T_USER_DIR here) */
/* (host/nn_fs.c's: the profile's saves/, chosen and made before the sandbox; T_SAVE_DIR here, made by the case) */
const char *hos_save_dir_chosen(void) { return getenv("T_SAVE_DIR") && *getenv("T_SAVE_DIR") ? getenv("T_SAVE_DIR") : NULL; }
int hos_sandbox_confined(void);
int hos_sandbox_lets_scripts(void);

DWORD GetModuleFileNameA(HMODULE m, LPSTR out, DWORD cap) {
    (void)m;
    return (DWORD)snprintf(out, cap, "%s", getenv("T_EXE"));
}
const char *hos_options_file(void) { return getenv("T_OPTIONS") ? getenv("T_OPTIONS") : ""; }
/* The game's settings interface, standing in for its TOML reader in this sandbox-only harness. */
void game_options_value(const char *key, char *out, size_t cap) {
    int graphics = 0, on = 0;
    FILE *f = fopen(hos_options_file(), "r");
    char line[256];
    if (f) {
        while (fgets(line, sizeof line, f)) {
            if (line[0] == '[') graphics = strncmp(line, "[\"system/graphics\"]", 19) == 0;
            else if (graphics && strcmp(key, "headset") == 0 && strncmp(line, "headset = true", 14) == 0) on = 1;
        }
        fclose(f);
    }
    snprintf(out, cap, "%d", on);
}
void hos_log(const char *fmt, ...) { (void)fmt; }
static int write_text(const char *path, const void *data, size_t size) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    const int ok = fwrite(data, 1, size, f) == size;
    return fclose(f) == 0 && ok;
}
int hos_atomic_write(const char *path, const void *data, size_t size) { return write_text(path, data, size); }
int hos_atomic_copy_file(const char *from, const char *to) {
    FILE *f = fopen(from, "rb");
    if (!f) return 0;
    char buf[65536];
    const size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    return write_text(to, buf, n);
}
void hos_language_txt_ensure(void) {
    char path[4096];
    snprintf(path, sizeof path, "%s/data/image.bin", getenv("T_GAME"));   /* (host/nn_applet.c: config/ in an organized folder) */
    const int organized = access(path, F_OK) == 0;
    snprintf(path, sizeof path, "%s/%s", getenv("T_GAME"), organized ? "config/language.txt" : "language.txt");
    if (organized) {
        char dir[4096];
        snprintf(dir, sizeof dir, "%s/config", getenv("T_GAME"));
        mkdir(dir, 0755);
    }
    if (access(path, F_OK)) write_text(path, "en-US\n", 6);
}
/* (mods' network routed to the builder: game/game.h's, the game side's Rust) */
void bnet_use_builder(int (*running)(void), int (*channel)(void)) { (void)running, (void)channel; printf("builder net\n"); }
int game_builder_net_running(void) { return 0; }
int game_builder_net_channel(void) { return -1; }
/* (what the builder's hello said: game/game.h's, the game side's Rust; T_SAID_LANDLOCK and T_SAID_PRIVATE here) */
int game_builder_said(const char *key, char *out, size_t cap) {
    const char *v = !strcmp(key, "landlock") ? getenv("T_SAID_LANDLOCK") : !strcmp(key, "private") ? getenv("T_SAID_PRIVATE") : NULL;
    if (!v || !*v || strlen(v) >= cap) return -1;
    snprintf(out, cap, "%s", v);
    return (int)strlen(out);
}
int sbx_test_prctl(int op, unsigned long arg) { (void)op, (void)arg; return 0; }
/* (a restart's look at the kernel: T_KERNEL_CONFINED, the run before confined this process whole, so a network socket and
   a write of the trust file are refused as seccomp and Landlock refuse them; else the real calls) */
int sbx_test_socket(int domain, int type, int protocol) {
    if (getenv("T_KERNEL_CONFINED") && (domain == 2 || domain == 10)) return errno = EACCES, -1;
    return socket(domain, type, protocol);
}
int sbx_test_open(const char *path, int flags) {
    /* (T_BUILDER_CONFINED: the builder's Landlock in place, which lists no rule for the root folder) */
    if (getenv("T_BUILDER_CONFINED") && !strcmp(path, "/")) return errno = EACCES, -1;
    if (getenv("T_KERNEL_CONFINED") && (flags & O_ACCMODE) != O_RDONLY) return errno = EACCES, -1;
    return open(path, flags);
}

/* (T_MOUNTINFO: the restart's /proc/self/mountinfo; T_PROC_SYS: a folder standing in for /proc/sys; else none there) */
const char *sbx_test_proc(const char *path) {
    static char p[4096];
    if (!strcmp(path, "/proc/self/mountinfo")) return getenv("T_MOUNTINFO") ? getenv("T_MOUNTINFO") : "/nonexistent/mountinfo";
    if (!strncmp(path, "/proc/sys/", 10) && getenv("T_PROC_SYS")) return snprintf(p, sizeof p, "%s/%s", getenv("T_PROC_SYS"), path + 10), p;
    return "/nonexistent/sys";
}

struct attr { uint64_t fs, net, scoped; };
struct beneath { uint64_t access; int32_t fd; } __attribute__((packed));
static uint64_t handled;
#define FILE_RIGHTS ((1ull << 0) | (1ull << 1) | (1ull << 2) | (1ull << 14) | (1ull << 15) | (1ull << 16))
long sbx_test_syscall(long nr, ...) {
    va_list ap;
    va_start(ap, nr);
    long r = 0;
    if (nr == 444) {
        struct attr *a = va_arg(ap, struct attr *);
        (void)va_arg(ap, size_t);
        const unsigned flags = va_arg(ap, unsigned);
        if (!a && flags == 1) r = atoi(getenv("T_ABI"));
        else handled = a->fs, r = 900, printf("ruleset %llu %llu %llu\n", (unsigned long long)a->fs, (unsigned long long)a->net,
                                              (unsigned long long)a->scoped);
    } else if (nr == 445) {
        (void)va_arg(ap, int);
        (void)va_arg(ap, int);
        struct beneath *b = va_arg(ap, struct beneath *);
        struct stat st;
        char link[64], path[4096];
        snprintf(link, sizeof link, "/proc/self/fd/%d", b->fd);
        const ssize_t k = readlink(link, path, sizeof path - 1);
        path[k > 0 ? k : 0] = 0;
        const int dir = fstat(b->fd, &st) == 0 && S_ISDIR(st.st_mode);
        if ((!dir && (b->access & ~FILE_RIGHTS)) || (b->access & ~handled) || !b->access) r = -1, errno = EINVAL;
        else if (getenv("T_REFUSE_RESOLVE_FILE") && !dir && (b->access & (1ull << 16))) r = -1, errno = EINVAL;
        else printf("rule %llu %s\n", (unsigned long long)b->access, path);
    } else if (nr == 446) {
        (void)va_arg(ap, int);
        const unsigned flags = va_arg(ap, unsigned);
        printf("restrict %u\n", flags);
        if (getenv("T_REFUSE_TSYNC") && (flags & 8)) r = -1, errno = EINVAL;
    } else {   /* (seccomp) */
        (void)va_arg(ap, unsigned);
        const unsigned flags = va_arg(ap, unsigned);
        printf("seccomp %u\n", flags);
        if (getenv("T_NO_SPEC_ALLOW") && (flags & 4)) r = -1, errno = EINVAL;   /* (a kernel before 4.17) */
        if (getenv("T_REFUSE_SECCOMP")) r = -1, errno = EINVAL;   /* (a container whose own filter refuses seccomp(2)) */
    }
    va_end(ap);
    return r;
}
int apply_main(int argc, char **argv) {
    hos_user_dir = getenv("T_USER_DIR");
    const int r = hos_sandbox_start(argc, argv);
    printf("result %d confined %d\n", r, hos_sandbox_confined());
    printf("scripts %d\n", hos_sandbox_lets_scripts());
    printf("held %s\n", hos_sandbox_held_why());
    printf("note %s\n", hos_sandbox_note());
    printf("mesa %s\n", getenv("MESA_SHADER_CACHE_DIR") ? getenv("MESA_SHADER_CACHE_DIR") : "-");
    printf("dbus %s\n", getenv("DBUS_SESSION_BUS_ADDRESS") ? getenv("DBUS_SESSION_BUS_ADDRESS") : "-");
    for (const char *s = hos_sandbox_said(); *s;) {
        const char *e = strchr(s, '\n');
        printf("said %.*s\n", e ? (int)(e - s) : (int)strlen(s), s);
        if (!e) break;
        s = e + 1;
    }
    return 0;
}

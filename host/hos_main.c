/* Horizon OS layer, native host: process start and boot.

   What rtld and nn::init::Start do on hardware (see ports/zelda-totk/PORT.md, "How the game starts"), done here:
   map the guest window, load the relocated image (nx_image.py already linked it), make this host thread the
   guest main thread, run every module's DT_INIT in rtld's order (the SDK crt's _init: TLS registration with musl,
   then the module's constructors), then nninitStartup and nnMain.

   Usage: <game>.exe [image.bin] [--romfs <dir>] [--user <dir>] [--trace] [--prepare-shaders] [--compile-shaders all|most]
   Environment: HOS_TRACE=1 (log HLE calls), HOS_MEMORY_MB (memory the game is told it has),
                HOS_NVN_CONTINUE=1 (go on past nvnBootstrapLoader). */
#include "hos.h"
#include "romfs.h"
#include "romfs_index.h"
#ifdef TRACY_ENABLE
#include "hos_tracy.h"
#endif
#ifdef TRACY_ENABLE
/* (LONGSHOT_TRACY: the profiler's client, started by the game's main: host/hos_tracy.h) */
int hos_tracy_started;
void hos_tracy_start(void) {
    ___tracy_startup_profiler();
    hos_tracy_started = 1;
}
#endif
#ifndef LONGSHOT_ENV_H   /* (env_on: the switches' one rule) */
#include "../gpu/vk/compat/longshot_env.h"
#endif
#include "hos_paths.h"
#include "../game/game.h"   /* (the game's hooks: its start, its folder's layout, the mods, the widescreen picture) */
#include "sandbox.h"        /* (the process sandbox: hos_sandbox_start in main, hos_sandbox_log in game_main) */
#include "options_path.h"
#include "save_dir.h"       /* (the profile's saves/: the run's save folder, refused at the start when unusable) */
#include "start_timeline.h"   /* (the start-up timeline's marks) */
#include "builder_channel.h"   /* (the builder's channel: the game runs only with one) */
#include "env_own.h"       /* (the names only the real environment sets: env_sandbox_own) */
#include "prepare_args.h"   /* (the supervised --prepare-shaders run's arguments) */
#include "hos_wide_size.h"   /* (the widescreen picture's size, shared with the Insert menu) */
#include "game_settings.h"   /* (the Aspect ratio as the run started: HOS_SETTING_START) */
#include "ws_floor.h"        /* (the game's memory kept in RAM: HOS_WS_FLOOR_MB) */
#include "../gpu/vk/vk_api.h"
#include "longshot_profile.h"
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
const char *hos_version(void);   /* (host/version.c: the one file builder/crates/build-compile gives the version to) */
#ifndef LONGSHOT_VERSION   /* (a test that cuts a piece of this file out may give its own) */
#define LONGSHOT_VERSION hos_version()
#endif

#if defined(_WIN32) || defined(__EMSCRIPTEN__)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#else
#include <windows.h>   /* (linux: host/posix's) */
#include <sys/mman.h>
#ifdef __linux__
#include <sys/prctl.h>
#include <sys/sendfile.h>
#include <sys/sysinfo.h>
#endif
#include <fcntl.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <sys/stat.h>
#endif
#include "hos_atomic_file.h"   /* (the files the saves' move copies, saves-moved.txt and the stand-ins' clean-up: whole or not at all) */
/* (linux) the separator of the paths the executable's folder is joined with */
#ifdef _WIN32
#define SEP 92
#define SEP_S "\\"
#else
#define SEP '/'
#define SEP_S "/"
#endif


#ifdef A64_MEM_ZERO
/* web: guest address = wasm address; the guest window is wasm memory below the host's data (-sGLOBAL_BASE) */
extern char __global_base;
uint64_t hos_space_end;
#define GUEST_SPACE (hos_space_end)
#else
#define GUEST_SPACE HOS_GUEST_SPACE
#endif
#define IMAGE_BASE hos_image_base   /* (the lift's: Eden's layout) */

#ifdef _WIN32
static void no_power_throttling(void) {
    if (env_on("HOS_POWER_THROTTLING")) return;
    typedef BOOL(WINAPI * SetInfo)(HANDLE, int, LPVOID, DWORD);
    SetInfo set = (SetInfo)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "SetProcessInformation");
    if (!set) return;
    struct { ULONG version, control, state; } s = {1, 0x1 | 0x4, 0};
    if (!set(GetCurrentProcess(), 4, &s, sizeof s)) {
        s.control = 0x1;
        set(GetCurrentProcess(), 4, &s, sizeof s);
    }
}
#endif

#ifdef _WIN32
/* (longshot) The game's memory kept in RAM under memory pressure: a soft working-set minimum (host/ws_floor.h, HOS_WS_FLOOR_MB) */
static void ws_floor(void) {
    uint64_t mb, ram_mb;
    unsigned long err;
    /* (system/memory-settings:ws_floor_mb, HOS_WS_FLOOR_MB's: 0 Auto, n + 1 n MB, as the switch's text ws_floor_mb reads) */
    const int set = HOS_SETTING_START(ws_floor_mb, 0);
    char asked[16];
    if (set > 0) snprintf(asked, sizeof asked, "%d", set - 1);
    const int r = ws_floor_apply(set > 0 ? asked : NULL, &mb, &ram_mb, &err);
    if (r > 0)
        hos_log("mem: the working set's minimum is %llu MB of the PC's %llu MB: Windows keeps that much of the game in RAM before "
                "it trims below it (HOS_WS_FLOOR_MB=0: Windows' own)", (unsigned long long)mb, (unsigned long long)ram_mb);
    else if (!r)
        hos_log("mem: the working set's minimum is Windows' own (HOS_WS_FLOOR_MB=0)");
    else
        hos_log("mem: a working set minimum of %llu MB was refused (error %lu): Windows' own stays", (unsigned long long)mb, err);
}
#endif

int hos_game_is_mkw(void) { return !strcmp(hos_main_build_id, "d00e4f399e411d0613aa8d26b1c02fef"); }

/* nn_fs.c */
extern const char *hos_romfs_dir, *hos_user_dir;

/* HOS_LARGE_PAGES=1 (experiment): the guest window in 2 MB pages, for fewer TLB misses (the game touches hundreds of MB
   of scattered heap; 4 KB pages cover only ~12 MB of it in the CPU's TLB). The whole window is then physical memory at
   once (4 GB, locked), and Windows needs the account to hold "Lock pages in memory" (SeLockMemoryPrivilege, Local
   Security Policy > User Rights Assignment; log off and on after): without it this logs why and uses normal pages. */
int hos_large_pages;   /* (hos_mem.c: freed pages are not discarded then) */
#if defined(_WIN32) && !defined(A64_MEM_ZERO)
#pragma comment(lib, "advapi32.lib")   /* (the token privilege calls) */
static void *reserve_large(SIZE_T size) {
    HANDLE token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return NULL;
    TOKEN_PRIVILEGES tp = {0};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    const BOOL looked = LookupPrivilegeValueA(NULL, "SeLockMemoryPrivilege", &tp.Privileges[0].Luid);
    const BOOL adjusted = looked && AdjustTokenPrivileges(token, FALSE, &tp, 0, NULL, NULL);
    const DWORD err = GetLastError();
    CloseHandle(token);
    if (!adjusted || err == ERROR_NOT_ALL_ASSIGNED) {
        hos_log("mem: HOS_LARGE_PAGES: this account does not hold SeLockMemoryPrivilege (\"Lock pages in memory\"): "
                "normal pages");
        return NULL;
    }
    const SIZE_T large = GetLargePageMinimum();
    if (!large || size % large) return NULL;
    void *p = VirtualAlloc((void *)A64_HOST_BASE, size, MEM_RESERVE | MEM_COMMIT | MEM_LARGE_PAGES, PAGE_READWRITE);
    if (!p) hos_log("mem: HOS_LARGE_PAGES: %llu MB of large pages not available (error %lu): normal pages",
                    (unsigned long long)(size >> 20), GetLastError());
    return p;
}
#endif

#if !defined(_WIN32) && !defined(A64_MEM_ZERO)
extern int hos_guest_memfd;   /* (below) */
#endif
/* The guest window lives at the constant A64_HOST_BASE (rt/a64.h), so lifted code never loads its base. */
static int reserve_guest(void) {
#if defined(A64_MEM_ZERO)
    hos_space_end = (uint64_t)(uintptr_t)&__global_base & ~0xFFFFULL;
    return hos_space_end >= (1ULL << 30);
#elif defined(_WIN32)
    /* Committed but untouched pages cost no physical memory. Not write-watched: lifted stores and host writes mark
       their pages themselves (the soft write watch, rt/a64.h A64_MARK), and the renderer reads those marks. */
    if (env_on("HOS_LARGE_PAGES") && reserve_large(GUEST_SPACE) == (void *)A64_HOST_BASE) {
        hos_large_pages = 1;
        hos_log("mem: the guest window is in large pages (%llu MB)", (unsigned long long)(GUEST_SPACE >> 20));
        return 1;
    }
    /* mkw-recomp: 512 GB reserved, committed as the runtime hands memory out (hos_commit) or on first touch */
    void hos_commit_init(void);
    hos_commit_init();
    return VirtualAlloc((void *)A64_HOST_BASE, GUEST_SPACE, MEM_RESERVE, PAGE_NOACCESS) == (void *)A64_HOST_BASE;
#else
    /* (linux) the whole window readable and writable at once, its pages made as they are first touched (no commit
       step: MAP_NORESERVE). Decommitting is madvise (host/posix/win32_posix.c VirtualFree): the pages read as zero. */
    void hos_commit_init(void);
    hos_commit_init();   /* (the crash report) */
    /* The window is a memfd's, shared, so the Vulkan back end can hand the GPU the game's own pages as a dma-buf
       (udmabuf, gpu/vk/vk_memory.cpp import_dma_buf) instead of a host pointer: amdgpu checks every page of a host-pointer
       import again at each command submission, 15-45 ms a submission in Kokiri Forest. Pages of a shared mapping are freed
       with MADV_REMOVE, not MADV_DONTNEED (hos_posix_guest_discard). HOS_GUEST_MEMFD=0: anonymous memory, as before */
    {
        /* (only where /dev/udmabuf can be opened: a shared mapping's pages cannot be host-pointer imports (RADV:
           VK_ERROR_INVALID_EXTERNAL_HANDLE), so a pool udmabuf refused would be no import at all. A pool larger than udmabuf's
           size_limit_mb (64 MB unless raised) is imported as several dma-bufs bound into one sparse buffer, so no setting is
           needed. system/memory-settings:guest_memfd On (HOS_GUEST_MEMFD=1): the memfd all the same; Off (=0): anonymous) */
        const int asked = HOS_SETTING_START(guest_memfd, 0);   /* (0 Auto, 1 Off, 2 On) */
        int usable = 0;
        {
            const int u = open("/dev/udmabuf", O_RDWR | O_CLOEXEC);
            if (u < 0 && (errno == EACCES || errno == EPERM)) {
                const int err = errno;
                static int warned;
                if (!warned) {
                    warned = 1;
                    const char *warning = "WARNING: /dev/udmabuf permission denied; GPU imports may be slower, especially on AMD/RADV. "
                        "Ask your administrator for access via its device group or a device-specific udev rule "
                        "(see https://longshot.magicbean.dev/settings/advanced/, udmabuf). Do not run the game as root.";
                    hos_log("%s (%s)", warning, strerror(err));
                }
            }
            if (u >= 0) {
                close(u);
                /* usable whatever size_limit_mb says: the renderer reads the limit itself and takes udmabuf's
                   default, 64 MB, when it can't (gpu/vk/vk_memory.cpp import_dma_buf), and a limit too small only makes more
                   dma-bufs. A Flatpak's or Steam's container shows /dev/udmabuf but not /sys/module */
                FILE *f = fopen("/sys/module/udmabuf/parameters/size_limit_mb", "r");
                if (f)
                    fclose(f);
                else
                    hos_log("mem: udmabuf's size_limit_mb cannot be read (in a container?): its default, 64 MB, assumed");
                usable = 1;
            }
            if (!usable && !asked)
                hos_log("mem: guest memory stays host-pointer imports for the GPU (slow submissions on AMD): "
                        "/dev/udmabuf cannot be opened");
        }
        if (asked ? asked == 2 : usable) {
            const int fd = (int)syscall(SYS_memfd_create, "longshot-guest", 1u /* MFD_CLOEXEC */ | 2u /* MFD_ALLOW_SEALING */);
            if (fd >= 0 && ftruncate(fd, (off_t)GUEST_SPACE) == 0) {
                fcntl(fd, 1033 /* F_ADD_SEALS */, 0x0002 /* F_SEAL_SHRINK */ | 0x0004 /* F_SEAL_GROW */);
                void *p = mmap((void *)A64_HOST_BASE, GUEST_SPACE, PROT_READ | PROT_WRITE,
                               MAP_SHARED | MAP_FIXED_NOREPLACE | MAP_NORESERVE, fd, 0);
                if (p == (void *)A64_HOST_BASE) {
                    hos_guest_memfd = fd;
                    hos_log("mem: the guest window is a memfd's (%d), shared with the GPU as dma-bufs", fd);
                    return 1;
                }
                if (p != MAP_FAILED) munmap(p, GUEST_SPACE);
            }
            if (fd >= 0) close(fd);
            hos_log("mem: no memfd for the guest window (errno %d): anonymous memory", errno);
        }
    }
    if (mmap((void *)A64_HOST_BASE, GUEST_SPACE, PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE | MAP_NORESERVE, -1, 0) != (void *)A64_HOST_BASE)
        return 0;
    /* no transparent huge pages in the guest window: the renderer imports its pools as userptr memory, and every
       collapse khugepaged makes in them changes their mappings, which the kernel answers by pinning the pages again at the
       next submission: ~250 ms a submit on RADV while the GPU sits idle. HOS_THP=1: allowed */
    if (!env_on("HOS_THP")) madvise((void *)A64_HOST_BASE, GUEST_SPACE, MADV_NOHUGEPAGE);
#ifdef __linux__
    /* (HOS_NO_THP=1, experiment: none outside the window either. With THP "always" 400-450 MB of the host heap's and the binary's bss are huge
       pages, each resident whole when any of its 2 MB is touched) */
    if (env_on("HOS_NO_THP")) prctl(PR_SET_THP_DISABLE, 1, 0, 0, 0);
#endif
    return 1;
#endif
}

#if !defined(_WIN32) && !defined(A64_MEM_ZERO)
/* the guest window's memfd for the Vulkan back end (-1: anonymous memory), and freeing guest pages so that
   they read as zero again on either kind of mapping */
int hos_guest_memfd = -1;
int hos_posix_guest_memfd(void) { return hos_guest_memfd; }
int hos_posix_guest_discard(void *p, size_t n) {
    return madvise(p, n, hos_guest_memfd >= 0 ? MADV_REMOVE : MADV_DONTNEED);
}
#endif

/* The guest window, for the renderer (MkwVkHost.guest_base and guest_size, host/rx_backend.c). */
uint8_t *hos_guest_base(void) { return A64_MEM; }
uint64_t hos_guest_size(void) { return GUEST_SPACE; }

/* Call guest code at `addr` as a fresh call from the top of the main thread's stack, with whatever arguments the
   caller put in x0-x7 (call_guest clears x0 and x1 first; call_guest_args keeps them). */
static void call_guest_args(Ctx *c, uint64_t addr, uint64_t sp, const char *what) {
    A64Fn f = hos_game_lookup(addr);
    if (!addr || !f) hos_fatal(c, "%s: no function at %#llx", what, (unsigned long long)addr);
    hos_log("boot: %s (%#llx)", what, (unsigned long long)addr);
    c->x[30] = 0;
    c->x[31] = sp;
    void hos_mem_checkpoint(const char *what);
    hos_mem_checkpoint(what);
    f(c);
}
static void call_guest(Ctx *c, uint64_t addr, uint64_t sp, const char *what) {
    c->x[0] = c->x[1] = 0;
    call_guest_args(c, addr, sp, what);
}

/* (longshot) Saves live outside the game folder, so a rebuilt or updated game folder still finds them: on Linux in
   $XDG_DATA_HOME/longshot (~/.local/share/longshot); on Windows in %APPDATA%\Longshot, the folder the Longshot Launcher gives
   every build as --user (LongshotLauncher Core/Saves.cs LongshotRoot), so a game started by itself (RecompLauncher, a shortcut)
   keeps the same saves. The settings stay where options_path.c puts them (the game folder's longshot_options.ini, which
   RecompLauncher writes, when there is no --user).
   A user/ folder beside the executable from before is moved there the first time, entry by entry: each copied whole into the
   new place, then all renamed to their names, then the move committed, and only then the old entries deleted, so a start cut
   at any point (the PC lost power, the game killed) leaves every save in the place the next start uses (see SAVES_MOVING).
   Anything that cannot be moved keeps the old place, and so does any entry of the same name the new place has already (a
   launcher's saves there: the two are never mixed). --user still wins.
   (linux) A symbolic link in it, to saves the player keeps elsewhere (a synced folder, another drive), is made again in the
   new place, to the same folder, and never entered. It was moved as it stood, and one written from where it stood
   ("../../saves") then named nothing; from another drive it was copied as the folder it names and delete_tree emptied
   that folder, which is not Longshot's: the next start found the link still here, kept the old place, and showed no
   saves. A user/ that is a link itself is the player's choice of place, and is used as it is. (Windows) A user\ that is a
   link or a junction is used as it is too; one in it is not made again, so the old place keeps every entry. */
static int is_dir(const char *p) {
    const DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
static int is_link(const char *p) {
#ifdef _WIN32
    /* (a symbolic link or a junction: on Windows the move does not make one again, and an entry that has one stays, with the
       rest: see saves_dir) */
    const DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    struct stat st;
    return lstat(p, &st) == 0 && S_ISLNK(st.st_mode);
#endif
}
#ifdef _WIN32
static int copy_link(const char *from, const char *to) { (void)from, (void)to; return 0; }   /* (never reached: has_link keeps it) */
#else
static const char *move_old, *move_from, *move_new;   /* (the user folder on the move, as realpath names it and as given, and the new place) */
static int moved_to(char *target, const char *dir) {   /* (a target under dir: named where it will be) */
    char there[HOS_PATH_CAP];
    const size_t n = dir && dir[0] == SEP ? strlen(dir) : 0;
    if (!n || strncmp(target, dir, n) || target[n] != SEP) return 0;
    snprintf(there, sizeof there, "%s%s", move_new, target + n);
    snprintf(target, HOS_PATH_CAP, "%s", there);
    return 1;
}
static int copy_link(const char *from, const char *to) {   /* (to what it names, in full; one that names nothing: as written) */
    char target[HOS_PATH_CAP];
    if (!realpath(from, target)) {
        const ssize_t n = readlink(from, target, sizeof target - 1);
        if (n < 0) return 0;
        target[n] = 0;
    }
    /* (to an entry that moves too: where it will be. One whose entry went first names nothing by now, so its text is
       checked too: else it named the old place, and only when the folder listed it before the entry) */
    if (!moved_to(target, move_old)) moved_to(target, move_from);
    return symlink(target, to) == 0;
}
#endif
#ifdef _WIN32   /* (an entry with a link in it: not moved on Windows, see saves_dir) */
static int has_link(const char *p) {
    if (is_link(p)) return 1;
    if (!is_dir(p)) return 0;
    char pattern[HOS_PATH_CAP];
    snprintf(pattern, sizeof pattern, "%s" SEP_S "*", p);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    int found = 0;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
            char a[HOS_PATH_CAP];
            snprintf(a, sizeof a, "%s" SEP_S "%s", p, fd.cFileName);
            found = has_link(a);
        } while (!found && FindNextFileA(h, &fd));
        FindClose(h);
    }
    return found;
}
#endif
static int copy_tree(const char *from, const char *to) {
    if (is_link(from)) return copy_link(from, to);
    if (!is_dir(from)) {
        return hos_atomic_copy_file(from, to);   /* (each file whole under its name, or not there) */
    }
    if (!CreateDirectoryA(to, NULL) && !is_dir(to)) return 0;
    char pattern[HOS_PATH_CAP];
    snprintf(pattern, sizeof pattern, "%s" SEP_S "*", from);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    int ok = 1;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
            char a[HOS_PATH_CAP], b[HOS_PATH_CAP];
            snprintf(a, sizeof a, "%s" SEP_S "%s", from, fd.cFileName);
            snprintf(b, sizeof b, "%s" SEP_S "%s", to, fd.cFileName);
            ok = copy_tree(a, b);
        } while (ok && FindNextFileA(h, &fd));
        FindClose(h);
    }
    return ok;
}
static void delete_tree(const char *p) {
    if (!is_dir(p) || is_link(p)) {   /* (a link goes; what it names stays) */
        DeleteFileA(p);
        return;
    }
    char pattern[HOS_PATH_CAP];
    snprintf(pattern, sizeof pattern, "%s" SEP_S "*", p);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
            char a[HOS_PATH_CAP];
            snprintf(a, sizeof a, "%s" SEP_S "%s", p, fd.cFileName);
            delete_tree(a);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryA(p);
}
static int save_work_pending(const char *beside) {
    char pattern[HOS_PATH_CAP];
    if (snprintf(pattern, sizeof pattern, "%s" SEP_S "save-work" SEP_S "*.journal", beside) >= (int)sizeof pattern) return 1;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) { FindClose(h); return 1; }
    const DWORD e = GetLastError();
    return e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND;
}
/* (longshot) The move's own names in the new place: an entry copied under ".moving-<name>" until it is whole, then renamed to
   its name; the names of one move (".moving-names") while it renames them in, renamed ".moved-names" once all are in: the
   move's commit, after which the old place's entries of those names are deleted. A start that finds ".moved-names" finishes
   that deletion and uses the new place; one that finds ".moving-names" takes the copies it names out of the new place (the
   old place still has every entry), and every ".moving-*" left by a cut copy goes. A cut start never leaves the saves in
   neither place, nor in both with the old place used. */
#define SAVES_MOVING ".moving-"
#define SAVES_MOVING_LIST ".moving-names"
#define SAVES_MOVED_LIST ".moved-names"
static int saves_list_path(char *out, size_t cap, const char *dir, const char *name) {
    return snprintf(out, cap, "%s" SEP_S "%s", dir, name) < (int)cap;
}
/* (the names of a list, each on its line: fn(arg, name) for each; 0 when it cannot be read) */
static int saves_each_listed(const char *list, void (*fn)(void *, const char *), void *arg) {
    FILE *f = fopen(list, "rb");
    if (!f) return 0;
    char line[HOS_PATH_CAP];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] && strcmp(line, ".") && strcmp(line, "..") && !strchr(line, '/') && !strchr(line, '\\')) fn(arg, line);
    }
    fclose(f);
    return 1;
}
struct saves_pair { const char *old_place, *new_place; int left; };
static void saves_delete_old(void *arg, const char *name) {   /* (committed: the old place's entry goes) */
    struct saves_pair *p = (struct saves_pair *)arg;
    char a[HOS_PATH_CAP];
    if (snprintf(a, sizeof a, "%s" SEP_S "%s", p->old_place, name) >= (int)sizeof a) return;
    delete_tree(a);
    HOS_AF_STEP("saves: an old entry deleted");
    p->left += GetFileAttributesA(a) != INVALID_FILE_ATTRIBUTES || is_link(a);
}
static void saves_undo_copy(void *arg, const char *name) {   /* (not committed: the copy goes, where the old place still has it) */
    struct saves_pair *p = (struct saves_pair *)arg;
    char a[HOS_PATH_CAP], b[HOS_PATH_CAP];
    if (snprintf(a, sizeof a, "%s" SEP_S "%s", p->old_place, name) >= (int)sizeof a ||
        snprintf(b, sizeof b, "%s" SEP_S "%s", p->new_place, name) >= (int)sizeof b)
        return;
    if (GetFileAttributesA(a) != INVALID_FILE_ATTRIBUTES || is_link(a)) delete_tree(b);
}
static void saves_clear_moving(const char *dir) {   /* (every .moving-* a cut copy left) */
    char pattern[HOS_PATH_CAP];
    if (snprintf(pattern, sizeof pattern, "%s" SEP_S SAVES_MOVING "*", dir) >= (int)sizeof pattern) return;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        char a[HOS_PATH_CAP];
        if (strncmp(fd.cFileName, SAVES_MOVING, strlen(SAVES_MOVING))) continue;   /* (the posix layer's pattern is loose) */
        if (snprintf(a, sizeof a, "%s" SEP_S "%s", dir, fd.cFileName) < (int)sizeof a) delete_tree(a);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}
/* (an entry, a folder most often, renamed to its name in the new place, on the disk once done: hos_af_move's
   MOVEFILE_REPLACE_EXISTING is a file's alone on Windows, and none is there to replace) */
static int saves_rename(const char *from, const char *to) {
    HOS_AF_STEP("saves: an entry renamed: before");
    if (!MoveFileExA(from, to, MOVEFILE_WRITE_THROUGH)) return 0;
#ifndef _WIN32
    hos_af_sync_folder(to);
#endif
    HOS_AF_STEP("saves: an entry renamed: after");
    return 1;
}
static const char *saves_dir(const char *beside);
/* (longshot) The user folder chosen before the process sandbox (host/sandbox_linux.c, host/sandbox_windows.c), as game_main
   would choose it for a game started with nothing beside its image.bin: saves_dir's, whose move of an older build's user/
   into $XDG_DATA_HOME/longshot or %APPDATA%\Longshot must run before the sandbox (the confined game may write the folders
   inside that folder, never the folder itself), and whose folder the sandbox grants. game_main keeps it; --user, an image
   named or --prepare-shaders leave the choice to game_main. On Windows the confined game, started by the builder,
   takes the folder the builder chose and granted (LONGSHOT_SANDBOX_USER) rather than choosing again from inside the
   container. Its log lines go to the stderr the game was started with: the log is not open yet */
static void user_dir_early(int argc, char **argv) {
    static char beside[HOS_PATH_CAP];
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--user") || (i == 1 && !strcmp(argv[i], "--prepare-shaders"))) return;
        if ((!strcmp(argv[i], "--romfs") || !strcmp(argv[i], "--compile-shaders") || hos_prepare_arg_switch(argv[i]) ||
             hos_settings_arg(argv[i]) == 2) && i + 1 < argc) i++;
        else if (strcmp(argv[i], "--trace") && !hos_settings_arg(argv[i])) return;   /* (an image named: game_main's choice) */
    }
#ifdef _WIN32
    const char *granted = getenv("LONGSHOT_SANDBOX_USER");
    if (granted && granted[0] && hos_sandbox_in_container()) {
        snprintf(beside, sizeof beside, "%s", granted);
        hos_user_dir = beside;
        return;
    }
#endif
    char dir[HOS_PATH_CAP], image[HOS_PATH_CAP + 16];
    const DWORD len = hos_game_path_a(dir, HOS_PATH_CAP);
    char *slash = len ? strrchr(dir, SEP) : NULL;
    if (!slash) return;
    *slash = 0;
    snprintf(image, sizeof image, "%s" SEP_S "image.bin", dir);
    if (GetFileAttributesA(image) == INVALID_FILE_ATTRIBUTES) return;
    snprintf(beside, sizeof beside, "%s" SEP_S "user", dir);
    hos_user_dir = saves_dir(beside);
}
static const char *saves_dir(const char *beside) {
    static char dir[HOS_PATH_CAP];
    if (is_link(beside)) return beside;
    /* (a pending journal belongs with C; let the next save mount finish recovery before moving C) */
    if (save_work_pending(beside)) return beside;
#ifdef _WIN32
    /* (Windows: %APPDATA%\Longshot itself, as the launcher has it; an APPDATA that is no full path: the old place) */
    const char *appdata = getenv("APPDATA");
    if (!appdata || !appdata[0] || !(appdata[1] == ':' || (appdata[0] == '\\' && appdata[1] == '\\')) ||
        snprintf(dir, sizeof dir, "%s\\Longshot", appdata) >= (int)sizeof dir)
        return beside;
    CreateDirectoryA(dir, NULL);
#else
    const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    if (xdg && xdg[0] == '/') snprintf(dir, sizeof dir, "%s", xdg);
    else if (home && home[0] == '/') {
        snprintf(dir, sizeof dir, "%s/.local", home);
        CreateDirectoryA(dir, NULL);
        snprintf(dir, sizeof dir, "%s/.local/share", home);
    } else return beside;
    CreateDirectoryA(dir, NULL);
    snprintf(dir + strlen(dir), sizeof dir - strlen(dir), "/longshot");
    CreateDirectoryA(dir, NULL);
#endif
    if (GetFileAttributesA(dir) == INVALID_FILE_ATTRIBUTES) return beside;
    char moving[HOS_PATH_CAP], moved_list[HOS_PATH_CAP];
    if (!saves_list_path(moving, sizeof moving, dir, SAVES_MOVING_LIST) || !saves_list_path(moved_list, sizeof moved_list, dir, SAVES_MOVED_LIST))
        return beside;
    struct saves_pair pair = {beside, dir, 0};
    /* (a move that committed, cut before the old place's entries were all deleted: the new place is the saves' place) */
    if (GetFileAttributesA(moved_list) != INVALID_FILE_ATTRIBUTES) {
        saves_each_listed(moved_list, saves_delete_old, &pair);
        if (!pair.left) DeleteFileA(moved_list), RemoveDirectoryA(beside);
        else hos_log("saves: %d of %s's moved entries could not be deleted yet: tried again at the next start", pair.left, beside);
        saves_clear_moving(dir);
        return dir;
    }
    /* (a move cut before its commit: its copies out of the new place, the old place has every entry) */
    if (saves_each_listed(moving, saves_undo_copy, &pair)) DeleteFileA(moving);
    saves_clear_moving(dir);
    char pattern[HOS_PATH_CAP];
    snprintf(pattern, sizeof pattern, "%s" SEP_S "*", beside);
#ifndef _WIN32   /* (copy_link's: Linux only) */
    char real[HOS_PATH_CAP];
    move_old = realpath(beside, real), move_from = beside, move_new = dir;
#endif
    /* (looked at first, then copied: with an entry the new place has already, the old place is kept, and it keeps them all.
       Each entry is copied whole under ".moving-<name>"; none is renamed out of the old place, which keeps every entry until
       the commit. One that cannot go (a copy that fails: a full disk) keeps the old place, and the copies go) */
    char **names = NULL;
    size_t n_names = 0, renamed = 0, text_len = 0;
    int kept = 0;
    for (int copy = 0; copy < 2 && !kept; copy++) {
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA(pattern, &fd);
        if (h == INVALID_HANDLE_VALUE) return dir;
        do {
            if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..") || !strcmp(fd.cFileName, "save-work") || kept) continue;
            char from[HOS_PATH_CAP], to[HOS_PATH_CAP];
            if (snprintf(from, sizeof from, "%s" SEP_S "%s", beside, fd.cFileName) >= (int)sizeof from ||
                snprintf(to, sizeof to, "%s" SEP_S SAVES_MOVING "%s", dir, fd.cFileName) >= (int)sizeof to ||
                strchr(fd.cFileName, '\n') || strchr(fd.cFileName, '\r')) {
                kept++;
                continue;
            }
            if (!copy) {
                char there[HOS_PATH_CAP];
                snprintf(there, sizeof there, "%s" SEP_S "%s", dir, fd.cFileName);
                kept += GetFileAttributesA(there) != INVALID_FILE_ATTRIBUTES || is_link(there);
                continue;
            }
            void *more = realloc(names, (n_names + 1) * sizeof *names);
            char *name = more ? _strdup(fd.cFileName) : NULL;
            if (more) names = (char **)more;
            if (!name) kept++;
#ifdef _WIN32
            else if (has_link(from)) free(name), kept++;   /* (a link is not made again on Windows: the old place keeps all) */
#endif
            else if (copy_tree(from, to)) names[n_names++] = name, text_len += strlen(name) + 1;
            else delete_tree(to), free(name), kept++;
            HOS_AF_STEP("saves: an entry copied");
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    /* (the names of this move, then each copy renamed to its name, then the commit) */
    if (!kept) {
        char *text = (char *)malloc(text_len + 1);
        size_t at = 0;
        for (size_t i = 0; text && i < n_names; i++) at += (size_t)sprintf(text + at, "%s\n", names[i]);
        if (!text || !hos_atomic_write(moving, text ? text : "", at)) kept++;
        free(text);
    }
    for (size_t i = 0; i < n_names && !kept; i++) {
        char from[HOS_PATH_CAP], to[HOS_PATH_CAP];
        snprintf(from, sizeof from, "%s" SEP_S SAVES_MOVING "%s", dir, names[i]);
        snprintf(to, sizeof to, "%s" SEP_S "%s", dir, names[i]);
        if (saves_rename(from, to)) renamed++;
        else kept++;
    }
    if (!kept && !hos_af_move(moving, moved_list)) kept++;
    if (kept) {
        for (size_t i = 0; i < n_names; i++) {
            char a[HOS_PATH_CAP];
            snprintf(a, sizeof a, "%s" SEP_S "%s%s", dir, i < renamed ? "" : SAVES_MOVING, names[i]);
            delete_tree(a);
        }
        DeleteFileA(moving);
    }
    for (size_t i = 0; i < n_names; i++) free(names[i]);
    free(names);
    if (kept) {
        hos_log("saves: %d of %s's entries could not go to %s: the saves stay in %s", kept, beside, dir, beside);
        return beside;
    }
    /* (committed: the old place's entries go; one that cannot is deleted at the next start) */
    saves_each_listed(moved_list, saves_delete_old, &pair);
    if (!pair.left) DeleteFileA(moved_list);
    RemoveDirectoryA(beside);
    if (n_names) {
        char note[HOS_PATH_CAP];
        const char *sep = strrchr(beside, SEP);
        snprintf(note, sizeof note, "%.*s" SEP_S "saves-moved.txt", sep ? (int)(sep - beside) : 0, beside);
        char text[HOS_PATH_CAP + 160];
        const int n = snprintf(text, sizeof text, "Longshot's saves are now in\n%s\n\nThey moved there from the user folder that was here.\n", dir);
        if (n > 0 && (size_t)n < sizeof text) hos_atomic_write(note, text, (size_t)n);
        hos_log("saves: moved from %s to %s", beside, dir);
    }
    return dir;
}

/* (longshot) What a write of a setting that a kill cut left (host/hos_atomic_file.h), at the start, before the game reads any
   setting: a "<name>.hosnew" beside the setting. language.txt is the game folder's (a game from before wrote it); mouse_sens.txt is the user folder's; the
   settings file is where options_path.c chose it (the profile's settings.ini, else the game folder's): the options'
   one-time copy into the profile leaves its stand-in there. */
static void recover_writes(void) {
    char path[HOS_PATH_CAP];
    const DWORD len = hos_game_path_a(path, HOS_PATH_CAP);
    char *slash = len ? strrchr(path, SEP) : NULL;
    if (slash) {
        snprintf(slash + 1, (size_t)(path + HOS_PATH_CAP - slash - 1), "%s", hos_organized_build() ? "config/language.txt" : "language.txt");
        hos_atomic_remove_stale(path);
    }
    if (hos_options_file()[0]) hos_atomic_remove_stale(hos_options_file());
    snprintf(path, sizeof path, "%s" SEP_S "mouse_sens.txt", hos_user_dir);
    hos_atomic_remove_stale(path);
}

/* longshot_env.txt in the profile, or beside the game when the profile has none: NAME=VALUE lines set as environment variables before anything reads them, for the
   switches players are asked to test (RX_VK_NOOPT and the rest). Lines starting with # are notes. On Linux this runs
   before the window, so HOS_HEADLESS and HOS_WINDOW_SIZE are already set when the window is made.
   HOS_ENV_FILE=<path> reads that file instead: a scripted or A/B test run brings its own switches and leaves the
   player's longshot_env.txt as it is.
   (longshot) longshot_env.txt is a file players pass around, so it sets only the game's own switches (RX_, HOS_,
   LONGSHOT_, EDEN_, NVN_ and SDL_ names), never HOS_ENV_FILE, HOS_CONTROL, HOS_CONTROL_PEER_SID or SDL's library override, and no
   value that is a path: the system's variables (the Vulkan loader's layers, PATH and the like) can
   load code, and the dump switches write files where they name. The file HOS_ENV_FILE names sets anything but the
   sandbox's own switches (env_sandbox_own). */
/* (longshot) HOS_SANDBOX, the builder's pipes and notes: from the real environment only, never from a file, not even the one
   HOS_ENV_FILE names (which may lie where a confined run writes): a run the sandbox confined (host/sandbox_linux.c,
   host/sandbox_windows.c) must not be able to turn the next run's sandbox off, or hand it another builder's pipes, through a file
   (docs/dev/reference/sandbox.md) */
static int env_sandbox_own(const char *name) {
    /* (one list with the builder's: host/env_own.h, written from build_core::env_own) */
    for (const char *const *n = hos_env_own; *n; n++)
        if (!strcmp(name, *n)) return 1;
    return !strncmp(name, HOS_ENV_OWN_PREFIX, strlen(HOS_ENV_OWN_PREFIX));
}
static int env_line_allowed(const char *name, const char *value) {
    static const char *const prefixes[] = {"RX_", "HOS_", "LONGSHOT_", "EDEN_", "NVN_", "SDL_"};
    int ok = 0;
    for (size_t i = 0; i < sizeof prefixes / sizeof *prefixes; i++) ok |= !strncmp(name, prefixes[i], strlen(prefixes[i]));
    if (!ok || !strcmp(name, "HOS_ENV_FILE") || !strcmp(name, "SDL_DYNAMIC_API")) return 0;
    /* (longshot) nor HOS_CONTROL_PEER_SID: it lets one more account into the control bridge's pipe (host/control.c), so a
       shared file would let another user of this PC steer the game and read its memory. The environment still sets it */
    if (!strcmp(name, "HOS_CONTROL_PEER_SID")) return 0;
    /* (longshot) nor HOS_CONTROL: the builder listens on the control bridge and sets it in the real environment when it
       does (build_core::control::take_over); from a shared file it once widened the sandbox's rules to its folder */
    if (!strcmp(name, "HOS_CONTROL")) return 0;
    if (env_sandbox_own(name)) return 0;   /* (nor the sandbox's own switches) */
    /* (longshot) nor the libraries SDL loads by name (SDL_VULKAN_LIBRARY, SDL_OPENGL_LIBRARY, SDL_VIDEO_GL_DRIVER,
       SDL_VIDEO_EGL_DRIVER...): a bare file name is looked for beside the game and in the current folder on Windows */
    if (!strncmp(name, "SDL_", 4) && (strstr(name, "_LIB") || strstr(name, "GL_DRIVER"))) return 0;
    for (const char *p = name; *p; p++)
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_')) return 0;
    /* (longshot) the switches that name a file to write or a folder take no value here, not even a bare name: one
       resolves in the game's folder (HOS_SAMPLE_FILE=longshot_vk.dll emptied the renderer). A path's is the real
       environment's or the builder's alone: the Windows sandbox grants what it names (LONGSHOT_SHADER_STORE=... was the
       game folder, written: GetFullPathNameW drops a name's trailing dots). build_core sandbox_windows/env_line.rs */
    /* (one list with the builder's, the test switches whose value is a file or folder under another name too:
       host/env_own.h, written from build_core::env_own) */
    const size_t nl = strlen(name);
    int names_file = 0;
    for (const char *const *t = hos_env_path_tails; *t; t++)
        names_file |= nl > strlen(*t) && !strcmp(name + nl - strlen(*t), *t);
    for (const char *const *n = hos_env_path_by_name; *n; n++) names_file |= !strcmp(name, *n);
    /* (RX_VK_DLSS_DIR too, as every _DIR: the Windows sandbox grants it read, and the game loads DLLs from it) */
    if (names_file) return 0;
    const int drive = ((value[0] | 0x20) >= 'a' && (value[0] | 0x20) <= 'z' && value[1] == ':');
    /* (nor a value Windows reads as a folder: one ending in a dot or a space is the name without them, ... the
       current folder) */
    const size_t vl = strlen(value);
    const int dotted = vl && (value[vl - 1] == '.' || value[vl - 1] == ' ');
    return !strpbrk(value, "/\\") && !drive && value[0] != '~' && !dotted;
}
static void load_longshot_env(void) {
    char path[HOS_PATH_CAP + 32];
    const char *other = getenv("HOS_ENV_FILE");
    FILE *f = NULL;
    if (other && *other) {
        f = fopen(other, "r");
    } else {
        if (longshot_profile_path(getenv(LONGSHOT_PROFILE), SEP, "longshot_env.txt", path, sizeof path)) {
            f = fopen(path, "r");
            if (!f && errno != ENOENT) return;
        }
        if (!f) {
            DWORD n = hos_game_path_a(path, HOS_PATH_CAP);
            if (!n || n >= HOS_PATH_CAP) return;
            while (n && path[n - 1] != 92 && path[n - 1] != 47) n--;
            snprintf(path + n, sizeof path - n, "%s", hos_organized_build() ? "config/longshot_env.txt" : "longshot_env.txt");
            f = fopen(path, "r");
        }
    }
    if (!f) return;
    /* The environment the game was started with wins over the file: a switch set for one launch (HOS_FULLSCREEN=0 in a
       shell, a script's RX_VK_FRAMEGEN=0) beats the same name saved in the file. The file's own later lines still replace its
       earlier ones: the names it set are kept here (for the whole run: a second read sets them again), so they are not taken
       for the environment's */
    static char from_file[256][128];   /* (names of up to 127 characters; a file with more names than this has its later
                                          lines for the names past it taken as the environment's, logged as left out) */
    static int from_file_n;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char *s = line;
        if ((unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) s += 3;   /* (Notepad's BOM) */
        while (*s == ' ' || *s == 9) s++;
        size_t len = strlen(s);
        while (len && (s[len - 1] == 10 || s[len - 1] == 13 || s[len - 1] == ' ' || s[len - 1] == 9)) s[--len] = 0;
        if (!len || *s == '#' || !strchr(s, '=')) continue;
        char *eq = strchr(s, '=');
        *eq = 0;
        /* a note after the value ("HOS_AUDIO=0  # mute"): cut at a '#' that follows a space or a tab, and the spaces
           before it, so the note is not read as part of the value (where 0 once read as off, "0  # mute" would read
           as on) */
        for (char *v = eq + 1; *v; v++)
            if (*v == '#' && v > eq + 1 && (v[-1] == ' ' || v[-1] == 9)) {
                *v = 0;
                while (v > eq + 1 && (v[-1] == ' ' || v[-1] == 9)) *--v = 0;
                break;
            }
        if (!(other && *other) && !env_line_allowed(s, eq + 1)) {
            fprintf(stderr, "env: longshot_env.txt: %s left out (only the game's switches, and no paths, are taken from it)\n", s);
            continue;
        }
        if (other && *other && env_sandbox_own(s)) {
            fprintf(stderr, "env: HOS_ENV_FILE: %s left out (the sandbox's switches come from the real environment only)\n", s);
            continue;
        }
        int ours = 0;
        for (int i = 0; i < from_file_n && !ours; i++) ours = !strcmp(from_file[i], s);
        if (!ours && getenv(s)) {
            fprintf(stderr, "env: %s: %s left out (set in the environment, which goes first)\n",
                    other && *other ? "HOS_ENV_FILE" : "longshot_env.txt", s);
            continue;
        }
        if (!ours && from_file_n < (int)(sizeof from_file / sizeof *from_file) && strlen(s) < sizeof from_file[0])
            strcpy(from_file[from_file_n++], s);
#ifdef _WIN32
        *eq = '=';
        _putenv(s);
#else
        setenv(s, eq + 1, 1);
#endif
    }
    fclose(f);
}

/* Switches this build no longer reads, still set (in the environment or longshot_env.txt, as older issues told players):
   one log line each, naming what took its place, so a bug report shows the switch did nothing. Only the names of
   another family are left here: a removed RX_ or HOS_ switch is a GONE row of gpu/vk/switches.def, said by the
   renderer's start (switches.h) */
static void removed_switch_notes(void) {
    static const char *const gone[][2] = {
        {"TOTK_MINIMAL_LAYOUT", NULL},
    };
    for (size_t i = 0; i < sizeof gone / sizeof *gone; i++)
        if (getenv(gone[i][0])) {
            if (gone[i][1]) hos_log("env: %s is no longer read: use %s", gone[i][0], gone[i][1]);
            else hos_log("env: %s is no longer read: it does nothing", gone[i][0]);
        }
}


float hos_aspect_ratio = 0;   /* (the window's default shape: host/display.c) */
float hos_screen_ratio = 0;   /* (the main screen's shape, width over height, set before the game's settings are read: 0 none) */
/* (the widescreen system mod, game/mods/widescreen) read by the widescreen hook sites in the game's code; 0: the game's own 16:9 */
volatile uint64_t hos_wide_out, hos_wide_scene;
volatile float hos_wide_ratio, hos_wide_squeeze, hos_wide_margin;
int hos_camera_trace_enabled(void) {
    FILE *marker = fopen("camera-clearance.trace", "rb");
    if (!marker) return 0;
    fclose(marker);
    return 1;
}
/* Swap can keep a small Linux PC from running out of backing storage without keeping it responsive.
   Warn below the existing 10 GiB floor in physical RAM there too; this is not a promise that 10 GiB is enough.
   The game starts anyway, and headless runs only log the warning. Windows keeps its commit-limit check. */
#define HOS_MEMORY_NEEDED_MB 10240ull
static int memory_notice_text(unsigned long long ram_mb, unsigned long long swap_mb, char *out, size_t cap) {
#if defined(__linux__) && !defined(_WIN32)
    if (ram_mb < HOS_MEMORY_NEEDED_MB) {
        snprintf(out, cap,
                 "This PC has %.1f GiB of RAM and %.1f GiB of swap. Longshot recommends 16 GB of RAM or more; "
                 "the game alone can use more than 13 GiB.\n\n"
                 "Swap can prevent an out-of-memory exit, but heavy swapping can make the game and desktop unresponsive. "
                 "Close other programs before playing. More swap is not a replacement for RAM. The game starts anyway.",
                 ram_mb / 1024.0, swap_mb / 1024.0);
        return 1;
    }
#endif
    if (ram_mb + swap_mb >= HOS_MEMORY_NEEDED_MB) return 0;
    snprintf(out, cap,
             "This PC has %.1f GB of memory and %.1f GB of swap (the page file on Windows). The game needs about %llu GB of the "
             "two together; with less it can close by itself while it loads.\n\nClose other programs, or add swap (on Windows: "
             "let it manage the page file's size), then start the game again. It starts now anyway.",
             ram_mb / 1024.0, swap_mb / 1024.0, HOS_MEMORY_NEEDED_MB / 1024);
    return 1;
}
#ifndef A64_MEM_ZERO
static void memory_notice(void) {
    unsigned long long ram = 0, swap = 0;   /* (MB) */
#ifdef _WIN32
    MEMORYSTATUSEX m = {.dwLength = sizeof m};
    if (!GlobalMemoryStatusEx(&m)) return;
    ram = m.ullTotalPhys >> 20;
    swap = m.ullTotalPageFile > m.ullTotalPhys ? (m.ullTotalPageFile - m.ullTotalPhys) >> 20 : 0;   /* (the commit limit: RAM and page file) */
#elif defined(__linux__)
    struct sysinfo si;
    if (sysinfo(&si)) return;
    ram = ((unsigned long long)si.totalram * si.mem_unit) >> 20, swap = ((unsigned long long)si.totalswap * si.mem_unit) >> 20;
#else
    return;
#endif
    char text[512];
    if (!memory_notice_text(ram, swap, text, sizeof text)) {
        hos_log("boot: %llu MB of memory, %llu MB of swap", ram, swap);
        return;
    }
#if defined(__linux__) && !defined(_WIN32)
    hos_log("boot: LOW MEMORY: %llu MB of memory, %llu MB of swap; below %llu MB of physical RAM: heavy swapping can make "
            "the game and desktop unresponsive (16 GB RAM or more recommended)", ram, swap, HOS_MEMORY_NEEDED_MB);
#else
    hos_log("boot: LOW MEMORY: %llu MB of memory, %llu MB of swap, below the ~%llu MB the game needs", ram, swap, HOS_MEMORY_NEEDED_MB);
#endif
    if (env_on("HOS_HEADLESS")) return;
#ifndef _WIN32
    int hos_sdl_load(void);
    hos_sdl_load();   /* (host/posix MessageBoxA shows it through the SDL already loaded) */
#endif
    MessageBoxA(NULL, text, "Longshot", MB_OK | MB_ICONWARNING);
}
#endif
/* (longshot, linux) What driver_env_choose did with the driver's environment, said again in the game's own log once it is open
   (it runs before, when stderr is still the launcher's) */
static char driver_env_said[1024];
static void driver_env_log(void) {
    if (driver_env_said[0]) hos_log("%s", driver_env_said);
}
/* (longshot) The profile's start slot (host/longshot_profile.h): with LONGSHOT_PROFILE, its profile.json's start_slot
   handed on to the game's side as HOS_START_SLOT (0-99), the slot the run starts on. The profile is its one source: a
   HOS_START_SLOT the environment or longshot_env.txt brought is taken away first, so the run starts on the profile's slot
   or on none. Set before anything reads it (after longshot_env.txt); the log says what it did once it is open
   (profile_note_log). The pressing is the Skip title mod's (the Mod API's) */
static char profile_note[512];
static void profile_start_slot(void) {
    const char *profile = getenv(LONGSHOT_PROFILE);
    char path[HOS_PATH_CAP];
#ifdef _WIN32
    SetEnvironmentVariableA("HOS_START_SLOT", NULL);
    _putenv("HOS_START_SLOT=");
#else
    unsetenv("HOS_START_SLOT");
#endif
    if (!longshot_profile_file(profile, SEP, path, sizeof path)) return;
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(profile_note, sizeof profile_note, "profile: %s (no %s: no start slot)", profile, LONGSHOT_PROFILE_FILE);
        return;
    }
    static char text[LONGSHOT_PROFILE_FILE_MAX];
    const size_t n = fread(text, 1, sizeof text, f);
    fclose(f);
    int slot = -1;
    const char *why = NULL;
    const int got = n < sizeof text ? longshot_profile_start_slot(text, n, &slot, &why) : (why = "it is too large", -2);
    if (got == 1) {
        char set[32];
        snprintf(set, sizeof set, "%d", slot);
#ifdef _WIN32
        SetEnvironmentVariableA("HOS_START_SLOT", set);
        char put[64];
        snprintf(put, sizeof put, "HOS_START_SLOT=%s", set);
        _putenv(put);
#else
        setenv("HOS_START_SLOT", set, 1);
#endif
        snprintf(profile_note, sizeof profile_note, "profile: %s; its start slot slot_%02d (HOS_START_SLOT=%d)", profile,
                 slot, slot);
    } else if (got == 0)
        snprintf(profile_note, sizeof profile_note, "profile: %s (no start slot)", profile);
    else
        snprintf(profile_note, sizeof profile_note, "profile: %s: %s %s: no start slot taken (the run starts as it would "
                 "without)", profile, got == -1 ? "its start_slot:" : LONGSHOT_PROFILE_FILE ":", why);
}
static void profile_note_log(void) {
    if (profile_note[0]) hos_log("%s", profile_note);
}
#ifdef _WIN32
/* (longshot) On laptops with two GPUs, the drivers run a program on the dedicated one when it exports these (NVIDIA Optimus, AMD
   PowerXpress): without them a laptop could put the game on its integrated GPU, 5 fps */
__declspec(dllexport) unsigned long NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;

/* (longshot) The game's paths are UTF-8 char strings through Windows' A functions and fopen: its manifest (builder/crates/build-compile/src/generated/res.rs)
   makes the process's code page UTF-8, from Windows 10 1903 on. Before that, or with the manifest missing, those take the system's
   ANSI code page, and a folder name it cannot spell (Japanese on a Western Windows, an emoji) comes back as "?": nothing opens and
   the game closed with no window and no log. The exe's own path through GetModuleFileNameA must name the exe (a name past HOS_PATH_CAP
   bytes fails the same way); when it does not, a message says why (none for the builder's --prepare-shaders run: its log has it). */
static int narrow_paths_ok(int argc, char **argv) {
    char a[HOS_PATH_CAP];
    const DWORD n = GetModuleFileNameA(NULL, a, HOS_PATH_CAP);
    wchar_t w[HOS_PATH_CAP] = L"";
    GetModuleFileNameW(NULL, w, HOS_PATH_CAP);
    /* (the code page not UTF-8 (the manifest's activeCodePage not applied: before Windows 10 1903, 1809 LTSC): the A
       functions take the ANSI code page's bytes, which the game's UTF-8 paths (hos_game_path_a) are only for plain ASCII.
       A path the ANSI code page spells (Zélda on a Western Windows) opened here but named nothing once made UTF-8) */
    int plain = 1;
    for (const wchar_t *c = w; *c; c++) plain &= *c < 0x80;
    if (n && n < HOS_PATH_CAP && GetFileAttributesA(a) != INVALID_FILE_ATTRIBUTES && (plain || GetACP() == CP_UTF8)) return 1;
    fprintf(stderr, "longshot: this folder's path cannot be opened (code page %u, %s): move the game to a folder with a plain name\n",
            GetACP(), n >= HOS_PATH_CAP ? "too long" : "has characters the code page lacks");
    int quiet = env_on("HOS_HEADLESS");
    quiet |= argc > 1 && !strcmp(argv[1], "--prepare-shaders");
    if (!quiet) {
        wchar_t text[HOS_PATH_CAP + 640];
        _snwprintf(text, sizeof text / sizeof text[0],
                   L"Longshot can't open its files in this folder:\n\n%ls\n\n"
                   L"%ls\n\nMove the game folder somewhere with a shorter name of plain letters and digits (for example C:\\Games\\Longshot), "
                   L"or update Windows.",
                   w, GetACP() == CP_UTF8 ? L"The path is too long."
                                          : L"Its name has characters this Windows can only give the game from Windows 10 version 1903 on.");
        text[sizeof text / sizeof text[0] - 1] = 0;
        MessageBoxW(NULL, text, L"Longshot", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    }
    return 0;
}

#endif

/* (longshot) The game process runs only as the builder's child: the builder (Longshot.exe, Longshot) is the game,
   and gives the process it starts its channel (host/builder_channel.h). Started any other way (a player opening the game
   folder's longshot-game, a script), it says so and ends with 1, before it starts anything: a message box on
   Windows, SDL's on Linux (none headless), and stderr. Windows' confined game, started by the sandbox's first process,
   is the one other start (docs/dev/reference/sandbox.md). docs/dev/reference/build.md, "Only the builder starts the game" */
static int started_by_builder(void) {
    if (bc_claim() == 1) return 1;
#ifdef _WIN32
    if (hos_sandbox_in_container()) return 1;
    MessageBoxW(NULL,
                L"This is a part of Longshot that can't be started by itself.\n\n"
                L"Start Longshot with Longshot.exe, or from the Longshot Launcher.",
                L"Longshot", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
#else
    {   /* (host/posix's MessageBoxA: stderr, and SDL's box when not headless) */
        const char *headless = getenv("HOS_HEADLESS");
        const char *text = "This is a part of Longshot that can't be started by itself.\n\n"
                           "Start Longshot with the Longshot program in its folder, or from the Longshot Launcher.";
        if (headless && headless[0] && strcmp(headless, "0")) fprintf(stderr, "Longshot: %s\n", text);
        else MessageBoxA(NULL, text, "Longshot", MB_OK);
    }
#endif
    return 0;
}

/* (longshot) `longshot-builder game --wait-for-debugger`: LONGSHOT_WAIT_FOR_DEBUGGER=1 and the game waits here, its first
   step after the builder's check, until a debugger is attached (the builder said its process id). Taken out of the
   environment, so what it starts again does not wait */
static void wait_for_debugger(void) {
    const char *v = getenv("LONGSHOT_WAIT_FOR_DEBUGGER");
    if (!v || strcmp(v, "1")) return;
#ifdef _WIN32
    _putenv_s("LONGSHOT_WAIT_FOR_DEBUGGER", "");
    while (!IsDebuggerPresent()) Sleep(50);
#else
    unsetenv("LONGSHOT_WAIT_FOR_DEBUGGER");
    for (;;) {
        char buf[4096];
        const int fd = open("/proc/self/status", O_RDONLY | O_CLOEXEC);
        const ssize_t n = fd >= 0 ? read(fd, buf, sizeof buf - 1) : -1;
        if (fd >= 0) close(fd);
        if (n <= 0) return;
        buf[n] = 0;
        const char *t = strstr(buf, "TracerPid:");
        if (!t) return;
        t += 10;
        while (*t == ' ' || *t == '\t') t++;
        if (*t != '0') return;
        usleep(50000);
    }
#endif
}

/* The game module's table, before anything reads the image's constants or calls the game (host/game_module.c); a
   module that is missing or does not fit ends the start with its sentence. The builder's --prepare-shaders run needs
   none: it returns before the image (a runtime on its own prepares the shaders too) */
static int game_module_first(int argc, char **argv) {
    char why[1024];
    if (hos_game_module_load(why, sizeof why)) return 1;
    for (int i = 1; i < argc; i++)
        if (i == 1 && !strcmp(argv[i], "--prepare-shaders")) return 1;
    fprintf(stderr, "longshot: %s\n", why);
    return 0;
}

#ifdef _WIN32
int main(int argc, char **argv) {
#else
static int game_main(int argc, char **argv) {
#endif
#ifdef _WIN32   /* (the Windows start; Linux's main below does its own) */
    hos_start_mark("main");   /* (the executable and its libraries loaded: host/start_timeline.h) */
    {   /* (longshot) --version, --help and `longshot mod` (which points at the builder's mod tools): game/game.h
           game_mod_tool, in Rust: first, so it starts nothing of the game. -1: not the tools' command line, the game starts */
        const int tool = game_mod_tool(argc, argv);
        if (tool >= 0) return tool;
    }
    if (!game_module_first(argc, argv)) return 1;
#ifdef TRACY_ENABLE
    hos_tracy_start();   /* (LONGSHOT_TRACY: the profiler's client, in the game alone: host/hos_tracy.h) */
#endif
    if (!narrow_paths_ok(argc, argv)) return 1;
    if (!started_by_builder()) return 1;   /* (and the builder's channel ends kept from what the game starts) */
    wait_for_debugger();
    hos_start_mark("channel");
    hos_game_layout();   /* (the game folder's cache/ and logs/, before anything writes there: longshot-game's layout.rs) */
    {
        void hos_relaunch_keep_env(void);   /* (host/hos_relaunch.c: the environment before the file's lines, for a restart) */
        hos_relaunch_keep_env();
    }
    load_longshot_env();
    profile_start_slot();   /* (the profile's start_slot as HOS_START_SLOT, after the file, which may set it) */
    hos_profiling_env();   /* (HOS_PROFILE=1, host/profiling.c: after the file, which may set it) */
    {   /* (longshot) the game's test mode's switches (--mod-tests <folder>, or HOS_MOD_TESTS) and --mod-dev, before the
           options file, the sandbox and the mods are looked at (game/game.h game_start_args): -1 goes on, else the run
           did not start and this is its exit code */
        const int code = game_start_args(argc, argv);
        if (code >= 0) return code;
    }
#endif
    /* (the settings file, the profile's: chosen before the renderer reads it; Linux's main chose it already:
       host/options_path.c) */
    hos_options_choose();
#ifdef _WIN32
    // doc: docs/dev/reference/sandbox.md#windows
    /* (longshot) the process sandbox (host/sandbox_windows.c): before the log is moved, anything starts a thread or SDL,
       Vulkan or the image are loaded, and after the settings file is chosen. Inside the container it connects to the
       builder's pipes (0); outside one, a game the builder did not confine ends the start here (-1). Not for the
       builder's preparation, which runs no game; HOS_SANDBOX=0 turns it off (the builder works the plan out itself:
       build_core::sandbox_windows::plan) */
    {
        user_dir_early(argc, argv);    /* (the saves' folder: the builder's choice inside the container, LONGSHOT_SANDBOX_USER) */
        (void)hos_save_dir_choose();   /* (the save folder made before its rule: game_main refuses an unusable one) */
        const int sandbox = hos_sandbox_start(argc, argv);
        if (sandbox < 0) return 1;
    }
    {   // (the whole process, not only the window's thread: the renderer asks the window's size from its own, and on a 4K screen at 150%
        // Windows answered such a thread 2560 x 1440: the picture was that size, in the corner of the window. Longshot issues 15, 18, 20)
        typedef BOOL(WINAPI * SetAware)(void *);
        SetAware set = (SetAware)(void *)GetProcAddress(GetModuleHandleA("user32.dll"), "SetProcessDpiAwarenessContext");
        if (set && !env_on("HOS_DPI_UNAWARE")) set((void *)(intptr_t)-4);
    }
#endif
    void hos_crash_record_prepare(const char *log_path);
    {   /* (the game's log is the builder's: it turned the runs before over, made longshot_log.txt and copies everything this
           process writes to its stderr into it and to the stderr the builder was given (build_core::game_log), so the game
           opens, moves and names no file of its logs folder. Its path, LONGSHOT_LOG_PATH, names it for the crash record;
           none in a --prepare-shaders run, whose stderr the builder reads) */
        const char *given = getenv("LONGSHOT_LOG_PATH");
        hos_crash_record_prepare(given && *given ? given : NULL);
    }
    hos_log("longshot %s", LONGSHOT_VERSION);   /* (the log's first line: which build a report comes from) */
    const char *hos_report_run_id(void);
    hos_log("run_id: %s", hos_report_run_id());
    hos_log_flush();   /* (the run's own boundary, on disk before anything written straight to stderr: on Windows
                          hos_log batches up to 250 ms, and a fast start that fails right after (no image, a guest
                          window that can't be reserved, an image that can't be opened) writes its line direct —
                          physically before the queued banner, so the crash dialog's reader gated at the run's
                          run_id would never see the failure it is there to explain. The flush costs one write at
                          start, and the report keeps both the version and the startup-failure line (issue #1374,
                          review round three)) */
    hos_game_layout_log();
    driver_env_log();
#ifndef __EMSCRIPTEN__
    {   /* (longshot) what the process sandbox did before the log was open (host/sandbox_linux.c, host/sandbox_windows.c), and
           the game side told whether this run is confined: a player's script mod starts only when files and the network both
           are, and on Linux the local services too (Landlock ABI 9, or below it the private folders: host/sandbox.h
           hos_sandbox_lets_scripts, hos_sandbox_held_why for why not; game/game.h game_set_confined; HOS_SANDBOX=0, the
           player's own choice, lets them start unconfined) */
        hos_sandbox_log();
        game_set_confined(hos_sandbox_lets_scripts());
        game_set_held_why(hos_sandbox_held_why());
        game_set_sandbox_note(hos_sandbox_note());
    }
#endif
    void hos_crash_record_log_notes(void);
    hos_crash_record_log_notes();
    removed_switch_notes();
    void hos_control_start(const char *version);
    hos_control_start(LONGSHOT_VERSION);   /* (HOS_CONTROL=<socket>: the control bridge, host/control.c) */
    const char *image = NULL;
    /* (longshot) --compile-shaders all or most: what a preparation of this run builds (gpu/vk/vk_draw.cpp compile_all), over
       compile_shaders= in longshot_options.ini; as RX_VK_COMPILE_SHADERS, set before --prepare-shaders runs, wherever it stands */
    for (int i = 1; i + 1 < argc; i++)
        if (!strcmp(argv[i], "--compile-shaders")) {
#ifdef _WIN32
            char set[64];
            snprintf(set, sizeof set, "RX_VK_COMPILE_SHADERS=%s", argv[i + 1]);
            _putenv(set);
#else
            setenv("RX_VK_COMPILE_SHADERS", argv[i + 1], 1);
#endif
        }
    hos_prepare_args_env(argc, argv);   /* (longshot) a supervised preparation's journal, skips and limit: prepare_args.h */
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--romfs") && i + 1 < argc) hos_romfs_dir = argv[++i];
        else if (!strcmp(argv[i], "--compile-shaders") && i + 1 < argc) i++;   /* (taken above) */
        else if (hos_prepare_arg_switch(argv[i]) && i + 1 < argc) i++;         /* (taken above) */
        else if (!strcmp(argv[i], "--user") && i + 1 < argc) hos_user_dir = argv[++i];
        else if (!strcmp(argv[i], "--trace")) hos_trace = 1;
        /* (longshot) a build's last step: no game. Only as the first argument, as the builder starts it
           (build_core::sandbox_linux prepare_run): anywhere else it starts no unconfined run */
        else if (i == 1 && !strcmp(argv[i], "--prepare-shaders")) {
#ifdef _WIN32
            _putenv("LONGSHOT_PREPARE_ONLY=1");
#else
            setenv("LONGSHOT_PREPARE_ONLY", "1", 1);
#endif
            int rx_prepare_shaders(void);
            if (rx_prepare_shaders()) {
                printf("@@done shaders\n");
                return 0;
            }
            printf("@@error no usable Vulkan here: the game prepares its shaders at its first start\n");
            return 3;
        }
        else if (hos_settings_arg(argv[i]) == 2 && i + 1 < argc) i++;   /* (the game's settings for the run: modtool.rs) */
        else if (hos_settings_arg(argv[i])) {}
        else if (!image) image = argv[i];
    }
    static char beside_image[HOS_PATH_CAP], beside_romfs[HOS_PATH_CAP], beside_user[HOS_PATH_CAP];
    if (!image) {   /* (longshot) started with nothing, as a game is: everything beside the executable (the builder's folder) */
        char dir[HOS_PATH_CAP];
        const DWORD len = hos_game_path_a(dir, HOS_PATH_CAP);
        char *slash = len ? strrchr(dir, SEP) : NULL;
        if (slash) {
            *slash = 0;
            SetCurrentDirectoryA(dir);
            snprintf(beside_image, HOS_PATH_CAP, "%s" SEP_S "%s", dir, hos_organized_build() ? "data/image.bin" : "image.bin");
            snprintf(beside_romfs, HOS_PATH_CAP, "%s" SEP_S "romfs", dir);
            snprintf(beside_user, HOS_PATH_CAP, "%s" SEP_S "user", dir);
            if (GetFileAttributesA(beside_image) != INVALID_FILE_ATTRIBUTES) {
                image = beside_image;
                if (!hos_romfs_dir) hos_romfs_dir = beside_romfs;
                if (!hos_user_dir) hos_user_dir = saves_dir(beside_user);
            }
        }
    }
    if (!image) {
        fprintf(stderr, "usage: %s [image.bin] [--romfs <dir>] [--user <dir>] [--trace] [--prepare-shaders] [--compile-shaders all|most]\n",
                argv[0]);
        return 2;
    }
    {   /* (longshot) The RomFS read in place from the player's .nup (romfs_index.h): the game folder has the index the
           builder wrote beside image.bin, and no romfs folder. A .nup moved or replaced is said here, before the game starts */
        static char index_path[2048], romfs_beside[2048];
        if (!hos_romfs_index_beside(image, index_path, sizeof index_path))
            hos_fatal(NULL, "romfs_index_bad: the game folder's path is too long (%s)", image);
        /* (started as `game image.bin` with no --romfs: the romfs folder beside the image, as a start with nothing has it
           beside the executable, so the index beside the image is opened when that folder is not there) */
        if (!hos_romfs_dir && hos_romfs_dir_beside(image, romfs_beside, sizeof romfs_beside)) hos_romfs_dir = romfs_beside;
        if (hos_romfs_dir && GetFileAttributesA(hos_romfs_dir) == INVALID_FILE_ATTRIBUTES &&
            GetFileAttributesA(index_path) != INVALID_FILE_ATTRIBUTES) {
            extern HosRomfsIndex *hos_romfs_index;   /* nn_fs.c */
            char why[1536];
            hos_romfs_index = hos_romfs_index_open(index_path, why, sizeof why);
            if (!hos_romfs_index) hos_fatal(NULL, "%s", why);
            hos_log("romfs: %u files read in place from %s", hos_romfs_index_count(hos_romfs_index), hos_romfs_index_nup(hos_romfs_index));
        }
    }
    if (env_on("HOS_TRACE")) hos_trace = 1;
    if (env_on("HOS_HLE_STATS")) {
        void hos_hle_stats_start(void);
        hos_hle_stats_start();
    }
    if (!hos_user_dir) hos_user_dir = "user";
    /* (longshot) The run's save folder (host/save_dir.h): the profile's saves/ (LONGSHOT_PROFILE). An unusable folder is a
       plain fatal error (the builder makes and tries the profile's folders before it starts the game, and says so itself),
       and never falls back to the user folder's saves, which may be another profile's */
    if (!hos_save_dir_choose()) {
        hos_log("fatal: the save folder can't be used: %s", hos_save_dir_refused());
        fprintf(stderr, "longshot: the save folder can't be used: %s\n", hos_save_dir_refused());
        hos_log_flush();
        return 1;
    }
    if (hos_save_dir_chosen()) hos_log("fs: the saves are kept in %s (%s)", hos_save_dir_chosen(), hos_save_dir_source());
    profile_note_log();
    recover_writes();   /* (what a write of a setting that a kill cut left: before anything reads the settings) */
    CreateDirectoryA(hos_user_dir, NULL);
    hos_options_carry();   /* (a game folder's settings from before into the profile, once: host/options_path.c) */
    hos_start_mark("settings");
    if (!reserve_guest()) {
        fprintf(stderr, "cannot reserve the guest window\n");
        return 1;
    }
    hos_start_mark("reserve");
    void hos_crash_test_arm(void);
    hos_crash_test_arm();   /* (HOS_CRASH_TEST: a crash on purpose, once the crash handlers are set up: host/hos_crash_test.c) */
#ifdef A64_MEM_ZERO
    web_fs_init(NULL, hos_romfs_dir);
    /* (the whole file, no range: the server sends it brotli-compressed, 85 -> 26 MB) */
    const int got = web_fetch_all(image, A64_MEM + IMAGE_BASE, GUEST_SPACE - IMAGE_BASE);
    if (got < 0) {
        fprintf(stderr, "cannot fetch %s\n", image);
        return 1;
    }
    size_t n = (size_t)got;
#else
    FILE *f = fopen(image, "rb");
    if (!f) {
        fprintf(stderr, "cannot open %s\n", image);
        return 1;
    }
    /* exactly the file's size: a read into "the rest of the guest window" (~4 GB) made Windows commit physical memory
       for ~2 GB of it before the game ran (the whole heap was resident from the start, ~1.3 GB of it never used) */
    fseek(f, 0, SEEK_END);
    const long long file_size = _ftelli64(f);
    fseek(f, 0, SEEK_SET);
    if (file_size > 0) hos_commit(IMAGE_BASE, (uint64_t)file_size);
    size_t n = 0;
#ifdef __linux__
    /* (linux, the window a memfd's) the kernel copies the image straight into the window's own pages (sendfile into
       the memfd at the image's offset), not a read through the mapping: no page fault for each of its pages, no copy
       through this process. It is not mapped from the file instead: the renderer hands the GPU the memfd's pages as
       dma-bufs, so the image must be in them. A copy cut short is read again as below */
    if (hos_guest_memfd >= 0 && file_size > 0 && (uint64_t)file_size <= GUEST_SPACE - IMAGE_BASE &&
        lseek(hos_guest_memfd, (off_t)IMAGE_BASE, SEEK_SET) == (off_t)IMAGE_BASE) {
        off_t in = 0;
        while (n < (size_t)file_size) {
            const ssize_t k = sendfile(hos_guest_memfd, fileno(f), &in, (size_t)file_size - n);
            if (k <= 0) break;
            n += (size_t)k;
        }
        if (n != (size_t)file_size) n = 0;
    }
#endif
    if (!n)
        n = file_size > 0 && (uint64_t)file_size <= GUEST_SPACE - IMAGE_BASE
                ? fread(A64_MEM + IMAGE_BASE, 1, (size_t)file_size, f) : 0;
    fclose(f);
#endif
    if (IMAGE_BASE + n != hos_image_end) {
        fprintf(stderr, "%s: %zu bytes, the lifted code expects %#llx: lift and image do not match\n", image, n,
                (unsigned long long)(hos_image_end - IMAGE_BASE));
        return 1;
    }
    hos_start_mark("image");
    hos_mem_init(hos_image_end);
    {   /* (longshot) Widescreen and ultrawide (the widescreen system mod): HOS_ASPECT=<ratio> (2.3889 for 3440x1440), else the Insert menu's
           Aspect ratio (on unless it says 0) takes the main monitor's shape. The game's picture takes that shape at its own height (the
           world wider at the sides on an ultrawide screen, narrower on a 16:10 or 4:3 one), its 16:9 cameras the picture's ratio.
           An output that is not 16:9 takes precedence over both HOS_ASPECT and the Aspect ratio, matching the menu's picture. Wider
           than 16:9 the HUD, menus and movies keep the middle 16:9; narrower they fill the picture's width. Until now the one 16:9
           constant in the game's data was changed and the 16:9 picture stretched to the window. */
        const char *e = getenv("HOS_ASPECT");
        float want = e ? (float)atof(e) : 0.0f;
        if (!e) {
            void hos_monitor_prepare(void);
            int hos_monitor_screen_size(int *,int *);
            int hos_monitor_main_size(int *,int *);
            hos_monitor_prepare();   /* (the monitors, without the settings) */
            int sw=0,sh=0;
            /* (the screen's shape before the game's settings are read: an older file's 16:9 on a screen narrower than 16:9
               moves to the monitor's shape there, longshot-game options_store.rs migrate's version 6. The current or main
               monitor's, since the saved fullscreen monitor is itself a setting) */
            if (!hos_monitor_main_size(&sw,&sh)) {
                sw=GetSystemMetrics(SM_CXSCREEN); sh=GetSystemMetrics(SM_CYSCREEN);
            }
            if (hos_screen_ratio <= 0.0f) hos_screen_ratio = sh > 0 ? (float)sw / (float)sh : 0.0f;   /* (Linux: set by the SDL init) */
            /* (then the settings: the saved fullscreen monitor's size, when it is the one the run starts on) */
            if (!hos_monitor_screen_size(&sw,&sh)) {
                sw=GetSystemMetrics(SM_CXSCREEN); sh=GetSystemMetrics(SM_CYSCREEN);
            }
            /* (the Aspect ratio as the run started with it: the monitor's shape unless it says the game's 16:9) */
            const int on = HOS_SETTING_START(ultrawide, 1) != 0;
            if (on && sh > 0) want = (float)sw / (float)sh;
        }
        extern volatile uint64_t hos_wide_out, hos_wide_scene;
        extern volatile float hos_wide_ratio, hos_wide_squeeze, hos_wide_margin;
        uint32_t hos_output_size(int height);
        /* The picture for that shape (game/game.h game_wide_picture, the widescreen system mod's: an output of a shape of its
           own, the Insert menu's Aspect ratio of 21:9, 16:10, 4:3 or a 32:9 surround, asks for that shape over HOS_ASPECT and
           Ultrawide; a screen narrower than 16:9 keeps the game's height and is narrower; at most HOS_WIDE_MAX_PX pixels, as
           host/hos_wide_size.h's, which the Insert menu's Output and Render resolution rows share). The host keeps its words
           for the swapchain's size and the renderer (nn_applet.c, rx_backend.c); the game side logs it */
        GameWidePicture picture;
        if (game_wide_picture(want, hos_output_size(0), hos_output_size(1), &picture)) {
            hos_wide_out = (uint64_t)picture.out_h << 32 | picture.out_w;
            hos_wide_scene = (uint64_t)picture.scene_h << 32 | picture.scene_w;
            hos_wide_ratio = picture.ratio;
            hos_wide_squeeze = picture.squeeze;
            hos_wide_margin = picture.margin;
            hos_aspect_ratio = hos_wide_ratio;
        }
    }
    hos_log("boot: image %zu MB at %#llx, %llu MB of memory for the game", n >> 20, IMAGE_BASE,
            (unsigned long long)(hos_total_memory >> 20));
    if (hos_game_module_path()) hos_log("boot: the game module %s", hos_game_module_path());
#ifndef A64_MEM_ZERO
    memory_notice();
#endif
    /* (longshot) the game side (game/game.h, liblongshot_rs.a): the core's engine sites installed, the mods found (the
       profile's mods and profile.json, the system mods: the loader's scan) and their RomFS files published, and the mod runtime's
       step added to the acquire phase (it starts the mods at its first run). After the RomFS index, before the guest's
       first instruction */
    hos_start_mark("host");
    game_init();
    hos_start_mark("game_init");

    const A64Image *im = hos_game_image();   /* (the image's boot constants: gen/image.c, through the module's table) */
    Ctx *c = hos_boot_main_thread(im->main_stack_size);
    uint64_t sp = c->x[31];
    void hos_prof_start(void);
    hos_prof_start();   /* HOS_PROFILE_EVERY=<seconds>, the samplers, HOS_PROFILE=1 */
    void hos_chain_start(void);
    hos_chain_start();  /* HOS_CHAIN=<path> */
    hos_ab_start();     /* (longshot) HOS_AB=<switch>=<value>: an A/B within the run (host/hos_ab.c), before the game's threads */
#ifdef _WIN32
    timeBeginPeriod(1);   /* 1 ms timer resolution: the 60 Hz vsync and the game's frame pacing sleep in short steps */
    no_power_throttling();
    ws_floor();   /* (the game's memory kept in RAM under memory pressure: host/ws_floor.h) */
#endif
    void hos_display_start(void);
    hos_display_start();  /* the game's window; HOS_HEADLESS=1 for none */
    hos_start_mark("display");
    /* nn::init::Start's order (sdk+0xfa060), with rtld's three callbacks done here: f1 only marks rtld initialized,
       f2 is every module's DT_INIT, f3 the DT_FINIs (not needed: we never return from nnMain to unload). */
    call_guest(c, im->entry_init_libc0, sp, "_init_libc0");
    hos_start_mark("libc0");
    c->x[0] = hos_thread_handle(hos_self());   /* the main thread's handle */
    c->x[1] = 0;                               /* program arguments: none (an unmapped address) */
    call_guest_args(c, im->entry_nnosInitialize, sp, "nnosInitialize");
    hos_start_mark("nnos");
    void hos_thread_adopt_guest(HosThread *t);
    hos_thread_adopt_guest(hos_self());
    call_guest(c, im->entry_init_libc1, sp, "_init_libc1");
    hos_start_mark("libc1");
    /* nninitInitializeSdkModule (sdk+0xfa000) only opens the SDK's service clients (sm:, diag, oe, aoc, err, fs,
       pctl) over IPC; the HLE stands in for every one of them, so it is not run. */
    call_guest(c, im->entry_nninitStartup, sp, "nninitStartup");
    hos_start_mark("nninit");
    call_guest(c, im->entry_init_libc2, sp, "_init_libc2");
    hos_start_mark("libc2");
    for (int i = 0; i < im->module_count; i++) {
        char what[64];
        snprintf(what, sizeof what, "%s DT_INIT", im->module_name[i]);
        call_guest(c, im->module_init[i], sp, what);
    }
    hos_start_mark("module_init");   /* (nnMain entered next) */
    call_guest(c, im->entry_nnMain, sp, "nnMain");
    /* (longshot) the game is over: RenHDrum's backends stop and let go of the pads (host/rumble_renhdrum.c) */
    void hos_sdl_vibration_shutdown(void);
    hos_sdl_vibration_shutdown();
    hos_log("nnMain returned");
    void hos_pad_speaker_shutdown(void);   /* (longshot) host/pad_speaker.c */
    hos_pad_speaker_shutdown();
    void hos_crash_clean_end(void);
    hos_crash_clean_end();
    return 0;
}

#ifndef _WIN32
/* (linux) The window belongs on the process's main thread (SDL), so the game runs on a thread of its own, with the
   stack the guest main thread's lifted code needs (the main thread has the system's 8 MB): host/posix/display_sdl.c */
static int game_argc;
static char **game_argv;
static DWORD WINAPI game_thread(void *p) {
    (void)p;
    const UINT result = (UINT)game_main(game_argc, game_argv);
    void hos_crash_clean_end(void);
    hos_crash_clean_end();
    ExitProcess(result);
}
/* (longshot, linux) Room in the drivers' own shader caches for what the preparation builds. The pipelines the notes predict (~43,000
   in the game, vk_draw.cpp predict_run) are built into the driver's disk cache alone, not into longshot_vk_pipelines.bin, which is read in whole
   at every start. NVIDIA's cache holds 1 GiB by default and cleans itself down to that as it is written: a full preparation filled
   it to the limit (1026 MB) and the pipelines it dropped were compiled again in play. Mesa's (RADV, ANV) has the same 1 GiB default.
   Raised for this process only, before anything loads Vulkan; a value the player set (or longshot_env.txt) is kept. Windows: the
   NVIDIA driver takes its size from the control panel's Shader Cache Size alone (no environment variable), for every program;
   the launcher raises it through NVIDIA's driver settings (LongshotLauncher's DriverSettings.RaiseShaderCache), and the game
   reads it for the log and the pipeline cache file's rule (gpu/vk/nvidia_cache_limit.h) */
static void driver_cache_room(void) {
    setenv("__GL_SHADER_DISK_CACHE_SIZE", "10737418240", 0);   /* (10 GiB, bytes) */
    setenv("MESA_SHADER_CACHE_MAX_SIZE", "10G", 0);
}
#include <errno.h>
#include <sys/stat.h>
/* (longshot, linux) NVIDIA's driver keeps no shader cache at all when __GL_SHADER_DISK_CACHE_PATH names a folder that does not exist:
   it neither creates it nor falls back to ~/.cache/nvidia, and every start compiles every pipeline again (a test of 300 pipelines:
   7.9 ms each at the first start and at the second, against 0.06 ms from the cache; driver 620.70). The folder a player or a
   launcher named is made here, before anything loads Vulkan. Mesa makes its own (MESA_SHADER_CACHE_DIR, parents too). Not needed:
   NVIDIA files the cache by the program's file name alone (bin/longshot), not its folder, bytes or date, nor VkApplicationInfo, so
   an update in place, a folder moved or copied and every Longshot folder on the PC share one cache (a cache of another driver or
   GPU is the driver's to drop) */
static void driver_cache_folder(void) {
    const char *dir = getenv("__GL_SHADER_DISK_CACHE_PATH");
    if (!dir || !*dir || strlen(dir) >= 4096) return;
    char path[4096];
    strcpy(path, dir);
    for (char *p = path + 1;; p++) {   /* (each parent, then the folder itself: mkdir -p) */
        const char c = *p;
        if (c != '/' && c) continue;
        *p = 0;
        if (mkdir(path, 0700) != 0 && errno != EEXIST) {
            fprintf(stderr, "vk: __GL_SHADER_DISK_CACHE_PATH %s: cannot make %s (%s): NVIDIA's driver keeps no shader cache\n", dir,
                    path, strerror(errno));
            return;
        }
        if (!c) {   /* (a file already at that name counts as made for mkdir, but the driver can't use it) */
            struct stat st;
            if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode))
                fprintf(stderr, "vk: __GL_SHADER_DISK_CACHE_PATH %s: cannot make it, a file has that name: NVIDIA's driver keeps no shader cache\n", dir);
            return;
        }
        *p = '/';
    }
}
/* (longshot, linux) RADV_FORCE_VRS_CONFIG_FILE dropped before anything loads Vulkan. The Steam Deck's Game Mode sets it for
   Steam and everything it starts, naming a file it writes the Half Rate Shading rate to (/tmp/radv_vrs.<random>, "1x1" when
   off). When that file exists, RADV forces VRS for the device and puts that into every graphics pipeline's key, so nothing
   built without it is found, in the driver's cache or in ours: measured on a Steam Deck OLED (RADV, Mesa 26.2.0-devel), the
   same install compiled its 32,438 noted pipelines at about 20 a second (25-30 minutes) with the variable naming a file, empty
   or "1x1", and loaded them in 22 s without it or with it naming no file. The preparation (the Builder, a first start from the
   desktop) runs without it, so every start from Game Mode compiled again what it built. Dropped only when it names a file that
   exists, which is when RADV reads it; no other driver reads it. RX_VK_HALF_RATE_SHADING=1 keeps it: Steam's Half Rate Shading
   works for Longshot then (little: RADV leaves a fragment program that reads its position at full rate, and nearly all of
   ours do), and the starts in Game Mode compile their own pipelines. RADV_FORCE_VRS, a rate someone set by hand, is kept.
   The variable is named in LONGSHOT_DRIVER_ENV_SET for the renderer's driver cache line. A restart (hos_relaunch.c) starts
   again from the first environment and drops it again */
static void driver_env_choose(void) {
    const char *file = getenv("RADV_FORCE_VRS_CONFIG_FILE");
    struct stat st;
    if (!file || !*file || stat(file, &st) != 0) return;
    const char *keep = getenv("RX_VK_HALF_RATE_SHADING");
    if (keep && !strcmp(keep, "1")) {
        snprintf(driver_env_said, sizeof driver_env_said,
                 "vk: RADV_FORCE_VRS_CONFIG_FILE kept (RX_VK_HALF_RATE_SHADING=1): Steam's Half Rate Shading reaches the game, "
                 "and RADV gives every graphics pipeline another key than the preparation's, so they are compiled again");
    } else {
        snprintf(driver_env_said, sizeof driver_env_said,
                 "vk: RADV_FORCE_VRS_CONFIG_FILE=%.300s dropped: with it RADV gives every graphics pipeline another key than the "
                 "preparation's and compiles them all again; Steam's Half Rate Shading has no effect on Longshot "
                 "(RX_VK_HALF_RATE_SHADING=1 keeps it)", file);
        unsetenv("RADV_FORCE_VRS_CONFIG_FILE");
        setenv("LONGSHOT_DRIVER_ENV_SET", "RADV_FORCE_VRS_CONFIG_FILE", 1);
    }
    fprintf(stderr, "%s\n", driver_env_said);
}
int main(int argc, char **argv) {
    hos_start_mark("main");   /* (the executable and its libraries loaded: host/start_timeline.h) */
#ifndef __EMSCRIPTEN__
#endif
    {   /* (longshot) --version, --help and `longshot mod` (which points at the builder's mod tools): game/game.h
           game_mod_tool, in Rust: first, so it starts nothing of the game. -1: not the tools' command line, the game starts */
        const int tool = game_mod_tool(argc, argv);
        if (tool >= 0) return tool;
    }
    if (!game_module_first(argc, argv)) return 1;
    if (!started_by_builder()) return 1;   /* (and the builder's channel ends kept from what the game starts) */
    wait_for_debugger();
    hos_start_mark("channel");
#ifdef TRACY_ENABLE
    hos_tracy_start();   /* (LONGSHOT_TRACY: the profiler's client, in the game alone: host/hos_tracy.h) */
#endif
    int hos_display_init(void);
    void hos_display_loop(void);
    hos_game_layout();   /* (the game folder's cache/ and logs/, before anything writes there, --prepare-shaders too: longshot-game's layout.rs) */
    {
        void hos_relaunch_keep_env(void);   /* (host/hos_relaunch.c: whether the game was given a stderr, for a restart) */
        hos_relaunch_keep_env();
    }
    load_longshot_env();
    profile_start_slot();   /* (the profile's start_slot as HOS_START_SLOT, after the file, which may set it) */
    hos_profiling_env();   /* (HOS_PROFILE=1, host/profiling.c: after the file, which may set it) */
    {   /* (longshot) the game's test mode's switches (--mod-tests <folder>, or HOS_MOD_TESTS) and --mod-dev, before the
           options file, the sandbox and the mods are looked at (game/game.h game_start_args): -1 goes on, else the run
           did not start and this is its exit code */
        const int code = game_start_args(argc, argv);
        if (code >= 0) return code;
    }
    hos_options_choose();   /* (host/options_path.c) */
    driver_cache_room();
    driver_cache_folder();
    driver_env_choose();
    game_argc = argc, game_argv = argv;
    int prepare_shaders = 0;
    for (int i = 1; i < argc; i++) {
        if (i == 1 && !strcmp(argv[i], "--prepare-shaders")) prepare_shaders = 1;
        else if (!strcmp(argv[i], "--romfs") || !strcmp(argv[i], "--user") || !strcmp(argv[i], "--compile-shaders") ||
                 hos_settings_arg(argv[i]) == 2) i++;
    }
#ifndef __EMSCRIPTEN__
    // doc: docs/dev/reference/sandbox.md
    /* (longshot) the process sandbox (host/sandbox_linux.c): every run, the user folder chosen (its move from an older build's
       place done) and mods' network routed to the builder, then the process confined, before SDL, the sound or Vulkan start a thread (one
       already running would stay outside Landlock below ABI 8). Not for the builder's preparation, which runs no game.
       HOS_SANDBOX=0 turns it off; HOS_SANDBOX=strict that cannot confine ends the start here */
    if (!prepare_shaders) {
        user_dir_early(argc, argv);
        (void)hos_save_dir_choose();   /* (the save folder made before its rule: game_main refuses an unusable one) */
        if (hos_sandbox_start(argc, argv) < 0) return 1;
    }
#endif
    /* The builder's preparation worker needs Vulkan, but no SDL display. */
    const int window = prepare_shaders ? 0 : hos_display_init();
    if (window < 0) {
        hos_log_flush();
        return 1;
    }
    HANDLE t = CreateThread(NULL, 64u << 20, game_thread, NULL, 0, NULL);
    if (!t) {
        fprintf(stderr, "cannot start the game's thread\n");
        return 1;
    }
    SetThreadDescription(t, L"Game");
    if (window) hos_display_loop();   /* (does not return: the window's events until the process ends) */
    void hos_display_wait_windowless(HANDLE game);
    hos_display_wait_windowless(t);   /* (no window: the menu's Restart now and Quit, until the game's thread ends) */
    return 0;
}
#endif

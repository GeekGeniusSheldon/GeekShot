/* The game's file system stays inside its mounts and never works through links (host/nn_fs.c guest_path_ok, delete_tree
   over host/posix/win32_posix.c): ".." parts, \\ and : refused; deleting a save folder removes links, not their targets;
   a link is a reparse point. Linux. */
#include "ls_paths.h"
#include <windows.h>
#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
static DWORD last_error;
#define HOS_FS_PATH 1024   /* (host/nn_fs.c's path buffers, #1497) */
#define HOS_PATH_CAP MAX_PATH   /* (host/hos_paths.h, as on Linux) */
static void hos_log(const char *f, ...) { (void)f; }
#include "cut/fs_links.inc"
#include "cut/fs_links_nn.inc"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); return 1; } } while (0)
int main(void) {
    static char base[PATH_MAX], cmd0[PATH_MAX + 16];
    snprintf(base, sizeof base, "%s/tmp/fs-links-XXXXXX", LS_BUILD);
    snprintf(cmd0, sizeof cmd0, "mkdir -p '%s/tmp'", LS_BUILD);
    if (system(cmd0) || !mkdtemp(base)) return 2;
    char *argv[] = {NULL, base};
    CHECK(guest_path_ok("") && guest_path_ok("slot_00/progress.sav") && guest_path_ok("a//b/c.d"));
    CHECK(!guest_path_ok("..") && !guest_path_ok("slot_00/../../x") && !guest_path_ok("a/./b"));
    CHECK(!guest_path_ok("a\\..\\b") && !guest_path_ok("C:/x") && !guest_path_ok("a:stream") && !guest_path_ok("a\nb"));
    char save[PATH_MAX], victim[PATH_MAX], keep[PATH_MAX], cmd[3 * PATH_MAX];
    snprintf(save, sizeof save, "%s/save", argv[1]);
    snprintf(victim, sizeof victim, "%s/victim", argv[1]);
    snprintf(keep, sizeof keep, "%s/victim/keep.txt", argv[1]);
    snprintf(cmd, sizeof cmd, "mkdir -p '%s/slot_00/inner' '%s' && echo x > '%s' && echo s > '%s/slot_00/progress.sav' && "
             "ln -s '%s' '%s/slot_00/link' && ln -s '%s' '%s/slot_00/inner/file'", save, victim, keep, save, victim, save, keep, save);
    CHECK(system(cmd) == 0);
    char slot[PATH_MAX];
    snprintf(slot, sizeof slot, "%s\\slot_00", save);
    delete_tree(slot);
    struct stat st;
    CHECK(stat(keep, &st) == 0);      /* what the links pointed to is still there */
    CHECK(lstat(slot, &st) != 0);     /* and the slot is gone, links and all */
    char dir[PATH_MAX], dirlink[PATH_MAX];
    snprintf(dir, sizeof dir, "%s/plain", argv[1]);
    snprintf(dirlink, sizeof dirlink, "%s/plain/up1", argv[1]);
    snprintf(cmd, sizeof cmd, "mkdir -p '%s' && ln -s . '%s'", dir, dirlink);
    CHECK(system(cmd) == 0);
    CHECK((GetFileAttributesA(dirlink) & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ==
          (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY));
    CHECK(!(GetFileAttributesA(dir) & FILE_ATTRIBUTE_REPARSE_POINT));
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", base);
    CHECK(system(cmd) == 0);
    puts("ok");
    return 0;
}

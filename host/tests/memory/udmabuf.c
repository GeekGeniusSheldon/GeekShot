/* hos_main.c's /dev/udmabuf start-up check (issue 1135): opened, the guest window is a memfd's whether or not
   size_limit_mb can be read (a container's /sys), said once in the log when not; EACCES/EPERM warn once, on stderr.
   Under Auto a device that does not open is said with errno's reason, a missing one (ENOENT) also with what loads it;
   with the row On or Off the line is not written.
   argv[1]: "limit", or the errno case 0-4 (EACCES, EPERM, ENOENT, EIO, success) whose once-only warning it checks first. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "c_check.h"
#define hos_log(...) (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
static const char *limit_path;   /* (the limit file's stand-in; NULL: missing) */
static FILE *fixture_fopen(const char *path, const char *mode) {
    return strcmp(path, "/sys/module/udmabuf/parameters/size_limit_mb") || !limit_path ? NULL : fopen(limit_path, mode);
}
static int opens, open_errno;
static int fake_open(void) { if (opens) return open("/dev/null", O_RDWR); errno = open_errno; return -1; }
#define fopen fixture_fopen
#include "cut/udmabuf_check.inc"
#undef fopen
static int row;   /* (the guest_memfd row: 0 Auto, 1 Off, 2 On) */
static int decide(void) { return udmabuf_usable(row); }
static char said[2048];
static int run(int opened, const char *limit) {   /* (usable; what went to stderr in said) */
    opens = opened, limit_path = limit;
    fflush(stderr);
    FILE *log = tmpfile();
    const int saved = dup(2);
    dup2(fileno(log), 2);
    const int usable = decide();
    fflush(stderr);
    dup2(saved, 2), close(saved);
    rewind(log);
    said[fread(said, 1, sizeof said - 1, log)] = 0;
    fclose(log);
    return usable;
}
int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "limit")) {
        const int errors[] = {EACCES, EPERM, ENOENT, EIO, 0}, c = atoi(argv[1]);
        open_errno = errors[c];
        char both[4096];
        run(c == 4, NULL), snprintf(both, sizeof both, "%s", said);
        run(c == 4, NULL), strncat(both, said, sizeof both - strlen(both) - 1);
        if (c < 2) {
            CHECK(strstr(both, "WARNING:") && !strstr(strstr(both, "WARNING:") + 1, "WARNING:"));
            const char *words[] = {"/dev/udmabuf", "permission", "group", "udev", "longshot.magicbean.dev/settings/advanced/", "AMD"};
            for (int i = 0; i < 6; i++) CHECK(strstr(both, words[i]));
        } else CHECK(!strstr(both, "WARNING"));
        /* (the line under Auto: errno's reason every time, and what loads the device only when it is missing) */
        if (c < 4) CHECK(strstr(said, "cannot be opened (") && strstr(said, strerror(errors[c])));
        else CHECK(!strstr(said, "cannot be opened"));
        CHECK(!strstr(said, "modprobe udmabuf") == (c != 2));
        if (c == 2) CHECK(strstr(said, "longshot.magicbean.dev/settings/advanced/"));
        for (row = 1; row <= 2; row++) CHECK(run(c == 4, NULL) == (c == 4) && !strstr(said, "cannot be opened"));
        row = 0;
    }   /* (then the limit file's cases, every mode: the cut's mutants are run against each) */
    CHECK(run(1, NULL) == 1 && strstr(said, "size_limit_mb") && strstr(said, "64 MB"));
    const char *texts[] = {"64\n", "256\n", "0\n", "x\n", ""};
    char path[64];   /* (in the check's working folder, one per process: udmabuf_0 to _4 and _limit run at once) */
    snprintf(path, sizeof path, "udmabuf_size_limit_mb.%d", (int)getpid());
    for (int i = 0; i < 5; i++) {   /* (readable, whatever it holds: quietly) */
        FILE *f = fopen(path, "w");
        CHECK(f);
        if (!f) return 1;
        fputs(texts[i], f), fclose(f);
        CHECK(run(1, path) == 1 && !said[0]);
    }
    open_errno = ENOENT;
    CHECK(run(0, NULL) == 0 && run(0, path) == 0);
    remove(path);
    return LS_DONE();
}
